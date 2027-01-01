#pragma once

// What order integration needs from the escrow state machine. The real
// implementation is in escrow_session_adapter.hpp.

#include "escrow_types.hpp"

#include <functional>
#include <memory>

namespace neroshop {

struct EscrowSessionStatus {
    std::string state;   // short human readable state
    std::string address; // multisig address, only once all parties agree on it
    std::string alarm;   // non-empty: the session stopped for good, do not pay or sign
    std::string notice;  // alerts and errors worth showing
    bool needs_confirmation = false; // `state` says what the user has to agree to
    bool finished = false;           // paid out or stopped: the wallet is not needed any more
    // "new", "key_exchange", "address_check", "awaiting_deposit", "partly_funded", "deposit_missing", "funded",
    // "disputed", "releasing", "refunding", "ruling", "signed_away", "broadcasting", "settled" or "halted"
    std::string phase;
    std::vector<std::string> actions; // live decisions, never restored from the database
    std::string hint; // display only, see EscrowStatus
    bool may_ship = false; // live session permission, never restored from text
};

class EscrowSessionPort {
public:
    virtual ~EscrowSessionPort() = default;
    // Each call returns the messages that have to go to the other participants
    virtual std::vector<EscrowMessage> start() = 0;  // calling it again only repeats what may be missing
    virtual std::vector<EscrowMessage> resend() = 0; // same, after a restart
    virtual std::vector<EscrowMessage> on_message(const EscrowMessage& message, const std::string& authenticated_sender) = 0;
    virtual std::vector<EscrowMessage> approve_release() = 0;                // buyer
    virtual std::vector<EscrowMessage> request_refund() = 0;                 // seller
    virtual std::vector<EscrowMessage> open_dispute() = 0;                   // buyer or seller, 2-of-3
    virtual std::vector<EscrowMessage> rule_dispute(EscrowRole winner) = 0;  // arbiter
    virtual std::vector<EscrowMessage> confirm_ruling() = 0;
    virtual std::vector<EscrowMessage> cancel_attempt() = 0;
    virtual std::vector<EscrowMessage> poll() = 0; // wallet sync, funding checks
    virtual EscrowSessionStatus status() const = 0;
    virtual std::string serialize() const = 0;
    virtual bool needs_reload() const { return false; }
    virtual std::string backup_seed() const { return ""; } // secret, brings back the escrow wallet if its file is lost
};

// Stores the serialized session durably before it returns, throws if it cannot
using EscrowPersist = std::function<void(const std::string&)>;

// `saved` is empty for a new session, otherwise the last stored state
using EscrowSessionFactory = std::function<std::unique_ptr<EscrowSessionPort>(
    const EscrowTerms& terms, EscrowRole role, const std::string& saved, EscrowPersist persist)>;

}
