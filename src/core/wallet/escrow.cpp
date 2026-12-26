// escrow.cpp — see escrow.hpp for the lifecycle description.

#include "escrow.hpp"

namespace neroshop {

std::uint64_t escrow_arbitration_fee(std::uint64_t amount_atomic) {
    // 0.5%, rounded down; the seller/buyer absorbs the remainder.
    return (amount_atomic * ESCROW_ARBITRATION_FEE_NUM) / ESCROW_ARBITRATION_FEE_DEN;
}

escrow_session::escrow_session(escrow_order order, escrow_party local_party,
                               std::shared_ptr<escrow_wallet_ops> wallet)
    : order_(std::move(order)), local_party_(local_party), wallet_(std::move(wallet)) {}

int escrow_session::threshold() const {
    return 2; // both 2-of-2 and 2-of-3 settle with 2 signatures
}

int escrow_session::participant_count() const {
    return order_.mode == escrow_mode::escrow_2of3 ? 3 : 2;
}

bool escrow_session::begin_multisig_setup(std::string& my_info_hex) {
    if (order_.mode == escrow_mode::finalize || state_ != escrow_state::created ||
        setup_started_) {
        return false;
    }
    if (!wallet_->prepare_multisig(my_info_hex)) {
        return false;
    }
    setup_started_ = true;
    return true;
}

bool escrow_session::create_multisig_wallet(
    const std::vector<std::string>& all_info_hexes, std::string& next_round_info_hex) {
    if (!setup_started_ || state_ != escrow_state::created) {
        return false;
    }
    if (static_cast<int>(all_info_hexes.size()) != participant_count()) {
        return false;
    }
    if (!wallet_->make_multisig(all_info_hexes, threshold(), next_round_info_hex)) {
        return false;
    }
    if (order_.mode == escrow_mode::multisig_2of2) {
        state_ = escrow_state::keys_exchanged; // 2-of-2 needs one round
    }
    return true;
}

bool escrow_session::finish_multisig_setup(
    const std::vector<std::string>& all_next_round_hexes) {
    if (order_.mode != escrow_mode::escrow_2of3 || !setup_started_ ||
        state_ != escrow_state::created) {
        return false;
    }
    if (static_cast<int>(all_next_round_hexes.size()) != participant_count()) {
        return false;
    }
    if (!wallet_->exchange_multisig_keys(all_next_round_hexes)) {
        return false;
    }
    state_ = escrow_state::keys_exchanged;
    return true;
}

bool escrow_session::multisig_address(std::string& address) {
    if (state_ == escrow_state::created) {
        return false;
    }
    return wallet_->multisig_address(address);
}

bool escrow_session::check_funding(
    const std::vector<std::string>& peer_multisig_hexes) {
    if (state_ != escrow_state::keys_exchanged) {
        return false;
    }
    std::uint64_t balance = 0;
    if (!wallet_->sync_and_balance(peer_multisig_hexes, balance)) {
        return false;
    }
    if (balance < order_.amount_atomic) {
        return false; // still underfunded; caller retries after sync
    }
    state_ = escrow_state::funded;
    return true;
}

std::map<std::string, std::uint64_t> escrow_session::release_destinations() const {
    std::map<std::string, std::uint64_t> destinations;
    if (order_.mode == escrow_mode::escrow_2of3) {
        const std::uint64_t fee = escrow_arbitration_fee(order_.amount_atomic);
        destinations[order_.seller_address] = order_.amount_atomic - fee;
        destinations[order_.arbitrator_address] = fee;
    } else {
        destinations[order_.seller_address] = order_.amount_atomic;
    }
    return destinations;
}

std::map<std::string, std::uint64_t> escrow_session::refund_destinations() const {
    std::map<std::string, std::uint64_t> destinations;
    if (order_.mode == escrow_mode::escrow_2of3) {
        const std::uint64_t fee = escrow_arbitration_fee(order_.amount_atomic);
        destinations[order_.buyer_address] = order_.amount_atomic - fee;
        destinations[order_.arbitrator_address] = fee;
    } else {
        destinations[order_.buyer_address] = order_.amount_atomic;
    }
    return destinations;
}

bool escrow_session::create_settlement_tx(bool is_release, std::string& tx_hex) {
    if (state_ != escrow_state::funded && state_ != escrow_state::disputed) {
        return false;
    }
    // In a dispute, only the arbitrator may create the settlement tx;
    // buyer/seller creation is allowed in the undisputed funded state.
    if (state_ == escrow_state::disputed && local_party_ != escrow_party::arbitrator) {
        return false;
    }
    const auto destinations = is_release ? release_destinations() : refund_destinations();
    std::string unsigned_hex;
    if (!wallet_->create_unsigned_tx(destinations, unsigned_hex)) {
        return false;
    }
    bool threshold_met = false;
    if (!wallet_->sign_tx(unsigned_hex, tx_hex, threshold_met)) {
        return false;
    }
    pending_release_ = is_release;
    settlement_created_ = true;
    signatures_.clear();
    signatures_[local_party_] = true; // creator signs immediately
    return true;
}

bool escrow_session::create_release_tx(std::string& tx_hex) {
    return create_settlement_tx(true, tx_hex);
}

bool escrow_session::create_refund_tx(std::string& tx_hex) {
    return create_settlement_tx(false, tx_hex);
}

bool escrow_session::sign_settlement_tx(const std::string& tx_hex, bool is_release,
                                        std::string& signed_tx_hex) {
    if (state_ != escrow_state::funded && state_ != escrow_state::disputed) {
        return false;
    }
    bool threshold_met = false;
    if (!wallet_->sign_tx(tx_hex, signed_tx_hex, threshold_met)) {
        return false;
    }
    if (!settlement_created_) {
        pending_release_ = is_release;
        settlement_created_ = true;
        signatures_.clear();
    }
    signatures_[local_party_] = true;
    return true;
}

void escrow_session::note_peer_signature(escrow_party party) {
    if (settlement_created_) {
        signatures_[party] = true;
    }
}

bool escrow_session::submit_settlement_tx(const std::string& signed_tx_hex,
                                          std::string& tx_hash) {
    if (!settlement_created_) {
        return false;
    }
    if (state_ != escrow_state::funded && state_ != escrow_state::disputed) {
        return false;
    }
    if (static_cast<int>(signatures_.size()) < threshold()) {
        return false; // not enough distinct signers yet
    }
    if (!wallet_->submit_tx(signed_tx_hex, tx_hash)) {
        return false;
    }
    state_ = pending_release_ ? escrow_state::released : escrow_state::refunded;
    settlement_created_ = false;
    signatures_.clear();
    return true;
}

bool escrow_session::open_dispute() {
    if (order_.mode != escrow_mode::escrow_2of3 || state_ != escrow_state::funded) {
        return false;
    }
    if (local_party_ == escrow_party::arbitrator) {
        return false; // only buyer/seller open disputes
    }
    state_ = escrow_state::disputed;
    // Any in-flight undisputed settlement is void once disputed; the
    // arbitrator creates a fresh one.
    settlement_created_ = false;
    signatures_.clear();
    return true;
}

bool escrow_session::abort() {
    if (state_ != escrow_state::created && state_ != escrow_state::keys_exchanged) {
        return false; // funded escrows settle, they do not abort
    }
    state_ = escrow_state::aborted;
    return true;
}

} // namespace neroshop
