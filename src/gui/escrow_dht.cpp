#include "escrow_dht.hpp"

#include "../neroshop_config.hpp"
#include "../core/crypto/sha3.hpp"
#include "../core/database/database.hpp"
#include "../core/protocol/rpc/protobuf.hpp"
#include "../core/protocol/transport/client.hpp"
#include "../core/protocol/transport/put_result.hpp"
#include "../core/settings.hpp"
#include "../core/tools/timestamp.hpp"
#include "../core/wallet/wallet.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <mutex>
#include <set>
#include <stdexcept>

namespace neroshop {

UserEscrowIdentity::UserEscrowIdentity(const User& user) : user(user), user_id(user.get_id()),
    public_pem(user.get_public_key()), private_pem(user.get_private_key()) {}

std::string UserEscrowIdentity::id() const { return user_id; }

std::string UserEscrowIdentity::sign(const std::string& text) {
    return user.get_wallet()->sign_message(text, monero_message_signature_type::SIGN_WITH_SPEND_KEY);
}

bool UserEscrowIdentity::verify(const std::string& text, const std::string& address, const std::string& signature) {
    const auto* wallet = user.get_wallet();
    return wallet && wallet->verify_spend_key(text, address, signature);
}

std::string UserEscrowIdentity::public_key() const { return public_pem; }

std::string UserEscrowIdentity::private_key() const { return private_pem; }

// WalletSession holds this lock during sync and payment. Do not block logout.
std::unique_lock<std::mutex> UserEscrowIdentity::lock_backend() {
    auto* wallet = user.get_wallet();
    if (!wallet) throw std::runtime_error("no wallet is open");
    std::unique_lock<std::mutex> access(wallet->backend_mutex, std::try_to_lock);
    if (!access) throw std::runtime_error("Wallet is busy. Try again later.");
    return access;
}

bool UserEscrowIdentity::ready() {
    const auto wallet = user.get_wallet();
    behind = false;
    if(!wallet || !wallet->is_opened()) return false;
    std::unique_lock<std::mutex> access(wallet->backend_mutex, std::try_to_lock);
    if(!access || !wallet->is_connected_to_daemon()) return false;
    behind = !wallet->is_daemon_synced();
    return !behind && wallet->is_synced() && wallet->get_monero_wallet()->get_primary_address() == user_id;
}

std::string UserEscrowIdentity::network() { return user.get_wallet()->get_wallet_network_type_as_string(); }

bool UserEscrowIdentity::valid(const std::string& address) {
    const auto net = user.get_wallet()->get_wallet_network_type();
    // Monero subaddress prefixes 42, 63 and 36, in base58. Reject primary and integrated addresses.
    const char prefix = net == WalletNetworkType::Mainnet ? '8' : net == WalletNetworkType::Testnet ? 'B' : '7';
    return address.size() == 95 && address.front() == prefix
        && monero_utils::is_valid_address(address, static_cast<monero::monero_network_type>(net));
}

std::vector<DirectAddress> UserEscrowIdentity::list() {
    auto access = lock_backend();
    std::vector<DirectAddress> addresses;
    for(const auto& a : user.get_wallet()->get_monero_wallet()->get_account(0, true).m_subaddresses)
        addresses.push_back({a.m_index.get(), a.m_address.get(), a.m_label ? *a.m_label : ""});
    return addresses;
}

std::string UserEscrowIdentity::address_at(unsigned index) {
    auto access = lock_backend();
    return user.get_wallet()->get_monero_wallet()->get_address(0, index);
}

DirectAddress UserEscrowIdentity::create(const std::string& label) {
    auto access = lock_backend();
    // Wallet::create_subaddress rejects used indices. A restored index may
    // already have receipts, so let the allocator distinguish recovery from reuse.
    const auto a = user.get_wallet()->get_monero_wallet()->create_subaddress(0, label);
    return {a.m_index.get(), a.m_address.get(), label, a.m_is_used.get()};
}

void UserEscrowIdentity::set_label(unsigned index, const std::string& label) {
    auto access = lock_backend();
    user.get_wallet()->get_monero_wallet()->set_subaddress_label(0, index, label);
}

void UserEscrowIdentity::save() {
    auto access = lock_backend();
    user.get_wallet()->get_monero_wallet()->save();
}

std::vector<DirectTransfer> UserEscrowIdentity::incoming() {
    auto access = lock_backend();
    monero::monero_transfer_query query;
    query.m_is_incoming = true;
    query.m_account_index = 0;
    std::vector<DirectTransfer> result;
    const auto transfers = user.get_wallet()->get_monero_wallet()->get_transfers(query);
    std::set<std::shared_ptr<monero::monero_tx_wallet>> transactions;
    for(const auto& transfer : transfers) {
        if(!transfer) continue;
        const auto tx = transfer->m_tx;
        if(!tx) continue;
        transactions.insert(tx);
        const auto in = std::dynamic_pointer_cast<monero::monero_incoming_transfer>(transfer);
        if(!in || !in->m_account_index || *in->m_account_index != 0 || !in->m_address || !in->m_amount
            || (tx->m_is_failed && *tx->m_is_failed)) continue;
        const bool confirmed = tx->m_is_confirmed && *tx->m_is_confirmed && !(tx->m_in_tx_pool && *tx->m_in_tx_pool);
        const bool unlocked = confirmed && tx->m_is_locked && !*tx->m_is_locked;
        result.push_back({*in->m_address, *in->m_amount, unlocked, confirmed});
    }
    for(const auto& tx : transactions) monero_utils::free(std::static_pointer_cast<monero::monero_tx>(tx));
    return result;
}

std::vector<DirectTransfer> UserEscrowIdentity::outgoing() {
    auto access = lock_backend();
    const auto opened = user.get_wallet();
    // A query waits for a sync that's still running, and would hold up signing out.
    if(!opened || !opened->is_opened() || (opened->is_connected_to_daemon() && !opened->is_synced()))
        throw std::runtime_error("The wallet is still syncing");
    const auto wallet = opened->get_monero_wallet();
    if(wallet->get_primary_address() != user_id) return {};
    monero::monero_transfer_query query;
    query.m_is_incoming = false;
    query.m_account_index = 0;
    std::vector<DirectTransfer> result;
    std::set<std::shared_ptr<monero::monero_tx_wallet>> transactions;
    for(const auto& transfer : wallet->get_transfers(query)) {
        if(!transfer || !transfer->m_tx) continue;
        const auto tx = transfer->m_tx;
        transactions.insert(tx);
        const auto out = std::dynamic_pointer_cast<monero::monero_outgoing_transfer>(transfer);
        if(!out || !out->m_account_index || *out->m_account_index != 0 || (tx->m_is_failed && *tx->m_is_failed)) continue;
        const bool pool = tx->m_in_tx_pool && *tx->m_in_tx_pool;
        const bool confirmed = !pool && tx->m_is_confirmed && *tx->m_is_confirmed;
        if(!confirmed && !pool) continue;
        const bool unlocked = confirmed && tx->m_is_locked && !*tx->m_is_locked;
        // A seed restore can recover a spend without its destinations. Never use the transfer total.
        for(const auto& dest : out->m_destinations) {
            if(dest && dest->m_address && !dest->m_address->empty() && dest->m_amount && *dest->m_amount)
                result.push_back({*dest->m_address, *dest->m_amount, unlocked, confirmed});
        }
    }
    for(const auto& tx : transactions) monero_utils::free(std::static_pointer_cast<monero::monero_tx>(tx));
    return result;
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
    if(sqlite3_prepare_v2(mappings, "SELECT DISTINCT key FROM mappings WHERE search_term = ?1 AND content = ?2 ORDER BY key;", -1, &stmt, nullptr) == SQLITE_OK) {
        sqlite3_bind_text(stmt, 1, search_term.c_str(), search_term.length(), SQLITE_STATIC);
        sqlite3_bind_text(stmt, 2, content.c_str(), content.length(), SQLITE_STATIC);
        while(!stopped && sqlite3_step(stmt) == SQLITE_ROW) keys.emplace_back(reinterpret_cast<const char *>(sqlite3_column_text(stmt, 0)));
    }
    sqlite3_finalize(stmt);
    return keys;
}

// Connects when needed, also after the daemon was restarted. Null if it does not run
Client * DhtEscrowTransport::connected(std::unique_ptr<Client>& client) {
    {
        std::lock_guard<std::mutex> lock(connections);
        if(stopped) return nullptr;
        if(client && client->is_connected()) return client.get();
        client = std::make_unique<Client>();
    }
    if(!client->connect(NEROSHOP_IPC_DEFAULT_PORT, "127.0.0.1")) {
        std::lock_guard<std::mutex> lock(connections);
        client.reset();
    }
    return stopped ? nullptr : client.get();
}

// shutdown wakes poll/recv. Only the worker releases the socket descriptor,
// so a concurrent close cannot race descriptor reuse.
void DhtEscrowTransport::cancel() noexcept {
    std::lock_guard<std::mutex> lock(connections);
    stopped = true;
    if(reader) reader->shutdown();
    if(writer) writer->shutdown();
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
    for(const auto& key : mapped_keys(user_id, "user")) {
        if(stopped) return {};
        records.push_back(ask(key));
    }
    return stopped ? std::string{} : order_seal::agreed_public_key(records, user_id, verify_order, false);
}

std::optional<std::string> DhtEscrowTransport::lookup_direct_key(const std::string& user_id,
    const std::function<bool()>& interrupted) {
    // Keep results for each mapping until the scan finishes, even if new keys
    // sort before those already checked. Verify the current set together.
    auto& scan = key_scans[user_id];
    std::vector<std::string> records;
    unsigned requests = 0;
    for(const auto& key : mapped_keys(user_id, "user")) {
        if(stopped || (interrupted && interrupted())) return std::nullopt;
        auto it = scan.find(key);
        if(it == scan.end()) {
            if(requests == 4) return std::nullopt;
            it = scan.emplace(key, ask(key)).first;
            ++requests;
        }
        records.push_back(it->second);
    }
    if(stopped) return std::nullopt;
    key_scans.erase(user_id);
    return order_seal::agreed_public_key(records, user_id, verify_order, true);
}

std::vector<OrderValue> DhtEscrowTransport::orders(const std::string& user_id, const std::function<bool()>& interrupted) {
    std::vector<OrderValue> result;
    const auto cancelled = [&] { return stopped || (interrupted && interrupted()); };
    if(cancelled()) return {};
    sqlite3 * local = nullptr;
    const auto path = neroshop::get_default_database_path() + "/" + NEROSHOP_USERDATA_FILENAME;
    if(sqlite3_open_v2(path.c_str(), &local, SQLITE_OPEN_READONLY, nullptr) == SQLITE_OK) {
        sqlite3_busy_timeout(local, 2000);
        sqlite3_stmt * stmt = nullptr;
        if(sqlite3_prepare_v2(local, "SELECT value FROM my_order WHERE user_id=?1;", -1, &stmt, nullptr) == SQLITE_OK) {
            sqlite3_bind_text(stmt, 1, user_id.c_str(), user_id.size(), SQLITE_STATIC);
            while(!cancelled() && sqlite3_step(stmt) == SQLITE_ROW) result.push_back({true, reinterpret_cast<const char *>(sqlite3_column_text(stmt, 0))});
        }
        sqlite3_finalize(stmt);
    }
    sqlite3_close(local);
    if(cancelled()) return {};
    const auto fetch = [this](const std::string& key) { return get(key); };
    for(const auto& [key, value] : inbox.collect(mapped_keys(user_id, "order"), fetch, std::chrono::seconds(2), cancelled))
        result.push_back({false, value});
    return result;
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
