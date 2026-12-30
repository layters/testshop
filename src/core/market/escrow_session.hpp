#pragma once

#ifndef ESCROW_SESSION_HPP_NEROSHOP
#define ESCROW_SESSION_HPP_NEROSHOP

// Escrow state machine for 2-of-2 and 2-of-3 orders. It knows nothing about
// monero-cpp, the network or the database: messages come in, messages go out,
// and wallet work goes through MultisigWallet.
//
// Every outgoing message is meant for all other participants of the order.

#include "escrow_types.hpp"

#include <functional>
#include <optional>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace neroshop {

// Local settings. The two fee settings have to be the same for all participants.
struct EscrowPolicy {
    uint32_t arbiter_fee_bps = 50;          // 0.5%, the most a session accepts as arbiter fee
    // true: every 2-of-3 order that was paid in full pays the arbiter, however it ends. false: only a ruling does.
    // Part of the terms hash and of the offer, see escrow_payouts() for the amounts
    bool arbiter_fee_always = true;
    uint64_t max_network_fee = 5000000000;  // 0.005 XMR, refuse to sign anything above
    int64_t stall_after = 3 * 24 * 60 * 60; // seconds without progress before status() reports a stall
};

// Rounded down to a whole piconero, cannot overflow for bps <= 10000
uint64_t escrow_fee(uint64_t amount, uint32_t bps);
// Unambiguous text form of the terms (every field is length-prefixed)
std::string canonical_escrow_terms(const EscrowTerms& terms, bool arbiter_fee_always = true);
std::string escrow_terms_hash(const EscrowTerms& terms, bool arbiter_fee_always = true);
// Throws EscrowError("bad_terms")
void validate_escrow_terms(const EscrowTerms& terms, const EscrowPolicy& policy = {});

std::string encode_escrow_message(const EscrowMessage& message);
// Throws EscrowError("bad_message")
EscrowMessage decode_escrow_message(const std::string& text);

// what() is a fixed code and never contains addresses or key material
struct EscrowError : std::runtime_error { using std::runtime_error::runtime_error; };

enum class EscrowPath { Release, Refund, Ruling };

// Who gets what when `total` piconero leave the escrow. The network fee still comes off the first entry.
//  - The arbiter fee is the agreed amount, worked out from the order and not from what arrived. It comes out
//    of the escrow: the side that gets the money receives that much less.
//  - Paid too much: the fee stays the same and the buyer gets the rest back.
//  - Paid in parts: only the sum counts.
//  - Paid too little: the order never took place. All of it goes back to the buyer, without an arbiter fee.
std::vector<Payout> escrow_payouts(const EscrowTerms& terms, EscrowPath path, EscrowRole winner, uint64_t total, bool arbiter_fee_always = true);

enum class EscrowPhase {
    New, KeyExchange, AddressCheck, AwaitingDeposit, PartlyFunded, DepositMissing, Funded, Disputed,
    Releasing, Refunding, Ruling, SignedAway, Broadcasting, Settled, Halted
};

enum class EscrowReceipt {
    Accepted, Duplicate, Stale,
    NotForUs,       // other order or unknown version
    NotParticipant, // sender is not part of the order, or claims to be somebody else
    WrongTerms,     // same order, different terms
    WrongRole,      // this participant may not send this message
    Malformed,
    Conflict        // a second, different message for the same slot
};

struct EscrowAlert { std::string code; std::string from; int64_t at; }; // from: buyer, seller, arbiter

struct EscrowStatus {
    EscrowPhase phase = EscrowPhase::New;
    std::string text;            // English, safe to show and to log
    std::string deposit_address; // set only after every participant confirmed the same address
    uint64_t balance = 0;        // last unlocked balance seen, piconero
    std::vector<EscrowRole> waiting_on;
    int64_t last_progress = 0;
    bool stalled = false;
    bool needs_confirmation = false; // see confirm_ruling()
    bool may_ship = false;       // seller: paid in full, unlocked, and nothing signed or under way that takes it back
    bool finished = false;       // nothing left to do. Keep calling poll() until then, also after Settled.
    std::string warning;         // the permanent 2-of-2 lock warning
    std::string last_error;      // fixed code of the last wallet call that failed; it is retried on poll()
    std::string outcome;         // "release", "refund", "ruling:buyer", "ruling:seller"; set when settled
    std::vector<std::string> txids;
    std::vector<EscrowAlert> alerts;
    std::vector<std::string> actions; // available now, in addition to needs_confirmation
    std::string hint; // Orders page only: "release", "ship", "ruling" or empty. Never stored or sent.
};

class EscrowSession {
public:
    // Must write durably before it returns and throw if it could not. It runs
    // before a wallet change is saved and before the messages are handed out.
    using Persist = std::function<void(const std::string&)>;
    using Clock = std::function<int64_t()>;

    EscrowSession(const EscrowTerms& terms, EscrowRole self, MultisigWallet& wallet, Persist persist,
        const EscrowPolicy& policy = {}, Clock clock = {});
    // Continues from the last persisted text and finishes what a crash interrupted.
    // Call resend() afterwards. Throws EscrowError("bad_state") for a damaged or foreign state.
    static std::unique_ptr<EscrowSession> restore(const std::string& state, const EscrowTerms& terms, EscrowRole self,
        MultisigWallet& wallet, Persist persist, const EscrowPolicy& policy = {}, Clock clock = {});

    std::vector<EscrowMessage> start();
    // The caller has verified the signature; authenticated_sender is the identity that signed.
    std::vector<EscrowMessage> on_message(const EscrowMessage& message, const std::string& authenticated_sender);
    std::vector<EscrowMessage> poll();         // after a wallet sync: deposit check and retries
    std::vector<EscrowMessage> resend() const; // everything the others may still be missing, same bytes as before

    // User decisions. They throw EscrowError when not possible right now.
    // leave_surplus gives up what was paid on top of the order. Only for a wallet so full of
    // dust that create_payout keeps failing, and only after asking the user.
    std::vector<EscrowMessage> approve_release(bool leave_surplus = false); // buyer
    std::vector<EscrowMessage> request_refund(bool leave_surplus = false);  // seller
    std::vector<EscrowMessage> open_dispute(const std::string& reason = ""); // buyer or seller, 2-of-3
    std::vector<EscrowMessage> rule_dispute(EscrowRole winner, bool leave_surplus = false); // arbiter, after a dispute was opened
    std::vector<EscrowMessage> confirm_ruling();                           // receiving side, see needs_confirmation: a ruling
                                                                           // without a known dispute, or money that stays behind
    // Drops a payout attempt that got stuck. The receiving side also uses it when its payout was sent, but the
    // network lost it and refuses it now: that asks for a new one in the same direction. The old one is kept.
    std::vector<EscrowMessage> cancel_attempt();

    EscrowReceipt last_receipt() const { return receipt; }
    EscrowStatus status() const;
    std::string dispute_reason() const; // untrusted text from the participant who opened the dispute
    // Holds multisig setup data: store it like a wallet file, never log it.
    std::string serialize() const;
    bool needs_reload() const { return broken; }

private:
    enum class Step { NeedConfirm, NeedExport, WaitPeer, NeedCreate, NeedSubmit, WaitDone, Done, Void };
    struct Slot { uint32_t round = 0; std::string payload; }; // the latest message of one kind
    // One try to pay out. round counts the tries of a path, a higher one replaces a lower one
    struct Attempt {
        EscrowPath path = EscrowPath::Release;
        uint32_t round = 0;
        uint32_t seen = 0;               // buyer and seller: round of the other side's open that the opener knew of, 0 = none
        uint32_t reopens = 0;            // new rounds after the other wallet could not sign, at most 3
        EscrowRole winner = EscrowRole::Seller;
        uint64_t total = 0;
        Step step = Step::Void;
        bool relay_unknown = false; // an earlier submission may have succeeded
        bool relay_rejected = false; // a node explicitly refused this transaction
        bool watch_only = false; // previously rejected or cancelled: only look up the signed transaction
        int surplus = 0;                 // left behind by this payout: 1 = ask the user, 2 = accepted
        std::vector<std::string> txids;  // of signed_tx
        std::vector<std::string> inputs;
        std::string info, tx, signed_tx; // own export, own proposal, fully signed payout
    };
    // What the receiving side last said about its payout. round: of the last attempt this covers
    struct Report { enum { Nothing, Paid, Lost } word = Nothing; uint32_t round = 0; std::vector<std::string> txids; };
    struct State {
        bool started = false, halted = false, setup_done = false, nonces_used = true;
        int kex_round = -1;              // last key exchange round produced by our wallet
        std::string address, pending;    // pending: wallet change that may not be saved yet
        std::map<std::string, Slot> sent, received; // "type#round" for setup, "type" for the rest; received adds "@role"
        std::map<std::string, uint32_t> handled;    // path -> last attempt round we joined
        Attempt attempt;
        std::vector<Attempt> kept;       // older signed payouts that may still appear in a pool or block
        std::vector<std::vector<std::string>> payout_inputs;
        std::vector<std::string> legacy_payouts; // transactions whose inputs could not yet be read
        bool missing_payouts = false; // older versions overwrote some signed proposals
        uint64_t money = 0;              // the most that was in the escrow since then, locked or not
        uint64_t balance = 0;
        bool funded = false;
        bool final = false;              // our payout is deep enough in the chain
        int64_t ruled_at = 0;
        int ruled_for = -1;              // arbiter: winner of the last ruling whose transaction we signed
        std::string last_error, outcome;
        std::vector<std::string> txids;
        std::vector<EscrowAlert> alerts;
        int64_t last_progress = 0;
    };

    EscrowTerms terms;
    EscrowRole self;
    MultisigWallet& wallet;
    Persist persist;
    EscrowPolicy policy;
    Clock clock;
    std::string hash;
    State state;
    bool dirty = false;  // state changed since the last persist
    bool broken = false; // storing failed half way, only restore() helps
    bool balance_current = false; // a saved balance has to be checked again after a restart
    uint64_t locked = 0; // deposits without 10 confirmations, as of the last refresh_balance()
    std::optional<bool> payout_visible; // unknown until queried or submitted
    EscrowReceipt receipt = EscrowReceipt::Accepted;
    std::vector<EscrowMessage> out;

    void load(const std::string& text);
    void recover();
    void guard() const;
    void flush();
    void commit_wallet(const std::string& change);
    std::vector<EscrowMessage> take_messages(); // stores what changed, hands out what is to be sent

    std::vector<EscrowRole> peers() const;
    const std::string& id_of(EscrowRole role) const;
    EscrowMessage message(const std::string& type, const Slot& slot) const;
    void send(const std::string& type, uint32_t round, const std::string& payload);
    const Slot* got(const std::string& type, EscrowRole from) const;
    const Slot* mine(const std::string& type) const;
    void alert(const std::string& code, EscrowRole from);
    void halt(const std::string& code, EscrowRole from);
    void progress();
    template <typename F> bool try_wallet(const char* code, F&& call, bool record_failure = true);

    void advance();
    bool advance_setup();
    bool join_attempt();
    bool settled_by_peer();
    void review_outcome();
    Report report(EscrowPath path, EscrowRole winner) const;
    bool advance_attempt();
    void settle(EscrowPath path, EscrowRole winner, const std::vector<std::string>& txids);
    bool advance_opener();
    bool advance_cosigner();
    bool newer_than_active(EscrowPath path, uint32_t round, uint32_t seen) const;
    bool dispute_known() const;
    bool everyone_ready() const;
    bool payout_requested() const;
    bool ruling_blocked(EscrowRole winner) const;
    void require_open() const; // throws unless set up, not halted and not settled
    void begin(EscrowPath path, EscrowRole winner, bool leave_surplus);
    bool signed_away() const;
    bool escrow_empty() const;
    bool paid_out() const;
    enum class Relay { Sent, NotSent, Rejected, Unknown };
    Relay submit_payout(Attempt& attempt, std::vector<std::string>& ids);
    bool can_replace(bool allow_unknown = false) const;
    bool recheck_rejected_payout(bool allow_unknown = false);
    bool payout_lost() const;
    bool own_payout_lost() const;
    void keep(const Attempt& attempt);
    bool payout_history_complete() const;
    bool conflicts_with_every_payout(const std::vector<std::string>& inputs) const;
    bool replaceable(const Attempt& old) const;
    bool kept_relay_unknown() const;
    bool kept_payout_back();
    void revise(const Attempt& attempt, const std::vector<std::string>& txids);
    bool safe_to_pay() const;
    void reopen();
    void forget_attempt_error();
    void refuse(const std::string& code, bool tell);
    void refresh_balance(bool required = false);
    bool has_payout_history() const;
    void remember_inputs(const std::vector<std::string>& inputs);
    void restore_payout_inputs();
    bool is_opener() const;
    bool attempt_live() const;
    std::vector<Payout> payouts(const Attempt& attempt) const;
    std::string check_payout(const Attempt& attempt, const TxSummary& tx) const;
};

}

#endif
