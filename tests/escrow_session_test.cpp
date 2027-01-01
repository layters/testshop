// EscrowSession tests with a fake wallet: no monero-cpp, no network.
//   c++ -std=c++17 -DFMT_HEADER_ONLY -Isrc -Iexternal/json/single_include -Iexternal/fmt/include
//       tests/escrow_session_test.cpp src/core/market/escrow_session.cpp src/core/crypto/sha256.cpp -lcrypto

#include "../src/core/market/escrow_session.hpp"
#include "fake_multisig_wallet.hpp"

#include <algorithm>
#include <cstdio>
#include <deque>
#include <iostream>
#include <random>

using namespace neroshop;
using json = nlohmann::json;

static int checks = 0, failures = 0;
#define CHECK(condition) do { ++checks; if(!(condition)) { ++failures; std::printf("FAILED line %d: %s\n", __LINE__, #condition); } } while(0)

template <typename F> static std::string error_of(F&& call) {
    try { call(); } catch(const EscrowError& error) { return error.what(); }
    return "";
}

struct Crash {}; // power loss: not a std::exception, nothing may swallow it

static const EscrowRole B = EscrowRole::Buyer, S = EscrowRole::Seller, A = EscrowRole::Arbiter;
static const uint64_t amount = 1234567890123;
enum class End { Release, Refund, RuleBuyer, RuleSeller };
static const End all_ends[] = { End::Release, End::Refund, End::RuleBuyer, End::RuleSeller };

static EscrowTerms make_terms(EscrowMode mode) {
    EscrowTerms terms;
    terms.order_id = "order-1";
    terms.mode = mode;
    terms.amount = amount;
    terms.buyer_id = "buyer-id";
    terms.seller_id = "seller-id";
    terms.seller_payout = "seller-payout";
    terms.buyer_refund = "buyer-refund";
    terms.created_at = 1790000000;
    if(mode == EscrowMode::TwoOfThree) {
        terms.arbiter_id = "arbiter-id";
        terms.arbiter_fee_address = "arbiter-fees";
        terms.arbiter_fee = escrow_fee(amount, 50);
    }
    return terms;
}

struct Party {
    EscrowRole role;
    std::string id, disk; // disk: last persisted session
    EscrowTerms terms;
    EscrowPolicy policy;
    std::unique_ptr<FakeMultisigWallet> wallet;
    std::unique_ptr<EscrowSession> session;
    bool offline = false;
};

struct World {
    FakeChain chain;
    EscrowTerms terms;
    std::vector<std::unique_ptr<Party>> parties;
    std::deque<std::pair<std::string, std::string>> network; // sender, encoded message
    std::vector<std::pair<std::string, std::string>> history;
    std::mt19937 random;
    int64_t now = 1790000100;
    int crash_at = -1, points = 0, crashes = 0;
    EscrowRole crash_role = B;
    bool restart_always = false, lossy = false, deposited = false;
    int swallow_at = -1, batches = 0; // the crash_role stores its state, but this batch of messages never leaves it
    bool swallowed = false, no_repeats = false, newest_first = false;
    std::function<void(EscrowMessage&)> intercept; // man in the middle inside a participant's own client

    explicit World(EscrowMode mode, EscrowPolicy policy = {}, unsigned seed = 1) : terms(make_terms(mode)), random(seed) {
        for(EscrowRole role : { B, S, A }) {
            if(role == A && mode == EscrowMode::TwoOfTwo) continue;
            auto party = std::make_unique<Party>();
            party->role = role;
            party->id = role == B ? "buyer-id" : role == S ? "seller-id" : "arbiter-id";
            party->terms = terms;
            party->policy = policy;
            party->wallet = std::make_unique<FakeMultisigWallet>(chain, "k" + std::to_string(static_cast<int>(role)));
            Party * raw = party.get();
            party->wallet->on_save = [this, raw] { point(*raw); };
            parties.push_back(std::move(party));
            open(*raw);
        }
    }
    Party& at(EscrowRole role) { for(auto& party : parties) if(party->role == role) return *party; throw std::logic_error("role"); }
    EscrowSession& operator[](EscrowRole role) { return *at(role).session; }

    void point(Party& party) {
        if(party.role != crash_role) return;
        if(points++ == crash_at) { crashes++; throw Crash(); }
    }
    EscrowSession::Persist writer(Party& party) {
        return [this, &party](const std::string& state) { point(party); party.disk = state; point(party); };
    }
    void open(Party& party) {
        auto clock = [this] { return now; };
        party.session = party.disk.empty() ? std::make_unique<EscrowSession>(party.terms, party.role, *party.wallet, writer(party), party.policy, clock)
            : EscrowSession::restore(party.disk, party.terms, party.role, *party.wallet, writer(party), party.policy, clock);
    }
    void restart(Party& party) {
        party.session.reset();
        party.wallet->reload();
        for(bool ok = false; !ok;) try {
            open(party);
            ok = true;
        } catch(const Crash&) { party.wallet->reload(); }
        act(party, [&](EscrowSession& session) { return party.disk.empty() ? session.start() : session.resend(); });
    }
    // Runs one call, puts its messages on the wire, restarts after a crash
    void act(Party& party, const std::function<std::vector<EscrowMessage>(EscrowSession&)>& call) {
        std::vector<EscrowMessage> messages;
        try { messages = call(*party.session); } catch(const Crash&) { restart(party); return; }
        if(party.role == crash_role && !messages.empty() && batches++ == swallow_at) { swallowed = true; restart(party); return; }
        for(auto message : messages) {
            if(intercept) intercept(message);
            put(party.id, message);
        }
    }
    void put(const std::string& sender, const EscrowMessage& message) {
        if(message.type.size() > 3 && message.type.substr(message.type.size() - 3) == ".tx") {
            json tx = json::parse(message.payload, nullptr, false);
            if(tx.is_object() && tx.contains("tx")) chain.reveal(tx["tx"]);
        }
        network.push_back({ sender, encode_escrow_message(message) });
        history.push_back(network.back());
    }
    void deliver(const std::string& sender, const std::string& text) {
        for(auto& party : parties) {
            if(party->id == sender || party->offline) continue;
            act(*party, [&](EscrowSession& session) { return session.on_message(decode_escrow_message(text), sender); });
            if(restart_always) { party->session.reset(); party->wallet->reload(); open(*party); }
        }
    }
    void pump(size_t limit = 100000) {
        while(!network.empty() && limit--) {
            size_t index = lossy ? random() % network.size() : newest_first ? network.size() - 1 : 0;
            auto entry = network[index];
            network.erase(network.begin() + static_cast<long>(index));
            if(lossy && random() % 100 < 35) continue;                    // lost
            if(lossy && random() % 100 < 25) network.push_back(entry);    // delivered twice
            deliver(entry.first, entry.second);
        }
        CHECK(network.empty());
    }
    void start() { for(auto& party : parties) if(!party->offline) act(*party, [](EscrowSession& s) { return s.start(); }); }
    void poll() { for(auto& party : parties) if(!party->offline) act(*party, [](EscrowSession& s) { return s.poll(); }); }
    void resend() { for(auto& party : parties) if(!party->offline) act(*party, [](EscrowSession& s) { return s.resend(); }); }
    void fund(uint64_t value = amount) { chain.deposit(parties[0]->wallet->address(), value); poll(); pump(); }
    void setup() { start(); pump(); }
    void release() { act(at(B), [](EscrowSession& s) { return s.approve_release(); }); }
    void refund() { act(at(S), [](EscrowSession& s) { return s.request_refund(); }); }
    void dispute(EscrowRole role) { act(at(role), [](EscrowSession& s) { return s.open_dispute("not delivered"); }); }
    void rule(EscrowRole winner) { act(at(A), [&](EscrowSession& s) { return s.rule_dispute(winner); }); }

    bool all(const std::function<bool(const EscrowStatus&)>& test) {
        for(auto& party : parties) if(!test(party->session->status())) return false;
        return true;
    }
    bool has_alert(EscrowRole role, const std::string& code) {
        for(const auto& alert : (*this)[role].status().alerts) if(alert.code == code) return true;
        return false;
    }
    // Plays the whole order the way real clients would: act, resend, try again
    bool play(End end, int limit = 300) {
        start();
        for(int turn = 0; turn < limit; ++turn) {
            pump();
            if(!no_repeats && (turn == 0 || turn % 2)) resend();
            const bool ready = all([](const EscrowStatus& s) { return !s.deposit_address.empty(); });
            if(ready && !deposited) { chain.deposit(at(B).wallet->address(), amount); deposited = true; }
            poll();
            const EscrowRole actor = end == End::Release ? B : end == End::Refund ? S : A;
            auto status = [&](EscrowRole role) { return (*this)[role].status().phase; };
            if(actor != A) { if(status(actor) == EscrowPhase::Funded) end == End::Release ? release() : refund(); }
            else {
                if(status(B) == EscrowPhase::Funded) dispute(B);
                if(status(A) == EscrowPhase::Disputed) rule(end == End::RuleBuyer ? B : S);
            }
            const EscrowRole other = end == End::Release || end == End::RuleSeller ? S : B;
            if(network.empty() && status(actor) == EscrowPhase::Settled && status(other) == EscrowPhase::Settled) return true;
        }
        return false;
    }
};

static void check_money(World& w, End end, bool fee_always = true) {
    const bool ruled = end == End::RuleBuyer || end == End::RuleSeller;
    const uint64_t fee = ruled || fee_always ? w.terms.arbiter_fee : 0;
    const bool seller = end == End::Release || end == End::RuleSeller;
    CHECK(w.chain.relayed.size() == 1);
    CHECK(w.chain.paid[seller ? "seller-payout" : "buyer-refund"] == amount - fee - w.chain.fee);
    CHECK(w.chain.paid[seller ? "buyer-refund" : "seller-payout"] == 0);
    CHECK(w.chain.paid["arbiter-fees"] == fee);
    CHECK(!w.chain.nonce_reused());
}

static std::vector<End> ends_of(EscrowMode mode) {
    if(mode == EscrowMode::TwoOfTwo) return { End::Release, End::Refund };
    return { all_ends, all_ends + 4 };
}
static const EscrowMode modes[] = { EscrowMode::TwoOfTwo, EscrowMode::TwoOfThree };

//-----------------------------------------------------------------------------

static void test_full_flows() {
    for(EscrowMode mode : modes) for(End end : ends_of(mode)) {
        World w(mode);
        CHECK(w.play(end));
        check_money(w, end);
        CHECK(w.all([](const EscrowStatus& s) { return s.phase == EscrowPhase::Settled && s.alerts.empty() && s.last_error.empty() && s.txids.size() == 1; }));
        // Nobody keeps talking once it is over. After a restart it is repeated how it ended, and that dies down
        int ended = 0;
        for(auto& party : w.parties) for(const auto& m : party->session->resend()) ended += m.type.substr(m.type.size() - 4) == "done";
        CHECK(ended == 1);
        w.resend();
        w.pump(100);
        w.poll();
        CHECK(w.network.empty());
    }
    EscrowPolicy policy;
    policy.arbiter_fee_always = false; // the other setting: only a ruling costs something
    for(End end : all_ends) {
        World w(EscrowMode::TwoOfThree, policy);
        CHECK(w.play(end));
        check_money(w, end, false);
    }
}

static void test_restart_after_every_step() {
    for(EscrowMode mode : modes) for(End end : ends_of(mode)) {
        World w(mode);
        w.restart_always = true;
        CHECK(w.play(end));
        check_money(w, end);
    }
}

// Power loss before and after every single write of the session or the wallet file
static int test_crash_everywhere() {
    int total = 0;
    for(EscrowMode mode : modes) for(End end : ends_of(mode)) for(EscrowRole role : { B, S, A }) {
        if(role == A && mode == EscrowMode::TwoOfTwo) continue;
        for(int at = 0;; ++at) {
            World w(mode);
            w.crash_role = role;
            w.crash_at = at;
            CHECK(w.play(end));
            check_money(w, end);
            CHECK(w.all([](const EscrowStatus& s) { return s.phase != EscrowPhase::Halted; }));
            if(!w.crashes) break;
            total++;
        }
    }
    CHECK(total > 200);
    return total;
}

// The state is stored, then the power fails before the messages are. Nobody else repeats anything, because
// what they sent was received: only what resend() says after the restart can keep the order going.
static int test_swallowed_messages() {
    int total = 0;
    for(EscrowMode mode : modes) for(End end : ends_of(mode)) for(EscrowRole role : { B, S, A }) for(bool newest_first : { false, true }) {
        if(role == A && mode == EscrowMode::TwoOfTwo) continue;
        for(int at = 0;; ++at) {
            World w(mode);
            w.crash_role = role;
            w.swallow_at = at;
            w.no_repeats = true;
            w.newest_first = newest_first; // then more happens in one step: ready is sent, and the setup is done
            CHECK(w.play(end, 40));
            CHECK(w.all([](const EscrowStatus& s) { return s.phase == EscrowPhase::Settled; }));
            if(w.chain.relayed.size() == 1) check_money(w, end);
            if(!w.swallowed) break;
            total++;
        }
    }
    CHECK(total > 60);
    return total;
}

// Same, with a wallet that stores itself before the session knows the result. In the key exchange
// that ends the order before anybody can pay; once there is money, every crash has to be survivable.
static void test_crash_with_early_wallet_writes() {
    int finished = 0, stopped = 0;
    for(EscrowMode mode : modes) for(End end : ends_of(mode)) for(EscrowRole role : { B, S, A }) {
        if(role == A && mode == EscrowMode::TwoOfTwo) continue;
        for(int at = 0;; ++at) {
            World w(mode);
            for(auto& party : w.parties) party->wallet->writes_early = true;
            w.crash_role = role;
            w.crash_at = at;
            const bool done = w.play(end, 12);
            if(done) check_money(w, end);
            else {
                CHECK(!w.deposited && w[role].status().phase == EscrowPhase::Halted);
                CHECK(w.all([](const EscrowStatus& s) { return s.deposit_address.empty(); }));
            }
            if(!w.crashes) break;
            done ? finished++ : stopped++;
        }
    }
    std::printf("wallet that writes early: %d crashes survived, %d ended before the deposit\n", finished, stopped);
    CHECK(finished > 500 && stopped > 0);
}

static int test_bad_network() {
    int runs = 0;
    for(EscrowMode mode : modes) for(End end : ends_of(mode)) for(unsigned seed = 1; seed <= 60; ++seed) {
        World w(mode, {}, seed);
        w.lossy = true;
        w.crash_role = static_cast<EscrowRole>(seed % w.parties.size());
        w.crash_at = static_cast<int>(seed * 7 % 60);
        CHECK(w.play(end));
        check_money(w, end);
        CHECK(w.all([](const EscrowStatus& s) { return s.phase != EscrowPhase::Halted; }));
        runs++;
    }
    // Everything ever sent, delivered again in reverse order, changes nothing
    World w(EscrowMode::TwoOfThree);
    CHECK(w.play(End::RuleBuyer));
    auto history = w.history;
    std::reverse(history.begin(), history.end());
    for(const auto& entry : history) w.deliver(entry.first, entry.second);
    w.pump(1000);
    check_money(w, End::RuleBuyer);
    return runs;
}

static void test_wrong_senders_and_terms() {
    World w(EscrowMode::TwoOfThree);
    w.setup();
    w.fund();
    EscrowSession& buyer = w[B];
    EscrowMessage good { 1, "order-1", escrow_terms_hash(w.terms), "refund.open", "seller-id", 1, json { { "info", "k1=x" }, { "total", amount }, { "seen", 0 } }.dump() };
    const std::string before = buyer.serialize();
    auto receipt = [&](EscrowMessage m, const std::string& signer) { CHECK(buyer.on_message(m, signer).empty()); return buyer.last_receipt(); };
    CHECK(receipt(good, "stranger") == EscrowReceipt::NotParticipant);     // stranger claiming to be the seller
    CHECK(receipt(good, "arbiter-id") == EscrowReceipt::NotParticipant);   // participant claiming to be another one
    CHECK(receipt(good, "buyer-id") == EscrowReceipt::NotParticipant);     // our own message echoed back
    EscrowMessage m = good;
    m.sender_id = "stranger";
    CHECK(receipt(m, "stranger") == EscrowReceipt::NotParticipant);
    m = good; m.order_id = "order-2";
    CHECK(receipt(m, "seller-id") == EscrowReceipt::NotForUs);
    m = good; m.version = 2;
    CHECK(receipt(m, "seller-id") == EscrowReceipt::NotForUs);
    m = good; m.type = "release.open";
    CHECK(receipt(m, "seller-id") == EscrowReceipt::WrongRole);
    m = good; m.type = "refund.tx"; m.sender_id = "arbiter-id"; m.payload = "{\"tx\":\"x\"}";
    CHECK(receipt(m, "arbiter-id") == EscrowReceipt::WrongRole);
    m = good; m.type = "ruling.open"; m.payload = "{\"info\":\"x\",\"total\":1,\"winner\":\"seller\"}";
    CHECK(receipt(m, "seller-id") == EscrowReceipt::WrongRole);
    CHECK(buyer.serialize() == before);

    // Same order, other terms: one changed character is enough
    m = good; m.terms_hash[0] = m.terms_hash[0] == '0' ? '1' : '0';
    CHECK(receipt(m, "seller-id") == EscrowReceipt::WrongTerms);
    CHECK(w.has_alert(B, "terms_mismatch"));

    // A seller who quietly runs with another payout address never gets a deposit address
    World changed(EscrowMode::TwoOfTwo);
    Party& seller = changed.at(S);
    seller.terms.seller_payout = "someone-else";
    changed.open(seller);
    changed.setup();
    CHECK(changed.has_alert(B, "terms_mismatch") && changed.has_alert(S, "terms_mismatch"));
    CHECK(changed.all([](const EscrowStatus& s) { return s.deposit_address.empty(); }));
    // The same goes for different fee rules
    EscrowPolicy policy;
    policy.arbiter_fee_always = false;
    World rules(EscrowMode::TwoOfThree);
    rules.at(A).policy = policy;
    rules.open(rules.at(A));
    rules.setup();
    CHECK(rules.all([](const EscrowStatus& s) { return s.deposit_address.empty(); }));
}

static void test_conflicts() {
    for(EscrowMode mode : modes) { // during setup: stop for good
        World w(mode);
        w.start();
        EscrowMessage m = decode_escrow_message(w.network.at(1).second);
        CHECK(m.type == "setup.kex" && m.sender_id == "seller-id");
        w[B].on_message(m, "seller-id");
        m.payload += "x";
        w[B].on_message(m, "seller-id");
        CHECK(w[B].last_receipt() == EscrowReceipt::Conflict);
        CHECK(w[B].status().phase == EscrowPhase::Halted && w[B].status().deposit_address.empty());
        w.restart(w.at(B));
        CHECK(w[B].status().phase == EscrowPhase::Halted && w[B].resend().empty());
        CHECK(error_of([&] { w[B].approve_release(); }) == "halted");
    }
    { // one participant reports another escrow address
        World w(EscrowMode::TwoOfThree);
        w.intercept = [](EscrowMessage& m) { if(m.type == "setup.address" && m.sender_id == "arbiter-id") m.payload = "escrow:evil"; };
        w.setup();
        CHECK(w[B].status().phase == EscrowPhase::Halted && w[S].status().phase == EscrowPhase::Halted);
        CHECK(w.has_alert(B, "address_mismatch"));
        CHECK(w.all([](const EscrowStatus& s) { return s.deposit_address.empty(); }));
    }
    { // after the deposit: only the attempt stops, a new one goes through
        World w(EscrowMode::TwoOfTwo);
        w.setup();
        w.fund();
        w.release();
        auto entry = w.network.at(0);
        EscrowMessage m = decode_escrow_message(entry.second);
        w.deliver(entry.first, entry.second);
        json changed = json::parse(m.payload);
        changed["total"] = amount - 1;
        m.payload = changed.dump();
        w.deliver("buyer-id", encode_escrow_message(m));
        CHECK(w[S].last_receipt() == EscrowReceipt::Conflict && w.has_alert(S, "conflict:release.open"));
        w.pump();
        CHECK(w.chain.relayed.empty() && w.has_alert(B, "rejected:conflict"));
        w.release();
        w.pump();
        check_money(w, End::Release);
        CHECK(!w[S].status().alerts.empty()); // the alarm stays visible
    }
}

static void test_tampered_payouts() {
    using Change = std::function<void(json&)>;
    const std::vector<std::pair<std::string, Change>> changes {
        { "wrong_address", [](json& tx) { tx["outputs"][0][0] = "thief"; } },
        { "wrong_amount", [](json& tx) { tx["outputs"][0][1] = tx["outputs"][0][1].get<uint64_t>() - 1; } },
        { "wrong_amount", [](json& tx) { tx["outputs"][0][1] = tx["outputs"][0][1].get<uint64_t>() + 1; } },
        { "wrong_amount", [](json& tx) { tx["fee"] = tx["fee"].get<uint64_t>() + 1; } },
        { "wrong_amount", [](json& tx) { tx["outputs"][0][1] = 0; } },
        { "outputs", [](json& tx) { tx["outputs"].push_back({ "thief", 1 }); } },
        { "outputs", [](json& tx) { tx["outputs"].push_back(tx["outputs"][0]); } },
        { "outputs", [](json& tx) { tx["outputs"] = json::array(); } },
        { "network_fee", [](json& tx) { tx["fee"] = 5000000001; tx["outputs"][0][1] = tx["outputs"][0][1].get<uint64_t>() + 30000000 - 5000000001; } },
        { "network_fee", [](json& tx) { tx["outputs"][0][1] = tx["outputs"][0][1].get<uint64_t>() + tx["fee"].get<uint64_t>(); tx["fee"] = 0; } },
        { "foreign_change", [](json& tx) { tx["change"] = 1; tx["change_ours"] = false; } },
        { "unreadable_tx", [](json& tx) { tx.erase("outputs"); } },
        { "unreadable_tx", [](json& tx) { tx = "garbage"; } },
    };
    for(EscrowMode mode : modes) for(End end : ends_of(mode)) for(const auto& [code, change] : changes) {
        const EscrowRole victim = end == End::Release || end == End::RuleSeller ? S : B;
        World w(mode);
        w.setup();
        w.fund();
        if(end == End::RuleBuyer || end == End::RuleSeller) { w.dispute(B); w.pump(); }
        auto go = [&] { end == End::Release ? w.release() : end == End::Refund ? w.refund() : w.rule(victim); w.pump(); };
        bool on = true;
        const Change& edit = change;
        w.intercept = [&](EscrowMessage& m) {
            if(!on || m.type.find(".tx") == std::string::npos) return;
            json tx = json::parse(json::parse(m.payload)["tx"].get<std::string>());
            edit(tx);
            m.payload = json { { "tx", tx.dump() } }.dump();
        };
        go();
        CHECK(w.at(victim).wallet->signatures == 0 && w.chain.relayed.empty());
        CHECK(w.has_alert(victim, "refused:" + code));
        const EscrowRole opener = end == End::Release ? B : end == End::Refund ? S : A;
        CHECK(w.has_alert(opener, "rejected:" + code));
        on = false; // an honest second attempt works
        go();
        CHECK(w[victim].status().phase == EscrowPhase::Settled);
        CHECK(w.chain.relayed.size() == 1);
        // reveal() saw the tampered copy instead of the original, so nonce reuse is not checked here
    }
    // The side that builds the payout cheats with the arbiter fee
    const std::vector<std::pair<const char *, std::function<void(json&)>>> cheats {
        { "outputs", [](json& tx) { tx["outputs"][0][1] = tx["outputs"][0][1].get<uint64_t>() + tx["outputs"][1][1].get<uint64_t>(); tx["outputs"].erase(1); } },
        { "outputs", [](json& tx) { tx["change"] = tx["change"].get<uint64_t>() + tx["outputs"][1][1].get<uint64_t>(); tx["outputs"].erase(1); } },
        { "wrong_address", [](json& tx) { tx["outputs"][1][0] = "thief"; } },
        { "wrong_amount", [](json& tx) { tx["outputs"][1][1] = tx["outputs"][1][1].get<uint64_t>() + 1; tx["outputs"][0][1] = tx["outputs"][0][1].get<uint64_t>() - 1; } },
        { "wrong_amount", [](json& tx) { tx["outputs"][1][1] = tx["outputs"][1][1].get<uint64_t>() - 1; tx["outputs"][0][1] = tx["outputs"][0][1].get<uint64_t>() + 1; } },
    };
    for(const auto& [code, cheat] : cheats) for(bool release : { true, false }) {
        World fees(EscrowMode::TwoOfThree);
        fees.setup();
        fees.fund();
        fees.intercept = [&, change = cheat](EscrowMessage& m) {
            if(m.type != "release.tx" && m.type != "refund.tx") return;
            json tx = json::parse(json::parse(m.payload)["tx"].get<std::string>());
            change(tx);
            m.payload = json { { "tx", tx.dump() } }.dump();
        };
        release ? fees.release() : fees.refund();
        fees.pump();
        const EscrowRole signer = release ? S : B;
        CHECK(fees.at(signer).wallet->signatures == 0 && fees.has_alert(signer, std::string("refused:") + code) && fees.chain.relayed.empty());
    }
    // The arbiter raises its own fee
    World w(EscrowMode::TwoOfThree);
    w.setup();
    w.fund();
    w.dispute(S);
    w.pump();
    w.intercept = [](EscrowMessage& m) {
        if(m.type != "ruling.tx") return;
        json tx = json::parse(json::parse(m.payload)["tx"].get<std::string>());
        tx["outputs"][0][1] = tx["outputs"][0][1].get<uint64_t>() - 5;
        tx["outputs"][1][1] = tx["outputs"][1][1].get<uint64_t>() + 5;
        m.payload = json { { "tx", tx.dump() } }.dump();
    };
    w.rule(S);
    w.pump();
    CHECK(w.at(S).wallet->signatures == 0 && w.has_alert(S, "refused:wrong_amount"));

    // Our own wallet builds something else: nothing leaves this machine
    World own(EscrowMode::TwoOfTwo);
    own.setup();
    own.fund();
    own.at(B).wallet->tamper = [](json& tx) { tx["outputs"][0][0] = "thief"; };
    own.release();
    own.pump();
    CHECK(own.has_alert(B, "own_payout:wrong_address"));
    for(const auto& entry : own.history) CHECK(decode_escrow_message(entry.second).type != "release.tx");
}

static void show(World& w, const char * when, EscrowRole role) {
    EscrowStatus s = w[role].status();
    std::printf("    %-38s %-8s| %s\n", when, role == B ? "buyer" : role == S ? "seller" : "arbiter", s.text.c_str());
}

static void test_someone_disappears() {
    std::printf("  what the other side sees when somebody disappears:\n");
    const int64_t days = 4 * 24 * 60 * 60;
    { // before the wallet exists
        World w(EscrowMode::TwoOfThree);
        w.at(A).offline = true;
        w.setup();
        w.now += days;
        EscrowStatus s = w[B].status();
        CHECK(s.phase == EscrowPhase::KeyExchange && s.waiting_on == std::vector<EscrowRole> { A } && s.stalled && s.deposit_address.empty());
        show(w, "arbiter gone during setup", B);
        w.at(A).offline = false; // back again
        w.act(w.at(A), [](EscrowSession& session) { return session.start(); });
        w.resend();
        w.pump();
        CHECK(w.all([](const EscrowStatus& status) { return !status.deposit_address.empty() && !status.stalled; }));
    }
    { // everybody has the address, but one confirmation is missing: still no deposit address
        World w(EscrowMode::TwoOfTwo);
        w.intercept = [](EscrowMessage& m) { if(m.type == "setup.ready" && m.sender_id == "seller-id") m.order_id = "lost"; };
        w.setup();
        EscrowStatus s = w[B].status();
        CHECK(s.phase == EscrowPhase::AddressCheck && s.deposit_address.empty() && s.waiting_on == std::vector<EscrowRole> { S });
        show(w, "seller never confirms the address", B);
        w.intercept = nullptr;
        w.resend();
        w.pump();
        CHECK(!w[B].status().deposit_address.empty());
    }
    { // 2-of-2, buyer gone after paying
        World w(EscrowMode::TwoOfTwo);
        w.setup();
        CHECK(w[S].status().phase == EscrowPhase::AwaitingDeposit);
        w.fund();
        CHECK(w[B].status().hint == "release" && w[S].status().hint == "ship");
        const std::string address = w.at(B).wallet->address();
        w.chain.locked[address] = 1000;
        w.poll();
        CHECK(w[B].status().hint.empty() && w[S].status().hint.empty());
        w.chain.locked[address] = 0;
        w.poll();
        w.at(B).offline = true;
        w.now += days;
        EscrowStatus s = w[S].status();
        CHECK(s.phase == EscrowPhase::Funded && s.warning.find("locked forever") != std::string::npos);
        show(w, "2-of-2 buyer gone after paying", S);
        w.refund();
        w.pump();
        w.now += days;
        s = w[S].status();
        CHECK(s.phase == EscrowPhase::Refunding && s.waiting_on == std::vector<EscrowRole> { B } && s.stalled && w.chain.relayed.empty());
        show(w, "2-of-2 refund, buyer still gone", S);
        CHECK(error_of([&] { w[S].open_dispute(); }) == "not_allowed");
    }
    { // 2-of-3, seller gone after the deposit: the arbiter and the buyer finish without the seller
        World w(EscrowMode::TwoOfThree);
        w.setup();
        w.fund();
        w.at(S).offline = true;
        w.release(); // even a release that is stuck does not get in the way
        w.pump();
        w.now += days;
        CHECK(w[B].status().stalled);
        show(w, "2-of-3 release, seller gone", B);
        w.dispute(B);
        w.pump();
        CHECK(w[A].status().phase == EscrowPhase::Disputed && w[A].dispute_reason() == "not delivered");
        w.rule(B);
        w.pump();
        check_money(w, End::RuleBuyer);
        w.at(S).offline = false;
        w.now += days;
        w.poll();
        CHECK(w[S].status().text.find("left the escrow") != std::string::npos);
        w.resend();
        w.pump();
        w.poll();
        show(w, "seller returns after a ruling", S);
        CHECK(w[S].status().phase == EscrowPhase::Settled && w[S].status().outcome == "ruling:buyer"); // the buyer told how it ended
        CHECK(error_of([&] { w[S].request_refund(); }) == "not_funded");
    }
    { // 2-of-3, arbiter gone: buyer and seller do not need it
        World w(EscrowMode::TwoOfThree);
        w.setup();
        w.fund();
        w.at(A).offline = true;
        w.dispute(B);
        w.pump();
        w.now += days;
        CHECK(w[B].status().phase == EscrowPhase::Disputed && w[B].status().stalled);
        show(w, "2-of-3 dispute, arbiter gone", B);
        w.refund();
        w.pump();
        check_money(w, End::Refund);
    }
}

static void test_competing_attempts() {
    { // A message can arrive after restart but before the first balance check.
        World w(EscrowMode::TwoOfThree);
        w.setup();
        w.fund();
        w.restart(w.at(B));
        CHECK(w[B].status().actions.empty());
        w.dispute(S);
        w.pump();
        CHECK(w[B].status().phase == EscrowPhase::Disputed);
        CHECK(w[B].status().actions.empty());
        w.poll();
        CHECK(w[B].status().actions == std::vector<std::string>{"release"});
    }
    { // both give in at the same moment: the refund wins, exactly one payout
        for(EscrowMode mode : modes) for(unsigned seed = 0; seed < 30; ++seed) {
            World w(mode, {}, seed);
            w.setup();
            w.fund();
            w.lossy = seed > 0;
            w.release();
            w.refund();
            for(int i = 0; i < 60 && !(w[B].status().phase == EscrowPhase::Settled && w[S].status().phase == EscrowPhase::Settled); ++i) { w.pump(); w.resend(); w.poll(); }
            w.pump();
            check_money(w, End::Refund);
            CHECK(w[B].status().outcome == "refund" && w[S].status().outcome == "refund");
        }
    }
    { // the seller opened a refund and vanished, came back, and meanwhile the buyer chose to pay after all
        World w(EscrowMode::TwoOfTwo);
        w.setup();
        w.fund();
        w.intercept = [](EscrowMessage& m) { if(m.type == "refund.info") m.order_id = "lost"; };
        w.refund();
        w.pump();
        CHECK(w[B].status().phase == EscrowPhase::Refunding);
        w.release();
        w.pump();
        check_money(w, End::Release);
    }
    { // the losing side cannot disturb a ruling with new attempts
        World w(EscrowMode::TwoOfThree);
        w.setup();
        w.fund();
        w.dispute(B);
        w.pump();
        std::vector<std::pair<std::string, std::string>> held;
        w.rule(B);
        held.push_back(w.network.front());
        w.network.pop_front();
        w.at(A).offline = true;
        w.deliver(held[0].first, held[0].second); // buyer and seller see the ruling, the buyer answers
        w.pump();
        CHECK(w[S].status().phase == EscrowPhase::Ruling);
        CHECK(w[S].status().actions == std::vector<std::string>{"refund"}); // no attempt to cancel
        CHECK(w[B].status().actions == std::vector<std::string>{"cancel"}); // a ruling blocks release
        for(int i = 0; i < 5; ++i) { w.refund(); w.pump(); }
        CHECK(w[B].status().phase == EscrowPhase::Ruling);
        CHECK(error_of([&] { w[B].approve_release(); }) == "ruling_in_progress");
        w.at(A).offline = false;
        w.resend();
        w.pump();
        check_money(w, End::RuleBuyer);
    }
    { // a ruling nobody asked for needs a decision by the winner
        World w(EscrowMode::TwoOfThree);
        w.setup();
        w.fund();
        CHECK(error_of([&] { w[A].rule_dispute(S); }) == "no_dispute");
        w.at(S).offline = true;
        w.dispute(B);
        w.pump();
        w.at(S).offline = false;
        w.rule(S); // the seller never heard of the dispute
        w.pump();
        CHECK(w[S].status().needs_confirmation && w.at(S).wallet->signatures == 0);
        CHECK(w[S].status().actions == std::vector<std::string>{"cancel"}); // can also confirm, cannot refund
        w.act(w.at(S), [](EscrowSession& s) { return s.confirm_ruling(); });
        w.pump();
        check_money(w, End::RuleSeller);
    }
    { // once a ruling is signed, the arbiter cannot sign one for the other side
        World w(EscrowMode::TwoOfThree);
        w.setup();
        w.fund();
        w.dispute(B);
        w.pump();
        w.chain.online = true;
        w.intercept = [](EscrowMessage& m) { if(m.type == "ruling.tx") m.order_id = "lost"; };
        w.rule(B);
        w.pump();
        CHECK(error_of([&] { w[A].rule_dispute(S); }) == "payout_already_sent");
        w.act(w.at(A), [](EscrowSession& s) { return s.cancel_attempt(); });
        CHECK(error_of([&] { w[A].rule_dispute(S); }) == "payout_already_sent");
        CHECK(w[A].status().actions == std::vector<std::string>{"rule_buyer"});
        w.now += EscrowPolicy{}.stall_after + 1;
        CHECK((w[A].status().actions == std::vector<std::string>{"rule_buyer", "rule_seller"}));
        w.intercept = nullptr;
        w.rule(B);
        w.pump();
        check_money(w, End::RuleBuyer);
    }
}

// The arbiter only watches a release or a refund. It has to notice the end also when the last proposal it
// saw is not the one that was paid.
static void test_arbiter_sees_the_end() {
    for(EscrowPath path : { EscrowPath::Release, EscrowPath::Refund }) {
        const bool release = path == EscrowPath::Release;
        const EscrowRole signer = release ? S : B;
        World w(EscrowMode::TwoOfThree);
        w.setup();
        w.fund();
        const auto propose = [&] { release ? w.release() : w.refund(); };
        propose();
        std::string tx;
        while(!w.network.empty()) { // the signed proposal stays under way
            auto entry = w.network.front();
            w.network.pop_front();
            if(decode_escrow_message(entry.second).type == (release ? "release.tx" : "refund.tx")) tx = entry.second;
            else w.deliver(entry.first, entry.second);
        }
        CHECK(!tx.empty());
        w.at(signer).offline = true;
        propose(); // no answer for days, so once more
        w.pump();
        w.at(signer).offline = false;
        w.deliver(w.at(release ? B : S).id, tx); // the first one arrives after all
        w.pump();
        w.chain.confirmed = true;
        w.poll();
        w.pump();
        check_money(w, release ? End::Release : End::Refund);
        CHECK(w.all([](const EscrowStatus& s) { return s.phase == EscrowPhase::Settled && s.finished; }));
        CHECK(w[A].status().outcome == (release ? "release" : "refund"));
    }
    // Nobody can end an order by saying so while the money is still on its way in, or there
    for(const char * type : { "ruling.done", "release.done" }) for(int when : { 0, 1, 2 }) { // not paid, 10 blocks to go, paid
        World w(EscrowMode::TwoOfThree);
        w.setup();
        if(when == 1) { w.chain.locked[w.at(B).wallet->address()] = amount; w.poll(); w.pump(); }
        if(when == 2) w.fund();
        EscrowMessage lie { 1, w.terms.order_id, escrow_terms_hash(w.terms), type, "seller-id", 1, json { { "txids", { "abc" } } }.dump() };
        w.put("seller-id", lie);
        w.pump();
        w.poll();
        CHECK(!w[B].status().finished && !w[A].status().finished);
        if(when == 1) { w.chain.unlock(w.at(B).wallet->address()); w.poll(); w.pump(); }
        if(when) { w.release(); w.pump(); check_money(w, End::Release); }
    }
}

static void test_money_edge_cases() {
    { // too little: no release, but the deposit can go back, and the arbiter takes nothing
        World w(EscrowMode::TwoOfThree);
        w.setup();
        w.fund(amount / 2);
        CHECK(w[B].status().phase == EscrowPhase::PartlyFunded);
        CHECK(error_of([&] { w[B].approve_release(); }) == "not_funded");
        CHECK(!w[B].status().deposit_address.empty()); // the rest can still be paid
        w.dispute(B);
        w.pump();
        CHECK(w.all([](const EscrowStatus& s) { return s.deposit_address.empty(); })); // the arbiter decides about what is there
        CHECK(error_of([&] { w[A].rule_dispute(S); }) == "not_funded");
        CHECK(w[A].status().actions == std::vector<std::string>{"rule_buyer"});
        CHECK(w[B].status().actions.empty());
        CHECK(w[S].status().actions == std::vector<std::string>{"refund"});
        w.rule(B);
        w.pump();
        CHECK(w.chain.paid["buyer-refund"] == amount / 2 - w.chain.fee && w.chain.paid["arbiter-fees"] == 0);
    }
    for(End end : all_ends) { // too much: the difference goes back to the buyer
        World w(EscrowMode::TwoOfThree);
        w.setup();
        w.fund();
        w.fund(7000000000);
        if(end == End::RuleBuyer || end == End::RuleSeller) { w.dispute(B); w.pump(); }
        end == End::Release ? w.release() : end == End::Refund ? w.refund() : w.rule(end == End::RuleBuyer ? B : S);
        w.pump();
        const uint64_t total = w.chain.paid["buyer-refund"] + w.chain.paid["seller-payout"] + w.chain.paid["arbiter-fees"];
        CHECK(total == amount + 7000000000 - w.chain.fee);
        if(end == End::Release || end == End::RuleSeller) CHECK(w.chain.paid["buyer-refund"] == 7000000000);
    }
    { // dust does not block the payout, neither below nor above the surplus limit
        World w(EscrowMode::TwoOfTwo);
        w.setup();
        w.fund();
        for(int i = 0; i < 150; ++i) w.chain.deposit(w.at(B).wallet->address(), 10000000);
        w.poll();
        w.release();
        w.pump();
        CHECK(w[B].status().last_error == "create_payout");
        w.release();
        w.pump();
        CHECK(w.chain.relayed.empty()); // never left behind without being asked
        w.act(w.at(B), [](EscrowSession& s) { return s.approve_release(true); });
        w.pump();
        CHECK(w.chain.paid["seller-payout"] == amount - w.chain.fee);
    }
    { // daemon down at every wallet step: nothing lost, poll() goes on later
        World w(EscrowMode::TwoOfTwo);
        w.setup();
        w.fund();
        w.chain.online = false;
        w.release();
        w.pump();
        CHECK(w[S].status().last_error == "import_info");
        w.chain.online = true; w.poll();
        w.chain.online = false; w.pump();
        CHECK(w[B].status().last_error == "import_info");
        w.chain.online = true; w.poll();
        w.chain.online = false; w.pump();
        CHECK(w[S].status().phase == EscrowPhase::Broadcasting);
        CHECK(w[S].status().text.find("Waiting to send the signed payout.") != std::string::npos);
        CHECK(!nlohmann::json::parse(nlohmann::json::parse(w[S].serialize()).at("state").get<std::string>())
            .at("attempt").at("relay_unknown").get<bool>());
        CHECK(w[S].status().text.find("4Secret") == std::string::npos && w[S].serialize().find("4Secret") == std::string::npos);
        w.restart(w.at(S));
        w.chain.online = true; w.poll(); w.pump();
        check_money(w, End::Release);
    }
    { // the seller's wallet has not seen the deposit yet
        World w(EscrowMode::TwoOfTwo);
        w.setup();
        w.at(S).wallet->lagging = true;
        w.fund();
        w.release();
        w.pump();
        CHECK(w[S].status().text.find("escrow wallet to sync") != std::string::npos && w.chain.relayed.empty());
        w.at(S).wallet->lagging = false;
        w.poll();
        w.pump();
        check_money(w, End::Release);
    }
}

// Every way to pay in and every way to end, with both fee rules: each piconero is accounted for
static void test_arbiter_fee_rule() {
    const uint64_t agreed = amount / 200, extra = 7000000000, dust = 999999999;
    const std::vector<std::vector<uint64_t>> deposits {
        { amount }, { amount / 3, amount - amount / 3 }, { 1, amount - 2, 1 },          // exact, at once and in parts
        { amount, extra }, { amount / 2, amount / 2 + extra }, { amount, 1 }, { amount, dust }, // too much
        { amount - 1 }, { amount / 2 }, { amount / 4, amount / 4 },                     // too little
    };
    for(bool always : { true, false }) for(const auto& parts : deposits) for(End end : all_ends) {
        EscrowPolicy policy;
        policy.arbiter_fee_always = always;
        World w(EscrowMode::TwoOfThree, policy);
        w.setup();
        uint64_t in = 0;
        for(uint64_t part : parts) { w.fund(part); in += part; }
        const bool ruled = end == End::RuleBuyer || end == End::RuleSeller, to_seller = end == End::Release || end == End::RuleSeller;
        if(ruled) { w.dispute(B); w.pump(); }
        if(in < amount && to_seller) { // nothing to release yet
            CHECK(error_of([&] { ruled ? w[A].rule_dispute(S) : w[B].approve_release(); }) == "not_funded");
            continue;
        }
        end == End::Release ? w.release() : end == End::Refund ? w.refund() : w.rule(end == End::RuleBuyer ? B : S);
        w.pump();
        const uint64_t left = in > amount && in - amount < 1000000000 ? in - amount : 0; // too little to be worth an output
        const uint64_t fee = in >= amount && (always || ruled) ? agreed : 0, rest = in - left;
        std::map<std::string, uint64_t> expected;
        if(to_seller) expected["seller-payout"] = amount - fee - w.chain.fee;
        if(to_seller && rest > amount) expected["buyer-refund"] = rest - amount;
        if(!to_seller) expected["buyer-refund"] = rest - fee - w.chain.fee;
        if(fee) expected["arbiter-fees"] = fee;
        CHECK(w.chain.paid == expected && w.chain.relayed.size() == 1);
        uint64_t out = w.chain.fee + w.chain.balance(w.at(B).wallet->address());
        for(const auto& entry : w.chain.paid) out += entry.second;
        CHECK(out == in && w.chain.balance(w.at(B).wallet->address()) == left);
    }
    // An order made under the other rule keeps it after an update
    for(bool always : { true, false }) for(End end : { End::Release, End::Refund }) {
        EscrowPolicy policy;
        policy.arbiter_fee_always = always;
        World w(EscrowMode::TwoOfThree, policy);
        w.setup();
        w.fund();
        for(auto& party : w.parties) { party->policy.arbiter_fee_always = !always; w.restart(*party); }
        end == End::Release ? w.release() : w.refund();
        w.pump();
        check_money(w, end, always);
    }
    // The smallest order that still pays the network fee at its limit after the arbiter fee
    EscrowTerms small = make_terms(EscrowMode::TwoOfThree);
    const uint64_t limit = EscrowPolicy {}.max_network_fee;
    for(small.amount = limit * 10000 / 9950 - 20; small.amount - escrow_fee(small.amount, 50) <= limit; ++small.amount) {
        small.arbiter_fee = escrow_fee(small.amount, 50);
        CHECK(error_of([&] { validate_escrow_terms(small); }) == "bad_terms");
    }
    small.arbiter_fee = escrow_fee(small.amount, 50);
    validate_escrow_terms(small);
    for(EscrowRole winner : { B, S }) CHECK(escrow_payouts(small, winner == S ? EscrowPath::Release : EscrowPath::Refund, winner, small.amount)[0].amount == limit + 1);
}

static void test_fees_and_terms() {
    CHECK(escrow_fee(0, 50) == 0 && escrow_fee(199, 50) == 0 && escrow_fee(200, 50) == 1 && escrow_fee(399, 50) == 1);
    CHECK(escrow_fee(1000000000000, 50) == 5000000000);
    CHECK(escrow_fee(1234567890123, 50) == 6172839450); // ...450.615 rounds down
    CHECK(escrow_fee(UINT64_MAX, 50) == 92233720368547758ULL && escrow_fee(UINT64_MAX, 10000) == UINT64_MAX);
    CHECK(error_of([] { escrow_fee(1, 10001); }) == "bad_fee");
    std::mt19937_64 random(7);
    for(int i = 0; i < 20000; ++i) { // against the plain formula where that cannot overflow
        const uint64_t value = random() >> (8 + random() % 50);
        CHECK(escrow_fee(value, 50) == value * 50 / 10000);
    }

    const EscrowTerms base = make_terms(EscrowMode::TwoOfThree);
    validate_escrow_terms(base);
    std::vector<EscrowTerms> variants(12, base);
    variants[0].order_id += "x"; variants[1].mode = EscrowMode::TwoOfTwo; variants[2].amount++; variants[3].buyer_id += "x";
    variants[4].seller_id += "x"; variants[5].arbiter_id += "x"; variants[6].seller_payout += "x"; variants[7].buyer_refund += "x";
    variants[8].arbiter_fee_address += "x"; variants[9].arbiter_fee--; variants[10].created_at++;
    variants[11].buyer_id = base.seller_id; variants[11].seller_id = base.buyer_id;
    std::set<std::string> hashes { escrow_terms_hash(base), escrow_terms_hash(base, false) };
    for(const auto& terms : variants) hashes.insert(escrow_terms_hash(terms));
    CHECK(hashes.size() == variants.size() + 2);
    CHECK(escrow_terms_hash(base, false) == "95c30565109d85baf0362d8d40a1a9d73f3d8f71ff33f939bf874632916e77b2"); // pins the wire format
    EscrowTerms x = base, y = base; // text cannot move from one field into the next
    x.order_id = "a\nmode=4:2of2"; y.order_id = "a";
    CHECK(canonical_escrow_terms(x) != canonical_escrow_terms(y));

    auto bad = [&](const std::function<void(EscrowTerms&)>& change, EscrowMode mode = EscrowMode::TwoOfThree) {
        EscrowTerms terms = make_terms(mode);
        change(terms);
        return error_of([&] { validate_escrow_terms(terms); }) == "bad_terms";
    };
    CHECK(bad([](auto& t) { t.order_id = ""; }));
    CHECK(bad([](auto& t) { t.order_id = "a b"; }));
    CHECK(bad([](auto& t) { t.amount = 0; }));
    CHECK(bad([](auto& t) { t.amount = 5000000000; }));
    CHECK(bad([](auto& t) { t.arbiter_fee++; }));             // more than 0.5%
    CHECK(bad([](auto& t) { t.seller_id = t.buyer_id; }));
    CHECK(bad([](auto& t) { t.arbiter_id = t.seller_id; }));
    CHECK(bad([](auto& t) { t.arbiter_id = ""; }));
    CHECK(bad([](auto& t) { t.buyer_refund = t.seller_payout; }));
    CHECK(bad([](auto& t) { t.seller_payout = std::string(106, '4'); }));
    CHECK(bad([](auto& t) { t.created_at = 0; }));
    CHECK(bad([](auto& t) { t.arbiter_id = "someone"; }, EscrowMode::TwoOfTwo));
    CHECK(bad([](auto& t) { t.arbiter_fee = 1; }, EscrowMode::TwoOfTwo));
}

static void test_encoding_and_storage() {
    const EscrowMessage m { 1, "order-1", "hash", "setup.kex", "buyer-id", 2, "a\"b\\c" };
    const std::string text = encode_escrow_message(m);
    const EscrowMessage back = decode_escrow_message(text);
    CHECK(back.version == 1 && back.order_id == m.order_id && back.terms_hash == m.terms_hash && back.type == m.type &&
        back.sender_id == m.sender_id && back.round == 2 && back.payload == m.payload);
    for(size_t i = 0; i < text.size(); ++i) CHECK(error_of([&] { decode_escrow_message(text.substr(0, i)); }) == "bad_message");
    for(const char * broken : { "[]", "null", "{}", "1", "\xff", "{\"version\":-1}" }) CHECK(error_of([&] { decode_escrow_message(broken); }) == "bad_message");
    for(auto change : { std::pair<const char *, json> { "round", -1 }, { "round", 4294967296 }, { "round", "1" }, { "round", 1.5 }, { "payload", 1 }, { "type", "" }, { "extra", 1 } }) {
        json object = json::parse(text);
        object[change.first] = change.second;
        CHECK(error_of([&] { decode_escrow_message(object.dump()); }) == "bad_message");
    }

    World w(EscrowMode::TwoOfThree);
    w.setup();
    w.fund();
    EscrowSession& buyer = w[B];
    const std::string before = buyer.serialize();
    const std::vector<std::pair<std::string, std::string>> malformed {
        { "refund.open", "{}" }, { "refund.open", "{\"info\":\"x\",\"total\":-1,\"seen\":0}" }, { "refund.open", "{\"info\":\"\",\"total\":1,\"seen\":0}" },
        { "refund.open", "{\"info\":\"x\",\"total\":1,\"seen\":4294967296}" }, { "refund.open", "{\"info\":\"x\",\"total\":1,\"seen\":0,\"y\":1}" },
        { "refund.tx", "{\"tx\":5}" }, { "release.done", "{\"txids\":\"x\"}" }, { "release.reject", "{\"code\":\"<b>\"}" }, { "release.info", "[[[[" },
        { "setup.kex", "" }, { "setup.nothing", "x" }, { "nonsense", "x" }, { "refund.", "x" }, { "dispute.open", "{\"reason\":1}" },
        { "refund.tx", "{\"tx\":\"" + std::string(1100000, 'a') + "\"}" } };
    for(const auto& [type, payload] : malformed) {
        CHECK(buyer.on_message({ 1, "order-1", escrow_terms_hash(w.terms), type, "seller-id", 0, payload }, "seller-id").empty());
        CHECK(buyer.last_receipt() == EscrowReceipt::Malformed);
        buyer.on_message({ 1, "order-1", escrow_terms_hash(w.terms), type, "seller-id", 5, payload }, "seller-id");
        CHECK(buyer.last_receipt() == EscrowReceipt::Malformed);
    }
    CHECK(buyer.serialize() == before);

    // A damaged or foreign state is refused, never half loaded
    Party& party = w.at(B);
    auto reopen = [&](const std::string& state, EscrowRole role = B, uint64_t changed = 0) {
        EscrowTerms terms = w.terms;
        terms.amount += changed;
        return error_of([&] { EscrowSession::restore(state, terms, role, *party.wallet, [](const std::string&) {}); });
    };
    CHECK(reopen(party.disk) == "");
    CHECK(reopen(party.disk, S) == "bad_state");
    CHECK(reopen(party.disk, B, 1) == "bad_state");
    CHECK(reopen("") == "bad_state");
    for(size_t i = 0; i < party.disk.size(); i += 13) {
        std::string damaged = party.disk;
        damaged[i] = damaged[i] == '1' ? '2' : '1';
        CHECK(damaged == party.disk || reopen(damaged) == "bad_state");
        CHECK(reopen(party.disk.substr(0, i)) == "bad_state");
    }
    FakeMultisigWallet other(w.chain, "other");
    CHECK(error_of([&] { EscrowSession::restore(party.disk, w.terms, B, other, [](const std::string&) {}); }) == "wrong_wallet");

    // After a failed write the object refuses to go on
    FakeMultisigWallet wallet(w.chain, "k9");
    EscrowSession full(w.terms, B, wallet, [](const std::string&) { throw std::runtime_error("disk full"); });
    bool thrown = false;
    try { full.start(); } catch(const std::runtime_error&) { thrown = true; }
    CHECK(thrown && error_of([&] { full.resend(); }) == "reload_needed");
}

// One participant sends anything it likes, in its own name. The honest side must not crash,
// not sign anything but the agreed payout, and in 2-of-3 still get its money through the arbiter.
static int test_hostile_seller() {
    const int runs = 400;
    for(int seed = 0; seed < runs; ++seed) {
        World w(EscrowMode::TwoOfThree, {}, static_cast<unsigned>(seed));
        w.setup();
        w.fund();
        if(seed % 3 == 0) w.release();
        if(seed % 3 == 1) w.dispute(B);
        w.pump();
        std::vector<std::string> texts { "refund", "seller", "", "0" };
        const std::vector<std::string> types { "refund.open", "refund.tx", "refund.done", "release.info", "release.done", "release.reject", "ruling.info",
            "ruling.done", "ruling.reject", "ruling.open", "dispute.open", "setup.kex", "setup.address", "setup.ready", "setup.ack" };
        for(int i = 0; i < 40 && w.chain.relayed.empty(); ++i) {
            EscrowMessage m { 1, "order-1", escrow_terms_hash(w.terms), types[w.random() % types.size()], "seller-id", static_cast<uint32_t>(w.random() % 4), "" };
            if(w.random() % 20 == 0) m.round = UINT32_MAX;
            const uint64_t total = w.random() % 2 ? amount : w.random();
            const std::string junk = "j" + std::to_string(w.random() % 3);
            json tx { { "from", w.at(B).wallet->address() }, { "fee", 1000 }, { "change", 0 }, { "change_ours", true }, { "signers", { "k1" } },
                { "nonces", { { "k0", "n" + std::to_string(w.chain.counter - static_cast<int>(w.random() % 2)) }, { "k1", "z" } } },
                { "outputs", { { w.random() % 2 ? "thief" : "buyer-refund", amount - 1000 - w.random() % 2 } } } };
            if(m.type == "refund.open") m.payload = json { { "info", "k1=" + junk }, { "total", total }, { "seen", w.random() % 3 } }.dump();
            else if(m.type == "refund.tx") m.payload = json { { "tx", tx.dump() } }.dump();
            else if(m.type.find("done") != std::string::npos) m.payload = json { { "txids", { junk } } }.dump();
            else if(m.type.find("info") != std::string::npos) m.payload = json { { "info", "k1=" + junk } }.dump();
            else if(m.type.find("reject") != std::string::npos) m.payload = json { { "code", junk == "j0" ? "no" : "x1" } }.dump();
            else if(m.type == "dispute.open") m.payload = json { { "reason", junk } }.dump();
            else m.payload = junk;
            if(w.random() % 10 == 0 && !m.payload.empty()) m.payload[w.random() % m.payload.size()] ^= 1 << (w.random() % 7);
            for(EscrowRole role : { B, A }) {
                w.act(w.at(role), [&](EscrowSession& s) { return s.on_message(m, "seller-id"); });
            }
            for(auto entry = w.network.begin(); entry != w.network.end();) entry = entry->first == "seller-id" ? w.network.erase(entry) : entry + 1;
            w.pump();
        }
        CHECK(w.chain.paid["thief"] == 0 && w[B].status().phase != EscrowPhase::Halted && w[A].status().phase != EscrowPhase::Halted);
        w.at(S).offline = true; // now the honest way out
        if(w.chain.relayed.empty() && w[B].status().phase != EscrowPhase::Settled) {
            if(error_of([&] { w.dispute(B); }) == "") {}
            w.pump();
            w.rule(B);
            w.pump();
            check_money(w, End::RuleBuyer);
        } else {
            // The buyer had signed a release itself, or accepted a correct refund
            CHECK(w[B].status().outcome == "release" || w.chain.paid["buyer-refund"] > 0);
        }
    }
    return runs;
}

int main() {
    test_full_flows();                     std::printf("full flows done\n");
    test_restart_after_every_step();       std::printf("restart after every message done\n");
    int crashes = test_crash_everywhere(); std::printf("crash points tried: %d\n", crashes);
    int swallowed = test_swallowed_messages(); std::printf("batches of messages swallowed by a crash: %d\n", swallowed);
    test_crash_with_early_wallet_writes();
    int lossy = test_bad_network();        std::printf("runs with lost, repeated and reordered messages: %d\n", lossy);
    test_wrong_senders_and_terms();        std::printf("impostors and changed terms done\n");
    test_conflicts();                      std::printf("conflicting messages done\n");
    test_tampered_payouts();               std::printf("tampered payouts done\n");
    test_someone_disappears();             std::printf("disappearing participants done\n");
    test_competing_attempts();             std::printf("competing attempts done\n");
    test_arbiter_sees_the_end();           std::printf("the arbiter sees the end done\n");
    test_money_edge_cases();               std::printf("deposit and daemon edge cases done\n");
    test_arbiter_fee_rule();               std::printf("arbiter fee rule done\n");
    test_fees_and_terms();                 std::printf("fees and terms done\n");
    test_encoding_and_storage();           std::printf("encoding and storage done\n");
    int hostile = test_hostile_seller();   std::printf("hostile seller runs: %d\n", hostile);
    std::printf("%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
