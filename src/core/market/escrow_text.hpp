#pragma once

// Turns the short codes of the escrow session and wallet into sentences for the Orders page.
// Only for display: the code keeps comparing and storing the codes themselves.

#include <map>
#include <string>

namespace neroshop {
namespace escrow_text {

// Closed wallets have no live status. The saved summary is the only outcome available
// for all three participants, including an observer who never signed the payout.
inline constexpr char refund[] = " (Refund to the buyer)";
inline constexpr char ruling_buyer[] = " (Ruling for the buyer)";
inline constexpr char ruling_seller[] = " (Ruling for the seller)";
inline constexpr char ship[] = " You can ship.";

inline bool ends_with(const std::string& summary, const std::string& suffix) {
    return summary.size() >= suffix.size() && summary.compare(summary.size() - suffix.size(), suffix.size(), suffix) == 0;
}

inline bool has_ruling(const std::string& summary) {
    return ends_with(summary, ruling_buyer) || ends_with(summary, ruling_seller);
}

// Anything that is not a known code is returned unchanged, unknown codes get a general warning
inline std::string explain(const std::string& code) {
    static const std::map<std::string, std::string> known {
        // These messages are saved with the order. Keep the original values for older databases.
        { "the arbiter or fee address in this offer is not the one configured here",
          "This offer names a different arbiter or fee address than your settings, so it cannot be accepted. No money has moved. Agree on one arbiter with the buyer." },
        { "the arbiter fee in this offer is not the one configured here",
          "This offer has a different arbiter fee than your app expects, so it cannot be accepted. No money has moved. Decline it and ask the buyer to update neroshop." },
        { "the buyer's version of neroshop has another rule for the arbiter fee, both need the same version",
          "The buyer runs a neroshop version with another arbiter fee rule. No money has moved. Both need the same version." },
        { "no public key for a participant",
          "The key of someone in this order was not found on the network. Try again in a few minutes." },
        { "cannot open the escrow wallet",
          "Cannot open the escrow wallet. Do not pay or ship. Restart neroshop and try again." },
        { "the escrow session is not active yet",
          "This escrow is not ready yet. Wait until all participants have accepted. Do not pay yet." },
        { "this escrow is over or stopped",
          "This escrow is over or stopped, so nothing more was sent." },
        { "the seller sent different terms later, they are ignored",
          "The seller sent different terms later. They are ignored and the agreed terms still apply." },
        { "the seller sent two different sets of terms",
          "The seller sent two different sets of terms. Do not pay. Start a new order." },
        { "another participant uses a newer version of neroshop, update to go on",
          "Someone in this order uses a newer version of neroshop. Update neroshop to go on." },
        { "no arbiter is configured", "Add an arbiter in Settings and sign in again." },
        // A decision that was refused
        { "not_funded", "The escrow does not hold enough money for this yet, so nothing was sent. Wait for the deposit to confirm." },
        { "deposit_still_arriving", "A payment to the escrow is still arriving, so nothing was sent. Try again in about 20 minutes." },
        { "halted", "This escrow stopped during setup. Do not pay. Start a new order." },
        { "setup_not_finished", "The escrow is still being set up, so nothing was sent. Do not pay yet, try again in a few minutes." },
        { "already_settled", "This escrow is already settled, so nothing new was sent." },
        { "payout_already_signed", "The payout is already signed. Keep neroshop open to check it." },
        { "ruling_in_progress", "The arbiter's ruling is being paid out. Wait for it, nothing new was sent." },
        { "payout_lost", "The earlier payout could still go through. Wait for the other signer." },
        { "payout_already_sent", "You already signed a ruling for the other side and it may still be paid, so nothing was sent. You can rule the other way 3 days after that ruling." },
        { "wallet_not_available", "Can’t check the escrow wallet. Check your Monero node connection." },
        { "not_allowed", "Your role in this order cannot do that. Nothing was sent." },
        { "dispute_already_open", "You already opened a dispute. Wait for the arbiter." },
        { "bad_reason", "The dispute reason is too long or has characters that cannot be sent. Shorten it and try again." },
        { "no_dispute", "Nobody has opened a dispute, so there is nothing to rule on." },
        { "nothing_to_confirm", "There is nothing to confirm right now." },
        { "nothing_to_cancel", "There is no pending payout that can be cancelled." },
        // Terms and stored data
        { "bad_terms", "The terms of this order cannot be used for escrow. Do not pay. Start a new order." },
        { "bad_fee", "The arbiter fee is not valid. Do not pay. Check the arbiter settings and start a new order." },
        { "bad_payout_address", "A payout address is not a usable Monero address. Nothing was sent." },
        { "duplicate_payout_address", "Two payouts would go to the same address, so nothing was signed. Do not pay, ask the other side." },
        { "bad_payout_amount", "The payout amount is not valid, so nothing was signed." },
        { "no_payout", "There is nothing to pay out." },
        { "bad_message", "A message about this order could not be read and was not used." },
        { "hash_failed", "neroshop could not check the order data. Restart neroshop. Do not pay or ship until this is gone." },
        { "persist_required", "neroshop cannot save this escrow. Restart neroshop. Do not pay or ship until this is gone." },
        { "reload_needed", "Saving escrow failed. Check that you have free disk space." },
        { "bad_state", "The saved escrow data is damaged or belongs to another order. Do not pay or ship." },
        { "wrong_wallet", "The escrow wallet file does not match this order. Do not pay or ship." },
        // The wallet and its file
        { "escrow_wallet_file_missing", "The escrow wallet file is missing. Do not pay or ship. If you moved it, put that same file back, never an older copy." },
        { "file_missing", "The escrow wallet file is missing. Do not pay or ship. If you moved it, put that same file back, never an older copy." },
        { "file_damaged", "The escrow wallet file is damaged. Do not pay or ship. Keep the file and your backup seed, and ask for help." },
        { "file_in_use", "The escrow wallet file is open elsewhere. Close other copies of neroshop and try again." },
        { "file_read_failed", "The escrow wallet file cannot be read. Check the disk and file permissions. Do not pay or ship until then." },
        { "file_write_failed", "The escrow wallet file cannot be saved. Check that the disk is not full. Do not pay or ship until then." },
        { "file_exists", "An escrow wallet file for this order already exists and was left as it is. Restart neroshop and try again." },
        { "path_missing", "neroshop has no folder for the escrow wallet. Restart neroshop and try again." },
        { "password_missing", "The escrow wallet could not be unlocked. Log in again and retry." },
        { "wrong_password", "The escrow wallet could not be unlocked. Log in with the wallet you used for this order." },
        { "bad_wallet_name", "The escrow wallet of this order cannot be created. Do not pay. Start a new order." },
        { "main_wallet_is_view_only", "Your wallet is view-only and cannot do escrow. Log in with the full wallet." },
        { "main_wallet_not_usable", "Your wallet could not be used for escrow. Log in again and retry." },
        { "experimental_multisig_not_accepted", "Multisig wallets are not switched on, so no escrow wallet was made." },
        { "no_daemon", "The escrow wallet cannot reach a Monero node. Check your connection. neroshop will try again." },
        { "daemon_not_synced", "The escrow wallet or its Monero node is still syncing. Do not pay or ship yet." },
        { "restore_failed", "The escrow wallet could not be restored from the backup seed." },
        // The wallet adapter builds these codes from the operation name.
        { "create_failed", "Could not create the escrow wallet. Do not pay. Check the disk and try again." },
        { "open_failed", "Could not open the escrow wallet. Do not pay or ship. Restart neroshop and try again." },
        { "save_failed", "Could not save the escrow wallet. Check the disk before you continue." },
        { "set_daemon_failed", "Could not connect the escrow wallet to a Monero node. Check your connection." },
        { "prepare_failed", "Could not start setting up the shared wallet. Do not pay yet." },
        { "ready_failed", "Could not check whether the shared wallet is ready. Do not pay yet." },
        { "address_failed", "Could not read the escrow address. Do not pay yet." },
        { "backup_seed_failed", "Could not read the backup seed. Back up the escrow wallet before you pay." },
        { "restore_height_failed", "Could not read the restore height. Back up the escrow wallet before you pay." },
        { "export_info_failed", "Could not prepare the data needed to sign the payout. Keep neroshop open." },
        { "import_info_failed", "Could not read the signing data from the other side. Keep neroshop open." },
        { "unlocked_balance_failed", "Could not check the available balance. Do not pay or ship yet." },
        { "locked_balance_failed", "Could not check for payments still arriving. Do not pay or ship yet." },
        { "describe_failed", "Could not check the payout. Keep neroshop open." },
        { "submit_failed", "We can’t confirm this payout. Do not ship or pay again. Keep neroshop open to retry the same transaction." },
        { "payout_state_failed", "Could not check whether the payout was confirmed. Check your connection." },
        // Payout transactions
        { "import_needed", "The wallet still needs data from the other side. Keep neroshop open and wait." },
        { "export_needed", "The wallet needs fresh signing data. Cancel the pending payout and start it again." },
        { "already_signed", "This wallet has already signed that payout." },
        { "not_enough_signers", "Another participant still has to sign. Wait for them." },
        { "not_enough_money", "Not enough unlocked money in the escrow for this yet. Wait about 20 minutes and try again." },
        { "peer_missing", "Still waiting for the other participants. Do not pay yet." },
        { "create_payout_failed", "The payout could not be built, so nothing was sent. Try again." },
        { "make_failed", "The shared wallet could not be set up. Do not pay. Start a new order." },
        { "exchange_failed", "The shared wallet could not be set up. Do not pay. Start a new order." },
        { "unsupported_group", "The shared wallet could not be set up. Do not pay. Start a new order." },
        { "wrong_group_size", "The shared wallet could not be set up. Do not pay. Start a new order." },
        { "wrong_setup_step", "The shared wallet could not be set up. Do not pay. Start a new order." },
        { "nonces_used", "its signing data was already used" },
        { "network_fee", "the network fee is not acceptable" },
        { "foreign_change", "some of the money would go to an unknown address" },
        { "outputs", "it does not pay the people the order names" },
        { "wrong_address", "it pays to an address the order does not name" },
        { "wrong_amount", "the amounts do not match the order" },
        { "unreadable_tx", "the transaction could not be read" },
        { "unexpected_tx", "the transaction is not what neroshop expects" },
        { "time_locked_tx", "the money would stay locked after the payout" },
        { "payment_id_in_tx", "the transaction carries an unexpected payment ID" },
        { "tx_extra_too_long", "the transaction is too large to be sent" },
        { "not_described", "the transaction was not checked first" },
        { "other_deposit", "it could pay a second time on top of an earlier payout" },
        { "already_paid", "it seems to have been paid already" },
        { "incomplete", "signing did not finish it" },
        { "sign_failed", "the wallet could not sign it" },
        { "conflict", "two different versions of it arrived" },
        { "cancelled", "it was cancelled" },
        { "bad_total", "the amount does not match what is in escrow" },
    };
    const auto found = known.find(code);
    if(found != known.end()) return found->second;
    // Codes are lower case words with underscores, everything else is already a sentence
    if(code.empty() || code.find('_') == std::string::npos || code.find_first_not_of("abcdefghijklmnopqrstuvwxyz_") != std::string::npos) return code;
    return "A wallet step failed (" + code + "). Do not pay or ship until it works. Keep neroshop open or restart it.";
}

// One part of the notice line: "retrying: <step>" or "<alert> (<who>)", everything else is a sentence
inline std::string explain_part(const std::string& part) {
    static const std::string retrying = "retrying: ";
    if(part.compare(0, retrying.size(), retrying) == 0) {
        static const std::map<std::string, std::string> steps {
            { "unlocked_balance", "read the escrow balance" }, { "prepare", "set up the shared wallet" },
            { "ready", "set up the shared wallet" }, { "key_exchange", "set up the shared wallet" },
            { "address", "read the escrow address" }, { "export_info", "prepare the signing data" },
            { "import_info", "read the signing data from the other side" }, { "create_payout", "build the payout" },
            { "describe", "check the payout" }, { "sign", "sign the payout" },
            { "submit", "verify whether the network accepted the payout" }, { "payout_state", "check on the payout" },
        };
        const std::string step = part.substr(retrying.size());
        const auto found = steps.find(step);
        return "Could not " + (found != steps.end() ? found->second : "finish a wallet step (" + step + ")")
            + " yet. neroshop keeps trying, keep it open and check your connection.";
    }
    const size_t open = part.rfind(" (");
    if(open == std::string::npos) return explain(part);
    const std::string code = part.substr(0, open), tail = part.substr(open);
    if(tail != " (buyer)" && tail != " (seller)" && tail != " (arbiter)") return part;
    const std::string who = "the " + tail.substr(2, tail.size() - 3), Who = "The " + tail.substr(2, tail.size() - 3);
    const size_t colon = code.find(':');
    const std::string kind = code.substr(0, colon), detail = colon == std::string::npos ? "" : code.substr(colon + 1);

    if(kind == "terms_mismatch") return Who + " sent a message about different terms. It was ignored.";
    if(kind == "conflict") return detail.compare(0, 6, "setup.") == 0
        ? Who + " sent two different setup messages. Do not pay. Start a new order."
        : Who + " sent two different messages about one payout. If it did not go through, start it again.";
    if(kind == "payout_lost") return "A payout reported by " + who + " was lost before it was confirmed. Check your wallet before you rely on it.";
    if(kind == "nonces_used") return "A payout had to be dropped because its signing data was used up. If the money is still in escrow, start it again.";
    if(kind == "setup_failed") return "Setting up the shared wallet failed. Do not pay. Start a new order.";
    if(kind == "copied_key_exchange") return "Two participants sent the same wallet data, which is not safe. Do not pay. Start a new order.";
    if(kind == "address_mismatch") return Who + " sees a different escrow address. Do not pay. Start a new order.";
    if(kind == "bad_total") return Who + " asked for a payout with the wrong amount. It was not signed.";
    if(kind == "rejected") return Who + " did not sign a payout: " + explain(detail) + ".";
    if(kind == "refused") return "neroshop did not sign a payout from " + who + ": " + explain(detail) + ".";
    if(kind == "own_payout") return "neroshop did not make a payout: " + explain(detail) + ".";
    return "Warning about " + who + " (" + code + "). Check before you pay or ship.";
}

// The notice is a list of parts separated by "; ". The Orders page splits it there again, so keep the separator
inline std::string explain_notice(const std::string& notice) {
    std::string out;
    for(size_t from = 0; from < notice.size();) {
        size_t to = notice.find("; ", from);
        if(to == std::string::npos) to = notice.size();
        const std::string text = explain_part(notice.substr(from, to - from));
        out += (out.empty() ? "" : "; ") + text;
        from = to + 2;
    }
    return out;
}

}
}
