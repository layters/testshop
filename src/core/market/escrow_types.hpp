#pragma once

// Shared escrow interface types. The wallet layer implements MultisigWallet,
// the state machine (EscrowSession) only talks to that interface.

#include <cstdint>
#include <string>
#include <vector>

namespace neroshop {

struct Payout { std::string address; uint64_t amount; }; // piconero

struct TxSummary { std::vector<Payout> outputs; uint64_t fee; uint64_t change; bool change_is_ours; std::vector<std::string> inputs; };

struct SignResult { std::string hex; bool complete; std::vector<std::string> txids; }; // txids: known once complete

// Missing: neither in the pool nor in the chain. Final: at least 10 confirmations.
enum class PayoutState { Missing, Pending, Final };

class MultisigWallet {
public:
    virtual ~MultisigWallet() = default;
    virtual std::string prepare() = 0;
    virtual std::string make(const std::vector<std::string>& peers, int threshold) = 0;
    virtual std::string exchange(const std::vector<std::string>& peers) = 0; // empty = no further round
    virtual bool ready() const = 0;
    virtual std::string address() const = 0;
    virtual std::string export_info() = 0;
    virtual void import_info(const std::vector<std::string>& peers) = 0;
    virtual uint64_t unlocked_balance() = 0;
    virtual uint64_t locked_balance() = 0; // arrived, but not spendable yet; as of the last unlocked_balance()
    virtual std::string create_payout(const std::vector<Payout>&, bool subtract_fee_from_first) = 0; // does not relay
    virtual TxSummary describe(const std::string& hex) = 0;
    virtual SignResult sign(const std::string& hex) = 0;
    virtual std::vector<std::string> submit(const std::string& hex) = 0;
    virtual PayoutState payout_state(const std::vector<std::string>& txids) = 0; // throws if the node cannot be asked
    virtual void save() = 0;
};

enum class EscrowMode { TwoOfTwo, TwoOfThree };
enum class EscrowRole { Buyer, Seller, Arbiter };

struct EscrowTerms {
    std::string order_id;
    EscrowMode mode = EscrowMode::TwoOfTwo;
    uint64_t amount = 0;
    std::string buyer_id, seller_id, arbiter_id; // arbiter is empty for 2-of-2
    std::string seller_payout, buyer_refund, arbiter_fee_address;
    uint64_t arbiter_fee = 0;
    int64_t created_at = 0;
};

constexpr int escrow_message_version = 1;

struct EscrowMessage {
    int version = escrow_message_version;
    std::string order_id, terms_hash, type, sender_id;
    uint32_t round = 0;
    std::string payload;
};

}
