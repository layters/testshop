// escrow_monero_cpp.cpp
//
// monero-cpp adapter for escrow_wallet_ops. This is the only file that
// talks to monero-cpp directly; escrow.cpp (the state machine) stays
// testable without a daemon. Method names follow the monero-cpp /
// monero-ts wallet API (prepare_multisig, make_multisig,
// exchange_multisig_keys, export_multisig_hex, import_multisig_hex,
// create_tx with do_not_relay, sign_multisig_tx_hex,
// submit_multisig_tx_hex). If a bundled monero-cpp revision renames a
// call, this file is the single place to adjust.

#include "escrow.hpp"

#include "monero_wallet_full.h"

namespace neroshop {
namespace {

class monero_cpp_escrow_wallet : public escrow_wallet_ops {
public:
    // Takes ownership of an opened, synced monero_wallet_full whose
    // primary address is this participant's personal address. The
    // wallet becomes the multisig wallet after make_multisig().
    explicit monero_cpp_escrow_wallet(monero_wallet* wallet) : wallet_(wallet) {}

    ~monero_cpp_escrow_wallet() override {
        if (wallet_ != nullptr) {
            wallet_->close(true);
            delete wallet_;
            wallet_ = nullptr;
        }
    }

    bool prepare_multisig(std::string& multisig_info_hex) override {
        try {
            multisig_info_hex = wallet_->prepare_multisig();
            return !multisig_info_hex.empty();
        } catch (const std::exception&) {
            return false;
        }
    }

    bool make_multisig(const std::vector<std::string>& multisig_info_hexes,
                       int threshold, std::string& next_round_info_hex) override {
        try {
            next_round_info_hex =
                wallet_->make_multisig(multisig_info_hexes, threshold, "");
            return true;
        } catch (const std::exception&) {
            return false;
        }
    }

    bool exchange_multisig_keys(
        const std::vector<std::string>& multisig_info_hexes) override {
        try {
            wallet_->exchange_multisig_keys(multisig_info_hexes, "");
            return true;
        } catch (const std::exception&) {
            return false;
        }
    }

    bool multisig_address(std::string& address) override {
        try {
            address = wallet_->get_primary_address();
            return !address.empty();
        } catch (const std::exception&) {
            return false;
        }
    }

    bool sync_and_balance(const std::vector<std::string>& peer_multisig_hexes,
                          std::uint64_t& balance_atomic) override {
        try {
            for (const std::string& hex : peer_multisig_hexes) {
                wallet_->import_multisig_hex({hex});
            }
            wallet_->sync();
            balance_atomic = wallet_->get_balance();
            return true;
        } catch (const std::exception&) {
            return false;
        }
    }

    bool export_multisig_hex(std::string& multisig_hex) override {
        try {
            multisig_hex = wallet_->export_multisig_hex();
            return !multisig_hex.empty();
        } catch (const std::exception&) {
            return false;
        }
    }

    bool create_unsigned_tx(
        const std::map<std::string, std::uint64_t>& destinations,
        std::string& unsigned_tx_hex) override {
        try {
            monero_tx_config config;
            config.set_do_not_relay(true);
            for (const auto& entry : destinations) {
                config.add_destination(entry.first, entry.second);
            }
            monero_tx* tx = wallet_->create_tx(config);
            if (tx == nullptr) {
                return false;
            }
            unsigned_tx_hex = tx->get_multisig_tx_hex();
            monero_utils::free(tx);
            return !unsigned_tx_hex.empty();
        } catch (const std::exception&) {
            return false;
        }
    }

    bool sign_tx(const std::string& unsigned_tx_hex, std::string& signed_tx_hex,
                 bool& threshold_met) override {
        try {
            monero_multisig_sign_result result =
                wallet_->sign_multisig_tx_hex(unsigned_tx_hex);
            signed_tx_hex = result.get_signed_tx_hex();
            threshold_met = result.is_signed();
            return !signed_tx_hex.empty();
        } catch (const std::exception&) {
            return false;
        }
    }

    bool submit_tx(const std::string& signed_tx_hex, std::string& tx_hash) override {
        try {
            tx_hash = wallet_->submit_multisig_tx_hex(signed_tx_hex);
            return !tx_hash.empty();
        } catch (const std::exception&) {
            return false;
        }
    }

private:
    monero_wallet* wallet_ = nullptr;
};

} // namespace

std::shared_ptr<escrow_wallet_ops> make_monero_cpp_escrow_wallet(monero_wallet* wallet) {
    return std::make_shared<monero_cpp_escrow_wallet>(wallet);
}

} // namespace neroshop
