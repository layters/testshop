// Ways to lose money in an escrow, played against EscrowSession with the fake wallet.
// No monero-cpp, no network, no real funds. Every check states the SAFE behaviour.
//   c++ -std=c++17 -DFMT_HEADER_ONLY -Isrc -Iexternal/json/single_include -Iexternal/fmt/include
//       tests/escrow_loss_test.cpp src/core/market/escrow_session.cpp src/core/crypto/sha256.cpp -lcrypto

#include "../src/core/market/escrow_session.hpp"
#include "fake_multisig_wallet.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <deque>
#include <random>
#include <utility>

using namespace neroshop;
using json = nlohmann::json;

static const EscrowRole B = EscrowRole::Buyer, S = EscrowRole::Seller, A = EscrowRole::Arbiter;
static const uint64_t XMR = 1000000000000, amount = XMR;
struct Crash {}; // power loss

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
        SAFE(refund.chain.paid["buyer-refund"] == 0 && says(refund.status(B), "not been paid"));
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
// Relayed, then dropped, and by now below the minimum fee
static void dropped_payout_with_a_low_fee() {
    const Way& way = ways[0];
    World w(way.mode);
    paid(w, way);
    SAFE(w.status(B).finished);
    lose_the_payout(w);
    SAFE(says(w.status(S), "not been paid") && !w.status(S).may_ship && can(w, S, "cancel"));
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
        { World w(way.mode); // nobody signs, then the fees fall: the payout we already had is as good as before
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
          SAFE(w.chain.relayed.at(0) == old);
          paid_once(w, way); }
        if(way.mode == EscrowMode::TwoOfThree && way.opener != A) for(EscrowRole favoured : { B, S }) { // or the arbiter decides
          World w(way.mode);
          paid(w, way);
          lose_the_payout(w);
          SAFE(give_up(w, way.winner).empty());
          w.act(way.winner, [](EscrowSession& s) { return s.open_dispute("lost"); }); w.pump();
          SAFE(says(w.status(A), "was lost before it was confirmed")); // the arbiter knows what had been signed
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
    error_of([&] { w.act(B, [](EscrowSession& s) { return s.approve_release(true); }); }); w.pump(); w.settle_down();
    SAFE(w.chain.relayed.empty());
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
        CASE(honest_paths),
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
