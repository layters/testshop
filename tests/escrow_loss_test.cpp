// Ways to lose money in an escrow, played against EscrowSession with the fake wallet.
// No monero-cpp, no network, no real funds. Every check states the SAFE behaviour.
//   c++ -std=c++17 -DFMT_HEADER_ONLY -Isrc -Iexternal/json/single_include -Iexternal/fmt/include
//       tests/escrow_loss_test.cpp src/core/market/escrow_session.cpp src/core/crypto/sha256.cpp -lcrypto

#include "../src/core/market/escrow_session.hpp"
#include "../src/core/crypto/sha256.hpp"
#include "fake_multisig_wallet.hpp"
#ifdef ESCROW_TEST_LEGACY
#include "legacy_escrow_session.hpp"
#endif
#include "../src/core/wallet/monero/monero_submit_error.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <deque>
#include <optional>
#include <random>
#include <utility>

using namespace neroshop;
using json = nlohmann::json;

static const EscrowRole B = EscrowRole::Buyer, S = EscrowRole::Seller, A = EscrowRole::Arbiter;
static const uint64_t XMR = 1000000000000, amount = XMR;
struct Crash {}; // power loss
static constexpr auto daemon_rejected = "Failed to submit multisig tx: transaction was rejected by daemon";
static constexpr auto daemon_disconnected = "Failed to submit multisig tx: no connection to daemon";

static const char * current = "";
static bool failed = false;
#define SAFE(condition) do { if(!(condition)) { failed = true; std::printf("  %s line %d: expected %s\n", current, __LINE__, #condition); } } while(0)

// Rules of wallet2 that the plain fake does not have (read from the pinned monero 3e9d5d24):
//  - make_multisig, exchange_multisig_keys and sign_multisig_tx store the wallet file themselves
//  - our own key exchange message handed back to us is skipped, not refused
class StrictWallet : public FakeMultisigWallet {
    std::vector<std::string> own;
    std::vector<std::string> others(const std::vector<std::string>& peers) const {
        std::vector<std::string> list;
        for(const auto& peer : peers) if(std::find(own.begin(), own.end(), peer) == own.end()) list.push_back(peer);
        return list;
    }
    std::string keep(std::string hex) { if(!hex.empty()) own.push_back(hex); return hex; }
public:
    std::function<void()> after_make, after_sign, after_create;
    std::function<void()> after_submit, before_lookup;
    std::string submit_error;
    bool unreadable = false;
    TxSummary describe(const std::string& hex) override {
        if(unreadable) throw std::runtime_error("unreadable_tx");
        return FakeMultisigWallet::describe(hex);
    }
    bool hides_payout = false; // this node does not see another node's pool or tip
    std::optional<uint64_t> visible_balance;
    bool no_reply = false;
    std::vector<std::string> submissions;
    std::vector<std::string> submit(const std::string& hex) override {
        submissions.push_back(hex);
        if(!submit_error.empty()) throw std::runtime_error(monero_submit_error(submit_error));
        if(no_reply) throw std::runtime_error(monero_submit_error(daemon_disconnected));
        auto ids = FakeMultisigWallet::submit(hex);
        if(after_submit) after_submit();
        return ids;
    }
    PayoutState payout_state(const std::vector<std::string>& ids) override {
        if(before_lookup) before_lookup();
        return hides_payout ? PayoutState::Missing : FakeMultisigWallet::payout_state(ids);
    }
    uint64_t unlocked_balance() override {
        return visible_balance ? *visible_balance : FakeMultisigWallet::unlocked_balance();
    }
    int fail_create = 0; // the node does not answer this many times
    using FakeMultisigWallet::FakeMultisigWallet;
    std::string prepare() override { return keep(FakeMultisigWallet::prepare()); }
    std::string make(const std::vector<std::string>& peers, int threshold) override {
        std::string hex = keep(FakeMultisigWallet::make(others(peers), threshold));
        save();
        if(after_make) after_make();
        return hex;
    }
    std::string exchange(const std::vector<std::string>& peers) override {
        std::string hex = keep(FakeMultisigWallet::exchange(others(peers)));
        save();
        return hex;
    }
    std::string create_payout(const std::vector<Payout>& payouts, bool subtract_fee_from_first) override {
        if(fail_create > 0) { fail_create--; throw std::runtime_error("no daemon"); }
        std::string hex = FakeMultisigWallet::create_payout(payouts, subtract_fee_from_first);
        save();
        if(after_create) after_create();
        return hex;
    }
    SignResult sign(const std::string& hex) override {
        SignResult result = FakeMultisigWallet::sign(hex);
        save();
        if(after_sign) after_sign();
        return result;
    }
};

struct Party {
    EscrowRole role;
    std::string id, disk;
    EscrowPolicy policy;
    std::unique_ptr<StrictWallet> wallet;
    std::unique_ptr<EscrowSession> session;
    bool crash_on_persist = false;
    unsigned writes = 0;
};

struct World {
    FakeChain chain;
    EscrowTerms terms;
    std::vector<std::unique_ptr<Party>> parties;
    struct Mail { EscrowRole from, to; EscrowMessage message; };
    std::deque<Mail> network;
    std::function<bool(Mail&)> filter; // false: the sender never sent this one
    int64_t now = 1790000100;

    explicit World(EscrowMode mode) {
        terms.order_id = "order-1";
        terms.mode = mode;
        terms.amount = amount;
        terms.buyer_id = "buyer-id"; terms.seller_id = "seller-id";
        terms.seller_payout = "seller-payout"; terms.buyer_refund = "buyer-refund";
        terms.created_at = 1790000000;
        if(mode == EscrowMode::TwoOfThree) {
            terms.arbiter_id = "arbiter-id"; terms.arbiter_fee_address = "arbiter-fees"; terms.arbiter_fee = escrow_fee(amount, 50);
        }
        for(EscrowRole role : { B, S, A }) {
            if(role == A && mode == EscrowMode::TwoOfTwo) continue;
            auto party = std::make_unique<Party>();
            party->role = role;
            party->id = role == B ? terms.buyer_id : role == S ? terms.seller_id : terms.arbiter_id;
            party->wallet = std::make_unique<StrictWallet>(chain, "k" + std::to_string(static_cast<int>(role)));
            open(*party);
            parties.push_back(std::move(party));
        }
    }
    Party& at(EscrowRole role) { for(auto& p : parties) if(p->role == role) return *p; throw std::logic_error("role"); }
    void open(Party& p) {
        Party * raw = &p;
        auto persist = [raw](const std::string& state) {
            if(raw->crash_on_persist) { raw->crash_on_persist = false; throw Crash(); }
            raw->disk = state;
            ++raw->writes;
        };
        auto clock = [this] { return now; };
        p.session = p.disk.empty() ? std::make_unique<EscrowSession>(terms, p.role, *p.wallet, persist, p.policy, clock)
            : EscrowSession::restore(p.disk, terms, p.role, *p.wallet, persist, p.policy, clock);
    }
    void restart(EscrowRole role) {
        Party& p = at(role);
        for(bool up = false; !up;) {
            p.session.reset();
            p.wallet->reload();
            try { open(p); up = true; } catch(const Crash&) {} // power loss while recovering
        }
        post(role, p.session->resend());
    }
    void post(EscrowRole from, const std::vector<EscrowMessage>& messages) {
        for(const auto& message : messages) for(auto& p : parties) if(p->role != from) network.push_back({ from, p->role, message });
    }
    void act(EscrowRole role, const std::function<std::vector<EscrowMessage>(EscrowSession&)>& call) {
        try { post(role, call(*at(role).session)); } catch(const Crash&) { restart(role); }
    }
    // For a participant with its own, dishonest client
    EscrowMessage forge(EscrowRole from, const std::string& type, uint32_t round, const std::string& payload) {
        return { 1, terms.order_id, escrow_terms_hash(terms), type, at(from).id, round, payload };
    }
    void pump() {
        for(int left = 10000; !network.empty() && left; --left) {
            Mail mail = network.front();
            network.pop_front();
            if(filter && !filter(mail)) continue;
            act(mail.to, [&](EscrowSession& s) { return s.on_message(mail.message, at(mail.from).id); });
        }
    }
    void start() { for(auto& p : parties) act(p->role, [](EscrowSession& s) { return s.start(); }); pump(); }
    void poll() { for(auto& p : parties) act(p->role, [](EscrowSession& s) { return s.poll(); }); pump(); }
    void resend() { for(auto& p : parties) act(p->role, [](EscrowSession& s) { return s.resend(); }); pump(); }
    void settle_down() { for(int i = 0; i < 5; ++i) { poll(); resend(); } }
    void fund(uint64_t value = amount) { chain.deposit(at(B).wallet->address(), value); poll(); }
    void release() { act(B, [](EscrowSession& s) { return s.approve_release(); }); pump(); }
    void refund() { act(S, [](EscrowSession& s) { return s.request_refund(); }); pump(); }
    EscrowStatus status(EscrowRole role) { return at(role).session->status(); }
};

static std::string error_of(const std::function<void()>& call) {
    try { call(); } catch(const std::exception& error) { return error.what(); }
    return "";
}

// The buyer keeps the refund transaction the seller signed, says no, and lets the seller ship.
static std::string keep_refund(World& w) {
    std::string kept;
    w.filter = [&](World::Mail& mail) {
        if(mail.to != B || mail.message.type != "refund.tx") return true;
        kept = json::parse(mail.message.payload).at("tx");
        return false;
    };
    w.refund();
    SAFE(!kept.empty());
    w.filter = nullptr;
    w.post(B, { w.forge(B, "refund.reject", 1, "{\"code\":\"cancelled\"}") });
    w.pump();
    return kept;
}
static void signed_refund_stays_valid() {
    World w(EscrowMode::TwoOfTwo);
    w.start(); w.fund();
    const std::string kept = keep_refund(w);
    SAFE(w.status(S).phase != EscrowPhase::Funded); // the seller must not read this as "simply paid"
    w.at(B).wallet->submit(w.at(B).wallet->sign(kept).hex);
    if(w.chain.paid["buyer-refund"] > 0) std::printf("  the kept refund still pays the buyer %llu\n", static_cast<unsigned long long>(w.chain.paid["buyer-refund"]));
}
static void partial_refund_then_top_up() {
    World w(EscrowMode::TwoOfTwo);
    w.start(); w.fund(amount / 10 * 9);
    keep_refund(w);
    w.fund(amount / 10);
    SAFE(w.status(S).phase != EscrowPhase::Funded);
}

static bool withheld(const World::Mail& mail) {
    return mail.from == A && mail.to == S && (mail.message.type == "setup.ready" || mail.message.type == "setup.ack");
}
static void arbiter_withholds_ready() {
    World w(EscrowMode::TwoOfThree);
    w.filter = [](World::Mail& mail) { return !withheld(mail); };
    w.start();
    if(w.status(B).deposit_address.empty()) return; // the buyer was never told to pay: safe
    w.fund();
    error_of([&] { w.release(); });
    w.settle_down();
    SAFE(w.chain.paid["seller-payout"] > 0); // buyer and seller agree, that has to be enough
}
static void arbiter_conflict_after_buyer_paid() {
    World w(EscrowMode::TwoOfThree);
    w.filter = [](World::Mail& mail) { return !withheld(mail); };
    w.start();
    if(w.status(B).deposit_address.empty()) return;
    w.fund();
    w.network.push_back({ A, S, w.forge(A, "setup.address", 0, "escrow:other") });
    w.pump();
    error_of([&] { w.release(); });
    w.settle_down();
    SAFE(w.chain.paid["seller-payout"] > 0);
}
// The arbiter hands everybody their own key exchange message back. wallet2 skips it, so buyer and
// seller silently build a 2-of-2 that the arbiter is not part of.
static void echoed_key_exchange() {
    World w(EscrowMode::TwoOfThree);
    static const std::string mark = "forged:";
    w.filter = [&](World::Mail& mail) {
        EscrowMessage& m = mail.message;
        if(mail.from == A) { // only what the dishonest client sends
            if(m.payload.compare(0, mark.size(), mark) != 0) return false;
            m.payload.erase(0, mark.size());
            return true;
        }
        if(mail.to == A && m.type.compare(0, 6, "setup.") == 0) w.network.push_back({ A, mail.from, w.forge(A, m.type, m.round, mark + m.payload) });
        return mail.to != A;
    };
    w.start();
    SAFE(w.status(B).deposit_address.empty()); // no money into a wallet with a member missing
}
static void submit_failed_and_wallet_unsynced() {
    World w(EscrowMode::TwoOfTwo);
    w.start(); w.fund();
    w.at(S).wallet->after_sign = [&] { w.chain.online = false; w.at(S).wallet->lagging = true; }; // the node goes away
    w.release();
    w.poll();
    SAFE(w.status(S).phase != EscrowPhase::Settled); // nothing was ever sent
    w.chain.online = true;
    w.at(S).wallet->lagging = false;
    w.settle_down();
    SAFE(w.chain.paid["seller-payout"] > 0);
}
static void payout_dropped_by_the_network() {
    World w(EscrowMode::TwoOfTwo);
    w.start(); w.fund(); w.release();
    SAFE(w.chain.paid["seller-payout"] > 0);
    // Reorg, or expired from the pool: the deposit is unspent again, the payout is gone
    w.chain.coins[w.at(B).wallet->address()] = { { amount, false } };
    w.chain.paid.clear();
    w.chain.relayed.clear();
    w.settle_down();
    SAFE(w.chain.paid["seller-payout"] > 0 || w.status(S).phase != EscrowPhase::Settled);
}
static void refund_leaves_the_surplus() {
    World w(EscrowMode::TwoOfTwo);
    w.start(); w.fund(2 * amount); // the buyer paid twice
    std::string answer;
    w.filter = [&](World::Mail& mail) { if(mail.from == B) answer = mail.message.type; return true; };
    // The seller's client offers to refund only the order amount
    const std::string info = w.at(S).wallet->export_info();
    w.network.push_back({ S, B, w.forge(S, "refund.open", 1, json { { "info", info }, { "total", amount }, { "seen", 0 } }.dump()) });
    w.pump();
    SAFE(!answer.empty() ? answer == "refund.reject" : w.status(B).needs_confirmation); // or the second deposit stays behind for good
}
static void deposit_vanishes() {
    World w(EscrowMode::TwoOfTwo);
    w.start(); w.fund();
    SAFE(w.status(S).phase == EscrowPhase::Funded);
    w.chain.coins.clear(); // reorg, or the node lied
    w.poll();
    SAFE(w.status(S).phase == EscrowPhase::DepositMissing); // or the seller would ship
    SAFE(w.status(B).phase == EscrowPhase::DepositMissing); // or the buyer would be asked to pay again
    SAFE(w.status(S).actions.empty() && w.status(B).actions.empty());
}
static void update_changes_the_defaults() {
    const char * names[] = { "lower arbiter_fee_bps", "arbiter_fee_always", "higher max_network_fee" };
    for(int change = 0; change < 3; ++change) {
        World w(EscrowMode::TwoOfThree);
        w.start(); w.fund();
        for(auto& p : w.parties) {
            if(change == 0) p->policy.arbiter_fee_bps = 25;
            if(change == 1) p->policy.arbiter_fee_always = false;
            if(change == 2) p->policy.max_network_fee = amount;
        }
        const std::string error = error_of([&] { for(auto& p : w.parties) { p->session.reset(); w.open(*p); } });
        if(!error.empty()) std::printf("  %s: restore() throws %s\n", names[change], error.c_str());
        SAFE(error.empty()); // money is inside, the order has to open
    }
}
static void crash_after_make() {
    World w(EscrowMode::TwoOfTwo);
    // make() has stored the wallet, the session has not been written yet
    w.at(S).wallet->after_make = [&] { w.at(S).wallet->after_make = nullptr; w.at(S).crash_on_persist = true; };
    w.start();
    w.settle_down();
    // Nothing to lose yet: carrying on is best, stopping with "do not pay" is acceptable
    SAFE(!w.status(S).deposit_address.empty() || (w.status(S).phase == EscrowPhase::Halted && w.status(B).deposit_address.empty()));
}
static void crash_after_sign() {
    World w(EscrowMode::TwoOfTwo);
    w.start(); w.fund();
    w.at(S).wallet->after_sign = [&] { w.at(S).wallet->after_sign = nullptr; w.at(S).crash_on_persist = true; };
    w.release();
    w.settle_down();
    // The signature is lost and its nonces are spent: the buyer has to learn that a new attempt is needed
    if(w.chain.paid["seller-payout"] == 0) SAFE(w.status(B).phase != EscrowPhase::Releasing);
    error_of([&] { w.release(); });
    w.settle_down();
    SAFE(w.chain.paid["seller-payout"] > 0); // a second click must at least work
    SAFE(!w.chain.nonce_reused());
}
static void address_shown_after_settlement() {
    World w(EscrowMode::TwoOfTwo);
    w.start(); w.fund(); w.release();
    SAFE(w.status(B).phase == EscrowPhase::Settled);
    SAFE(w.status(B).deposit_address.empty()); // a late payment could never be moved again
}
static void ruled_winner_disappears() {
    World w(EscrowMode::TwoOfThree);
    w.start(); w.fund();
    w.act(B, [](EscrowSession& s) { return s.open_dispute("x"); });
    w.pump();
    w.filter = [](World::Mail& mail) { return !(mail.to == S && mail.message.type == "ruling.tx"); };
    w.act(A, [](EscrowSession& s) { return s.rule_dispute(S); });
    w.pump();
    w.filter = [](World::Mail& mail) { return mail.to != S; }; // the seller is gone for good
    w.now += 365 * 24 * 3600;
    error_of([&] { w.act(A, [](EscrowSession& s) { return s.cancel_attempt(); }); });
    const std::string error = error_of([&] { w.act(A, [](EscrowSession& s) { return s.rule_dispute(B); }); });
    if(!error.empty()) std::printf("  rule_dispute(buyer) a year later: %s\n", error.c_str());
    w.pump();
    w.poll();
    SAFE(w.chain.paid["buyer-refund"] > 0); // both payouts spend the same coins, only one can confirm
}
static bool says(const EscrowStatus& s, const char * text) { return s.text.find(text) != std::string::npos; }
static void signed_refund_warning_gets_covered() {
    for(int next = 0; next < 2; ++next) {
        World w(EscrowMode::TwoOfThree);
        w.start(); w.fund();
        keep_refund(w);
        if(next == 0) { w.filter = [](World::Mail& mail) { return mail.message.type != "release.tx"; }; w.release(); } // "I am paying you now"
        else { w.act(B, [](EscrowSession& s) { return s.open_dispute("x"); }); w.pump(); }
        SAFE(says(w.status(S), "Do not ship"));
    }
}
static void refund_beats_the_release() {
    World w(EscrowMode::TwoOfTwo);
    w.start(); w.fund();
    const std::string kept = keep_refund(w);
    const std::string refund = w.at(B).wallet->sign(kept).hex;
    w.at(S).wallet->after_sign = [&] { w.at(S).wallet->after_sign = nullptr; w.at(B).wallet->submit(refund); };
    w.release();
    w.settle_down();
    SAFE(w.chain.paid["seller-payout"] == 0 && w.status(S).phase != EscrowPhase::Settled);
    SAFE(says(w.status(S), "Do not ship")); // it is not "being sent", it can never be sent
}
static void settled_before_it_is_confirmed() {
    World w(EscrowMode::TwoOfTwo);
    w.start(); w.fund(); w.release();
    SAFE(says(w.status(S), "confirm")); // only relayed so far
    SAFE(says(w.status(B), "recipient reports") && says(w.status(B), "does not track confirmations"));
    w.chain.confirmed = true;
    w.poll();
    SAFE(w.status(S).phase == EscrowPhase::Settled && !says(w.status(S), "confirm"));
    SAFE(says(w.status(S), "Settled on chain"));
    // A "done" message can arrive before a refund drops out of the pool.
    for(EscrowMode mode : { EscrowMode::TwoOfTwo, EscrowMode::TwoOfThree }) {
        World refund(mode);
        refund.start(); refund.fund(); refund.refund();
        refund.chain.coins[refund.at(B).wallet->address()] = { { amount, false } };
        refund.chain.paid.clear(); refund.chain.relayed.clear();
        refund.chain.min_fee = 2 * refund.chain.fee;
        refund.settle_down();
        SAFE(refund.chain.paid["buyer-refund"] == 0 && says(refund.status(B), "node rejected"));
        SAFE(says(refund.status(S), "recipient reports") && says(refund.status(S), "does not track confirmations"));
        if(mode == EscrowMode::TwoOfThree) SAFE(says(refund.status(A), "reported by the other participants"));
    }
}
static void relayed_payout_is_replaced() {
    World w(EscrowMode::TwoOfTwo);
    w.start(); w.fund(); w.release();
    w.chain.coins.clear(); w.chain.paid.clear(); w.chain.relayed.clear(); // reorg, another payout took the coins
    w.settle_down();
    SAFE(w.status(S).phase != EscrowPhase::Settled);
    SAFE(w.status(S).actions.empty()); // rebroadcasting a completed attempt, nothing to cancel
}
static void node_hiccup_loses_the_surplus() {
    World w(EscrowMode::TwoOfTwo);
    w.start(); w.fund(2 * amount); // paid twice by mistake
    w.at(B).wallet->fail_create = 1;
    w.release();
    error_of([&] { w.release(); }); // clicks again
    w.settle_down();
    SAFE(w.chain.paid["seller-payout"] > 0);
    SAFE(w.chain.paid["buyer-refund"] == amount);
}
static void dust_locks_the_ruling() {
    World w(EscrowMode::TwoOfThree);
    w.start(); w.fund();
    for(int i = 0; i < 150; ++i) w.chain.deposit(w.at(B).wallet->address(), 10000000); // 0.0015 XMR in 150 pieces, from the losing side
    w.poll();
    w.act(B, [](EscrowSession& s) { return s.open_dispute("x"); }); w.pump();
    w.act(A, [](EscrowSession& s) { return s.rule_dispute(B); }); w.pump(); w.settle_down();
    error_of([&] { w.act(A, [](EscrowSession& s) { return s.rule_dispute(B, true); }); }); w.pump();
    if(w.status(B).needs_confirmation) w.act(B, [](EscrowSession& s) { return s.confirm_ruling(); });
    w.pump(); w.settle_down();
    SAFE(w.chain.paid["buyer-refund"] > 0);
}
static void crash_after_create() {
    World w(EscrowMode::TwoOfTwo);
    w.start(); w.fund();
    w.at(B).wallet->after_create = [&] { w.at(B).wallet->after_create = nullptr; w.at(B).crash_on_persist = true; };
    w.release();
    w.settle_down();
    // Its nonces are spent, so this attempt can never finish and must not look alive
    if(w.chain.paid["seller-payout"] == 0) SAFE(w.status(B).phase != EscrowPhase::Releasing);
    error_of([&] { w.release(); });
    w.settle_down();
    SAFE(w.chain.paid["seller-payout"] > 0);
    SAFE(!w.chain.nonce_reused());
}
static void address_shown_when_paying_is_wrong() {
    { World w(EscrowMode::TwoOfTwo); w.start(); w.fund(amount / 2); SAFE(!w.status(B).deposit_address.empty()); keep_refund(w);
      SAFE(w.status(B).deposit_address.empty()); } // the signed refund does not cover a later top-up
    { World w(EscrowMode::TwoOfTwo); w.start(); w.fund(); SAFE(w.status(B).deposit_address.empty()); } // paid, do not pay twice
    { World w(EscrowMode::TwoOfTwo); w.start();
      w.network.push_back({ S, B, w.forge(S, "setup.address", 0, "escrow:other") }); w.pump();
      SAFE(w.status(B).deposit_address.empty()); } // the seller has named two addresses, nothing is paid yet
}
static void network_fee_outgrows_the_old_limit() {
    World w(EscrowMode::TwoOfTwo);
    w.start(); w.fund();
    w.chain.fee = 6000000000; // above today's 0.005 XMR
    for(auto& p : w.parties) { p->policy.max_network_fee = 20000000000; p->session.reset(); w.open(*p); } // a later version allows more
    w.release();
    w.settle_down();
    SAFE(w.chain.paid["seller-payout"] > 0);
}
// Nodes refuse a payout with a fee below their minimum, but wallet2 signs it without complaint.
static void fee_of(json& tx, uint64_t fee) {
    tx["outputs"][0][1] = tx["outputs"][0][1].get<uint64_t>() + tx["fee"].get<uint64_t>() - fee;
    tx["fee"] = fee;
}
static void worthless_release_blocks_the_ruling() {
    World w(EscrowMode::TwoOfThree);
    w.start(); w.fund();
    w.chain.min_fee = 1000000;
    w.at(B).wallet->tamper = [](json& tx) { fee_of(tx, 1); }; // the buyer has the goods and "pays"
    w.release();
    w.settle_down();
    SAFE(w.chain.paid["seller-payout"] == 0 && !w.status(S).may_ship);
    w.act(S, [](EscrowSession& s) { return s.open_dispute("the release cannot be sent"); }); w.pump();
    w.act(A, [](EscrowSession& s) { return s.rule_dispute(S); }); w.pump();
    w.settle_down();
    SAFE(w.chain.paid["seller-payout"] > 0);
    SAFE(w.chain.relayed.size() == 1 && !w.chain.nonce_reused());
}
static void fee_rises_before_the_seller_is_back() {
    World w(EscrowMode::TwoOfTwo);
    w.start(); w.fund();
    w.filter = [](World::Mail& mail) { return mail.message.type != "release.tx"; };
    w.release();
    w.filter = nullptr;
    w.chain.min_fee = 2 * w.chain.fee; // weeks later
    w.resend();
    w.settle_down();
    SAFE(w.status(S).phase == EscrowPhase::Broadcasting && w.chain.paid.empty());
    w.chain.fee *= 3;
    w.act(S, [](EscrowSession& s) { return s.cancel_attempt(); }); w.pump();
    w.release();
    w.settle_down();
    SAFE(w.chain.paid["seller-payout"] == amount - w.chain.fee);
    SAFE(w.chain.relayed.size() == 1 && !w.chain.nonce_reused());
}
// The seller holds a good release while his node is away. Neither the buyer nor a ruling may take it from him.
static void signed_release_cannot_be_replaced() {
    World w(EscrowMode::TwoOfThree);
    w.start(); w.fund();
    w.at(S).wallet->after_sign = [&] { w.chain.online = false; };
    w.release();
    w.settle_down();
    w.post(B, { w.forge(B, "release.open", 2, json { { "info", "k0=n999" }, { "total", amount }, { "seen", 0 } }.dump()) });
    w.pump();
    w.post(A, { w.forge(A, "ruling.open", 1, json { { "info", "k2=n998" }, { "total", amount }, { "winner", "seller" } }.dump()) });
    w.pump(); w.settle_down();
    SAFE(w.status(S).phase == EscrowPhase::Broadcasting);
    w.chain.online = true;
    w.settle_down();
    SAFE(w.chain.paid["seller-payout"] == amount - w.terms.arbiter_fee - w.chain.fee);
}
// A deposit needs 10 blocks before it can be spent. Settling earlier leaves it behind for good.
static void settled_while_money_is_still_locked() {
    { World w(EscrowMode::TwoOfTwo); // paid twice, because the first payment stayed invisible for 20 minutes
      w.start(); w.fund();
      const std::string address = w.at(B).wallet->address();
      w.chain.locked[address] = amount;
      const std::string error = error_of([&] { w.release(); });
      w.settle_down();
      w.chain.unlock(address);
      w.poll();
      if(!error.empty()) { w.release(); w.settle_down(); }
      SAFE(w.chain.paid["seller-payout"] > 0 && w.chain.paid["buyer-refund"] == amount); }
    { World w(EscrowMode::TwoOfTwo); // paid in two parts, refunded in between
      w.start(); w.fund(amount / 2);
      const std::string address = w.at(B).wallet->address();
      w.chain.locked[address] = amount / 2;
      w.refund();
      w.settle_down();
      const bool asked = w.status(B).needs_confirmation;
      w.chain.unlock(address);
      w.poll();
      if(asked) { w.act(B, [](EscrowSession& s) { return s.cancel_attempt(); }); w.pump(); w.refund(); w.settle_down(); }
      SAFE(w.chain.paid["buyer-refund"] == amount - w.chain.fee); }
}
static void crash_swallows_the_last_message() {
    World w(EscrowMode::TwoOfTwo);
    w.start(); w.fund();
    w.at(S).wallet->after_sign = [&] { w.chain.online = false; }; // so that the payout goes out during a later poll()
    w.release();
    w.chain.online = true;
    w.at(S).session->poll(); // the program ends before the order layer has stored the answer
    w.restart(S);
    w.pump();
    SAFE(w.chain.paid["seller-payout"] > 0);
    SAFE(w.status(B).phase == EscrowPhase::Settled);
}
// The seller signed a refund, then the buyer released instead. The buyer still completes the refund.
static void settled_by_the_older_payout() {
    World w(EscrowMode::TwoOfTwo);
    w.start(); w.fund();
    const std::string kept = keep_refund(w);
    const std::string refund = w.at(B).wallet->sign(kept).hex;
    w.filter = [](World::Mail& mail) { return mail.message.type != "release.tx"; };
    w.release(); // the seller joins, the transaction never comes
    w.at(B).wallet->submit(refund);
    w.chain.confirmed = true;
    w.post(B, { w.forge(B, "refund.done", 1, "{\"txids\":[\"t\"]}") });
    w.pump(); w.poll();
    SAFE(w.status(S).outcome == "refund" && !w.status(S).may_ship);
    SAFE(w.status(S).finished); // or its wallet is polled for ever, and the seller reads "Paid out"
}
// The payout went out and everybody closed the order. Then the network dropped it and does not take it back: the fee
// is too low by now, or a reorganization took its ring members. It stays valid all the same.
static std::string lose_the_payout(World& w, uint64_t deposit = amount) {
    SAFE(w.chain.relayed.size() == 1);
    const std::string old = w.chain.relayed.at(0);
    w.chain.coins[w.at(B).wallet->address()] = { { deposit, false } };
    w.chain.paid.clear(); w.chain.relayed.clear();
    w.chain.fee += 60000000; w.chain.min_fee = w.chain.fee - 10000000;
    w.settle_down();
    return old;
}
static void mine_it(World& w, const std::string& tx) { // some miner still had it
    FakeMultisigWallet anybody(w.chain, "anybody");
    const uint64_t fee = std::exchange(w.chain.min_fee, 0);
    const bool online = std::exchange(w.chain.online, true);
    anybody.submit(tx);
    w.chain.min_fee = fee;
    w.chain.online = online;
}
static std::string give_up(World& w, EscrowRole winner) {
    const std::string error = error_of([&] { w.act(winner, [](EscrowSession& s) { return s.cancel_attempt(); }); });
    w.pump();
    return error;
}
static bool can(World& w, EscrowRole role, const char * action) {
    const auto list = w.status(role).actions;
    return std::find(list.begin(), list.end(), action) != list.end();
}
struct Way { EscrowMode mode; EscrowRole opener, winner; const char * path, * again, * address; };
static const Way ways[] = {
    { EscrowMode::TwoOfTwo, B, S, "release", "release", "seller-payout" }, { EscrowMode::TwoOfTwo, S, B, "refund", "refund", "buyer-refund" },
    { EscrowMode::TwoOfThree, B, S, "release", "release", "seller-payout" }, { EscrowMode::TwoOfThree, S, B, "refund", "refund", "buyer-refund" },
    { EscrowMode::TwoOfThree, A, S, "ruling", "rule_seller", "seller-payout" }, { EscrowMode::TwoOfThree, A, B, "ruling", "rule_buyer", "buyer-refund" },
};
static void pay(World& w, const Way& way) {
    w.act(way.opener, [&](EscrowSession& s) { return way.opener == B ? s.approve_release() : way.opener == S ? s.request_refund() : s.rule_dispute(way.winner); });
    w.pump();
}
static void paid(World& w, const Way& way) {
    w.start(); w.fund();
    if(way.opener == A) { w.act(B, [](EscrowSession& s) { return s.open_dispute("x"); }); w.pump(); }
    pay(w, way);
    SAFE(w.chain.paid[way.address] > 0);
}
static void paid_once(World& w, const Way& way) {
    SAFE(w.chain.relayed.size() == 1 && !w.chain.nonce_reused());
    const uint64_t fee = json::parse(w.chain.relayed.at(0)).at("fee");
    SAFE(w.chain.paid[way.address] == amount - w.terms.arbiter_fee - fee && w.chain.paid["arbiter-fees"] == w.terms.arbiter_fee);
    w.chain.confirmed = true;
    w.settle_down();
    const std::string outcome = std::string(way.path) + (way.opener == A ? way.winner == B ? ":buyer" : ":seller" : "");
    for(auto& p : w.parties) {
        const EscrowStatus s = w.status(p->role);
        SAFE(s.phase == EscrowPhase::Settled && s.finished && s.outcome == outcome && s.actions.empty());
        SAFE(s.txids == std::vector<std::string> { "txid-" + json::parse(w.chain.relayed.at(0)).at("nonces").begin()->get<std::string>() });
    }
}
// A stale Cancel click must not change a signed transaction into a rejection.
static void set_views(World& w, unsigned buyer, unsigned seller) {
    w.at(B).wallet->visible_deposits = buyer;
    w.at(S).wallet->visible_deposits = seller;
    w.poll();
}

static void restart_both(World& w) {
    w.restart(B); w.restart(S); w.pump();
}

static void replace_unknown_payout() {
    for(const Way& way : { ways[0], ways[2] }) for(int old_arrives : { 0, 1, 2, 3 }) {
        World w(way.mode);
        w.start(); w.fund();
        auto& seller = *w.at(S).wallet;
        seller.submit_error = daemon_disconnected;
        auto persisted = [](const Party& party) {
            return json::parse(json::parse(party.disk).at("state").get<std::string>());
        };
        seller.after_sign = [&] {
            const auto saved = persisted(w.at(S));
            SAFE(!saved.at("attempt").at("inputs").empty());
            SAFE(saved.at("received").contains("release.tx@buyer"));
        };
        w.filter = [&](World::Mail& mail) {
            if(mail.message.type == "release.tx") {
                const auto saved = persisted(w.at(B));
                SAFE(!saved.at("attempt").at("inputs").empty());
                SAFE(!saved.at("attempt").at("tx").get<std::string>().empty());
            }
            return true;
        };
        w.release();
        seller.after_sign = nullptr;
        w.filter = nullptr;
        SAFE(w.chain.relayed.empty() && !can(w, S, "cancel"));
        if(old_arrives == 0) SAFE(give_up(w, B).empty());
        const auto original = seller.submissions.at(0);
        seller.submit_error = daemon_rejected;
        w.settle_down();
        restart_both(w);
        w.poll();
        SAFE(can(w, S, "cancel"));
        seller.before_lookup = [] { throw std::runtime_error("lookup failed"); };
        SAFE(give_up(w, S) == "wallet_not_available");
        seller.before_lookup = nullptr;
        w.poll();
        if(old_arrives == 1) {
            mine_it(w, original);
            SAFE(!give_up(w, S).empty());
        } else {
            if(!give_up(w, S).empty()) { SAFE(false); continue; }
            restart_both(w);
            const auto calls = seller.submissions.size();
            w.settle_down();
            SAFE(seller.submissions.size() == calls && w.chain.relayed.empty());
            seller.submit_error.clear();
            w.chain.fee *= 2;
            if(old_arrives == 2) {
                mine_it(w, original);
                w.chain.confirmed = true;
                w.poll();
            }
            if(old_arrives == 3) seller.after_sign = [&] {
                if(w.chain.relayed.empty()) mine_it(w, original);
                // The new submission sees the conflicting spend before the lookup does.
                seller.hides_payout = true;
            };
            if(old_arrives != 2) w.release();
            seller.hides_payout = false;
        }
        w.settle_down();
        SAFE(w.chain.relayed.size() == 1);
        if(w.chain.relayed.size() != 1) continue;
        SAFE((w.chain.relayed.front() == original) == (old_arrives != 0));
        if(old_arrives == 3) SAFE(seller.signatures == 2 && seller.submissions.back() != original);
        if(old_arrives == 0) SAFE(!error_of([&] { mine_it(w, original); }).empty());
        paid_once(w, way);
    }
}

static void dispute(World& w, EscrowRole role) {
    w.act(role, [](EscrowSession& s) { return s.open_dispute("Please finish the order"); });
    w.pump();
}

static void cancelled_payout_allows_ruling() {
    for(size_t i : { 2U, 3U }) for(bool old_first : { false, true }) {
        const Way& old = ways[i], &ruling = ways[i + 2];
        World w(old.mode);
        w.start(); w.fund();
        auto& winner = *w.at(old.winner).wallet;
        winner.submit_error = daemon_disconnected;
        pay(w, old);
        const auto original = winner.submissions.at(0);
        winner.submit_error = daemon_rejected;
        w.poll();
        SAFE(can(w, old.winner, "cancel") && give_up(w, old.winner).empty());
        restart_both(w);
        dispute(w, old.winner);
        if(old_first) {
            mine_it(w, original);
            w.settle_down();
            SAFE(!error_of([&] { pay(w, ruling); }).empty());
            paid_once(w, old);
        } else {
            winner.submit_error.clear();
            w.chain.fee *= 2;
            pay(w, ruling);
            SAFE(winner.signatures == 2 && w.chain.relayed.size() == 1);
            if(w.chain.relayed.empty()) continue;
            SAFE(!error_of([&] { mine_it(w, original); }).empty());
            paid_once(w, ruling);
        }
    }
}

static unsigned check_inclusion_orders(World& w, std::vector<std::string> candidates, unsigned deposits) {
    std::sort(candidates.begin(), candidates.end());
    candidates.erase(std::unique(candidates.begin(), candidates.end()), candidates.end());
    unsigned orders = 0;
    do {
        FakeChain chain;
        for(unsigned i = 0; i < deposits; ++i) chain.deposit(w.at(B).wallet->address(), amount);
        FakeMultisigWallet miner(chain, "miner");
        for(const auto& candidate : candidates) error_of([&] { miner.submit(candidate); });
        SAFE(chain.relayed.size() <= 1);
        if(chain.relayed.size() > 1) return 0;
        ++orders;
    } while(std::next_permutation(candidates.begin(), candidates.end()));
    return orders;
}

static void cancelled_payout_ruling_matrix() {
    unsigned sessions = 0, orders = 0;
    for(size_t i : { 2U, 3U }) for(unsigned deposits = 1; deposits <= 3; ++deposits) {
        const Way& old = ways[i], &ruling = ways[i + 2];
        const unsigned masks = 1U << deposits;
        const unsigned views = masks * masks;
        for(unsigned first = 0; first < views; ++first) for(unsigned second = 0; second < views; ++second) {
            World w(old.mode);
            w.start();
            for(unsigned d = 0; d < deposits; ++d) w.chain.deposit(w.at(B).wallet->address(), amount);
            set_views(w, first / masks, first % masks);
            auto& winner = *w.at(old.winner).wallet;
            winner.submit_error = daemon_disconnected;
            error_of([&] { pay(w, old); });
            if(winner.submissions.empty()) continue;
            winner.submit_error = daemon_rejected;
            w.poll();
            SAFE(give_up(w, old.winner).empty());
            const auto original = winner.submissions.front();
            w.at(A).wallet->visible_deposits = second / masks;
            winner.visible_deposits = second % masks;
            w.poll();
            if(second / masks && second % masks) {
                dispute(w, old.winner);
                w.chain.fee *= 2;
                error_of([&] { pay(w, ruling); });
                if(w.status(old.winner).needs_confirmation)
                    w.act(old.winner, [](EscrowSession& s) { return s.confirm_ruling(); });
                w.pump();
                if(deposits == 1) SAFE(winner.signatures == 2);
            }
            const auto count = check_inclusion_orders(w, winner.submissions, deposits);
            if(!count) {
                std::printf("  %s deposits=%u first=%u second=%u\n", old.path, deposits, first, second);
                return;
            }
            SAFE(winner.submissions.front() == original);
            orders += count;
            ++sessions;
        }
    }
    std::printf("  %u cancelled-payout sessions, %u inclusion orders\n", sessions, orders);
}

static void disjoint_deposits_cannot_replace() {
    for(bool cosigner_checks : { false, true }) {
        World w(EscrowMode::TwoOfTwo);
        w.start();
        const auto address = w.at(B).wallet->address();
        w.chain.deposit(address, amount); w.chain.deposit(address, amount);
        set_views(w, 1, 1);
        auto& seller = *w.at(S).wallet;
        seller.submit_error = daemon_rejected;
        w.release();
        const auto original = seller.submissions.at(0);
        SAFE(give_up(w, S).empty());
        restart_both(w);
        set_views(w, cosigner_checks ? 1 : 2, 2);
        if(cosigner_checks) w.filter = [&](World::Mail& mail) {
            if(mail.to == S && mail.message.type == "release.tx") {
                auto payload = json::parse(mail.message.payload);
                auto tx = json::parse(payload.at("tx").get<std::string>());
                tx["inputs"] = { 1 };
                payload["tx"] = tx.dump();
                mail.message.payload = payload.dump();
            }
            return true;
        };
        w.release();
        SAFE(seller.signatures == 1);
        const auto status = w.status(cosigner_checks ? S : B);
        const std::string expected = cosigner_checks ? "refused:other_deposit" : "own_payout:other_deposit";
        SAFE(std::any_of(status.alerts.begin(), status.alerts.end(), [&](const auto& a) { return a.code == expected; }));
        if(seller.signatures != 1) {
            mine_it(w, original);
            mine_it(w, seller.submissions.back());
            SAFE(w.chain.relayed.size() == 1);
            continue;
        }
        if(cosigner_checks) SAFE(give_up(w, B) == "nothing_to_cancel");
        else SAFE(give_up(w, S).empty());
        w.filter = nullptr;
        set_views(w, 3, 3);
        seller.submit_error.clear();
        w.release();
        w.settle_down();
        SAFE(w.chain.relayed.size() == 1 && w.chain.paid["buyer-refund"] == amount);
        SAFE(!error_of([&] { mine_it(w, original); }).empty());
    }
}

static void replacement_checks_every_round() {
    World w(EscrowMode::TwoOfTwo);
    w.start();
    const auto address = w.at(B).wallet->address();
    for(int i = 0; i < 3; ++i) w.chain.deposit(address, amount);
    auto& seller = *w.at(S).wallet;
    seller.submit_error = daemon_rejected;
    set_views(w, 1, 1);
    w.release();
    SAFE(give_up(w, S).empty());
    set_views(w, 3, 3);
    w.release();
    SAFE(seller.signatures == 2 && give_up(w, S).empty());
    set_views(w, 6, 6);
    w.release();
    SAFE(seller.signatures == 2);
    const auto status = w.status(B);
    SAFE(std::any_of(status.alerts.begin(), status.alerts.end(), [](const auto& a) { return a.code == "own_payout:other_deposit"; }));
}

// All two-round views; all three-round views for up to two deposits. With
// three deposits the third round sees every deposit on both sides.
static void payout_input_view_matrix() {
    unsigned sessions = 0, orders = 0;
    for(unsigned deposits = 1; deposits <= 3; ++deposits) {
        const unsigned masks = 1U << deposits, views = masks * masks;
        for(unsigned rounds : { 2U, 3U }) {
            const unsigned third = rounds == 3 && deposits <= 2 ? views : 1;
            for(unsigned sequence = 0; sequence < views * views * third; ++sequence) {
                World w(EscrowMode::TwoOfTwo);
                w.start();
                for(unsigned i = 0; i < deposits; ++i) w.chain.deposit(w.at(B).wallet->address(), amount);
                auto& seller = *w.at(S).wallet;
                seller.submit_error = daemon_rejected;
                unsigned pattern = sequence;
                for(unsigned round = 0; round < rounds; ++round) {
                    const auto view = round < 2 || third > 1 ? pattern % views : views - 1;
                    pattern /= views;
                    set_views(w, view / masks, view % masks);
                    if(view / masks) error_of([&] { w.release(); });
                    give_up(w, S);
                    give_up(w, B);
                }
                // Single-deposit liveness after both views and the fee recover.
                if(deposits == 1) {
                    seller.submit_error.clear();
                    set_views(w, 1, 1);
                    w.release();
                    SAFE(w.chain.relayed.size() == 1);
                }
                const auto count = check_inclusion_orders(w, seller.submissions, deposits);
                if(!count) {
                    std::printf("  deposits=%u rounds=%u views=%u\n", deposits, rounds, sequence);
                    return;
                }
                orders += count;
                ++sessions;
            }
        }
    }
    std::printf("  %u sessions, %u inclusion orders\n", sessions, orders);
}

#ifdef ESCROW_TEST_LEGACY
static json saved_session(const Party& party) {
    return json::parse(json::parse(party.disk).at("state").get<std::string>());
}

struct LegacyWorld : World {
    std::map<EscrowRole, std::unique_ptr<LegacyEscrowSession>> legacy;

    explicit LegacyWorld(EscrowMode mode) : World(mode) {
        for(auto& p : parties)
            legacy[p->role] = std::make_unique<LegacyEscrowSession>(terms, p->role, *p->wallet,
                [party = p.get()](const std::string& disk) { party->disk = disk; });
        filter = [this](Mail& mail) {
            post(mail.to, legacy.at(mail.to)->on_message(mail.message, at(mail.from).id));
            return false;
        };
        for(auto& p : parties) legacy_act(p->role, [](auto& s) { return s.start(); });
    }

    template<typename Action> void legacy_act(EscrowRole role, Action action) {
        post(role, action(*legacy.at(role)));
        pump();
    }

    void legacy_poll() {
        for(auto& p : parties) legacy_act(p->role, [](auto& s) { return s.poll(); });
    }

    void legacy_pay(const Way& way) {
        legacy_act(way.opener, [&](auto& s) {
            return way.opener == B ? s.approve_release() : way.opener == S ? s.request_refund() : s.rule_dispute(way.winner);
        });
    }

    void upgrade() {
        filter = nullptr;
        legacy.clear();
        for(auto& p : parties) restart(p->role);
        pump();
    }
};

static void evict_legacy_payout(LegacyWorld& w, StrictWallet& wallet) {
    w.chain.coins[wallet.address()] = { { amount, false } };
    w.chain.relayed.clear();
    w.chain.paid.clear();
    wallet.submit_error = daemon_rejected;
    w.legacy_poll();
}

static void mixed_version_cancelled_save() {
    for(size_t i : { 0U, 1U, 2U, 3U }) for(bool archived : { false, true })
        for(const std::string expect : { "resign", "old first", "unreadable" }) {
        const Way& way = ways[i];
        LegacyWorld w(way.mode);
        auto& recipient = w.at(way.winner);
        auto& wallet = *recipient.wallet;
        w.chain.deposit(wallet.address(), amount);
        w.legacy_poll();
        if(!archived) wallet.submit_error = daemon_rejected;
        w.legacy_pay(way);
        const auto original = wallet.submissions.at(0);
        if(archived) evict_legacy_payout(w, wallet);
        w.legacy_act(way.winner, [](auto& s) { return s.cancel_attempt(); });
        const auto saved = saved_session(recipient);
        SAFE(!saved.contains("relay_checkpoint"));
        SAFE(saved.at("attempt").at("step") == 7);
        if(archived) SAFE(saved.at("kept").size() == 1 && saved.at("kept").at(0).size() == 6);
        else SAFE(saved.at("kept").empty() && saved.at("attempt").at("signed_tx") == original);
        wallet.unreadable = expect == "unreadable";
        const auto submissions = wallet.submissions.size();
        w.upgrade();
        restart_both(w);
        w.settle_down();
        SAFE(wallet.submissions.size() == submissions);
        if(expect == "old first") {
            mine_it(w, original);
        } else {
            wallet.submit_error.clear();
            w.chain.fee *= 2;
            pay(w, way);
            w.settle_down();
            SAFE(wallet.signatures == (expect == "resign" ? 2 : 1));
            if(expect == "unreadable") {
                SAFE(w.chain.relayed.empty() && wallet.submissions.size() == submissions);
                mine_it(w, original);
            } else {
                SAFE(w.chain.relayed.size() == 1);
                if(w.chain.relayed.empty()) continue;
                SAFE(!error_of([&] { mine_it(w, original); }).empty());
            }
        }
        paid_once(w, way);
    }
}

static void mixed_version_previous_round() {
    for(bool signed_first : { false, true }) {
        LegacyWorld w(EscrowMode::TwoOfTwo);
        auto& seller = *w.at(S).wallet;
        w.chain.deposit(seller.address(), amount);
        w.legacy_poll();
        seller.submit_error = daemon_rejected;
        const auto deliver = w.filter;
        if(!signed_first) w.filter = [&](World::Mail& mail) {
            return mail.message.type == "release.info" ? false : deliver(mail);
        };
        w.legacy_pay(ways[0]);
        w.legacy_act(signed_first ? S : B, [](auto& s) { return s.cancel_attempt(); });
        w.filter = deliver;
        w.legacy_pay(ways[0]);
        for(EscrowRole role : { B, S }) {
            const auto saved = saved_session(w.at(role));
            SAFE(saved.at("attempt").at("round") == 2 && saved.at("kept").empty());
        }
        SAFE(seller.signatures == (signed_first ? 2 : 1));
        w.upgrade();
        w.poll();
        SAFE(!can(w, S, "cancel"));
        SAFE(says(w.status(S), "earlier version") && !says(w.status(S), "retry the same transaction"));
        mine_it(w, seller.submissions.back());
        paid_once(w, ways[0]);
    }
}

static void mixed_version_unconfirmed_ruling() {
    for(size_t i : { 4U, 5U }) for(bool upgrade : { false, true }) {
        const Way& way = ways[i];
        LegacyWorld w(way.mode);
        auto& winner = *w.at(way.winner).wallet;
        w.chain.deposit(winner.address(), amount);
        w.legacy_poll();
        w.legacy_act(B, [](auto& s) { return s.open_dispute("Finish the order"); });
        w.legacy_pay(way);
        SAFE(w.chain.relayed.size() == 1 && !w.chain.confirmed);
        const auto original = winner.submissions.at(0);
        evict_legacy_payout(w, winner);
        if(!upgrade) {
            w.legacy_act(way.winner, [](auto& s) { return s.cancel_attempt(); });
            w.chain.fee *= 2;
            winner.submit_error.clear();
            w.legacy_pay(way);
            SAFE(winner.signatures == 2 && w.chain.relayed.size() == 1);
            SAFE(!error_of([&] { mine_it(w, original); }).empty());
        } else {
            w.upgrade();
            w.poll();
            SAFE(!can(w, way.winner, "cancel") && !give_up(w, way.winner).empty());
            winner.submit_error.clear();
            w.settle_down();
            SAFE(winner.signatures == 1 && w.chain.relayed == std::vector<std::string>{ original });
            paid_once(w, way);
        }
    }
}

static void mixed_version_payout() {
    for(const auto old_role : { B, S }) for(bool disjoint : { false, true }) {
        World w(EscrowMode::TwoOfTwo);
        std::string saved;
        auto legacy = std::make_unique<LegacyEscrowSession>(w.terms, old_role, *w.at(old_role).wallet,
            [&](const std::string& text) { saved = text; });
        w.filter = [&](World::Mail& mail) {
            if(mail.to != old_role) return true;
            w.post(old_role, legacy->on_message(mail.message, w.at(mail.from).id));
            return false;
        };
        const auto other = old_role == S ? B : S;
        const auto act = [&](EscrowRole role, auto action) {
            if(role == old_role) w.post(role, action(*legacy));
            else w.act(role, action);
            w.pump();
        };
        const auto cancel = [](auto& session) { return session.cancel_attempt(); };
        const auto release = [](auto& session) { return session.approve_release(); };
        const auto sync = [&] {
            for(int i = 0; i < 3; ++i) {
                w.poll();
                act(old_role, [](auto& session) { return session.poll(); });
            }
        };
        act(old_role, [](auto& session) { return session.start(); });
        act(other, [](auto& session) { return session.start(); });
        auto& seller = *w.at(S).wallet;
        w.chain.deposit(seller.address(), amount);
        if(disjoint) w.chain.deposit(seller.address(), amount);
        w.at(B).wallet->visible_deposits = seller.visible_deposits = 1;
        sync();
        seller.submit_error = daemon_disconnected;
        act(B, release);
        const auto original = seller.submissions.at(0);
        seller.submit_error = daemon_rejected;
        sync();
        act(S, cancel);
        const auto buyer_cancel = error_of([&] { act(B, cancel); });
        SAFE(buyer_cancel.empty() || buyer_cancel == "nothing_to_cancel");

        w.at(old_role).wallet->reload();
        legacy = LegacyEscrowSession::restore(saved, w.terms, old_role, *w.at(old_role).wallet,
            [&](const std::string& text) { saved = text; });
        act(old_role, [](auto& session) { return session.resend(); });
        w.restart(other);
        if(disjoint) {
            w.at(B).wallet->visible_deposits = seller.visible_deposits = 2;
            sync();
            act(B, release);
            SAFE(seller.signatures == 1);
            error_of([&] { act(S, cancel); });
            error_of([&] { act(B, cancel); });
            w.at(B).wallet->visible_deposits = seller.visible_deposits = 3;
        }
        seller.submit_error.clear();
        w.chain.fee *= 2;
        sync();
        act(B, release);
        sync();
        SAFE(w.chain.relayed.size() == 1 && seller.signatures == 2);
        SAFE(!error_of([&] { mine_it(w, original); }).empty());
        w.chain.confirmed = true;
        sync();
        SAFE(w.status(other).outcome == "release" && legacy->status().outcome == "release");
        SAFE(w.status(other).txids == legacy->status().txids && !legacy->status().txids.empty());
    }
}
#endif

static void cancel_after_lost_submit_reply() {
    for(bool accepted : { true, false }) for(bool balance_out : { false, true }) {
        World w(EscrowMode::TwoOfTwo);
        w.start(); w.fund();
        auto& seller = *w.at(S).wallet;
        if(accepted) seller.after_submit = [&] {
            w.chain.online = false;
            throw std::runtime_error("reply lost");
        };
        else seller.after_sign = [&] { seller.no_reply = true; w.chain.online = false; };
        w.release();
        SAFE(w.chain.relayed.size() == (accepted ? 1 : 0));
        SAFE(seller.signatures == 1 && !seller.submissions.empty());
        w.chain.balance_unavailable = balance_out;
        w.poll();
        const auto blocked = [&] {
            const auto status = w.status(S);
            SAFE(status.phase == EscrowPhase::Broadcasting && !status.finished);
            SAFE(!status.may_ship && status.hint.empty() && says(status, "Do not ship"));
            SAFE(!says(status, "not been paid") && !says(status, "not accepted"));
            SAFE(!can(w, S, "cancel") && !can(w, S, "refund"));
            SAFE(!give_up(w, S).empty());
            for(const auto& alert : w.status(B).alerts) SAFE(alert.code != "rejected:cancelled");
            SAFE(!can(w, B, "release"));
            if(w.status(S).phase == EscrowPhase::Broadcasting) SAFE(!error_of([&] { w.refund(); }).empty());
        };
        blocked();
        w.restart(S); w.restart(B); w.pump();
        blocked();
        w.chain.online = true;
        w.chain.balance_unavailable = false;
        seller.after_submit = nullptr;
        if(!accepted) {
            // A reachable node sees the deposit but not the transaction.
            seller.no_reply = true;
            w.poll();
            blocked();
            seller.no_reply = false;
        }
        w.settle_down();
        SAFE(!w.status(S).may_ship && w.status(S).hint.empty());
        SAFE(w.chain.relayed.size() == 1);
        if(w.chain.relayed.size() == 1) {
            if(accepted) {
                // Even a pool observation can disappear before confirmation.
                seller.submit_error = daemon_disconnected;
                const auto original = lose_the_payout(w);
                SAFE(!can(w, S, "cancel") && !give_up(w, S).empty());
                SAFE(!w.status(S).may_ship && says(w.status(S), "Do not ship"));
                SAFE(!says(w.status(S), "sign a new one"));
                mine_it(w, original);
                w.settle_down();
            }
            paid_once(w, ways[0]);
            w.restart(B); w.restart(S); w.pump();
            SAFE(w.status(B).finished && w.status(S).finished);
            SAFE(w.status(B).txids == w.status(S).txids && !w.status(S).txids.empty());
        }
        SAFE(seller.signatures == 1 && seller.submissions.size() >= 2);
        for(const auto& tx : seller.submissions) SAFE(tx == seller.submissions.front());
    }
}

static void buyer_cancel_does_not_revoke_a_release() {
    World w(EscrowMode::TwoOfTwo);
    w.start(); w.fund();
    auto& seller = *w.at(S).wallet;
    seller.after_submit = [&] {
        w.chain.online = false;
        w.chain.balance_unavailable = true;
        throw std::runtime_error("reply lost");
    };
    w.release();
    SAFE(w.chain.relayed.size() == 1);
    SAFE(can(w, B, "cancel") && !can(w, S, "cancel"));
    SAFE(says(w.status(B), "The seller can complete it at any time."));
    SAFE(give_up(w, B).empty());
    SAFE(says(w.status(B), "The seller can complete it at any time."));
    seller.after_submit = {};
    w.chain.online = true;
    w.chain.balance_unavailable = false;
    w.settle_down();
    SAFE(seller.signatures == 1 && seller.submissions.size() == 1);
    paid_once(w, ways[0]);
}

// A node can answer Missing while another still has the transaction.
// Neither Cancel nor a ruling may replace it, even when the deposit looks intact.
static void cancel_after_missing_lookup() {
    for(bool mined : { false, true }) {
        World w(EscrowMode::TwoOfThree);
        w.start(); w.fund();
        auto& seller = *w.at(S).wallet;
        seller.no_reply = true;
        w.release();
        SAFE(seller.signatures == 1 && seller.submissions.size() == 1);
        SAFE(!can(w, S, "cancel") && !give_up(w, S).empty());
        w.act(B, [](EscrowSession& s) { return s.open_dispute("waiting"); }); w.pump();
        w.act(A, [](EscrowSession& s) { return s.rule_dispute(S); }); w.pump();
        SAFE(!w.status(S).may_ship && w.status(S).hint.empty());
        if(mined) mine_it(w, seller.submissions.front());
        seller.no_reply = false;
        w.settle_down();
        SAFE(seller.signatures == 1);
        for(const auto& tx : seller.submissions) SAFE(tx == seller.submissions.front());
        SAFE(w.chain.relayed.size() == 1);
        if(!w.chain.relayed.empty()) paid_once(w, ways[2]);
    }
}

// tx_rejected::reason() is not included in what(). Exercise the wallet mapper
// and the session together, including the retry at a newly negotiated fee.
static void cancel_after_real_daemon_rejection() {
    World w(EscrowMode::TwoOfTwo);
    w.start(); w.fund();
    auto& seller = *w.at(S).wallet;
    seller.submit_error = daemon_rejected;
    w.release();
    const auto saved = json::parse(json::parse(w.at(S).disk).at("state").get<std::string>());
    SAFE(!saved.at("attempt").at("relay_unknown").get<bool>());
    SAFE(can(w, S, "cancel") && !w.status(S).may_ship);
    SAFE(give_up(w, S).empty());
    if(!can(w, B, "release")) { SAFE(false && "buyer must be able to offer a new fee"); return; }
    seller.submit_error.clear();
    w.chain.fee *= 2;
    w.chain.min_fee = w.chain.fee;
    w.release();
    w.settle_down();
    paid_once(w, ways[0]);
    SAFE(seller.signatures == 2 && !w.chain.nonce_reused());
}

static void rejection_when_payout_is_already_visible() {
    // The excerpt does not specify all duplicate responses. If this node
    // refuses a duplicate, the lookup must still recover the same payout.
    for(const bool mined : { false, true }) {
        World w(EscrowMode::TwoOfTwo);
        w.start(); w.fund();
        auto& seller = *w.at(S).wallet;
        seller.submit_error = daemon_rejected;
        w.release();
        const std::string signed_tx = seller.submissions.at(0);
        mine_it(w, signed_tx);
        w.chain.confirmed = mined;
        SAFE(!give_up(w, S).empty()); // a Cancel click from the old screen
        w.settle_down(); // submit still gets the rejection, but the lookup sees it
        SAFE(!can(w, S, "cancel") && seller.signatures == 1);
        SAFE(w.status(S).finished == mined);
        for(const auto& submitted : seller.submissions) SAFE(submitted == signed_tx);
        paid_once(w, ways[0]);
    }
}

static void restart_offline_after_rejected_payout_is_seen() {
    World w(EscrowMode::TwoOfTwo);
    w.start(); w.fund();
    auto& seller = *w.at(S).wallet;
    seller.submit_error = daemon_rejected;
    seller.before_lookup = [&] {
        if(w.chain.relayed.empty()) mine_it(w, seller.submissions.at(0));
    };
    w.release();
    seller.before_lookup = {};
    SAFE(w.status(S).phase == EscrowPhase::Settled && !w.status(S).finished);
    SAFE(w.status(S).balance == amount);

    w.chain.online = false;
    w.restart(S);
    for(const bool polled : { false, true }) {
        if(polled) w.poll();
        const auto status = w.status(S);
        SAFE(status.phase == EscrowPhase::Settled && says(status, "Waiting for 10 confirmations"));
        SAFE(!says(status, "rejected") && !status.may_ship);
        SAFE(!can(w, S, "cancel"));
        SAFE(give_up(w, S) == "nothing_to_cancel");
    }

    w.chain.online = true;
    w.chain.coins[seller.address()] = { { amount, false } };
    w.chain.relayed.clear();
    w.chain.paid.clear();
    w.poll();
    SAFE(w.status(S).phase == EscrowPhase::Broadcasting && says(w.status(S), "rejected"));
    SAFE(can(w, S, "cancel") && give_up(w, S).empty());
    SAFE(seller.submissions.size() == 1);
}

static void visible_payout_clears_balance_error() {
    for(const bool kept : { false, true }) {
        World w(EscrowMode::TwoOfTwo);
        w.start(); w.fund();
        auto& seller = *w.at(S).wallet;
        seller.submit_error = daemon_rejected;
        w.release();
        const std::string signed_tx = seller.submissions.at(0);
        if(kept) {
            SAFE(give_up(w, S).empty());
            w.chain.confirmed = true; // the cancelled payout comes back already final
        } else {
            mine_it(w, signed_tx);
            w.poll();
            seller.hides_payout = true;
        }
        w.chain.balance_unavailable = true;
        w.poll();
        SAFE(w.status(S).last_error == "unlocked_balance" && !w.status(S).may_ship);
        w.restart(S); // exercise an error already saved to disk

        if(kept) mine_it(w, signed_tx);
        seller.hides_payout = false;
        w.poll();
        SAFE(w.status(S).last_error.empty());
        SAFE(w.status(S).finished == kept && w.status(S).may_ship == kept);
        w.chain.confirmed = true;
        w.poll();
        w.restart(S);
        SAFE(w.status(S).finished && w.status(S).last_error.empty() && w.status(S).may_ship);
        SAFE(seller.submissions.size() == 1);
    }
}

static void failed_action_does_not_dirty_balance() {
    World w(EscrowMode::TwoOfTwo);
    w.start(); w.fund();
    auto& buyer = w.at(B);
    w.chain.balance_unavailable = true;
    const auto buyer_writes = buyer.writes;
    SAFE(error_of([&] { w.release(); }) == "wallet_not_available");
    SAFE(buyer.session->serialize() == buyer.disk && buyer.writes == buyer_writes);
    SAFE(buyer.session->status().last_error.empty() && !can(w, B, "release"));

    w.chain.balance_unavailable = false;
    auto& seller = w.at(S);
    seller.wallet->submit_error = daemon_rejected;
    w.release();
    const std::string signed_tx = seller.wallet->submissions.at(0);
    mine_it(w, signed_tx);
    w.poll();
    seller.wallet->hides_payout = true;
    seller.wallet->visible_balance = amount;
    w.poll();
    SAFE(can(w, S, "cancel"));
    seller.wallet->visible_balance.reset();

    w.chain.balance_unavailable = true;
    const auto seller_writes = seller.writes;
    SAFE(give_up(w, S) == "wallet_not_available");
    SAFE(seller.session->serialize() == seller.disk && seller.writes == seller_writes);
    SAFE(w.status(S).last_error.empty() && w.status(S).outcome == "release");
    seller.wallet->hides_payout = false;
    w.poll();
    SAFE(w.status(S).last_error.empty() && seller.writes == seller_writes);
    SAFE(w.status(S).phase == EscrowPhase::Settled && !can(w, S, "cancel"));
}

static void rejection_after_a_conflicting_spend() {
    World w(EscrowMode::TwoOfTwo);
    w.start(); w.fund();
    auto& seller = *w.at(S).wallet;
    const std::string refund = w.at(B).wallet->sign(keep_refund(w)).hex;
    seller.after_sign = [&] { mine_it(w, refund); };
    w.release();
    w.chain.confirmed = true;
    w.settle_down();
    SAFE(!can(w, S, "cancel") && !give_up(w, S).empty());
    SAFE(!w.status(S).may_ship && seller.signatures == 1);
    SAFE(w.chain.relayed == std::vector<std::string>{ refund });
    SAFE(w.chain.paid["seller-payout"] == 0 && w.chain.paid["buyer-refund"] == amount - w.chain.fee);
    for(const auto& submitted : seller.submissions) SAFE(submitted == seller.submissions.front());
}

static void rejection_then_old_payout_arrives_during_replacement() {
    World w(EscrowMode::TwoOfTwo);
    w.start(); w.fund();
    auto& seller = *w.at(S).wallet;
    seller.submit_error = daemon_rejected;
    w.release();
    const std::string signed_tx = seller.submissions.at(0);
    SAFE(give_up(w, S).empty());
    SAFE(can(w, B, "release"));
    bool old_arrived = false;
    w.filter = [&](World::Mail& mail) {
        if(mail.to == S && mail.message.type == "release.tx" && mail.message.round > 1 && !old_arrived) {
            old_arrived = true;
            mine_it(w, signed_tx); // another node takes the old transaction while the proposal is in flight
        }
        return true;
    };
    w.release();
    w.settle_down();
    SAFE(old_arrived && seller.signatures == 1);
    SAFE(w.chain.relayed == std::vector<std::string>{ signed_tx });
    for(const auto& submitted : seller.submissions) SAFE(submitted == signed_tx);
    paid_once(w, ways[0]);
}

static void rejection_survives_disconnect_and_node_change() {
    World w(EscrowMode::TwoOfTwo);
    w.start(); w.fund();
    auto& seller = *w.at(S).wallet;
    seller.submit_error = daemon_rejected;
    w.release();
    SAFE(can(w, S, "cancel") && w.status(S).last_error.empty());
    seller.submit_error = "Failed to submit multisig tx: daemon is busy";
    w.chain.online = false;
    w.poll();
    SAFE(can(w, S, "cancel") && seller.submissions.size() == 1);
    SAFE(give_up(w, S) == "wallet_not_available");
    w.restart(S);
    w.poll();
    SAFE(can(w, S, "cancel") && seller.submissions.size() == 1);
    SAFE(w.status(S).outcome.empty() && says(w.status(S), "rejected"));
    w.chain.online = true;
    seller.submit_error.clear();
    w.poll();
    SAFE(can(w, S, "cancel") && seller.submissions.size() == 1 && w.chain.relayed.empty());
    SAFE(give_up(w, S).empty() && can(w, B, "release"));
}

static void cancelled_dropped_payout_is_only_watched() {
    World w(EscrowMode::TwoOfTwo);
    w.start(); w.fund(); w.release();
    auto& seller = *w.at(S).wallet;
    const std::string signed_tx = seller.submissions.at(0);
    w.chain.coins[w.at(B).wallet->address()] = { { amount, false } };
    w.chain.relayed.clear();
    w.chain.paid.clear();
    seller.submit_error = daemon_rejected;
    w.poll();
    SAFE(can(w, S, "cancel") && give_up(w, S).empty());
    const size_t calls = seller.submissions.size();
    seller.submit_error.clear();
    w.restart(S);
    w.settle_down();
    SAFE(seller.submissions.size() == calls && w.chain.relayed.empty());
    if(w.chain.relayed.empty()) mine_it(w, signed_tx);
    w.chain.confirmed = true;
    w.poll();
    SAFE(w.status(S).finished && seller.submissions.size() == calls && seller.signatures == 1);
    paid_once(w, ways[0]);
}

static void higher_fee_can_use_the_same_large_deposit() {
    World w(EscrowMode::TwoOfTwo);
    w.start(); w.fund(amount * 16 / 10); w.fund(amount);
    auto& seller = *w.at(S).wallet;
    seller.submit_error = daemon_rejected;
    w.act(B, [](EscrowSession& s) { return s.approve_release(true); });
    w.pump();
    SAFE(seller.signatures == 1 && give_up(w, S).empty());
    seller.submit_error.clear();
    w.chain.fee *= 2;
    w.act(B, [](EscrowSession& s) { return s.approve_release(true); });
    w.settle_down();
    SAFE(seller.signatures == 2 && w.chain.relayed.size() == 1);
}

static void switching_nodes_exposes_the_original_payout() {
    World w(EscrowMode::TwoOfTwo);
    w.start(); w.fund();
    auto& seller = *w.at(S).wallet;
    seller.hides_payout = true;
    seller.visible_balance = amount;
    seller.submit_error = daemon_rejected;
    w.release();
    const std::string signed_tx = seller.submissions.at(0);
    mine_it(w, signed_tx);
    w.poll();
    SAFE(can(w, S, "cancel")); // this view cannot establish global absence
    seller.hides_payout = false;
    seller.visible_balance.reset();
    SAFE(!give_up(w, S).empty()); // the new node sees the transaction
    w.settle_down();
    SAFE(seller.signatures == 1 && w.chain.relayed == std::vector<std::string>{ signed_tx });
    paid_once(w, ways[0]);
}

static void ambiguous_retries_stay_locked() {
    World w(EscrowMode::TwoOfTwo);
    w.start(); w.fund();
    auto& seller = *w.at(S).wallet;
    seller.submit_error = daemon_disconnected;
    w.release();
    const std::string signed_tx = seller.submissions.at(0);
    for(const char* error : { daemon_disconnected, "daemon is busy", "request timed out" }) {
        seller.submit_error = error;
        w.now += 24 * 3600;
        w.restart(S);
        w.settle_down();
        SAFE(w.status(S).balance == amount && w.chain.relayed.empty());
        SAFE(!can(w, S, "cancel") && !give_up(w, S).empty());
        SAFE(!w.status(S).may_ship && !can(w, B, "release"));
        SAFE(says(w.status(S), "retry the same transaction"));
    }
    seller.submit_error.clear();
    w.settle_down();
    SAFE(seller.signatures == 1 && seller.submissions.size() > 3);
    for(const auto& submitted : seller.submissions) SAFE(submitted == signed_tx);
    paid_once(w, ways[0]);
}

static void offline_polls_do_not_submit_or_rewrite() {
    World w(EscrowMode::TwoOfTwo);
    w.start(); w.fund();
    auto& party = w.at(S);
    auto& seller = *party.wallet;
    seller.after_sign = [&] { w.chain.online = false; w.chain.balance_unavailable = true; };
    w.release();
    const auto calls = seller.submissions.size();
    SAFE(seller.signatures == 1 && w.chain.relayed.empty());
    w.poll(); // record the connection error once
    const auto writes = party.writes;
    w.poll();
    SAFE(seller.submissions.size() == calls && party.writes == writes);
    w.chain.online = true;
    w.chain.balance_unavailable = false;
    w.poll();
    paid_once(w, ways[0]);
}

static void unchanged_uncertain_retry_does_not_rewrite() {
    World w(EscrowMode::TwoOfTwo);
    w.start(); w.fund();
    auto& party = w.at(S);
    party.wallet->submit_error = daemon_disconnected;
    w.release();
    const auto writes = party.writes;
    const auto calls = party.wallet->submissions.size();
    party.wallet->submit_error = daemon_rejected;
    w.poll();
    SAFE(party.wallet->submissions.size() == calls + 1 && party.writes > writes);
    const auto checkpoint = party.writes;
    w.poll();
    SAFE(party.wallet->submissions.size() == calls + 2 && party.writes == checkpoint);
    SAFE(can(w, S, "cancel"));
}

static void rejected_payout_shows_settled_ruling() {
    World w(EscrowMode::TwoOfThree);
    w.start(); w.fund();
    w.at(S).wallet->submit_error = daemon_rejected;
    w.release();
    SAFE(can(w, S, "cancel"));
    w.filter = [](World::Mail& mail) {
        return mail.to != S || (mail.message.type != "dispute.open" && mail.message.type != "ruling.open");
    };
    w.act(B, [](EscrowSession& s) { return s.open_dispute("return the deposit"); }); w.pump();
    w.act(A, [](EscrowSession& s) { return s.rule_dispute(B); }); w.pump();
    w.poll();
    SAFE(w.chain.paid["buyer-refund"] > 0);
    SAFE(w.status(S).phase == EscrowPhase::Settled && w.status(S).outcome == "ruling:buyer");
}

static void seller_warned_about_kept_uncertain_payout() {
    World w(EscrowMode::TwoOfTwo);
    w.start(); w.fund();
    auto& seller = w.at(S);
    const auto before = json::parse(seller.disk);
    const auto idle = json::parse(before.at("state").get<std::string>());
    seller.wallet->submit_error = daemon_disconnected;
    w.release();
    auto record = json::parse(seller.disk);
    auto saved = json::parse(record.at("state").get<std::string>());
    const auto a = saved.at("attempt");
    // Restore the card with an older uncertain payout and no active attempt.
    saved["kept"].push_back({a.at("path"), a.at("round"), a.at("winner"), a.at("total"),
                            a.at("txids"), a.at("signed_tx"), false, true});
    saved["attempt"] = idle.at("attempt");
    const auto body = saved.dump();
    record["digest"] = crypto::sha256(body);
    record["state"] = body;
    seller.disk = record.dump();
    w.restart(S);
    SAFE(says(w.status(S), "retry the same transaction") && says(w.status(S), "Do not ship"));
}

static void restart_offline_after_relay() {
    World w(EscrowMode::TwoOfTwo);
    w.start(); w.fund();
    w.release();
    SAFE(w.chain.relayed.size() == 1);
    w.chain.online = false;
    w.restart(S);
    SAFE(says(w.status(S), "Waiting for 10 confirmations"));
    w.poll();
    SAFE(says(w.status(S), "Waiting for 10 confirmations") && says(w.status(S), "Do not ship"));
    SAFE(!w.status(S).may_ship);
}

static void uncertain_payout_seen_then_dropped() {
    World w(EscrowMode::TwoOfTwo);
    w.start(); w.fund();
    auto& seller = *w.at(S).wallet;
    seller.submit_error = daemon_disconnected;
    w.release();
    const auto original = seller.submissions.front();
    mine_it(w, original);
    seller.submit_error = daemon_rejected;
    w.poll();
    SAFE(w.status(S).phase == EscrowPhase::Settled && seller.submissions.size() == 1);
    w.chain.online = false;
    w.restart(S);
    w.poll();
    SAFE(says(w.status(S), "Waiting for 10 confirmations") && !can(w, S, "cancel"));
    w.chain.online = true;
    w.chain.coins[w.at(B).wallet->address()] = { { amount, false } };
    w.chain.relayed.clear();
    w.chain.paid.clear();
    w.settle_down();
    SAFE(can(w, S, "cancel") && seller.submissions.size() > 1);
    for(const auto& submitted : seller.submissions) SAFE(submitted == original);
    seller.submit_error.clear();
    w.poll();
    paid_once(w, ways[0]);
}

static void the_first_cancelled_payout_is_still_watched() {
    World w(EscrowMode::TwoOfTwo);
    w.start(); w.fund();
    auto& seller = *w.at(S).wallet;
    seller.submit_error = daemon_rejected;
    for(int round = 0; round < 10; ++round) {
        w.release();
        SAFE(can(w, S, "cancel") && give_up(w, S).empty());
    }
    SAFE(seller.signatures == 10 && seller.submissions.size() == 10);
    const auto first = seller.submissions.front();
    w.restart(S);
    mine_it(w, first);
    w.chain.confirmed = true;
    w.poll();
    SAFE(w.status(S).finished && seller.submissions.size() == 10);
    paid_once(w, ways[0]);
}

static void definitely_not_sent_then_rejected() {
    World w(EscrowMode::TwoOfTwo);
    w.start(); w.fund();
    auto& seller = *w.at(S).wallet;
    seller.after_sign = [&] { w.chain.online = false; }; // the preflight check fails
    w.release();
    SAFE(!can(w, S, "cancel") && w.chain.relayed.empty());
    w.restart(S);
    w.chain.online = true;
    seller.submit_error = daemon_rejected;
    w.poll();
    SAFE(can(w, S, "cancel") && give_up(w, S).empty());
    SAFE(seller.signatures == 1 && w.chain.relayed.empty() && can(w, B, "release"));
}

static void rejection_is_saved_before_the_lookup() {
    World w(EscrowMode::TwoOfTwo);
    w.start(); w.fund();
    auto& seller = *w.at(S).wallet;
    seller.submit_error = daemon_rejected;
    bool cut = false;
    seller.before_lookup = [&] {
        if(!cut && !seller.submissions.empty()) { cut = true; throw Crash(); }
    };
    w.release();
    w.poll();
    SAFE(cut && seller.submissions.size() == 1 && can(w, S, "cancel"));
}

static void restart_after_a_definite_rejection() {
    World w(EscrowMode::TwoOfTwo);
    w.start(); w.fund();
    auto& seller = *w.at(S).wallet;
    seller.submit_error = daemon_rejected;
    w.release();
    const std::string signed_tx = seller.submissions.at(0);
    w.restart(S);
    w.poll();
    SAFE(seller.submissions.size() == 1);
    SAFE(can(w, S, "cancel") && give_up(w, S).empty());
    const size_t attempts = seller.submissions.size();
    w.restart(S);
    seller.submit_error.clear();
    w.settle_down();
    SAFE(seller.submissions.size() == attempts && w.chain.relayed.empty());
    SAFE(can(w, B, "release"));
    w.chain.fee *= 2;
    w.release();
    w.settle_down();
    SAFE(seller.signatures == 2 && w.chain.relayed.size() == 1 && w.chain.relayed.at(0) != signed_tx);
    for(size_t i = 0; i < attempts; ++i) SAFE(seller.submissions.at(i) == signed_tx);
    paid_once(w, ways[0]);
}

static void edit_saved_session(Party& party, const std::function<void(json&)>& edit) {
    auto record = json::parse(party.disk);
    auto saved = json::parse(record.at("state").get<std::string>());
    edit(saved);
    const auto text = saved.dump();
    record["state"] = text;
    record["digest"] = crypto::sha256(text);
    party.disk = record.dump();
}

// The first payout comes back after we settled on the second, whose first submission got no answer. Then both are gone.
static void both_payouts_disappear() {
    for(bool accepted : { false, true }) {
        World w(EscrowMode::TwoOfTwo);
        w.start(); w.fund();
        auto& seller = *w.at(S).wallet;
        const auto evict = [&] {
            for(auto& coin : w.chain.coins[seller.address()]) coin.spent = false;
            w.chain.relayed.clear();
            w.chain.paid.clear();
        };
        seller.submit_error = daemon_rejected;
        w.release();
        SAFE(give_up(w, S).empty());
        const auto first = seller.submissions.back();
        seller.submit_error = daemon_disconnected;
        w.release();
        const auto second = seller.submissions.back();
        SAFE(second != first);
        seller.submit_error.clear();
        w.poll();
        SAFE(w.status(S).outcome == "release" && w.status(B).outcome == "release");
        evict();
        mine_it(w, first);
        seller.submit_error = daemon_rejected;
        w.poll();
        evict();
        if(accepted) seller.submit_error.clear();
        w.poll();
        w.restart(S);
        w.poll();
        if(!accepted) {
            SAFE(can(w, S, "cancel") && give_up(w, S).empty());
            seller.submit_error.clear();
            w.release();
            SAFE(seller.signatures == 3);
        }
        SAFE(w.chain.relayed.size() == 1);
        if(w.chain.relayed.empty()) continue;
        if(accepted) SAFE(w.chain.relayed.front() == second);
        SAFE(!error_of([&] { mine_it(w, first); }).empty());
        paid_once(w, ways[0]);
    }
}

// Without a current balance a refusal may also mean that the money is already gone
static void kept_payout_needs_a_current_balance() {
    World w(EscrowMode::TwoOfTwo);
    w.start(); w.fund();
    keep_refund(w);
    auto& seller = *w.at(S).wallet;
    seller.submit_error = daemon_disconnected;
    w.release();
    w.post(B, { w.forge(B, "refund.done", 1, R"({"txids":["refund-id"]})") });
    w.pump();
    w.post(B, { w.forge(B, "refund.revised", 1, R"({"round":1,"txids":[]})") });
    w.pump();
    seller.submit_error = daemon_rejected;
    w.chain.balance_unavailable = true;
    w.act(S, [](EscrowSession& s) { return s.poll(); });
    w.chain.balance_unavailable = false;
    w.pump();
    SAFE(!can(w, B, "release"));
    w.poll();
    SAFE(can(w, B, "release"));
    seller.submit_error.clear();
    w.release();
    SAFE(seller.signatures == 2 && w.chain.relayed.size() == 1);
    if(!w.chain.relayed.empty()) paid_once(w, ways[0]);
}

static void rejected_kept_payout_is_only_watched() {
    for(bool complete : { false, true }) {
        World w(EscrowMode::TwoOfTwo);
        w.start(); w.fund();
        keep_refund(w);
        auto& seller = *w.at(S).wallet;
        seller.submit_error = daemon_disconnected;
        w.release();
        const auto original = seller.submissions.at(0);
        w.post(B, { w.forge(B, "refund.done", 1, R"({"txids":["refund-id"]})") });
        w.pump();
        SAFE(w.status(S).outcome == "refund");
        w.post(B, { w.forge(B, "refund.revised", 1, R"({"round":1,"txids":[]})") });
        w.pump();
        SAFE(w.status(S).outcome.empty() && !can(w, S, "cancel"));
        if(!complete) {
            edit_saved_session(w.at(S), [](json& saved) { saved["missing_payouts"] = true; });
            w.restart(S);
        }
        bool revised = false;
        w.filter = [&](const World::Mail& mail) {
            if(mail.from == S && mail.message.type == "release.revised")
                revised = json::parse(mail.message.payload).at("txids").empty();
            return true;
        };
        seller.submit_error = daemon_rejected;
        w.poll();
        SAFE(revised == complete);
        const auto calls = seller.submissions.size();
        w.restart(S);
        w.settle_down();
        SAFE((seller.submissions.size() == calls) == complete);
        if(complete) {
            SAFE(can(w, B, "release"));
            seller.submit_error.clear();
            w.chain.fee *= 2;
            w.release();
            SAFE(seller.signatures == 2 && w.chain.relayed.size() == 1);
            if(w.chain.relayed.empty()) continue;
            SAFE(!error_of([&] { mine_it(w, original); }).empty());
        } else {
            mine_it(w, original);
        }
        paid_once(w, ways[0]);
    }
}

static void strip_payout_inputs(json& saved) {
    for(const char* key : { "payout_inputs", "legacy_payouts", "missing_payouts" }) saved.erase(key);
    for(const char* key : { "inputs", "relay_rejected" }) saved.at("attempt").erase(key);
}

static void legacy_without_payout_inputs() {
    for(bool readable : { false, true }) {
        World w(EscrowMode::TwoOfTwo);
        w.start(); w.fund();
        auto& seller = *w.at(S).wallet;
        seller.submit_error = daemon_disconnected;
        w.release();
        for(EscrowRole role : { B, S }) edit_saved_session(w.at(role), strip_payout_inputs);
        seller.unreadable = !readable;
        restart_both(w);
        seller.submit_error = daemon_rejected;
        w.poll();
        SAFE(can(w, S, "cancel") == readable);
        if(readable) {
            SAFE(give_up(w, S).empty());
            restart_both(w);
            seller.submit_error.clear();
            w.chain.fee *= 2;
            w.release();
            SAFE(seller.signatures == 2);
        } else {
            SAFE(!give_up(w, S).empty());
            seller.submit_error.clear();
            w.settle_down();
            SAFE(seller.signatures == 1);
        }
        if(w.chain.relayed.size() == 1) paid_once(w, ways[0]);
        else SAFE(w.chain.relayed.size() == 1);
    }
}

static void unknown_ruling_stays_locked() {
    World w(EscrowMode::TwoOfThree);
    w.start(); w.fund();
    w.act(B, [](EscrowSession& s) { return s.open_dispute("waiting for payout"); }); w.pump();
    auto& seller = *w.at(S).wallet;
    seller.submit_error = daemon_disconnected;
    pay(w, ways[4]);
    seller.submit_error = daemon_rejected;
    w.settle_down();
    SAFE(!can(w, S, "cancel") && !give_up(w, S).empty());
    seller.submit_error.clear();
    w.settle_down();
    paid_once(w, ways[4]);
}

static void restore_legacy_payout_stages() {
    World w(EscrowMode::TwoOfTwo);
    auto& seller = *w.at(S).wallet;
    auto reload = [&](const char* pending = "") {
        auto record = json::parse(w.at(S).disk);
        auto saved = json::parse(record.at("state").get<std::string>());
        saved.erase("relay_checkpoint");
        saved.erase("least_input");
        saved.erase("kept");
        saved.at("attempt").erase("relay_unknown");
        saved.at("attempt").erase("watch_only");
        saved["pending"] = pending;
        const auto legacy = saved.dump();
        record["state"] = legacy;
        record["digest"] = crypto::sha256(legacy);
        w.at(S).disk = record.dump();
        w.restart(S);
    };
    // First write, wallet setup, waiting for deposit, funded, and a proposal without the final signature.
    w.act(S, [](EscrowSession& s) { return s.start(); });
    reload();
    SAFE(w.status(S).phase == EscrowPhase::KeyExchange);
    w.start();
    reload();
    w.poll();
    SAFE(w.status(S).phase == EscrowPhase::AwaitingDeposit);
    w.fund();
    reload();
    w.poll();
    SAFE(w.status(S).phase == EscrowPhase::Funded);
    w.filter = [](World::Mail& mail) { return mail.message.type != "release.tx"; };
    w.release();
    reload();
    SAFE(w.status(S).phase == EscrowPhase::Releasing && seller.submissions.empty());
    w.filter = nullptr;
    seller.submit_error = daemon_rejected;
    w.resend();
    reload("sign");
    w.poll();
    SAFE(can(w, S, "cancel") && seller.signatures == 1);
    // A payout recorded as sent and an order already confirmed.
    seller.submit_error.clear();
    mine_it(w, seller.submissions.front());
    w.poll();
    reload();
    w.poll();
    SAFE(w.status(S).phase == EscrowPhase::Settled && !w.status(S).finished);
    w.chain.confirmed = true;
    w.poll();
    reload();
    SAFE(w.status(S).finished && seller.signatures == 1);
}

static void unresolved_release_blocks_a_ruling_that_can_use_another_deposit() {
    World w(EscrowMode::TwoOfThree);
    w.start(); w.fund();
    auto& seller = *w.at(S).wallet;
    seller.submit_error = daemon_disconnected;
    w.release();
    const std::string signed_tx = seller.submissions.at(0);
    w.fund(amount + 1); // the wallet selects this larger output on its own
    w.act(B, [](EscrowSession& s) { return s.open_dispute("waiting for payout"); });
    w.pump();
    w.act(A, [](EscrowSession& s) { return s.rule_dispute(B, true); });
    w.pump();
    SAFE(w.status(B).needs_confirmation);
    w.act(B, [](EscrowSession& s) { return s.confirm_ruling(); });
    w.settle_down();
    SAFE(w.at(B).wallet->signatures == 0 && w.chain.relayed.empty());
    const auto status = w.status(B);
    SAFE(std::any_of(status.alerts.begin(), status.alerts.end(), [](const EscrowAlert& a) {
        return a.code == "refused:other_deposit";
    }));
    seller.submit_error.clear();
    w.settle_down();
    SAFE(seller.signatures == 1 && w.chain.relayed == std::vector<std::string>{ signed_tx });
    paid_once(w, ways[2]);
}

// A fee rejection can be resolved without throwing the signed bytes away.
// Test the race both before and after the seller clicks Cancel.
static void cancel_after_fee_rejection() {
    for(bool late : { false, true }) {
        World w(EscrowMode::TwoOfTwo);
        w.start(); w.fund();
        auto& seller = *w.at(S).wallet;
        w.chain.min_fee = 2 * w.chain.fee;
        w.release();
        SAFE(can(w, S, "cancel") && !w.status(S).may_ship);
        w.chain.balance_unavailable = true;
        SAFE(!give_up(w, S).empty());
        w.chain.balance_unavailable = false;
        w.poll();
        const auto signed_tx = seller.submissions.at(0);
        if(!late) mine_it(w, signed_tx);
        SAFE(give_up(w, S).empty() == late);
        SAFE(!w.status(S).may_ship && w.status(S).hint.empty());
        SAFE(!can(w, S, "refund") && !error_of([&] { w.refund(); }).empty());
        w.restart(S); w.restart(B); w.pump();
        if(late) mine_it(w, signed_tx);
        w.settle_down();
        paid_once(w, ways[0]);
        SAFE(seller.signatures == 1);
        for(const auto& tx : seller.submissions) SAFE(tx == signed_tx);
    }
}

// Relayed, then dropped, and by now below the minimum fee
static void dropped_payout_with_a_low_fee() {
    const Way& way = ways[0];
    World w(way.mode);
    paid(w, way);
    SAFE(w.status(B).finished);
    lose_the_payout(w);
    SAFE(says(w.status(S), "node rejected") && !w.status(S).may_ship && can(w, S, "cancel"));
    SAFE(error_of([&] { w.release(); }) == "already_settled"); // only the seller can say that it is lost
    SAFE(give_up(w, S).empty());
    SAFE(!w.status(B).finished && can(w, B, "release") && says(w.status(B), "Sign it again"));
    w.release();
    w.settle_down();
    paid_once(w, way);
}
static void every_direction_is_signed_again_the_same_way() {
    for(const Way& way : ways) {
        World w(way.mode);
        paid(w, way);
        lose_the_payout(w);
        SAFE(w.status(way.winner).phase == EscrowPhase::Broadcasting && !w.status(way.winner).finished);
        SAFE(give_up(w, way.winner).empty());
        for(auto& p : w.parties) SAFE(!w.status(p->role).finished && !w.status(p->role).may_ship && w.status(p->role).deposit_address.empty());
        // The one who gave the money up cannot take that back, the other one cannot turn it around
        SAFE(can(w, way.opener, way.again));
        SAFE(can(w, B, "release") == (way.winner == S) && can(w, S, "refund") == (way.winner == B));
        if(way.winner == S) SAFE(error_of([&] { w.refund(); }) == "payout_lost");
        else SAFE(error_of([&] { w.release(); }) == "payout_lost");
        if(way.opener == A) SAFE(error_of([&] { w.act(A, [&](EscrowSession& s) { return s.rule_dispute(way.winner == B ? S : B); }); }) == "payout_already_sent");
        else if(way.mode == EscrowMode::TwoOfThree) {
            SAFE(!can(w, way.opener, "dispute") && can(w, way.winner, "dispute"));
            SAFE(error_of([&] { w.act(way.opener, [](EscrowSession& s) { return s.open_dispute("x"); }); }) == "payout_lost");
        }
        pay(w, way);
        w.settle_down();
        paid_once(w, way);
    }
}
// Both payouts are signed, and the network settles on either of them
static void the_old_payout_comes_back() {
    enum { BeforeCancel, AfterCancel, WhileSigning, NewOneSigned, NewOneSent, Last };
    for(const Way& way : ways) for(int moment = BeforeCancel; moment < Last; ++moment) {
        World w(way.mode);
        paid(w, way);
        const std::string old = lose_the_payout(w), tx = std::string(way.path) + ".tx";
        if(moment == BeforeCancel) { // and the winner clicks before the next poll notices
            mine_it(w, old);
            SAFE(give_up(w, way.winner) == "nothing_to_cancel");
            w.settle_down();
            paid_once(w, way);
            continue;
        }
        SAFE(give_up(w, way.winner).empty());
        if(moment == WhileSigning) w.filter = [&](World::Mail& mail) { return mail.message.type != tx; };
        if(moment == NewOneSigned) w.at(way.winner).wallet->after_sign = [&] { w.at(way.winner).wallet->after_sign = nullptr; w.chain.online = false; };
        if(moment != AfterCancel) pay(w, way);
        SAFE(!w.status(S).may_ship || moment == NewOneSent);
        w.filter = nullptr;
        w.chain.online = true;
        if(moment == NewOneSent) { // a miner prefers the old one
            SAFE(w.chain.relayed.size() == 1 && w.chain.relayed[0] != old);
            w.chain.coins[w.at(B).wallet->address()] = { { amount, false } };
            w.chain.paid.clear(); w.chain.relayed.clear();
        }
        mine_it(w, old);
        w.settle_down();
        SAFE(w.chain.relayed.at(0) == old && !says(w.status(way.winner), "not been paid"));
        paid_once(w, way);
    }
}
// Everybody is switched off, or loses power, at every single message of it
static void restarts_in_the_middle() {
    int played = 0;
    for(const Way& way : ways) for(int how = 0; how < 3; ++how) for(int stop = 0;; ++stop) {
        World w(way.mode);
        paid(w, way);
        lose_the_payout(w);
        int count = 0;
        w.filter = [&](World::Mail& mail) {
            if(count++ != stop) return true;
            if(how == 0) for(auto& p : w.parties) w.restart(p->role);
            if(how == 1) { w.at(mail.to).crash_on_persist = true; w.network.push_front(mail); } // not acknowledged, so it is delivered again
            if(how == 2) { w.restart(mail.from); return false; } // the sender dies before it is on its way
            return true;
        };
        SAFE(give_up(w, way.winner).empty());
        w.settle_down();
        pay(w, way);
        w.settle_down();
        for(int i = 0; i < 3 && w.chain.relayed.empty(); ++i) { error_of([&] { pay(w, way); }); w.settle_down(); } // an attempt may break, the next one has to work
        const bool reached = count > stop;
        w.filter = nullptr;
        for(auto& p : w.parties) p->crash_on_persist = false;
        w.settle_down();
        paid_once(w, way);
        played++;
        if(!reached || failed) { if(failed) std::printf("  %s, way %d, stop %d of %d\n", way.path, how, stop, count); if(failed) for(auto& p : w.parties) std::printf("    %d %s [%s] %d\n", static_cast<int>(p->role), w.status(p->role).text.c_str(), w.status(p->role).last_error.c_str(), w.status(p->role).finished); break; }
    }
    std::printf("  interruptions played: %d\n", played);
}
static void the_other_side_does_not_sign_again() {
    for(const Way& way : ways) {
        { World w(way.mode); // nobody signs again, but another node later relays the cancelled payout
          paid(w, way);
          const std::string old = lose_the_payout(w);
          SAFE(give_up(w, way.winner).empty());
          SAFE(give_up(w, way.winner) == "nothing_to_cancel");
          w.settle_down();
          SAFE(w.status(way.winner).waiting_on == std::vector<EscrowRole> { way.opener } || w.status(way.winner).phase == EscrowPhase::Disputed);
          SAFE(w.chain.paid.empty() && !w.status(way.winner).may_ship);
          for(auto& p : w.parties) w.restart(p->role);
          w.chain.min_fee = 0;
          w.settle_down();
          SAFE(w.chain.relayed.empty());
          if(w.chain.relayed.empty()) mine_it(w, old);
          w.settle_down();
          SAFE(w.chain.relayed.size() == 1 && w.chain.relayed.front() == old);
          paid_once(w, way); }
        if(way.mode == EscrowMode::TwoOfThree && way.opener != A) for(EscrowRole favoured : { B, S }) { // or the arbiter decides
          World w(way.mode);
          paid(w, way);
          lose_the_payout(w);
          SAFE(give_up(w, way.winner).empty());
          w.act(way.winner, [](EscrowSession& s) { return s.open_dispute("lost"); }); w.pump();
          SAFE(says(w.status(A), "couldn’t confirm the original")); // the arbiter knows what had been signed
          const Way ruling { way.mode, A, favoured, "ruling", "", favoured == B ? "buyer-refund" : "seller-payout" };
          pay(w, ruling);
          if(w.status(favoured).needs_confirmation) { w.act(favoured, [](EscrowSession& s) { return s.confirm_ruling(); }); w.pump(); }
          w.settle_down();
          paid_once(w, ruling); }
    }
}
// The receiving side was paid and says it was not
static void a_false_loss_opens_nothing() {
    for(const Way& way : ways) for(bool confirmed : { true, false }) {
        World w(way.mode);
        paid(w, way);
        w.chain.confirmed = confirmed;
        w.settle_down();
        const auto lie = [&](uint32_t serial, const char * payload = "{\"round\":1,\"txids\":[]}") {
            w.post(way.winner, { w.forge(way.winner, std::string(way.path) + ".revised", serial, payload) });
            w.pump();
        };
        const auto closed = [&] {
            for(auto& p : w.parties) if(p->role != way.winner) SAFE(w.status(p->role).phase == EscrowPhase::Settled && w.status(p->role).actions.empty());
            SAFE(!error_of([&] { pay(w, way); }).empty());
        };
        w.chain.online = false; w.chain.balance_unavailable = true; // no node to ask: nothing changes
        lie(1);
        if(way.opener != A || confirmed) SAFE(w.status(way.opener).phase == EscrowPhase::Settled);
        w.chain.online = true; w.chain.balance_unavailable = false;
        w.settle_down();
        closed();
        for(uint32_t serial = 2; serial < 6; ++serial) lie(serial);
        lie(6, "{\"round\":9,\"txids\":[]}"); // a round nobody signed
        for(auto& p : w.parties) w.restart(p->role);
        w.settle_down();
        closed();
        lie(7);
        if(confirmed) SAFE(w.status(way.opener).finished);
        else { w.now += 4 * 24 * 3600; SAFE(w.status(way.opener).finished); } // it does not keep a wallet open for ever
        SAFE(w.chain.relayed.size() == 1);
    }
    // A real wallet does not see that the pool spends its money, so it may believe the lie until the next block
    World w(EscrowMode::TwoOfTwo);
    paid(w, ways[0]);
    const std::string address = w.at(B).wallet->address();
    const auto spent = std::exchange(w.chain.coins[address], { { amount, false } });
    w.post(S, { w.forge(S, "release.revised", 1, "{\"round\":1,\"txids\":[]}") });
    w.pump();
    SAFE(!w.status(B).finished && can(w, B, "release"));
    w.chain.coins[address] = spent;
    w.chain.confirmed = true;
    w.settle_down();
    paid_once(w, ways[0]);
    w.chain.coins[address] = { { amount, false } }; // more than 10 blocks deep: not opened again
    w.post(S, { w.forge(S, "release.revised", 2, "{\"round\":1,\"txids\":[]}") });
    w.pump();
    SAFE(w.status(B).finished && error_of([&] { w.release(); }) == "already_settled");
}
// Paid twice by mistake, and the payouts leave one deposit behind: two of them could spend different deposits
static void the_new_payout_shares_a_deposit_with_the_old_one() {
    World w(EscrowMode::TwoOfTwo);
    w.start(); w.fund(); w.fund();
    w.act(B, [](EscrowSession& s) { return s.approve_release(true); }); w.pump();
    SAFE(w.chain.paid["seller-payout"] > 0);
    const std::string old = w.chain.relayed.at(0);
    w.chain.coins[w.at(B).wallet->address()] = { { amount, false }, { amount, false } };
    w.chain.paid.clear(); w.chain.relayed.clear();
    w.chain.min_fee = 2 * w.chain.fee; w.chain.fee *= 3;
    w.settle_down();
    SAFE(give_up(w, S).empty());
    w.at(B).wallet->tamper = [](json& tx) { tx["inputs"] = { 1 }; };
    error_of([&] { w.act(B, [](EscrowSession& s) { return s.approve_release(true); }); }); w.pump(); w.settle_down();
    SAFE(w.chain.relayed.empty());
    w.at(B).wallet->tamper = nullptr;
    w.release(); w.settle_down(); // spends both
    SAFE(w.chain.relayed.size() == 1 && w.chain.paid["buyer-refund"] == amount && w.chain.paid["seller-payout"] == amount - w.chain.fee);
    SAFE(!error_of([&] { mine_it(w, old); }).empty());
}
// The buyer paid twice and one deposit stayed behind. A seller who was paid says "lost" to get that one as well.
static void a_false_loss_does_not_reach_what_stayed_behind() {
    for(const bool told : { true, false }) for(const bool restarted : { true, false }) { // told: "done" came first, with an invented transaction id
        World w(EscrowMode::TwoOfTwo);
        w.start(); w.fund(); w.fund();
        int signed_again = 0;
        w.filter = [&](World::Mail& mail) {
            if(mail.from == B && mail.message.type == "release.tx" && mail.message.round > 1) signed_again++;
            return mail.from != S || (mail.message.type != "release.done" && mail.message.type != "release.revised");
        };
        w.act(B, [](EscrowSession& s) { return s.approve_release(true); }); w.pump();
        SAFE(w.chain.relayed.size() == 1);
        if(told) w.act(B, [&](EscrowSession& s) { return s.on_message(w.forge(S, "release.done", 1, json { { "txids", json::array({ std::string(64, 'a') }) } }.dump()), "seller-id"); });
        w.act(B, [&](EscrowSession& s) { return s.on_message(w.forge(S, "release.revised", 1, json { { "round", 1 }, { "txids", json::array() } }.dump()), "seller-id"); });
        if(restarted) w.restart(B);
        w.settle_down();
        SAFE(w.status(B).phase == EscrowPhase::Settled);
        SAFE(error_of([&] { w.act(B, [](EscrowSession& s) { return s.approve_release(true); }); }) == "already_settled");
        // The client of this seller would answer
        w.act(B, [&](EscrowSession& s) { return s.on_message(w.forge(S, "release.info", 2, json { { "info", w.at(S).wallet->export_info() } }.dump()), "seller-id"); });
        w.pump();
        SAFE(signed_again == 0);
        SAFE(w.chain.relayed.size() == 1);
    }
}
// Lost again and again, and the arbiter's node or the opener learn of it late or in the wrong order
static void lost_more_than_once() {
    for(const Way& way : ways) {
        World w(way.mode);
        paid(w, way);
        for(int time = 0; time < 12; ++time) {
            if(time % 3 == 1) { // this time the old one comes back in between
                mine_it(w, lose_the_payout(w));
                w.settle_down();
                SAFE(w.status(way.winner).phase == EscrowPhase::Settled);
            }
            lose_the_payout(w);
            std::vector<World::Mail> held;
            w.filter = [&](World::Mail& mail) { if(mail.from != way.winner) return true; held.push_back(mail); return false; };
            SAFE(give_up(w, way.winner).empty());
            w.at(way.winner).session->resend();
            w.filter = nullptr;
            for(size_t i = held.size(); i-- > 0;) w.network.push_back(held[i]);
            w.pump();
            pay(w, way);
            w.settle_down();
            SAFE(w.chain.relayed.size() == 1);
        }
        paid_once(w, way);
    }
}
// "done" of the winner only counts when the money is gone. Before the deposit it always looks gone.
static void early_done_silences_the_arbiter() {
    World w(EscrowMode::TwoOfThree);
    w.start();
    EscrowMessage lie { 1, "order-1", escrow_terms_hash(w.terms), "ruling.done", w.terms.seller_id, 1, json { { "txids", json::array({ std::string(64, 'a') }) } }.dump() };
    w.at(A).session->on_message(lie, w.terms.seller_id);
    SAFE(!w.status(A).finished);
    w.fund();
    SAFE(!w.status(A).finished);
}
// The same lie, told early, must not count later either: the wallet may see no money for a while (reorganization)
static void claimed_ruling_while_the_deposit_is_away() {
    for(EscrowRole victim : { A, B }) {
        World w(EscrowMode::TwoOfThree);
        w.start();
        EscrowMessage lie { 1, "order-1", escrow_terms_hash(w.terms), "ruling.done", w.terms.seller_id, 1, json { { "txids", json::array({ std::string(64, 'a') }) } }.dump() };
        w.at(victim).session->on_message(lie, w.terms.seller_id);
        w.fund();
        const std::string address = w.at(B).wallet->address();
        const auto coins = w.chain.coins[address];
        w.chain.coins[address].clear();
        w.poll();
        SAFE(!w.status(victim).finished); // finished is final, the controller never opens the wallet again
        w.chain.coins[address] = coins;
        w.poll();
        SAFE(!w.status(victim).finished && w.status(victim).phase == EscrowPhase::Funded);
    }
}
// The buyer opens a release, never finishes it, disputes and wins. The dispute message to the seller
// is lost, the ruling is not. The seller must not be told to ship: the buyer can complete the ruling.
static void may_ship_after_a_ruling_against_the_seller() {
    World w(EscrowMode::TwoOfThree);
    w.start(); w.fund();
    w.filter = [](World::Mail& mail) {
        if(mail.to == S && (mail.message.type == "release.tx" || mail.message.type == "dispute.open")) return false;
        return !(mail.to == A && mail.message.type == "ruling.info"); // the ruling is still under way
    };
    w.release();
    SAFE(w.status(S).may_ship); // releasing, nothing disputed yet
    w.act(B, [](EscrowSession& s) { return s.open_dispute("not delivered"); }); w.pump();
    w.act(A, [](EscrowSession& s) { return s.rule_dispute(B); }); w.pump();
    w.settle_down(); // nobody resends the dispute once the ruling is out
    SAFE(!w.status(S).may_ship && says(w.status(S), "Do not ship"));
}
// The other way round: a ruling that comes too late takes nothing back from a seller who was paid.
static void paid_before_the_ruling() {
    World w(EscrowMode::TwoOfThree);
    w.start(); w.fund();
    w.at(S).wallet->after_sign = [&] { w.chain.online = false; }; // signed, but not sent yet
    w.release();
    w.at(S).wallet->after_sign = nullptr;
    w.chain.online = true;
    w.filter = [](World::Mail& mail) { return !(mail.to == S && mail.message.type == "dispute.open") && !(mail.to == B && mail.message.type == "ruling.open"); };
    w.act(B, [](EscrowSession& s) { return s.open_dispute("not delivered"); }); w.pump();
    SAFE(w.status(S).outcome.empty());
    w.act(A, [](EscrowSession& s) { return s.rule_dispute(B); }); w.pump();
    w.chain.confirmed = true;
    w.settle_down();
    SAFE(w.chain.paid["seller-payout"] > 0 && w.status(S).outcome == "release" && w.status(S).finished);
    SAFE(w.status(S).may_ship);
}
// Controls: the honest paths have to work in this very setup, or the checks above mean nothing
static void honest_paths() {
    for(EscrowMode mode : { EscrowMode::TwoOfTwo, EscrowMode::TwoOfThree }) {
        { World w(mode); w.start(); w.fund(); w.release(); w.settle_down();
          SAFE(w.chain.paid["seller-payout"] == amount - w.terms.arbiter_fee - w.chain.fee); SAFE(w.chain.paid["arbiter-fees"] == w.terms.arbiter_fee); SAFE(w.status(B).phase == EscrowPhase::Settled); SAFE(!w.chain.nonce_reused()); }
        { World w(mode); w.start(); w.fund(); w.refund(); w.settle_down();
          SAFE(w.chain.paid["buyer-refund"] == amount - w.terms.arbiter_fee - w.chain.fee); SAFE(w.chain.paid["arbiter-fees"] == w.terms.arbiter_fee); SAFE(w.status(S).phase == EscrowPhase::Settled); }
    }
    for(EscrowRole winner : { B, S }) {
        World w(EscrowMode::TwoOfThree);
        w.start(); w.fund();
        w.act(B, [](EscrowSession& s) { return s.open_dispute("x"); }); w.pump();
        w.act(A, [&](EscrowSession& s) { return s.rule_dispute(winner); }); w.pump(); w.settle_down();
        SAFE(w.chain.paid[winner == B ? "buyer-refund" : "seller-payout"] == amount - w.terms.arbiter_fee - w.chain.fee);
        SAFE(w.chain.paid["arbiter-fees"] == w.terms.arbiter_fee);
    }
}
// Honest clients, careless users and a bad network: everybody clicks anything in any order. Afterwards
// buyer and seller agree, and the money has to come out, once, without ever reusing a nonce.
static void random_orders_never_lock() {
    int settled = 0, runs = 6000;
    for(unsigned seed = 1; seed <= static_cast<unsigned>(runs) && !failed; ++seed) {
        std::mt19937 random(seed);
        auto dice = [&](unsigned n) { return random() % n; };
        World w(seed % 2 ? EscrowMode::TwoOfTwo : EscrowMode::TwoOfThree);
        w.start();
        const uint64_t paid = amount + (dice(3) ? 0 : dice(2) ? 500000 : amount / 7);
        w.fund(paid);
        bool refund_signed = false;
        auto lossy = [&](World::Mail& mail) {
            if(mail.from == S && mail.message.type == "refund.tx") refund_signed = true;
            return dice(4) != 0;
        };
        w.filter = lossy;
        for(int step = 0; step < 30; ++step) {
            Party& p = *w.parties[dice(static_cast<unsigned>(w.parties.size()))];
            error_of([&] { w.act(p.role, [&](EscrowSession& s) -> std::vector<EscrowMessage> {
                switch(dice(9)) {
                    case 0: return s.approve_release();
                    case 1: return s.request_refund();
                    case 2: return s.open_dispute("x");
                    case 3: return s.rule_dispute(dice(2) ? B : S);
                    case 4: return s.cancel_attempt();
                    case 5: return s.confirm_ruling();
                    case 6: return s.resend();
                    default: return s.poll();
                } }); });
            if(dice(8) == 0) p.crash_on_persist = true;
            if(dice(8) == 0) p.wallet->fail_create = 1;
            if(dice(12) == 0) w.restart(p.role);
            w.chain.online = dice(5) != 0;
            if(dice(2)) w.pump();
            if(refund_signed) SAFE(!w.status(S).may_ship);
        }
        w.chain.online = true;
        w.filter = [&](World::Mail& mail) { lossy(mail); return true; };
        for(auto& p : w.parties) { p->crash_on_persist = false; p->wallet->fail_create = 0; }
        auto over = [&] { return w.chain.balance(w.at(B).wallet->address()) < amount; };
        for(int turn = 0; turn < 12 && !over(); ++turn) {
            w.settle_down();
            if(over()) break;
            for(EscrowRole role : { B, S }) if(w.status(role).needs_confirmation) w.act(role, [](EscrowSession& s) { return s.confirm_ruling(); });
            w.pump();
            if(turn % 3 == 2) for(auto& p : w.parties) error_of([&] { w.act(p->role, [](EscrowSession& s) { return s.cancel_attempt(); }); });
            w.pump();
            error_of([&] { w.release(); });
        }
        w.settle_down();
        SAFE(over());
        SAFE(w.chain.relayed.size() == 1);
        SAFE(!w.chain.nonce_reused());
        uint64_t total = w.chain.fee + w.chain.balance(w.at(B).wallet->address());
        for(const auto& entry : w.chain.paid) total += entry.second;
        SAFE(total == paid && w.chain.balance(w.at(B).wallet->address()) < 1000000000); // nothing but dust stays behind
        // Whoever lost may have missed the last message, but has to know that the money is gone
        for(EscrowRole role : { B, S }) SAFE(w.status(role).phase == EscrowPhase::Settled || (w.status(role).phase == EscrowPhase::Ruling && w.status(role).balance < 1000000000) || says(w.status(role), "left the escrow"));
        if(failed) { std::printf("  seed %u\n", seed); for(auto& p : w.parties) std::printf("    %d %s [%s]\n", static_cast<int>(p->role), w.status(p->role).text.c_str(), w.status(p->role).last_error.c_str()); }
        settled++;
    }
    std::printf("  random orders played: %d\n", settled);
}
// The same with a network that loses payouts, raises the fee, and sometimes confirms an old one after all
static void random_losses_never_lock_or_pay_twice() {
    int lost = 0, back = 0, again = 0;
    const int runs = 6000;
    for(unsigned seed = 1; seed <= static_cast<unsigned>(runs) && !failed; ++seed) {
        std::mt19937 random(seed);
        auto dice = [&](unsigned n) { return random() % n; };
        World w(seed % 2 ? EscrowMode::TwoOfTwo : EscrowMode::TwoOfThree);
        const std::string address = [&] { w.start(); return w.at(B).wallet->address(); }();
        const uint64_t deposit = amount + (dice(3) ? 0 : amount / 7);
        w.fund(deposit);
        std::vector<std::string> old;
        w.filter = [&](World::Mail&) { return dice(5) != 0; };
        const auto over = [&] { return !w.chain.relayed.empty(); };
        const auto lose = [&] {
            old.push_back(w.chain.relayed.at(0));
            w.chain.relayed.clear(); w.chain.paid.clear();
            w.chain.coins[address] = { { deposit, false } };
            w.chain.fee += 40000000; w.chain.min_fee = w.chain.fee - 10000000;
            lost++;
        };
        const auto click = [&](Party& p) {
            error_of([&] { w.act(p.role, [&](EscrowSession& s) -> std::vector<EscrowMessage> {
                switch(dice(10)) {
                    case 0: return s.approve_release();
                    case 1: return s.request_refund();
                    case 2: return s.open_dispute("x");
                    case 3: return s.rule_dispute(dice(2) ? B : S);
                    case 4: case 5: return s.cancel_attempt();
                    case 6: return s.confirm_ruling();
                    case 7: return s.resend();
                    default: return s.poll();
                } }); });
        };
        for(int step = 0; step < 60; ++step) {
            Party& p = *w.parties[dice(static_cast<unsigned>(w.parties.size()))];
            click(p);
            if(dice(10) == 0) p.crash_on_persist = true;
            if(dice(12) == 0) w.restart(p.role);
            w.chain.online = dice(6) != 0;
            if(dice(2)) w.pump();
            if(over() && dice(4) == 0 && old.size() < 5) lose();
            else if(!over() && !old.empty() && dice(25) == 0) { mine_it(w, old[dice(static_cast<unsigned>(old.size()))]); back++; }
            SAFE(w.chain.relayed.size() <= 1);
        }
        w.chain.online = true;
        w.filter = nullptr;
        for(auto& p : w.parties) p->crash_on_persist = false;
        // From here on the network behaves, and everybody wants the order to end
        for(int turn = 0; turn < 12 && !over(); ++turn) {
            w.settle_down();
            for(EscrowRole role : { B, S }) if(w.status(role).needs_confirmation) w.act(role, [](EscrowSession& s) { return s.confirm_ruling(); });
            w.pump();
            if(over()) break;
            if(turn % 2) for(auto& p : w.parties) give_up(w, p->role);
            if(turn > 8) w.now += 4 * 24 * 3600;
            error_of([&] { w.release(); });
            if(!over()) error_of([&] { w.refund(); });
            if(!over() && w.parties.size() == 3) for(EscrowRole winner : { S, B }) { error_of([&] { w.act(A, [&](EscrowSession& s) { return s.rule_dispute(winner); }); }); w.pump(); }
        }
        w.chain.confirmed = true;
        w.settle_down();
        SAFE(w.chain.relayed.size() == 1 && !w.chain.nonce_reused());
        uint64_t total = w.chain.balance(address) + (over() ? json::parse(w.chain.relayed.at(0)).at("fee").get<uint64_t>() : 0);
        for(const auto& entry : w.chain.paid) total += entry.second;
        SAFE(total == deposit && w.chain.balance(address) == 0);
        for(auto& p : w.parties) if(p->role != A) {
            const EscrowStatus s = w.status(p->role);
            const bool got_it = w.chain.paid[p->role == B ? "buyer-refund" : "seller-payout"] > (p->role == B ? deposit - amount : 0);
            SAFE(s.phase == EscrowPhase::Settled || s.phase == EscrowPhase::Ruling || says(s, "left the escrow"));
            if(got_it) SAFE(s.phase == EscrowPhase::Settled && !says(s, "not been paid")); // whoever was paid knows it
            if(p->role == S && !got_it) SAFE(!s.may_ship);
        }
        if(old.size() && over() && std::find(old.begin(), old.end(), w.chain.relayed[0]) == old.end()) again++;
        if(failed) { std::printf("  seed %u\n", seed); for(auto& p : w.parties) std::printf("    %d %s [%s] %s\n", static_cast<int>(p->role), w.status(p->role).text.c_str(), w.status(p->role).last_error.c_str(), w.status(p->role).outcome.c_str()); }
    }
    std::printf("  random orders played: %d, payouts lost %d, ended with a new one %d, old one mined after all %d\n", runs, lost, again, back);
    SAFE(lost > 1000 && again > 500 && back > 50);
}
// A known limit rather than a bug: a session cannot tell an old backup from a normal restart.
// The backup dialog says never to put back an older copy. main() expects this one to be unsafe.
static void old_backup_reuses_nonces() {
    World w(EscrowMode::TwoOfTwo);
    w.start(); w.fund();
    World::Mail tx { B, S, {} };
    w.filter = [&](World::Mail& mail) { if(mail.message.type != "release.tx") return true; tx = mail; return false; };
    w.release();
    w.filter = nullptr;
    Party& seller = w.at(S);
    const std::string session_backup = seller.disk; // session and wallet files copied here
    auto wallet_backup = std::make_unique<StrictWallet>(*seller.wallet);
    w.network.push_back(tx);
    w.pump();
    seller.session.reset();
    seller.wallet = std::move(wallet_backup);
    seller.disk = session_backup;
    w.open(seller);
    w.chain.coins[w.at(B).wallet->address()] = { { amount, false } };
    json other = json::parse(json::parse(tx.message.payload).at("tx").get<std::string>()); // same nonces, different fee
    other["fee"] = other["fee"].get<uint64_t>() + 1;
    other["outputs"][0][1] = other["outputs"][0][1].get<uint64_t>() - 1;
    tx.message.payload = json { { "tx", other.dump() } }.dump();
    w.network.push_back(tx);
    w.pump();
    SAFE(!w.chain.nonce_reused());
}

int main(int argc, char ** argv) {
    const struct { const char * name; void (*run)(); } cases[] = {
#define CASE(f) { #f, f }
#ifdef ESCROW_TEST_LEGACY
        CASE(mixed_version_payout), CASE(mixed_version_cancelled_save),
        CASE(mixed_version_previous_round), CASE(mixed_version_unconfirmed_ruling),
#endif
        CASE(cancelled_payout_allows_ruling), CASE(cancelled_payout_ruling_matrix),
        CASE(replace_unknown_payout), CASE(disjoint_deposits_cannot_replace), CASE(replacement_checks_every_round), CASE(payout_input_view_matrix),
        CASE(cancel_after_lost_submit_reply), CASE(cancel_after_missing_lookup),
        CASE(buyer_cancel_does_not_revoke_a_release),
        CASE(cancel_after_real_daemon_rejection), CASE(rejection_when_payout_is_already_visible),
        CASE(restart_offline_after_rejected_payout_is_seen), CASE(visible_payout_clears_balance_error),
        CASE(failed_action_does_not_dirty_balance),
        CASE(rejection_after_a_conflicting_spend), CASE(rejection_then_old_payout_arrives_during_replacement),
        CASE(rejection_survives_disconnect_and_node_change), CASE(cancelled_dropped_payout_is_only_watched),
        CASE(higher_fee_can_use_the_same_large_deposit), CASE(switching_nodes_exposes_the_original_payout),
        CASE(ambiguous_retries_stay_locked), CASE(uncertain_payout_seen_then_dropped),
        CASE(offline_polls_do_not_submit_or_rewrite), CASE(unchanged_uncertain_retry_does_not_rewrite),
        CASE(rejected_payout_shows_settled_ruling), CASE(restart_offline_after_relay),
        CASE(seller_warned_about_kept_uncertain_payout),
        CASE(the_first_cancelled_payout_is_still_watched), CASE(definitely_not_sent_then_rejected),
        CASE(restart_after_a_definite_rejection), CASE(rejection_is_saved_before_the_lookup),
        CASE(legacy_without_payout_inputs), CASE(rejected_kept_payout_is_only_watched), CASE(both_payouts_disappear), CASE(kept_payout_needs_a_current_balance), CASE(unknown_ruling_stays_locked), CASE(restore_legacy_payout_stages),
        CASE(unresolved_release_blocks_a_ruling_that_can_use_another_deposit),
        CASE(cancel_after_fee_rejection), CASE(honest_paths),
        CASE(signed_refund_stays_valid), CASE(partial_refund_then_top_up), CASE(arbiter_withholds_ready),
        CASE(arbiter_conflict_after_buyer_paid), CASE(echoed_key_exchange), CASE(submit_failed_and_wallet_unsynced),
        CASE(payout_dropped_by_the_network), CASE(refund_leaves_the_surplus), CASE(deposit_vanishes),
        CASE(update_changes_the_defaults), CASE(crash_after_make), CASE(crash_after_sign),
        CASE(address_shown_after_settlement), CASE(ruled_winner_disappears), CASE(signed_refund_warning_gets_covered),
        CASE(refund_beats_the_release), CASE(settled_before_it_is_confirmed), CASE(relayed_payout_is_replaced),
        CASE(node_hiccup_loses_the_surplus), CASE(dust_locks_the_ruling), CASE(crash_after_create),
        CASE(random_orders_never_lock), CASE(random_losses_never_lock_or_pay_twice), CASE(the_new_payout_shares_a_deposit_with_the_old_one),
        CASE(a_false_loss_does_not_reach_what_stayed_behind),
        CASE(address_shown_when_paying_is_wrong), CASE(network_fee_outgrows_the_old_limit), CASE(worthless_release_blocks_the_ruling),
        CASE(fee_rises_before_the_seller_is_back), CASE(settled_while_money_is_still_locked), CASE(crash_swallows_the_last_message),
        CASE(settled_by_the_older_payout), CASE(signed_release_cannot_be_replaced), CASE(early_done_silences_the_arbiter),
        CASE(claimed_ruling_while_the_deposit_is_away), CASE(may_ship_after_a_ruling_against_the_seller),
        CASE(paid_before_the_ruling),
        CASE(dropped_payout_with_a_low_fee), CASE(every_direction_is_signed_again_the_same_way), CASE(the_old_payout_comes_back),
        CASE(restarts_in_the_middle), CASE(the_other_side_does_not_sign_again), CASE(a_false_loss_opens_nothing),
        CASE(lost_more_than_once),
        CASE(old_backup_reuses_nonces),
    };
    int unsafe = 0;
    for(const auto& test : cases) {
        const bool known = test.run == old_backup_reuses_nonces;
        bool broken = false;
        if(argc > 1 && std::strncmp(argv[1], test.name, std::strlen(argv[1])) != 0) continue;
        current = test.name;
        failed = false;
        try { test.run(); }
        catch(const std::exception& error) { broken = true; std::printf("  %s: unexpected exception %s\n", current, error.what()); }
        catch(const Crash&) { broken = true; std::printf("  %s: unexpected crash\n", current); }
        if(known && !broken) { // if it stops being true, the warnings have to change as well
            std::printf("%s %s\n", failed ? "KNOWN LIMIT, still as documented:" : "UNSAFE no longer as documented:", test.name);
            unsafe += !failed;
            continue;
        }
        std::printf("%s %s\n", failed || broken ? "UNSAFE" : "ok    ", test.name);
        unsafe += failed || broken;
    }
    std::printf("%d unsafe\n", unsafe);
    return unsafe ? 1 : 0;
}
