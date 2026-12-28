#pragma once

#ifndef MULTISIG_WALLET_HPP_NEROSHOP
#define MULTISIG_WALLET_HPP_NEROSHOP

// One participant's share of the multisig wallet of one escrow order.
//
// It is never the user's own wallet: every order gets a new wallet with its own
// random keys, its own file and its own password.
//
// The wallet lives in memory. Nothing reaches the disk before save(), so the
// caller decides when a step counts. create_payout(), sign() and submit() are
// the exception: they save by themselves, and the first two do so before they
// return. The one-time nonces behind export_info() have to be gone from the
// disk before a signature made with them leaves this class. Whoever gets two
// signatures made with the same nonce can calculate the key.
//
// For the same reason never put back an older copy of the file once the address
// has been paid. Use restore() with the backup seed instead.

#include "../../market/escrow_types.hpp"
#include "multisig_file.hpp"

#include <daemon/monero_daemon_model.h>
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
#include <wallet/monero_wallet_full.h>
#pragma GCC diagnostic pop

#include <chrono>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace neroshop {

// what() is a fixed code that is safe to log and to show. detail is the text
// from monero, which may contain addresses and amounts: do not log it.
struct MultisigError : std::runtime_error {
    explicit MultisigError(const std::string& code, const std::string& detail = "") : std::runtime_error(code), detail(detail) {}
    std::string detail;
};

struct MultisigWalletConfig {
    std::string path;     // one file per order and participant
    std::string password; // must not be empty
    monero::monero_network_type network = monero::monero_network_type::STAGENET;
    bool regtest = false; // private test chain, needs MAINNET address prefixes
    std::shared_ptr<monero::monero_rpc_connection> daemon;
    // Monero calls multisig experimental and asks for an explicit opt-in.
    // Set this only after the user has been warned about the risk and agreed.
    bool accept_experimental_multisig = false;
};

class MoneroMultisigWallet final : public MultisigWallet {
public:
    static bool exists(const std::string& path);
    // False for integrated addresses too: the payment ID in them cannot be compared with the
    // terms before signing. Check this before accepting the terms, or the payout is stuck later.
    static bool is_payout_address(const std::string& address, monero::monero_network_type network);
    // Refuses to replace an existing file. Needs a daemon, which tells where the scan has to start.
    static std::unique_ptr<MoneroMultisigWallet> create(const MultisigWalletConfig& config);
    static std::unique_ptr<MoneroMultisigWallet> open(const MultisigWalletConfig& config);
    // From backup_seed(), if the file is lost. Signing starts with a new export_info().
    static std::unique_ptr<MoneroMultisigWallet> restore(const MultisigWalletConfig& config, const std::string& backup_seed, uint64_t restore_height);
    ~MoneroMultisigWallet() override; // does not save

    std::string prepare() override;
    std::string make(const std::vector<std::string>& peers, int threshold) override;
    std::string exchange(const std::vector<std::string>& peers) override;
    bool ready() const override;
    std::string address() const override; // empty until ready()

    // Makes earlier unfinished payouts useless, but not one that already has both signatures:
    // that one can be sent until its inputs are spent, whatever the parties agree on later.
    std::string export_info() override;
    void import_info(const std::vector<std::string>& peers) override;
    uint64_t unlocked_balance() override;
    uint64_t locked_balance() override;

    // One export_info() is good for one signature of its author. Of several payouts
    // made from it the author can sign only one, the others end with "export_needed".
    std::string create_payout(const std::vector<Payout>& payouts, bool subtract_fee_from_first) override;
    // Throws for anything a TxSummary cannot show: several transactions, a time lock, a payment ID,
    // surplus empty outputs, or an extra field so long that no node would relay the payout
    TxSummary describe(const std::string& hex) override;
    // Only signs what describe() was called for last, so nothing gets signed unseen.
    // The caller compares that summary with the terms of the order.
    SignResult sign(const std::string& hex) override;
    std::vector<std::string> submit(const std::string& hex) override; // sending the same payout again is harmless
    // For a party that signed or sent the payout, and only as far as its node knows. A payout sent
    // by somebody else shows up once it is mined. One that the node dropped from its pool is
    // Pending for at least 500 seconds after it was sent (monero's own limit), then Missing.
    PayoutState payout_state(const std::vector<std::string>& txids) override;
    void save() override;

    void set_daemon(const std::shared_ptr<monero::monero_rpc_connection>& connection);
    // Secret. The seed of the user's own wallet cannot bring back an escrow wallet, this one can.
    std::string backup_seed() const;
    uint64_t restore_height() const; // belongs to the backup: restore() then skips the older blocks
private:
    MoneroMultisigWallet(const MultisigWalletConfig& config, std::unique_ptr<MultisigFile> file);

    template <typename F> auto guarded(const char * operation, F&& call) const -> decltype(call());
    void require_ready() const;
    void sync();
    MultisigFile::Contents snapshot() const;
    void load(const MultisigFile::Contents& contents);
    TxSummary summarize(const std::string& hex) const;

    MultisigWalletConfig config;
    std::unique_ptr<MultisigFile> file;
    std::unique_ptr<monero::monero_wallet_full> wallet;
    bool reconnect = false; // a failed RPC invalidates the same-node shortcut
    std::string reviewed; // the last transaction describe() accepted
    std::chrono::steady_clock::time_point loaded_at = std::chrono::steady_clock::now();
    mutable std::recursive_mutex mutex;
};

// Opens the escrow wallet called name, or creates it on first use. It takes the
// network and the daemon (with its proxy) from the user's own wallet, and
// derives the file password from that wallet's spend key and the name. The user
// has nothing new to remember and nothing in the database can open the file.
std::unique_ptr<MoneroMultisigWallet> open_escrow_wallet(const monero::monero_wallet_full& main_wallet,
    const std::string& directory, const std::string& name, bool accept_experimental_multisig, bool regtest = false);

}

#endif
