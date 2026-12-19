// escrow.hpp
//
// Multisignature escrow for neroshop orders (issue #10).
//
// Implements the three payment options from the issue:
//   * escrow_2of3  — buyer + seller + arbitrator; any 2 of 3 can move
//                    funds. Arbitrator earns 0.5% of the order total.
//   * multisig_2of2 — buyer + seller; both must sign. No arbitrator,
//                    no fee, but funds are locked forever if one party
//                    refuses to sign (documented in the issue; the UI
//                    should warn and default to 2-of-3).
//   * finalize     — direct payment to the seller's address, no
//                    multisig wallet at all (existing behavior).
//
// This file implements the escrow state machine and the multisig
// key-exchange / signing flow on top of a small wallet-operations
// interface. `monero_cpp_escrow_wallet` (escrow_monero_cpp.cpp) adapts
// the interface to monero-cpp, which neroshop already bundles. Keeping
// the state machine behind an interface makes it unit-testable without
// a Monero daemon or funded wallets (see tests/test_escrow.cpp).
//
// Escrow lifecycle (2-of-3 and 2-of-2 share it):
//
//   created ──exchange multisig info──▶ keys_exchanged
//      │                                     │
//      │                              buyer funds the
//      │                              multisig address
//      │                                     ▼
//      │                                  funded ──buyer confirms receipt──▶ released (to seller)
//      │                                     │
//      │                                     ├──both agree to cancel──▶ refunded (to buyer)
//      │                                     │
//      │                                     └──either opens dispute──▶ disputed
//      │                                                                     │
//      │                                          arbitrator decides ──────┤
//      │                                                                     ▼
//      │                                              released / refunded (2-of-3 only)
//      └──any party aborts before funding──▶ aborted
//
// Funds movement always requires `threshold` distinct signatures on a
// transaction created against the multisig wallet. The state machine
// refuses out-of-order operations (e.g. signing before funding,
// releasing twice, arbitrating a 2-of-2 escrow).
//
// Follows the neroshop coding guidelines: snake_case, 4-space indent,
// no Qt dependency in core, header/cpp pair.

#ifndef NEROSHOP_ESCROW_HPP
#define NEROSHOP_ESCROW_HPP

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace neroshop {

enum class escrow_mode {
    escrow_2of3,   // buyer, seller, arbitrator — threshold 2
    multisig_2of2, // buyer, seller — threshold 2
    finalize       // direct payment, no multisig
};

enum class escrow_state {
    created,        // escrow record exists, multisig not yet set up
    keys_exchanged, // multisig wallet ready, waiting for buyer funding
    funded,         // multisig address holds the order amount
    disputed,       // dispute open, waiting for arbitration (2-of-3)
    released,       // funds sent to seller (terminal)
    refunded,       // funds sent back to buyer (terminal)
    aborted         // cancelled before funding (terminal)
};

enum class escrow_party {
    buyer,
    seller,
    arbitrator
};

struct escrow_order {
    std::string order_id;
    escrow_mode mode = escrow_mode::escrow_2of3;
    std::string buyer_address;      // personal (non-multisig) addresses
    std::string seller_address;
    std::string arbitrator_address; // empty for 2-of-2 / finalize
    std::uint64_t amount_atomic = 0; // order total in atomic units (piconero)
};

// Fee for 2-of-3 arbitration: 0.5% of the order total, per the issue.
inline constexpr std::uint64_t ESCROW_ARBITRATION_FEE_NUM = 5;
inline constexpr std::uint64_t ESCROW_ARBITRATION_FEE_DEN = 1000;

std::uint64_t escrow_arbitration_fee(std::uint64_t amount_atomic);

// ---- wallet operations interface --------------------------------------------
//
// One instance wraps one participant's view of the multisig wallet.
// The monero-cpp adapter implements this with monero_wallet calls:
// prepare_multisig / make_multisig / exchange_multisig_keys /
// export_multisig_hex / import_multisig_hex / create_tx (not relayed) /
// sign_multisig_tx_hex / submit_multisig_tx_hex.

struct escrow_wallet_ops {
    virtual ~escrow_wallet_ops() = default;

    // Step 1 of multisig setup: returns this wallet's multisig info hex
    // to share with the other participants.
    virtual bool prepare_multisig(std::string& multisig_info_hex) = 0;

    // Step 2: create the multisig wallet from all participants' info.
    // For 2-of-3 this returns a second-round info hex that must be
    // exchanged once more via exchange_multisig_keys().
    virtual bool make_multisig(const std::vector<std::string>& multisig_info_hexes,
                               int threshold, std::string& next_round_info_hex) = 0;

    // Final key-exchange round (2-of-3). After this, all participants
    // derive the same multisig address.
    virtual bool exchange_multisig_keys(
        const std::vector<std::string>& multisig_info_hexes) = 0;

    virtual bool multisig_address(std::string& address) = 0;

    // Syncs the multisig wallet state (imports other participants'
    // multisig info so balances/outputs are visible). Returns the
    // spendable balance of the multisig wallet in atomic units.
    virtual bool sync_and_balance(const std::vector<std::string>& peer_multisig_hexes,
                                  std::uint64_t& balance_atomic) = 0;

    virtual bool export_multisig_hex(std::string& multisig_hex) = 0;

    // Creates an unsigned (not relayed) multisig transaction paying
    // `destinations` (address -> atomic amount). Outputs the tx hex to
    // be signed by the other participants.
    virtual bool create_unsigned_tx(
        const std::map<std::string, std::uint64_t>& destinations,
        std::string& unsigned_tx_hex) = 0;

    // Adds this wallet's signature. Returns the signed tx hex and
    // whether the signature threshold is now met.
    virtual bool sign_tx(const std::string& unsigned_tx_hex, std::string& signed_tx_hex,
                         bool& threshold_met) = 0;

    // Relays a fully-signed multisig transaction. Returns the tx hash.
    virtual bool submit_tx(const std::string& signed_tx_hex, std::string& tx_hash) = 0;
};

// ---- escrow session -----------------------------------------------------------
//
// One session per order per participant. The three participants run the
// same state machine; messages between them (multisig info hexes, tx
// hexes, signatures) travel over neroshop's existing encrypted DHT
// messaging — see escrow.proto for the wire messages.

class escrow_session {
public:
    escrow_session(escrow_order order, escrow_party local_party,
                   std::shared_ptr<escrow_wallet_ops> wallet);

    escrow_state state() const { return state_; }
    const escrow_order& order() const { return order_; }
    int threshold() const;
    int participant_count() const;

    // --- multisig setup -----------------------------------------------------
    // Produces this participant's multisig info hex to send to peers.
    bool begin_multisig_setup(std::string& my_info_hex);

    // Consumes all participants' info hexes (including our own) and
    // creates the multisig wallet. For 2-of-3, `next_round_info_hex`
    // must be sent to peers and fed to finish_multisig_setup().
    bool create_multisig_wallet(const std::vector<std::string>& all_info_hexes,
                                std::string& next_round_info_hex);

    // 2-of-3 only: consumes the second-round hexes. On success the
    // session moves to keys_exchanged and multisig_address() is valid.
    bool finish_multisig_setup(const std::vector<std::string>& all_next_round_hexes);

    bool multisig_address(std::string& address);

    // --- funding --------------------------------------------------------------
    // Buyer side: after sending `amount_atomic` to the multisig address
    // with their personal wallet, every participant calls this with the
    // peers' exported multisig hexes. Moves to funded once the synced
    // balance covers the order amount. Returns false (state unchanged)
    // while underfunded.
    bool check_funding(const std::vector<std::string>& peer_multisig_hexes);

    // --- settlement -------------------------------------------------------------
    // Builds the release transaction (seller gets amount - fee,
    // arbitrator gets fee in 2-of-3) or the refund transaction (buyer
    // gets amount - fee in 2-of-3, full amount in 2-of-2). The creator
    // signs immediately; the returned hex goes to the co-signer(s).
    bool create_release_tx(std::string& tx_hex);
    bool create_refund_tx(std::string& tx_hex);

    // Adds the local signature to a settlement tx created by a peer.
    // `settlement_kind` is "release" or "refund" so the session can
    // record which outcome the signatures authorize.
    bool sign_settlement_tx(const std::string& tx_hex, bool is_release,
                            std::string& signed_tx_hex);

    // Relays a threshold-signed settlement tx and moves to the matching
    // terminal state. Fails if fewer than `threshold` distinct parties
    // have signed (tracked locally from sign_settlement_tx calls and
    // the creator's implicit signature).
    bool submit_settlement_tx(const std::string& signed_tx_hex, std::string& tx_hash);

    // Records that a peer signed the current settlement tx (call when a
    // signed hex arrives from that peer, before submitting).
    void note_peer_signature(escrow_party party);

    // --- dispute / abort --------------------------------------------------------
    bool open_dispute();   // funded -> disputed (2-of-3 only)
    bool abort();          // created/keys_exchanged -> aborted

    // Destinations for a settlement, exposed for UI display and tests.
    std::map<std::string, std::uint64_t> release_destinations() const;
    std::map<std::string, std::uint64_t> refund_destinations() const;

private:
    bool create_settlement_tx(bool is_release, std::string& tx_hex);

    escrow_order order_;
    escrow_party local_party_;
    std::shared_ptr<escrow_wallet_ops> wallet_;
    escrow_state state_ = escrow_state::created;
    bool setup_started_ = false;
    bool pending_release_ = false;   // settlement tx in flight is a release
    bool settlement_created_ = false;
    std::map<escrow_party, bool> signatures_; // distinct signers of in-flight tx
};

} // namespace neroshop

#endif // NEROSHOP_ESCROW_HPP
