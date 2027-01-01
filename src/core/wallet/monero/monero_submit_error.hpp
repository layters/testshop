#pragma once

#include <string>

namespace neroshop {

// monero-cpp 4cd4dbe wraps commit_tx exceptions with e.what() only.
// tx_rejected::reason() never reaches this boundary. Match the whole message
// so an RPC status quoting an error cannot authorize a replacement.
inline std::string monero_submit_error(const std::string& text) {
    if(text == "Failed to submit multisig tx: transaction was rejected by daemon")
        return "payout_rejected";
    // These checks precede the commit loop in submit_multisig_tx_hex().
    if(text == "This wallet is not multisig" ||
       text == "This wallet is multisig, but not yet finalized" ||
       text == "Failed to parse hex." ||
       text == "Failed to parse multisig tx data" ||
       text == "Not enough signers signed this transaction")
        return "payout_not_sent";
    return "submit_failed"; // including "no connection to daemon" and "daemon is busy"
}

}
