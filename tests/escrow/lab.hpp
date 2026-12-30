#pragma once

// Buyer, seller and arbiter on one computer: three EscrowControllers with their own database
// files, talking through an in-memory DHT. Which wallet they use is up to the test.
// Real code: controller, envelope (RSA, AES-GCM, chunks), sqlite storage, adapter, EscrowSession.
// SIMULATED: the DHT, and time. Identities are simulated too unless a test brings its own.

#include "core/market/escrow_controller.hpp"
#include "core/market/escrow_session_adapter.hpp"
#include "core/crypto/rsa.hpp"

#include <openssl/evp.h>
#include <openssl/rsa.h>

#include <algorithm>
#include <cstdio>
#include <iostream>
#include <map>
#include <memory>
#include <random>

namespace lab {

using namespace neroshop;
using nlohmann::json;

inline int64_t now = 1790000000; // seconds, shared by all parties

// Everything that outlives the program asks here first. From event number `cut_at` on nothing
// gets through any more: the power is off until restore().
struct Power {
    int events = 0, cut_at = 0;
    int again = 0; // the next cut comes this many events after the power is back
    bool off = false;
    bool on() {
        if(++events == cut_at) off = true;
        return !off;
    }
    void restore() { off = false; cut_at = again ? events + again : 0; again = 0; }
};

struct Dht {
    std::map<std::string, std::vector<std::string>> mail; // mailbox -> keys
    std::map<std::string, std::string> values, public_keys, secrets;
    std::map<std::string, std::string> said; // everything that was ever published, also what got lost: others may have seen it
    std::vector<std::string> posted; // the same, in the order it went out
    std::map<std::string, std::vector<EscrowOrderInfo>> orders;
    std::mt19937 random { 1 };
    int lost = 0, doubled = 0, drop_percent = 0; // of all messages
    int timeout = 0; // seconds it takes to find out that a value is not there
    std::function<void()> on_request = [] {}; // before every get, put and lookup

    void wait(int seconds) { now += seconds; }
    bool chance(int percent) { return percent > 0 && static_cast<int>(random() % 100) < percent; }
    void store(const std::string& value) {
        const std::string key = escrow_hash(value);
        if(values.emplace(key, value).second) mail[json::parse(value)["recipient_id"]].push_back(key);
    }
    void put(const std::string& value) {
        said.emplace(escrow_hash(value), value);
        posted.push_back(value);
        if(chance(drop_percent)) { ++lost; return; }
        store(value);
        if(chance(drop_percent)) { // the same chunk under another key
            json copy = json::parse(value);
            copy["copy"] = ++doubled;
            store(copy.dump());
        }
    }
};

class Transport : public EscrowTransport {
public:
    Dht& dht; Power& power; sqlite3 *& database;
    bool stored_first = true;
    int late = 0; // seconds until the daemon answers a put, because it also tries a node that cannot be reached: too late for us
    Transport(Dht& dht, Power& power, sqlite3 *& database) : dht(dht), power(power), database(database) {}
    bool publish(const std::string& value) override {
        if(!sqlite3_get_autocommit(database)) stored_first = false; // sent from inside an open transaction
        if(!power.on()) return false;
        dht.on_request();
        dht.put(value);
        if(late) { dht.wait(late); return false; }
        return true;
    }
    std::vector<std::string> mailbox_keys(const std::string& box) override {
        std::vector<std::string> keys = dht.mail[box];
        if(dht.drop_percent) std::shuffle(keys.begin(), keys.end(), dht.random);
        return keys;
    }
    std::string get(const std::string& key) override {
        dht.on_request();
        if(dht.chance(dht.drop_percent)) return "";
        if(!dht.values.count(key)) dht.wait(dht.timeout);
        return dht.values[key];
    }
    std::string key_for(const std::string& value) override { return escrow_hash(value); }
    std::vector<EscrowOrderInfo> lookup_order(const std::string& id) override { dht.on_request(); return dht.orders[id]; }
    std::string lookup_public_key(const std::string& id) override { dht.on_request(); return dht.public_keys[id]; }
    std::function<void()> on_cancel;
    void cancel() noexcept override { if(on_cancel) on_cancel(); }
    std::function<std::optional<std::string>(const std::string&)> on_direct_key; // to answer in steps
    std::optional<std::string> lookup_direct_key(const std::string& id, const std::function<bool()>&) override {
        return on_direct_key ? on_direct_key(id) : lookup_public_key(id);
    }
    std::string now() override { return "2026-12-26T00:00:00Z"; }
    std::string expiration() override { return "2027-01-26T00:00:00Z"; }
};

inline int key_bits = 2048; // neroshop uses 4096, that would make the tests five times slower

// One RSA key pair per name for the whole program: making them takes long
inline const std::pair<std::string, std::string>& keys_of(const std::string& name) {
    static std::map<std::string, std::pair<std::string, std::string>> all;
    auto& pair = all[name];
    if(pair.first.empty()) {
        EVP_PKEY * key = EVP_RSA_gen(key_bits);
        pair = { crypto::rsa_get_public_key(key), crypto::rsa_get_private_key(key) };
        EVP_PKEY_free(key);
    }
    return pair;
}

class Identity : public EscrowIdentity {
public:
    Dht& dht; std::string name;
    Identity(Dht& dht, const std::string& name) : dht(dht), name(name) { dht.secrets[name] = "secret of " + name; }
    std::string id() const override { return name; }
    std::string sign(const std::string& text) override { return escrow_hash(dht.secrets[name] + text); }
    bool verify(const std::string& text, const std::string& address, const std::string& signature) override {
        return dht.secrets.count(address) && escrow_hash(dht.secrets[address] + text) == signature;
    }
    std::string public_key() const override { return keys_of(name).first; }
    std::string private_key() const override { return keys_of(name).second; }
    std::string payout_address() override { return "payout-" + name; }
};

struct Party {
    Dht& dht;
    Power power;
    std::unique_ptr<EscrowIdentity> identity;
    sqlite3 * database = nullptr;
    Transport transport;
    std::string file;
    EscrowSessionFactory factory;
    EscrowArbiter trusted;
    EscrowLimits limits;
    bool enabled = true;
    std::unique_ptr<EscrowController> escrow;
    int restarts = 0;

    Party(Dht& dht, std::unique_ptr<EscrowIdentity> who, const std::string& file, EscrowSessionFactory factory, const EscrowArbiter& trusted)
        : dht(dht), identity(std::move(who)), transport(dht, power, database), file(file), factory(std::move(factory)), trusted(trusted) {
        remove_files();
        dht.public_keys[identity->id()] = identity->public_key();
        start();
    }
    ~Party() { stop(); remove_files(); }
    Party(const Party&) = delete;

    void remove_files() { for(const char * end : { "", "-journal", "-wal", "-shm" }) std::remove((file + end).c_str()); }
    void stop() { escrow.reset(); sqlite3_close(database); database = nullptr; }
    void start() {
        if(sqlite3_open(file.c_str(), &database) != SQLITE_OK) throw std::runtime_error("cannot open the database");
        sqlite3_commit_hook(database, [](void * power) { return static_cast<Power *>(power)->on() ? 0 : 1; }, &power);
        escrow = std::make_unique<EscrowController>(database, *identity, transport, factory, enabled, trusted, [] { return now; }, limits);
        sqlite3_stmt * statement = nullptr; // the controller must ask for a real write to the disk...
        sqlite3_prepare_v2(database, "PRAGMA synchronous;", -1, &statement, nullptr);
        if(sqlite3_step(statement) != SQLITE_ROW || sqlite3_column_int(statement, 0) != 3) throw std::runtime_error("commits may get lost");
        sqlite3_finalize(statement);
        sqlite3_exec(database, "PRAGMA synchronous = OFF; PRAGMA fullfsync = OFF; PRAGMA journal_mode = MEMORY;", nullptr, nullptr, nullptr); // ...but not thousands of times here
    }
    void restart() { stop(); power.restore(); ++restarts; start(); }

    EscrowRecord record(const std::string& order) {
        auto found = escrow->find(order);
        return found ? *found : EscrowRecord{};
    }
};

enum class Goal { Release, Refund, RuleForBuyer, RuleForSeller };

struct Order {
    std::string id;
    EscrowMode mode;
    Goal goal;
    uint64_t amount;
    std::function<void(const std::string& address, uint64_t amount)> deposit;
    std::function<void()> after_round = {}; // for example: mine a block
    std::string address = {};
    int rounds = 0;
};

inline bool contains(const std::string& text, const char * part) { return text.find(part) != std::string::npos; }

// What the user of this client would click next, going by nothing but what it shows
inline void click(Order& order, Party& me, Party& buyer, Party& seller, Party& arbiter) {
    EscrowController& c = *me.escrow;
    const EscrowRecord r = me.record(order.id);
    const std::string& state = r.status.state;
    if(&me == &buyer && r.stage.empty()) {
        c.offer(order.id, order.amount, order.mode, seller.identity->id(), arbiter.trusted, 1790000000);
    } else if(&me != &buyer && r.stage == "offered") c.accept(order.id);
    else if(&me == &buyer && !r.status.address.empty() && order.address.empty()) {
        order.address = r.status.address;
        order.deposit(order.address, order.amount);
    } else if(r.status.needs_confirmation) c.confirm_ruling(order.id);
    else if(&me == &buyer && order.goal == Goal::Release && contains(state, "Paid into escrow")) c.approve_release(order.id);
    else if(&me == &seller && order.goal == Goal::Refund && contains(state, "Paid into escrow")) c.request_refund(order.id);
    else if(&me == &buyer && order.goal >= Goal::RuleForBuyer && contains(state, "Paid into escrow")) c.open_dispute(order.id);
    else if(&me == &arbiter && contains(state, "your decision")) {
        c.rule_dispute(order.id, order.goal == Goal::RuleForBuyer ? EscrowRole::Buyer : EscrowRole::Seller);
    }
}

// The orders page enables its buttons by the phase, so it has to fit what the text says
inline bool phase_fits(const EscrowRecord& r) {
    const std::string& phase = r.status.phase;
    const auto is = [&](std::initializer_list<const char *> any) { return std::find(any.begin(), any.end(), phase) != any.end(); };
    if(r.status.state.empty()) return true; // not started
    if(contains(r.status.state, "Do not pay yet")) return is({ "key_exchange", "address_check" });
    if(contains(r.status.state, "Waiting for the deposit")) return is({ "awaiting_deposit" });
    if(contains(r.status.state, "Paid into escrow")) return is({ "funded", "signed_away" });
    if(contains(r.status.state, "Dispute open")) return is({ "disputed" });
    if(contains(r.status.state, "Releasing")) return is({ "releasing" });
    if(contains(r.status.state, "Refunding")) return is({ "refunding" });
    if(contains(r.status.state, "The arbiter ruled")) return is({ "ruling" });
    if(r.finished || contains(r.status.state, "Paid out")) return is({ "settled" });
    return !phase.empty();
}

// Runs orders side by side until nobody has anything left to do. Empty on success, otherwise what everybody shows.
inline std::string run(const std::vector<Order *>& orders, Party& buyer, Party& seller, Party& arbiter, int max_rounds = 60, int64_t seconds = 61) {
    const auto takes_part = [&](const Party * p, const Order * order) { return p == &buyer || p == &seller || order->mode == EscrowMode::TwoOfThree; };
    std::vector<Party *> all { &buyer, &seller };
    if(std::any_of(orders.begin(), orders.end(), [&](const Order * order) { return takes_part(&arbiter, order); })) all.push_back(&arbiter);
    for(const Order * order : orders) buyer.dht.orders[order->id].push_back({ buyer.identity->id(), seller.identity->id(), order->amount });
    for(int round = 1; round <= max_rounds; ++round) {
        bool finished = true;
        for(Party * p : all) {
            const auto step = [&](const std::function<void()>& action) {
                try { action(); } catch(const std::exception&) { if(!p->power.off) throw; } // the program is gone
                if(p->power.off) p->restart();
            };
            step([&] { p->escrow->poll(); });
            for(Order * order : orders) if(takes_part(p, order)) {
                order->rounds = round;
                step([&] { click(*order, *p, buyer, seller, arbiter); });
                const EscrowRecord r = p->record(order->id);
                if(!r.status.alarm.empty()) return p->file + " stopped: " + r.status.alarm + " " + r.status.notice;
                if(!phase_fits(r)) return p->file + ": phase \"" + r.status.phase + "\" does not fit \"" + r.status.state + "\"";
                if(!r.status.address.empty() && !order->address.empty() && r.status.address != order->address) return "different addresses";
                finished = finished && r.finished;
            }
        }
        if(finished) return "";
        now += seconds;
        for(Order * order : orders) if(order->after_round) order->after_round();
    }
    std::string text = "not finished after " + std::to_string(max_rounds) + " rounds";
    for(Party * p : all) for(const Order * order : orders) if(takes_part(p, order)) {
        const EscrowRecord r = p->record(order->id);
        text += "\n    " + p->file + " " + order->id + ": " + r.stage + " | " + r.status.state + " | " + r.status.notice + " | " + r.error;
    }
    return text;
}
inline std::string run(Order& order, Party& buyer, Party& seller, Party& arbiter, int max_rounds = 60, int64_t seconds = 61) {
    return run(std::vector<Order *> { &order }, buyer, seller, arbiter, max_rounds, seconds);
}

}
