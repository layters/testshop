#pragma once

// Joins the three parts of the escrow: the order integration (EscrowSessionPort),
// the state machine (EscrowSession) and a wallet for each order (MultisigWallet).

#include "escrow_session.hpp"
#include "escrow_session_port.hpp"

namespace monero { class monero_wallet_full; }

namespace neroshop {

struct EscrowWalletSource {
    // Opens the wallet of this order. `is_new` is false once a session was stored, a missing
    // wallet must then be an error: a new one could never spend what was paid to the old one.
    std::function<std::unique_ptr<MultisigWallet>(const EscrowTerms&, EscrowRole, bool is_new)> open;
    std::function<void(MultisigWallet&)> refresh; // optional, before every poll()
    std::function<std::string(const MultisigWallet&)> backup_seed; // optional
};

EscrowSessionFactory make_escrow_session_factory(EscrowWalletSource wallets, EscrowPolicy policy = {},
    EscrowSession::Clock clock = {});

// The real thing: one encrypted wallet file per order in `directory`, opened with a password
// derived from the user's own wallet, on the same network and daemon. Call this only if the
// user switched the experimental escrow on. The main wallet has to outlive the factory.
EscrowSessionFactory default_escrow_session_factory(const monero::monero_wallet_full& main_wallet,
    const std::string& directory, bool regtest = false);

}
