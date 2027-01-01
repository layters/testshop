// default_escrow_session_factory(): the adapter with real Monero wallets. Kept apart so that
// everything else builds without monero-cpp.

#include "escrow_session_adapter.hpp"

#include "../wallet/monero/multisig_wallet.hpp"
#include "escrow_envelope.hpp"

namespace neroshop {

EscrowSessionFactory default_escrow_session_factory(const monero::monero_wallet_full& main_wallet,
    const std::string& directory, bool regtest) {
    EscrowWalletSource source;
    source.open = [&main_wallet, directory, regtest](const EscrowTerms& terms, EscrowRole, bool is_new) -> std::unique_ptr<MultisigWallet> {
        for(const std::string& address : { terms.buyer_refund, terms.seller_payout, terms.arbiter_fee_address }) {
            if(is_new && !address.empty() && !MoneroMultisigWallet::is_payout_address(address, main_wallet.get_network_type())) throw EscrowError("bad_payout_address");
        }
        // Order ids come from the network and may repeat. This name is unique for these terms and this user.
        const std::string name = escrow_hash("escrow wallet:" + escrow_negotiation_hash(terms) + ":" + main_wallet.get_primary_address());
        if(!is_new && !MoneroMultisigWallet::exists(directory + "/" + name + ".escrow")) throw EscrowError("escrow_wallet_file_missing");
        return open_escrow_wallet(main_wallet, directory, name, true, regtest);
    };
    source.refresh = [&main_wallet](MultisigWallet& wallet) { // the user may have picked another node
        static_cast<MoneroMultisigWallet&>(wallet).set_daemon(main_wallet.get_daemon_connection());
    };
    source.backup_seed = [](const MultisigWallet& wallet) {
        const auto& escrow = static_cast<const MoneroMultisigWallet&>(wallet);
        return "restore height " + std::to_string(escrow.restore_height()) + "\n" + escrow.backup_seed();
    };
    return make_escrow_session_factory(std::move(source));
}

}
