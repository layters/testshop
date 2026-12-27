// Order to payout between local parties, without network or Monero.
// SIMULATED: the DHT is an in-memory map, wallet, session and signatures are fakes.
// Real code under test: controller, envelope (AES-GCM + RSA-OAEP, chunking), sqlite storage.

#include "core/market/escrow_worker.hpp"
#include "core/market/escrow_text.hpp"
#include "core/market/order_store.hpp"
#include "core/protocol/transport/put_result.hpp"
#include "core/crypto/rsa.hpp"

#include <openssl/evp.h>

#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <mutex>
#include <set>

using namespace neroshop;
using nlohmann::json;

static int checks = 0, failures = 0;
#define CHECK(condition) do { checks++; if(!(condition)) { failures++; std::cerr << "FAIL line " << __LINE__ << ": " #condition "\n"; } } while(0)

static std::string digest(const std::string& text) {
    unsigned char out[EVP_MAX_MD_SIZE]; unsigned int length = 0;
    EVP_Digest(text.data(), text.size(), out, &length, EVP_sha256(), nullptr);
    static const char * hex = "0123456789abcdef";
    std::string s;
    for(unsigned int i = 0; i < length; i++) { s += hex[out[i] >> 4]; s += hex[out[i] & 15]; }
    return s;
}

struct FakeChain { // shared by all fake wallets
    std::map<std::string, uint64_t> balance;
    std::vector<std::vector<Payout>> submitted;
    size_t payload_padding = 0; // makes messages as large as real multisig data
};
static FakeChain chain;
static int64_t fake_time = 1000000;
static int sessions_opened = 0;

class FakeWallet : public MultisigWallet {
public:
    std::string multisig_address;
    std::string prepare() override { return "info"; }
    std::string make(const std::vector<std::string>& peers, int) override { multisig_address = "MS" + digest(peers.at(0)).substr(0, 8); return ""; }
    std::string exchange(const std::vector<std::string>&) override { return ""; }
    bool ready() const override { return !multisig_address.empty(); }
    std::string address() const override { return multisig_address; }
    std::string export_info() override { return "export"; }
    void import_info(const std::vector<std::string>&) override {}
    uint64_t unlocked_balance() override { return chain.balance[multisig_address]; }
    uint64_t locked_balance() override { return 0; }
    std::string create_payout(const std::vector<Payout>& outputs, bool) override {
        return json{ {"to", outputs.at(0).address}, {"amount", outputs.at(0).amount}, {"signatures", 0} }.dump();
    }
    TxSummary describe(const std::string& hex) override {
        auto j = json::parse(hex);
        return TxSummary{ { Payout{ j["to"], j["amount"].get<uint64_t>() } }, 0, 0, true };
    }
    SignResult sign(const std::string& hex) override {
        auto j = json::parse(hex);
        j["signatures"] = j["signatures"].get<int>() + 1;
        return { j.dump(), j["signatures"].get<int>() >= 2 };
    }
    std::vector<std::string> submit(const std::string& hex) override {
        chain.submitted.push_back(describe(hex).outputs);
        chain.balance[multisig_address] = 0;
        return { "txid" };
    }
    PayoutState payout_state(const std::vector<std::string>&) override { return PayoutState::Final; }
    void save() override {}
};

// Toy stand-in for EscrowSession: the group address is derived from the order, then 2 signatures release or refund
class FakeSession : public EscrowSessionPort {
public:
    FakeSession(const EscrowTerms& terms, EscrowRole role, const std::string& saved, EscrowPersist persist) : terms(terms), role(role), persist(std::move(persist)) {
        data = saved.empty() ? json{ {"state", "new"}, {"address", ""}, {"ready", json::array()}, {"proposal", ""} } : json::parse(saved);
        wallet.multisig_address = data["address"];
    }
    std::vector<EscrowMessage> start() override {
        if(data["state"] != "new") return {};
        data["state"] = "setup";
        return stored({ make("setup", "") });
    }
    std::vector<EscrowMessage> resend() override { return {}; }
    std::vector<EscrowMessage> on_message(const EscrowMessage& m, const std::string& sender) override {
        const std::string slot = m.type + "/" + sender;
        std::set<std::string> handled = data.value("handled", std::set<std::string>{});
        if(!handled.insert(slot).second) return {};
        data["handled"] = handled;
        if(m.type == "setup") {
            std::set<std::string> ready = data["ready"].get<std::set<std::string>>();
            ready.insert(sender);
            data["ready"] = ready;
            if(ready.size() >= (terms.mode == EscrowMode::TwoOfTwo ? 1u : 2u) && data["state"] == "setup") {
                wallet.make({ terms.order_id }, 2);
                data["address"] = wallet.address();
                data["state"] = "awaiting funds";
            }
        } else if(m.type == "proposal") {
            data["proposal"] = json::parse(m.payload)["tx"];
            data["state"] = "payout proposed";
        } else if(m.type == "done") {
            data["state"] = m.payload;
        } else if(m.type == "dispute") {
            data["state"] = "disputed";
        }
        return stored({});
    }
    std::vector<EscrowMessage> approve_release() override { return stored(payout(terms.seller_payout, "released")); }
    std::vector<EscrowMessage> request_refund() override { return stored(payout(terms.buyer_refund, "refunded")); }
    std::vector<EscrowMessage> open_dispute() override { data["state"] = "disputed"; return stored({ make("dispute", "") }); }
    std::vector<EscrowMessage> rule_dispute(EscrowRole) override { throw std::runtime_error("not in the toy session"); }
    std::vector<EscrowMessage> confirm_ruling() override { return {}; }
    std::vector<EscrowMessage> cancel_attempt() override { return {}; }
    std::vector<EscrowMessage> poll() override {
        if(data["state"] == "awaiting funds" && wallet.unlocked_balance() >= terms.amount) data["state"] = "funded";
        return stored({});
    }
    EscrowSessionStatus status() const override {
        return { data["state"], data["address"], "", "", false, data["state"] == "released" || data["state"] == "refunded" };
    }
    std::string serialize() const override { return data.dump(); }
private:
    std::vector<EscrowMessage> stored(std::vector<EscrowMessage> messages) { persist(data.dump()); return messages; }
    EscrowMessage make(const std::string& type, const std::string& payload) {
        EscrowMessage m;
        m.order_id = terms.order_id; m.type = type; m.payload = payload; m.round = 1;
        return m;
    }
    std::vector<EscrowMessage> payout(const std::string& to, const std::string& done) {
        std::string tx = data["proposal"];
        if(tx.empty()) tx = wallet.create_payout({ { to, terms.amount } }, true);
        const TxSummary summary = wallet.describe(tx);
        if(summary.outputs.size() != 1 || summary.outputs[0].address != to || summary.outputs[0].amount != terms.amount) return {};
        const SignResult signed_tx = wallet.sign(tx);
        if(!signed_tx.complete) {
            data["state"] = "payout proposed"; data["proposal"] = signed_tx.hex;
            return { make("proposal", json{ {"tx", signed_tx.hex}, {"pad", std::string(chain.payload_padding, 'a')} }.dump()) };
        }
        wallet.submit(signed_tx.hex);
        data["state"] = done;
        return { make("done", done) };
    }
    EscrowTerms terms; EscrowRole role; EscrowPersist persist; json data; FakeWallet wallet;
};

static EscrowSessionFactory fake_factory() {
    return [](const EscrowTerms& t, EscrowRole r, const std::string& saved, EscrowPersist persist) {
        sessions_opened++;
        return std::make_unique<FakeSession>(t, r, saved, std::move(persist));
    };
}

struct FakeDht {
    std::map<std::string, std::vector<std::pair<std::string, std::string>>> mail; // mailbox -> (key, value)
    std::map<std::string, std::string> public_keys, secrets;
    std::map<std::string, std::vector<EscrowOrderInfo>> orders; // what the order records on the DHT say
    std::map<std::string, std::string> values; // key -> value
    size_t largest = 0;
    int puts = 0;
    bool online = true;
    std::mutex mutex; // the worker test reads on another thread
    void put(const std::string& value) {
        const std::lock_guard<std::mutex> lock(mutex);
        largest = std::max(largest, value.size());
        const std::string box = json::parse(value)["recipient_id"];
        const std::string key = digest(value);
        puts++;
        values[key] = value;
        for(auto& item : mail[box]) if(item.first == key) return;
        mail[box].emplace_back(key, value);
    }
};

class FakeTransport : public EscrowTransport {
public:
    FakeDht& dht;
    int gets = 0;
    std::set<std::string> broken; // keys that cannot be read
    explicit FakeTransport(FakeDht& d) : dht(d) {}
    bool publish(const std::string& value) override { if(!dht.online) return false; dht.put(value); return true; }
    std::vector<std::string> mailbox_keys(const std::string& box) override {
        const std::lock_guard<std::mutex> lock(dht.mutex);
        std::vector<std::string> keys;
        for(const auto& item : dht.mail[box]) keys.insert(keys.begin(), item.first); // out of order
        return keys;
    }
    std::string get(const std::string& key) override { const std::lock_guard<std::mutex> lock(dht.mutex); gets++; return broken.count(key) ? "" : dht.values[key]; }
    std::string key_for(const std::string& value) override { return digest(value); }
    std::vector<EscrowOrderInfo> lookup_order(const std::string& id) override { const std::lock_guard<std::mutex> lock(dht.mutex); return dht.orders[id]; }
    std::string lookup_public_key(const std::string& id) override { const std::lock_guard<std::mutex> lock(dht.mutex); return dht.public_keys[id]; }
    std::string now() override { return "2026-12-26T00:00:00Z"; }
    std::string expiration() override { return "2027-01-26T00:00:00Z"; }
};

struct KeyPair { std::string pub, priv; };
static KeyPair new_keys() {
    EVP_PKEY * key = crypto::rsa_generate_keys_get();
    KeyPair pair{ crypto::rsa_get_public_key(key), crypto::rsa_get_private_key(key) };
    EVP_PKEY_free(key);
    return pair;
}

class FakeIdentity : public EscrowIdentity {
public:
    FakeDht& dht; std::string name; KeyPair keys;
    FakeIdentity(FakeDht& d, const std::string& n) : dht(d), name(n), keys(new_keys()) {
        dht.public_keys[name] = keys.pub;
        dht.secrets[name] = "secret of " + name;
    }
    std::string id() const override { return name; }
    std::string sign(const std::string& text) override { return digest(dht.secrets[name] + text); }
    bool verify(const std::string& text, const std::string& address, const std::string& signature) override {
        return dht.secrets.count(address) && digest(dht.secrets[address] + text) == signature;
    }
    std::string public_key() const override { return keys.pub; }
    std::string private_key() const override { return keys.priv; }
    std::string payout_address() override { return "payout-" + name; }
};

static EscrowLimits small_amounts() { EscrowLimits limits; limits.policy.max_network_fee = 1000; return limits; }

struct Party { // one local client: its own database file, restartable
    FakeIdentity identity; FakeTransport transport; std::string file; sqlite3 * db = nullptr;
    std::unique_ptr<EscrowController> escrow;
    Party(FakeDht& dht, const std::string& name) : identity(dht, name), transport(dht), file("escrow-test-" + name + ".sqlite3") {
        std::remove(file.c_str());
        sqlite3_open(file.c_str(), &db);
        // a table of an existing user database must survive
        sqlite3_exec(db, "CREATE TABLE favorites(user_id TEXT, listing_key TEXT); INSERT INTO favorites VALUES('u','l');", nullptr, nullptr, nullptr);
        sqlite3_close(db); db = nullptr;
        restart();
    }
    void restart(bool enabled = true) {
        escrow.reset();
        if(db) sqlite3_close(db);
        sqlite3_open(file.c_str(), &db);
        escrow = std::make_unique<EscrowController>(db, identity, transport, fake_factory(), enabled,
            EscrowArbiter{ "arbiter", "payout-arbiter", 50 }, [] { return fake_time; }, small_amounts());
    }
    int count(const char * sql) {
        sqlite3_stmt * s = nullptr; sqlite3_prepare_v2(db, sql, -1, &s, nullptr);
        sqlite3_step(s); int n = sqlite3_column_int(s, 0); sqlite3_finalize(s); return n;
    }
    std::string state(const std::string& order) { auto r = escrow->find(order); return r ? r->status.state : "none"; }
    std::string stage(const std::string& order) { auto r = escrow->find(order); return r ? r->stage : "none"; }
    ~Party() { escrow.reset(); sqlite3_close(db); std::remove(file.c_str()); }
};

static void store_before_publish() {
    struct Database {
        int create = SQLITE_OK, insert = SQLITE_OK, writes = 0;
        int execute(const std::string&) { return create; }
        int execute_params(const std::string&, const std::vector<std::string>& args) {
            CHECK(args == std::vector<std::string>({ "id", "buyer", "signed order" }));
            ++writes;
            return insert;
        }
    } db;
    int puts = 0;
    const auto send = [&](bool delivered) {
        const int before = db.writes;
        return store_and_publish_order(&db, "id", "buyer", "signed order", [&] {
            CHECK(db.writes == before + 1 && db.insert == SQLITE_OK);
            ++puts;
            return delivered;
        });
    };
    db.create = SQLITE_BUSY;
    CHECK(!send(true) && puts == 0 && db.writes == 0);
    db.create = SQLITE_OK;
    db.insert = SQLITE_FULL;
    CHECK(!send(true) && puts == 0 && db.writes == 1);
    db.insert = SQLITE_OK;
    CHECK(!send(false) && puts == 1);
    CHECK(send(true) && puts == 2);
}

static void ambiguous_order_retry() {
    using P = PutResult;
    const auto check_retry = [](const std::vector<P>& replies, P expected) {
        size_t calls = 0;
        const auto result = put_with_retry([&] { return replies.at(calls++); });
        CHECK(result == expected && calls == replies.size());
    };
    check_retry({ P::Unknown, P::Failed }, P::Unknown);
    check_retry({ P::Unknown, P::Unknown, P::Failed }, P::Unknown);
    check_retry({ P::Unknown, P::Unknown, P::Unknown }, P::Unknown);
    check_retry({ P::Failed }, P::Failed);
    check_retry({ P::Sent }, P::Sent);
    check_retry({ P::OnlyHere }, P::OnlyHere);
    check_retry({ P::Unknown, P::Sent }, P::Sent);
    check_retry({ P::Unknown, P::Unknown, P::OnlyHere }, P::OnlyHere);
}

int main() {
    store_before_publish();
    ambiguous_order_retry();
    FakeDht dht;
    Party buyer(dht, "buyer"), seller(dht, "seller"), arbiter(dht, "arbiter"), mallory(dht, "mallory");
    const EscrowArbiter market{ "arbiter", "payout-arbiter", 50 };
    const auto order = [&](const std::string& id, uint64_t total) { dht.orders[id] = { { "buyer", "seller", total } }; };
    order("o1", 1000000000000ULL); order("o2", 2000000); order("o3", 77000); order("o4", 88000);
    const auto round = [&] { for(int i = 0; i < 3; i++) { buyer.escrow->poll(); seller.escrow->poll(); arbiter.escrow->poll(); } };

    // switched off by default: nothing happens
    buyer.restart(false);
    CHECK(!buyer.escrow->available());
    CHECK(!buyer.escrow->offer("o0", 1000, EscrowMode::TwoOfTwo, "seller", market, 1).empty());
    CHECK(dht.mail.empty());
    EscrowController none(buyer.db, buyer.identity, buyer.transport, EscrowSessionFactory{}, true);
    CHECK(!none.available());
    buyer.restart();

    // 2-of-2: order, messages, release; offline at first, restarts in between
    dht.online = false;
    CHECK(buyer.escrow->offer("o1", 1000000000000ULL, EscrowMode::TwoOfTwo, "seller", market, 1).empty());
    CHECK(buyer.count("SELECT COUNT(*) FROM escrow_outbox") > 0);
    CHECK(dht.mail.empty());
    buyer.restart();
    dht.online = true;
    buyer.escrow->poll();
    CHECK(!dht.mail.empty());
    CHECK(buyer.count("SELECT COUNT(*) FROM escrow_outbox WHERE acked = 0") > 0); // published is not delivered
    CHECK(!buyer.escrow->offer("o1", 5, EscrowMode::TwoOfTwo, "seller", market, 1).empty()); // no second session
    seller.escrow->poll();
    CHECK(seller.stage("o1") == "offered");
    CHECK(seller.escrow->find("o1")->terms.amount == 1000000000000ULL);
    CHECK(!buyer.escrow->approve_release("o1").empty()); // not active yet
    seller.restart();
    CHECK(seller.escrow->accept("o1").empty());
    round();
    CHECK(buyer.stage("o1") == "active" && seller.stage("o1") == "active");
    CHECK(buyer.state("o1") == "awaiting funds" && seller.state("o1") == "awaiting funds");
    const std::string address = buyer.escrow->find("o1")->status.address;
    CHECK(!address.empty() && address == seller.escrow->find("o1")->status.address);
    chain.balance[address] = 1000000000000ULL;
    round();
    CHECK(buyer.state("o1") == "funded" && seller.state("o1") == "funded");
    CHECK(!buyer.escrow->open_dispute("o1").empty()); // no arbiter in 2-of-2
    CHECK(buyer.count("SELECT COUNT(*) FROM escrow_outbox WHERE acked = 0") == 0); // all acknowledged
    chain.payload_padding = 120000; // well above one DHT value
    buyer.restart();
    CHECK(buyer.escrow->approve_release("o1").empty());
    CHECK(chain.submitted.empty()); // one signature is not enough
    round();
    CHECK(seller.state("o1") == "payout proposed");
    seller.restart();
    CHECK(seller.escrow->approve_release("o1").empty());
    round();
    CHECK(chain.submitted.size() == 1 && chain.submitted[0][0].address == "payout-seller" && chain.submitted[0][0].amount == 1000000000000ULL);
    CHECK(buyer.state("o1") == "released" && seller.state("o1") == "released");
    CHECK(dht.largest > 2200 && dht.largest <= 3700); // chunked and below the IPC buffer
    CHECK(buyer.count("SELECT COUNT(*) FROM favorites") == 1);
    for(const auto& [box, items] : dht.mail) {
        CHECK(box.rfind("escrow:", 0) == 0);
        for(const auto& item : items) CHECK(item.second.find("payout-") == std::string::npos); // encrypted
    }
    chain.payload_padding = 0;

    // finished: no more wallet, not ongoing
    CHECK(buyer.escrow->find("o1")->finished && !buyer.escrow->has_ongoing() && !seller.escrow->has_ongoing());
    int opened = sessions_opened;
    buyer.restart(); round();
    CHECK(sessions_opened == opened);
    CHECK(!buyer.escrow->approve_release("o1").empty());

    // replaying everything changes nothing
    sqlite3_exec(seller.db, "DELETE FROM escrow_seen;", nullptr, nullptr, nullptr);
    round();
    CHECK(seller.state("o1") == "released" && chain.submitted.size() == 1);

    // 2-of-3 refund
    CHECK(buyer.escrow->offer("o2", 2000000, EscrowMode::TwoOfThree, "seller", market, 2).empty());
    CHECK(buyer.escrow->find("o2")->terms.arbiter_fee == 10000); // 0.5%
    round();
    CHECK(arbiter.stage("o2") == "none"); // nothing for the arbiter before the seller agrees
    // A saved refusal must disappear once the seller has corrected the settings.
    CHECK(sqlite3_exec(seller.db, "UPDATE escrow_session SET error = "
        "'the arbiter or fee address in this offer is not the one configured here' WHERE order_id = 'o2';",
        nullptr, nullptr, nullptr) == SQLITE_OK);
    CHECK(sqlite3_changes(seller.db) == 1);
    CHECK(seller.escrow->find("o2")->error.empty());
    CHECK(escrow_text::explain("the arbiter or fee address in this offer is not the one configured here")
        .find("This offer names a different arbiter") == 0);
    CHECK(seller.escrow->accept("o2").empty());
    round();
    CHECK(arbiter.stage("o2") == "offered");
    CHECK(arbiter.escrow->accept("o2").empty());
    round();
    CHECK(buyer.stage("o2") == "active" && seller.stage("o2") == "active" && arbiter.stage("o2") == "active");
    CHECK(buyer.state("o2") == "awaiting funds" && seller.state("o2") == "awaiting funds" && arbiter.state("o2") == "awaiting funds");
    CHECK(buyer.escrow->open_dispute("o2").empty());
    round();
    CHECK(seller.state("o2") == "disputed" && arbiter.state("o2") == "disputed");
    CHECK(seller.escrow->request_refund("o2").empty());
    round();
    CHECK(buyer.escrow->request_refund("o2").empty());
    round();
    CHECK(chain.submitted.size() == 2 && chain.submitted[1][0].address == "payout-buyer");
    CHECK(seller.state("o2") == "refunded" && arbiter.state("o2") == "refunded");

    // decline
    CHECK(buyer.escrow->offer("o3", 77000, EscrowMode::TwoOfTwo, "seller", market, 3).empty());
    round();
    CHECK(seller.escrow->decline("o3").empty());
    round();
    CHECK(buyer.stage("o3") == "declined" && seller.stage("o3") == "declined");

    // attacks: forged sender, stranger, damaged chunk, junk
    CHECK(buyer.escrow->offer("o4", 88000, EscrowMode::TwoOfTwo, "seller", market, 4).empty());
    round();
    CHECK(seller.escrow->accept("o4").empty());
    round();
    const auto deliver = [&](FakeIdentity& signer, const std::string& claimed, const std::string& type, const std::string& payload) {
        EscrowEnvelope e;
        e.message.order_id = "o4"; e.message.type = type; e.message.payload = payload; e.message.sender_id = claimed;
        e.message.terms_hash = escrow_negotiation_hash(buyer.escrow->find("o4")->terms);
        e.recipient_id = "buyer"; e.sender_key = signer.public_key();
        e.signature = signer.sign(escrow_signing_text(e));
        for(const auto& v : escrow_split(escrow_seal(buyer.identity.public_key(), "buyer", escrow_envelope_to_json(e).dump()),
            escrow_mailbox("buyer"), "t", "x")) dht.put(v);
        buyer.escrow->poll();
    };
    deliver(mallory.identity, "seller", "done", "released");   // signature does not match the sender
    deliver(mallory.identity, "mallory", "done", "released");  // validly signed, not a participant
    CHECK(buyer.state("o4") == "awaiting funds");
    auto changed = buyer.escrow->find("o4")->terms;
    changed.seller_payout = "payout-mallory";
    deliver(seller.identity, "seller", "accept", json{ {"terms", escrow_terms_to_json(changed)}, {"offer", json::object()} }.dump());
    CHECK(buyer.escrow->find("o4")->terms.seller_payout == "payout-seller");
    dht.put(json{ {"recipient_id", "escrow:buyer"}, {"content", "junk"}, {"escrow", { {"id", std::string(32, '0')}, {"part", 0}, {"of", 1}, {"proof", ""} }} }.dump());
    dht.put(json{ {"recipient_id", "escrow:buyer"}, {"content", 1} }.dump());
    buyer.escrow->poll();
    CHECK(buyer.state("o4") == "awaiting funds");
    deliver(seller.identity, "seller", "done", "released"); // the real seller is accepted
    CHECK(buyer.state("o4") == "released");
    // a fake chunk with a real message's header does not spoil the message
    const auto real = escrow_split(std::string(ESCROW_CHUNK_SIZE * 5 - 7, 'q'), "box", "t", "x");
    EscrowReassembler reassembler;
    for(size_t i = 0; i < real.size(); i++) {
        auto fake = json::parse(real[i]);
        fake["content"] = "spoiled";
        reassembler.add("fake", fake.dump());
        CHECK(reassembler.complete().empty());
        reassembler.add("k" + std::to_string(i), real[i]);
    }
    CHECK(reassembler.complete().size() == 1 && reassembler.complete()[0].first == std::string(ESCROW_CHUNK_SIZE * 5 - 7, 'q'));
    CHECK(!escrow_open(mallory.identity.private_key(), "buyer", escrow_seal(buyer.identity.public_key(), "buyer", "x")));
    CHECK(!escrow_open(buyer.identity.private_key(), "seller", escrow_seal(buyer.identity.public_key(), "buyer", "x")));

    // one lost message: repeated (same bytes) until it is acknowledged, then never again
    {
        FakeDht net; Party b(net, "buyer"), s1(net, "seller");
        net.orders["l1"] = { { "buyer", "seller", 1000000 } };
        CHECK(b.escrow->offer("l1", 1000000, EscrowMode::TwoOfTwo, "seller", market, 1).empty());
        CHECK(!net.mail["escrow:seller"].empty());
        net.mail["escrow:seller"].clear(); // lost on the way
        s1.escrow->poll();
        CHECK(s1.stage("l1") == "none");
        const int puts = net.puts;
        b.escrow->poll();
        CHECK(net.puts == puts); // not before it is due
        fake_time += 61; b.restart(); b.escrow->poll();
        s1.escrow->poll();
        CHECK(s1.stage("l1") == "offered");
        CHECK(s1.escrow->accept("l1").empty());
        for(int i = 0; i < 3; i++) { b.escrow->poll(); s1.escrow->poll(); }
        CHECK(b.stage("l1") == "active" && b.count("SELECT COUNT(*) FROM escrow_outbox WHERE acked = 0") == 0);
        const int quiet = net.puts;
        for(int i = 0; i < 5; i++) { fake_time += 7 * 3600; b.escrow->poll(); s1.escrow->poll(); }
        CHECK(net.puts == quiet);
        // old bookkeeping goes away once the messages have expired
        CHECK(b.count("SELECT COUNT(*) FROM escrow_seen") > 0);
        net.mail.clear(); // the DHT has dropped them too
        fake_time += 32 * 24 * 3600; b.escrow->poll();
        CHECK(b.count("SELECT COUNT(*) FROM escrow_seen") == 0 && b.count("SELECT COUNT(*) FROM escrow_outbox") == 0
            && b.count("SELECT COUNT(*) FROM escrow_chunk") == 0);
        CHECK(b.stage("l1") == "active");
    }
    // each chunk is downloaded once, an unreadable key backs off and does not hold up the rest
    {
        FakeDht net; Party b(net, "buyer"), s1(net, "seller");
        net.orders["k1"] = { { "buyer", "seller", 5000000 } }; net.orders["k2"] = net.orders["k1"];
        b.escrow->offer("k1", 5000000, EscrowMode::TwoOfTwo, "seller", market, 1);
        const std::set<std::string> first = [&] { std::set<std::string> k; for(auto& i : net.mail["escrow:seller"]) k.insert(i.first); return k; }();
        b.escrow->offer("k2", 5000000, EscrowMode::TwoOfTwo, "seller", market, 1);
        s1.transport.broken = { *first.begin() };
        CHECK(!s1.escrow->poll()); // reports the failure so the worker backs off
        CHECK(s1.stage("k2") == "offered" && s1.stage("k1") == "none");
        const int gets = s1.transport.gets;
        s1.escrow->poll();
        CHECK(s1.transport.gets == gets); // nothing fetched twice, the bad key waits
        s1.transport.broken.clear(); fake_time += 3;
        s1.escrow->poll();
        CHECK(s1.stage("k1") == "offered");
    }
    // the client gave up on a slow request: every reply comes one request late
    {
        struct Late : FakeTransport {
            using FakeTransport::FakeTransport;
            std::string pending;
            std::string get(const std::string& key) override { std::string now = pending; pending = FakeTransport::get(key); return now; }
        };
        FakeDht net; Party b(net, "buyer"), s1(net, "seller");
        net.orders["r1"] = { { "buyer", "seller", 1000000 } };
        b.escrow->offer("r1", 1000000, EscrowMode::TwoOfTwo, "seller", market, 1);
        CHECK(net.mail["escrow:seller"].size() > 1);
        Late late(net);
        EscrowController slow(s1.db, s1.identity, late, fake_factory(), true, market, [] { return fake_time; }, small_amounts());
        slow.poll();
        CHECK(!slow.find("r1"));
        fake_time += 3; slow.poll(); // only the last chunk is asked for again
        CHECK(slow.find("r1") && slow.find("r1")->stage == "offered");
        CHECK(late.gets == static_cast<int>(net.mail["escrow:seller"].size()) + 1);
    }
    // offers must match the order and the configured arbiter
    {
        FakeDht net; Party b(net, "buyer"), s1(net, "seller"), m(net, "mallory");
        net.orders["v1"] = { { "buyer", "seller", 1000000 } };
        m.escrow->offer("v1", 1000000, EscrowMode::TwoOfTwo, "seller", market, 1); // order id taken first
        s1.escrow->poll();
        CHECK(s1.stage("v1") == "none");
        net.orders["v2"] = { { "buyer", "seller", 1000000 } };
        b.escrow->offer("v2", 999999, EscrowMode::TwoOfTwo, "seller", market, 1); // less than the order
        s1.escrow->poll();
        CHECK(s1.stage("v2") == "none");
        net.orders["v3"] = { { "buyer", "seller", 1000000 } };
        b.escrow->offer("v3", 1000000, EscrowMode::TwoOfThree, "seller", { "mallory", "payout-x", 50 }, 1);
        s1.escrow->poll();
        CHECK(s1.stage("v3") == "offered" && !s1.escrow->find("v3")->error.empty());
        CHECK(!s1.escrow->accept("v3").empty());
        // a stranger's broken message naming a real order leaves no trace and is read once
        net.orders["v4"] = { { "buyer", "seller", 1000000 } };
        b.escrow->offer("v4", 1000000, EscrowMode::TwoOfTwo, "seller", market, 1);
        s1.escrow->poll();
        EscrowEnvelope e;
        e.message.order_id = "v4"; e.message.type = "offer"; e.message.payload = "{"; e.message.sender_id = "mallory"; e.message.terms_hash = "x";
        e.recipient_id = "seller"; e.sender_key = m.identity.public_key(); e.signature = m.identity.sign(escrow_signing_text(e));
        for(const auto& v : escrow_split(escrow_seal(s1.identity.public_key(), "seller", escrow_envelope_to_json(e).dump()),
            escrow_mailbox("seller"), "t", "x")) net.put(v);
        s1.escrow->poll();
        CHECK(s1.escrow->find("v4")->error.empty());
        const int reads = s1.transport.gets;
        s1.escrow->poll();
        CHECK(s1.transport.gets == reads);
        // the arbiter's refusal overtakes the seller's accept
        net.orders["v5"] = { { "buyer", "seller", 1000000 } };
        Party a(net, "arbiter");
        b.escrow->offer("v5", 1000000, EscrowMode::TwoOfThree, "seller", market, 1);
        s1.escrow->poll(); s1.escrow->accept("v5");
        const auto late = net.mail["escrow:buyer"]; net.mail["escrow:buyer"].clear();
        a.escrow->poll(); CHECK(a.escrow->decline("v5").empty());
        b.escrow->poll();
        for(const auto& item : late) net.mail["escrow:buyer"].push_back(item);
        b.escrow->poll();
        CHECK(b.stage("v5") == "declined");
        // one unreadable row does not hide the others
        sqlite3_exec(b.db, "UPDATE escrow_session SET terms = '{}' WHERE order_id = 'v5';", nullptr, nullptr, nullptr);
        b.escrow->poll();
        CHECK(b.escrow->list().size() == 4);
    }
    // the worker: a transport that takes 5 s per call never holds up the caller
    {
        using std::chrono::steady_clock;
        using std::chrono::milliseconds;
        struct Slow : FakeTransport {
            using FakeTransport::FakeTransport;
            bool publish(const std::string& v) override { std::this_thread::sleep_for(std::chrono::seconds(5)); return FakeTransport::publish(v); }
        };
        struct State {
            FakeIdentity identity; Slow transport; sqlite3 * db = nullptr; std::unique_ptr<EscrowController> controller;
            State(FakeDht& d) : identity(d, "buyer"), transport(d) {}
            ~State() { controller.reset(); sqlite3_close(db); }
        };
        FakeDht net; Party s1(net, "seller");
        auto state = std::make_shared<State>(net);
        std::atomic<int> changes{0};
        double worst = 0;
        const auto timed = [&](const std::function<void()>& call) {
            const auto from = steady_clock::now();
            call();
            worst = std::max(worst, std::chrono::duration<double, std::milli>(steady_clock::now() - from).count());
        };
        std::unique_ptr<EscrowWorker> worker;
        EscrowSchedule fast{ milliseconds(50), milliseconds(100), milliseconds(10), milliseconds(100) };
        timed([&] { worker = std::make_unique<EscrowWorker>([state] {
            sqlite3_open(":memory:", &state->db);
            state->controller = std::make_unique<EscrowController>(state->db, state->identity, state->transport, fake_factory(), true, EscrowArbiter{}, EscrowClock{}, small_amounts());
            return std::shared_ptr<EscrowController>(state, state->controller.get());
        }, [&] { changes++; }, fast); });
        const auto offer = [](EscrowController& c) { return c.offer("w1", 1000000, EscrowMode::TwoOfTwo, "seller", {}, 1); };
        timed([&] { CHECK(worker->submit("w1", offer)); });
        timed([&] { CHECK(!worker->submit("w1", offer)); }); // double click
        for(int i = 0; i < 20; i++) {
            std::this_thread::sleep_for(milliseconds(100));
            timed([&] { worker->snapshot(); });
        }
        CHECK(worker->snapshot().pending.count("w1") == 1);
        for(int i = 0; i < 300 && worker->snapshot().pending.count("w1"); i++) std::this_thread::sleep_for(milliseconds(100));
        const EscrowSnapshot after = worker->snapshot();
        CHECK(after.pending.empty() && after.errors.empty() && after.records.size() == 1 && changes > 0);
        // without anybody asking: the seller's answer is picked up in the background
        { const std::lock_guard<std::mutex> lock(net.mutex); net.orders["w1"] = { { "buyer", "seller", 1000000 } }; }
        s1.escrow->poll();
        CHECK(s1.escrow->accept("w1").empty());
        bool active = false;
        for(int i = 0; i < 300 && !active; i++) {
            std::this_thread::sleep_for(milliseconds(100));
            const auto snapshot = worker->snapshot();
            active = !snapshot.records.empty() && snapshot.records[0].stage == "active";
        }
        CHECK(active);
        const auto from = steady_clock::now();
        worker->stop();
        const double stopped = std::chrono::duration<double>(steady_clock::now() - from).count();
        CHECK(stopped < 6); // at most the call in progress
        CHECK(!worker->submit("w2", offer));
        CHECK(worst < 50);
        std::printf("worker: slowest call from the caller's thread %.2f ms (transport sleeps 5000 ms), stop took %.2f s\n", worst, stopped);
    }
    // the worker: stopping does not wait until every message that has arrived is processed
    {
        constexpr int ORDERS = 12;
        FakeDht net; Party seller2(net, "seller");
        struct State {
            FakeIdentity identity; FakeTransport transport; sqlite3 * db = nullptr; std::unique_ptr<EscrowController> controller;
            State(FakeDht& d) : identity(d, "buyer"), transport(d) {}
            ~State() { controller.reset(); sqlite3_close(db); }
        };
        auto state = std::make_shared<State>(net);
        std::atomic<bool> slow{false};
        std::atomic<int> opened{0};
        const EscrowSessionFactory slow_factory = [&](const EscrowTerms& t, EscrowRole r, const std::string& saved, EscrowPersist persist) {
            if(slow) { opened++; std::this_thread::sleep_for(std::chrono::milliseconds(300)); } // opening a real wallet takes this long
            return std::make_unique<FakeSession>(t, r, saved, std::move(persist));
        };
        sqlite3_open(":memory:", &state->db);
        state->controller = std::make_unique<EscrowController>(state->db, state->identity, state->transport, slow_factory, true, EscrowArbiter{}, EscrowClock{}, small_amounts());
        for(int i = 0; i < ORDERS; i++) {
            const std::string id = "s" + std::to_string(i);
            net.orders[id] = { { "buyer", "seller", 1000000 } };
            CHECK(state->controller->offer(id, 1000000, EscrowMode::TwoOfTwo, "seller", {}, 1).empty());
        }
        state->controller->poll();
        seller2.escrow->poll();
        for(int i = 0; i < ORDERS; i++) CHECK(seller2.escrow->accept("s" + std::to_string(i)).empty());
        seller2.escrow->poll();
        slow = true;
        EscrowWorker worker([state] { return std::shared_ptr<EscrowController>(state, state->controller.get()); }, [] {});
        for(int i = 0; i < 500 && !opened; i++) std::this_thread::sleep_for(std::chrono::milliseconds(10));
        CHECK(opened > 0);
        const auto from = std::chrono::steady_clock::now();
        worker.stop();
        const double stopped = std::chrono::duration<double>(std::chrono::steady_clock::now() - from).count();
        std::printf("worker: stop with %d accepted offers waiting took %.2f s\n", ORDERS, stopped);
        CHECK(stopped < 1.5);
        slow = false;
        for(int i = 0; i < 3; i++) state->controller->poll(); // nothing was lost
        int active = 0;
        for(const auto& record : state->controller->list()) active += record.stage == "active";
        CHECK(active == ORDERS);
    }
    std::cout << (checks - failures) << "/" << checks << " checks passed\n";
    return failures ? 1 : 0;
}
