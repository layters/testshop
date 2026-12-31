#include "escrow_dht.hpp"

#include "../neroshop_config.hpp"
#include "../core/crypto/sha3.hpp"
#include "../core/database/database.hpp"
#include "../core/protocol/rpc/protobuf.hpp"
#include "../core/protocol/transport/client.hpp"
#include "../core/protocol/transport/put_result.hpp"
#include "../core/settings.hpp"
#include "../core/tools/timestamp.hpp"
#include "../core/wallet/monero/signature.hpp"
#include "../core/wallet/wallet.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <stdexcept>

namespace neroshop {

UserEscrowIdentity::UserEscrowIdentity(const User& user) : user(user), user_id(user.get_id()),
    public_pem(user.get_public_key()), private_pem(user.get_private_key()) {}

std::string UserEscrowIdentity::id() const { return user_id; }

std::string UserEscrowIdentity::sign(const std::string& text) {
    return user.get_wallet()->sign_message(text, monero_message_signature_type::SIGN_WITH_SPEND_KEY);
}

bool UserEscrowIdentity::verify(const std::string& text, const std::string& address, const std::string& signature) {
    return is_signed_by(*user.get_wallet()->get_monero_wallet(), monero_utils::is_valid_address, text, address, signature);
}

std::string UserEscrowIdentity::public_key() const { return public_pem; }

std::string UserEscrowIdentity::private_key() const { return private_pem; }

// Called on the worker's thread, monero-cpp pauses its background sync meanwhile
std::string UserEscrowIdentity::payout_address() {
    return user.get_wallet()->create_subaddress(0, "neroshop escrow").m_address.get();
}

DhtEscrowTransport::DhtEscrowTransport() {
    const std::string path = neroshop::get_default_database_path() + "/" + NEROSHOP_DATABASE_FILENAME;
    if(sqlite3_open_v2(path.c_str(), &mappings, SQLITE_OPEN_READONLY, nullptr) != SQLITE_OK) {
        sqlite3_close(mappings);
        throw std::runtime_error("Cannot open the neroshop database. Restart neroshop and try again.");
    }
    sqlite3_busy_timeout(mappings, 2000);
}

DhtEscrowTransport::~DhtEscrowTransport() { sqlite3_close(mappings); }

// Values of the DHT mappings stored by the local daemon for a search term
std::vector<std::string> DhtEscrowTransport::mapped_keys(const std::string& search_term, const std::string& content) {
    std::vector<std::string> keys;
    sqlite3_stmt * stmt = nullptr;
    if(sqlite3_prepare_v2(mappings, "SELECT DISTINCT key FROM mappings WHERE search_term = ?1 AND content = ?2;", -1, &stmt, nullptr) == SQLITE_OK) {
        sqlite3_bind_text(stmt, 1, search_term.c_str(), search_term.length(), SQLITE_STATIC);
        sqlite3_bind_text(stmt, 2, content.c_str(), content.length(), SQLITE_STATIC);
        while(sqlite3_step(stmt) == SQLITE_ROW) keys.emplace_back(reinterpret_cast<const char *>(sqlite3_column_text(stmt, 0)));
    }
    sqlite3_finalize(stmt);
    return keys;
}

// Connects when needed, also after the daemon was restarted. Null if it does not run
static Client * connected(std::unique_ptr<Client>& client) {
    if(client && !client->is_connected()) client.reset();
    if(!client) {
        auto fresh = std::make_unique<Client>();
        if(fresh->connect(NEROSHOP_IPC_DEFAULT_PORT, "127.0.0.1")) client = std::move(fresh);
    }
    return client.get();
}

// Orders and messages never change, so an answer that came late is as good as a new one
std::string DhtEscrowTransport::get(const std::string& key) {
    if(Client * client = connected(reader)) {
        const std::string late = client->take_late_value(key);
        if(!late.empty()) return late;
    }
    return ask(key);
}

std::string DhtEscrowTransport::ask(const std::string& key) {
    Client * client = connected(reader);
    if(!client) return "";
    std::vector<uint8_t> response;
    client->get(key, response);
    neroshop::DhtMessage message;
    if(response.empty() || !message.ParseFromArray(response.data(), static_cast<int>(response.size())) || message.has_error()) return "";
    const auto& data = message.response().response().data();
    const auto it = data.find("value");
    return (it != data.end()) ? it->second : "";
}

std::string DhtEscrowTransport::key_for(const std::string& value) { return neroshop::crypto::sha3_256(value); }

bool DhtEscrowTransport::publish(const std::string& value) {
    Client * client = connected(writer);
    if(!client) return false;
    std::vector<uint8_t> response;
    client->put(key_for(value), value, response, 5000); // not a minute: this thread has other work
    return put_result(response) == PutResult::Sent;
}

std::vector<std::string> DhtEscrowTransport::mailbox_keys(const std::string& mailbox) { return mapped_keys(mailbox, "message"); }

std::vector<EscrowOrderInfo> DhtEscrowTransport::lookup_order(const std::string& order_id) {
    std::vector<EscrowOrderInfo> orders;
    if(known_orders.size() > 10000) known_orders.clear();
    // Anybody can store records under this id. Each is downloaded and checked once, and a
    // flood of them only takes a few seconds of every round until the right one is reached
    const auto fetch = [this](const std::string& key) { return get(key); };
    for(const auto& [key, value] : inbox.collect(mapped_keys(order_id, "order"), fetch, std::chrono::seconds(10))) {
        // The same key can be mapped to other ids too, where it says nothing
        auto known = known_orders.find({ order_id, key });
        if(known == known_orders.end()) known = known_orders.emplace(std::make_pair(order_id, key), order_seal::read_signed(value, order_id, verify_order)).first;
        if(known->second) orders.push_back({ known->second->customer_id, known->second->seller_id, known->second->total });
    }
    return orders;
}

std::string DhtEscrowTransport::lookup_public_key(const std::string& user_id) {
    std::vector<std::string> records;
    for(const auto& key : mapped_keys(user_id, "user")) records.push_back(ask(key)); // these do change
    return order_seal::agreed_public_key(records, user_id, verify_order);
}

std::string DhtEscrowTransport::now() { return neroshop::timestamp::get_current_utc_timestamp(); }

std::string DhtEscrowTransport::expiration() { return neroshop::timestamp::get_utc_timestamp_after_duration(30, "days"); }

static nlohmann::json settings() {
    const auto json = nlohmann::json::parse(neroshop::load_json(), nullptr, false);
    return json.is_object() ? json : nlohmann::json::object();
}

bool experimental_escrow_enabled() {
    const auto json = settings();
    return json.contains("experimental_escrow") && json["experimental_escrow"] == true;
}

EscrowArbiter configured_escrow_arbiter() {
    EscrowArbiter arbiter;
    const auto json = settings();
    if(json.contains("escrow_arbiter") && json["escrow_arbiter"].is_object()) {
        const auto& entry = json["escrow_arbiter"];
        if(entry.contains("id") && entry["id"].is_string()) arbiter.id = entry["id"].get<std::string>();
        if(entry.contains("fee_address") && entry["fee_address"].is_string()) arbiter.fee_address = entry["fee_address"].get<std::string>();
    }
    return arbiter;
}

}
