// Puts an EscrowSession and its wallet behind EscrowSessionPort and turns the status into what
// the Orders page shows. Builds without Monero, the tests use it with their own wallets.

#include "escrow_session_adapter.hpp"
#include "escrow_text.hpp"

namespace neroshop {

namespace {

const char * phase_name(EscrowPhase phase) {
    switch(phase) {
        case EscrowPhase::New: return "new";
        case EscrowPhase::KeyExchange: return "key_exchange";
        case EscrowPhase::AddressCheck: return "address_check";
        case EscrowPhase::AwaitingDeposit: return "awaiting_deposit";
        case EscrowPhase::PartlyFunded: return "partly_funded";
        case EscrowPhase::DepositMissing: return "deposit_missing";
        case EscrowPhase::Funded: return "funded";
        case EscrowPhase::Disputed: return "disputed";
        case EscrowPhase::Releasing: return "releasing";
        case EscrowPhase::Refunding: return "refunding";
        case EscrowPhase::Ruling: return "ruling";
        case EscrowPhase::SignedAway: return "signed_away";
        case EscrowPhase::Broadcasting: return "broadcasting";
        case EscrowPhase::Settled: return "settled";
        case EscrowPhase::Halted: return "halted";
    }
    return "";
}

class SessionAdapter : public EscrowSessionPort {
public:
    std::unique_ptr<MultisigWallet> wallet; // must outlive the session
    std::unique_ptr<EscrowSession> inner;
    EscrowWalletSource source;

    std::vector<EscrowMessage> start() override { return inner->start(); }
    std::vector<EscrowMessage> resend() override { return inner->resend(); }
    std::vector<EscrowMessage> on_message(const EscrowMessage& m, const std::string& sender) override { return inner->on_message(m, sender); }
    std::vector<EscrowMessage> approve_release() override { return inner->approve_release(); }
    std::vector<EscrowMessage> request_refund() override { return inner->request_refund(); }
    std::vector<EscrowMessage> open_dispute() override { return inner->open_dispute(); }
    std::vector<EscrowMessage> rule_dispute(EscrowRole winner) override { return inner->rule_dispute(winner); }
    std::vector<EscrowMessage> confirm_ruling() override { return inner->confirm_ruling(); }
    std::vector<EscrowMessage> cancel_attempt() override { return inner->cancel_attempt(); }
    std::string serialize() const override { return inner->serialize(); }
    bool needs_reload() const override { return inner->needs_reload(); }
    std::string backup_seed() const override { return source.backup_seed ? source.backup_seed(*wallet) : ""; }

    std::vector<EscrowMessage> poll() override {
        if(source.refresh) source.refresh(*wallet);
        return inner->poll();
    }

    EscrowSessionStatus status() const override {
        const EscrowStatus s = inner->status();
        EscrowSessionStatus out;
        out.state = s.text;
        // Keep the confirmation count or the qualification that this is a peer report.
        if(s.phase == EscrowPhase::Settled) {
            if(s.outcome == "release") out.state += " (Release to the seller)";
            else if(s.outcome == "refund") out.state += escrow_text::refund;
            else if(s.outcome == "ruling:buyer") out.state += escrow_text::ruling_buyer;
            else if(s.outcome == "ruling:seller") out.state += escrow_text::ruling_seller;
        }
        if(s.may_ship && s.outcome.empty()) {
            if(out.state.back() != '.') out.state += ".";
            out.state += escrow_text::ship;
        }
        out.address = s.deposit_address;
        if(s.phase == EscrowPhase::Halted) out.alarm = s.text;
        const auto add = [&out](const std::string& note) { if(!note.empty()) out.notice += (out.notice.empty() ? "" : "; ") + note; };
        add(s.warning);
        for(const auto& alert : s.alerts) add(alert.code + " (" + alert.from + ")");
        if(!s.last_error.empty()) add("retrying: " + s.last_error);
        out.needs_confirmation = s.needs_confirmation;
        out.actions = s.actions;
        out.phase = phase_name(s.phase);
        out.hint = s.hint;
        out.may_ship = s.may_ship;
        out.finished = s.finished; // not at Settled: a payout can still vanish before 10 confirmations
        return out;
    }
};

}

EscrowSessionFactory make_escrow_session_factory(EscrowWalletSource wallets, EscrowPolicy policy, EscrowSession::Clock clock) {
    return [wallets, policy, clock](const EscrowTerms& terms, EscrowRole role, const std::string& saved, EscrowPersist persist) {
        if(saved.empty()) validate_escrow_terms(terms, policy); // before a wallet file is made
        auto adapter = std::make_unique<SessionAdapter>();
        adapter->wallet = wallets.open(terms, role, saved.empty());
        if(!adapter->wallet) return std::unique_ptr<EscrowSessionPort>();
        adapter->source = wallets;
        adapter->inner = saved.empty()
            ? std::make_unique<EscrowSession>(terms, role, *adapter->wallet, std::move(persist), policy, clock)
            : EscrowSession::restore(saved, terms, role, *adapter->wallet, std::move(persist), policy, clock); // with the rules stored in `saved`
        return std::unique_ptr<EscrowSessionPort>(std::move(adapter));
    };
}

}
