#pragma once

#ifndef MONERO_SIGNATURE_HPP_NEROSHOP
#define MONERO_SIGNATURE_HPP_NEROSHOP

// Stricter than m_is_good alone: who signed for money has to hold the spend key.

#include <exception>
#include <string>
#include <type_traits>

namespace neroshop {

// True if the owner of the spend key signed. wallet2 also calls a signature good that was made with
// the view key, which auditors and watch-only wallets have, and the old format that does not say which
// key was used. `Result` is monero::monero_message_signature_result.
template<typename Result> bool is_spend_key_signature(const Result& result) {
    using Type = std::decay_t<decltype(result.m_signature_type)>;
    return result.m_is_good && !result.m_is_old && result.m_version == 2 && result.m_signature_type == Type::SIGN_WITH_SPEND_KEY;
}

// True if the owner of the Monero address signed. The address comes from the network, and verify_message()
// takes anything that is not an address for a name to look up, so check it first.
// `Wallet` is monero::monero_wallet_full, `is_address` is monero_utils::is_valid_address.
template<typename Wallet, typename IsAddress> bool is_signed_by(const Wallet& wallet, const IsAddress& is_address,
    const std::string& message, const std::string& address, const std::string& signature) {
    try {
        return is_address(address, wallet.get_network_type()) && is_spend_key_signature(wallet.verify_message(message, address, signature));
    } catch(const std::exception&) {
        return false;
    }
}

}
#endif
