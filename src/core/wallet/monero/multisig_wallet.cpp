#include "multisig_wallet.hpp"
#include "monero_submit_error.hpp"

#include <utils/monero_utils.h>

#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>

#include <algorithm>
#include <cctype>
#include <limits>
#include <set>

namespace neroshop {

namespace {

constexpr size_t max_tx_hex_size = 8 * 1024 * 1024;
constexpr size_t max_tx_extra_size = 1060; // MAX_TX_EXTRA_SIZE of monero: nodes do not relay more
constexpr size_t integrated_address_size = 106;
constexpr uint64_t final_confirmations = 10;
constexpr auto pool_recheck_interval = std::chrono::minutes(10);

void wipe(std::string& secret) {
    if(!secret.empty()) OPENSSL_cleanse(&secret[0], secret.size());
    secret.clear();
}

struct Wiper {
    std::string& secret;
    ~Wiper() { wipe(secret); }
};

// monero-cpp transactions point at themselves and are never released otherwise
struct TxReleaser {
    std::vector<std::shared_ptr<monero::monero_tx_wallet>> txs;
    ~TxReleaser() { for(const auto& tx : txs) try { monero_utils::free(std::static_pointer_cast<monero::monero_tx>(tx)); } catch(...) {} }
};

// Turns the error text of monero into a fixed code
std::string code_for(const std::string& operation, std::string text) {
    if(operation == "submit") return monero_submit_error(text);
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    static const std::vector<std::pair<const char *, const char *>> known {
        { "invalid password", "wrong_password" },
        { "no connection to daemon", "no_daemon" },
        { "not connected to daemon", "no_daemon" },
        { "import multisig data", "import_needed" },
        { "export fresh multisig data", "export_needed" },
        { "already signed by this private key", "already_signed" },
        { "already fully signed", "already_signed" },
        { "not enough signers", "not_enough_signers" },
        { "not enough money", "not_enough_money" },
        { "not enough unlocked money", "not_enough_money" },
        { "tx not possible", "not_enough_money" },
        { "multisig info from more participants", "peer_missing" },
    };
    for(const auto& entry : known) if(text.find(entry.first) != std::string::npos) return entry.second;
    return operation + "_failed";
}

}
//-----------------------------------------------------------------------------
template <typename F> auto MoneroMultisigWallet::guarded(const char * operation, F&& call) const -> decltype(call()) {
    std::lock_guard<std::recursive_mutex> guard(mutex);
    try { return call(); }
    catch(const MultisigError&) { throw; }
    catch(const MultisigFileError& error) { throw MultisigError(error.what()); }
    catch(const std::exception& error) { throw MultisigError(code_for(operation, error.what()), error.what()); }
}
//-----------------------------------------------------------------------------
bool MoneroMultisigWallet::exists(const std::string& path) { return MultisigFile::exists(path); }
//-----------------------------------------------------------------------------
bool MoneroMultisigWallet::is_payout_address(const std::string& address, monero::monero_network_type network) {
    return address.size() != integrated_address_size && monero_utils::is_valid_address(address, network);
}
//-----------------------------------------------------------------------------
MoneroMultisigWallet::MoneroMultisigWallet(const MultisigWalletConfig& config, std::unique_ptr<MultisigFile> file)
    : config(config), file(std::move(file)) {}
//-----------------------------------------------------------------------------
MoneroMultisigWallet::~MoneroMultisigWallet() {
    try { if(wallet) wallet->close(false); } catch(...) {}
    wipe(config.password);
}
//-----------------------------------------------------------------------------
static std::unique_ptr<MultisigFile> lock_file(const MultisigWalletConfig& config) {
    if(!config.accept_experimental_multisig) throw MultisigError("experimental_multisig_not_accepted");
    if(config.password.empty()) throw MultisigError("password_missing");
    if(config.path.empty()) throw MultisigError("path_missing");
    try { return std::make_unique<MultisigFile>(config.path); }
    catch(const MultisigFileError& error) { throw MultisigError(error.what()); }
}
//-----------------------------------------------------------------------------
std::unique_ptr<MoneroMultisigWallet> MoneroMultisigWallet::create(const MultisigWalletConfig& config) {
    std::unique_ptr<MoneroMultisigWallet> self(new MoneroMultisigWallet(config, lock_file(config)));
    self->guarded("create", [&] {
        if(exists(config.path)) throw MultisigError("file_exists");
        monero::monero_wallet_config settings;
        settings.m_path = std::string(); // in memory
        settings.m_password = config.password;
        settings.m_network_type = config.network;
        settings.m_regtest = config.regtest;
        settings.m_server = config.daemon;
        self->wallet.reset(monero::monero_wallet_full::create_wallet(settings));
        if(!self->wallet->is_connected_to_daemon()) throw MultisigError("no_daemon");
        self->file->write(self->snapshot()); // the keys behind prepare() must not get lost
    });
    return self;
}
//-----------------------------------------------------------------------------
std::unique_ptr<MoneroMultisigWallet> MoneroMultisigWallet::open(const MultisigWalletConfig& config) {
    std::unique_ptr<MoneroMultisigWallet> self(new MoneroMultisigWallet(config, lock_file(config)));
    self->guarded("open", [&] { self->load(self->file->read()); });
    return self;
}
//-----------------------------------------------------------------------------
std::unique_ptr<MoneroMultisigWallet> MoneroMultisigWallet::restore(const MultisigWalletConfig& config, const std::string& backup_seed, uint64_t restore_height) {
    std::unique_ptr<MoneroMultisigWallet> self(new MoneroMultisigWallet(config, lock_file(config)));
    self->guarded("restore", [&] {
        if(exists(config.path)) throw MultisigError("file_exists");
        if(backup_seed.empty()) throw MultisigError("restore_failed");
        monero::monero_wallet_config settings;
        settings.m_path = std::string();
        settings.m_password = config.password;
        settings.m_network_type = config.network;
        settings.m_regtest = config.regtest;
        settings.m_server = config.daemon;
        settings.m_seed = backup_seed;
        settings.m_is_multisig = true;
        settings.m_restore_height = restore_height;
        self->wallet.reset(monero::monero_wallet_full::create_wallet(settings));
        self->require_ready();
        self->file->write(self->snapshot());
    });
    return self;
}
//-----------------------------------------------------------------------------
MultisigFile::Contents MoneroMultisigWallet::snapshot() const {
    return { wallet->get_keys_file_buffer(epee::wipeable_string(config.password), false), wallet->get_cache_file_buffer() };
}
//-----------------------------------------------------------------------------
void MoneroMultisigWallet::load(const MultisigFile::Contents& contents) {
    std::unique_ptr<monero::monero_wallet_full> loaded(monero::monero_wallet_full::open_wallet_data(config.password,
        config.network, contents.keys, contents.cache, config.daemon, nullptr, config.regtest));
    if(wallet) wallet->close(false);
    wallet = std::move(loaded);
    loaded_at = std::chrono::steady_clock::now();
    reviewed.clear();
}
//-----------------------------------------------------------------------------
void MoneroMultisigWallet::save() { guarded("save", [&] { file->write(snapshot()); }); }
//-----------------------------------------------------------------------------
void MoneroMultisigWallet::set_daemon(const std::shared_ptr<monero::monero_rpc_connection>& connection) {
    guarded("set_daemon", [&] {
        const auto same = [](const monero::monero_rpc_connection& a, const monero::monero_rpc_connection& b) {
            return a.m_uri == b.m_uri && a.m_username == b.m_username && a.m_password == b.m_password && a.m_proxy_uri == b.m_proxy_uri; };
        if(!reconnect && connection && config.daemon && same(*connection, *config.daemon)) return;
        reconnect = true; // a failed switch may also have closed the previous connection
        wallet->set_daemon_connection(connection);
        config.daemon = connection;
        reconnect = false;
    });
}
//-----------------------------------------------------------------------------
// monero-cpp quietly skips the sync if it thinks that the daemon is still catching
// up. The balance would then look final although it is old. It also thinks so by
// mistake: it remembers the height and the target height of the daemon for 30
// seconds each, but not for the same 30 seconds, and compares an old height with a
// newer target. By then both are fresh, so the next try gets it right.
void MoneroMultisigWallet::sync() {
    // On any failure (including a throw from monero-cpp), reapply the main wallet's
    // current node at the next poll. Never spin on a disconnected daemon here.
    reconnect = true;
    if(!wallet->is_connected_to_daemon()) throw MultisigError("no_daemon");
    for(int attempt = 0; attempt < 3; ++attempt) {
        if(!wallet->is_daemon_synced()) continue;
        wallet->sync();
        if(wallet->get_height() >= wallet->get_daemon_height()) {
            reconnect = false;
            return;
        }
    }
    throw MultisigError("daemon_not_synced");
}
//-----------------------------------------------------------------------------
void MoneroMultisigWallet::require_ready() const {
    const auto info = wallet->get_multisig_info();
    if(!info.m_is_multisig || !info.m_is_ready) throw MultisigError("setup_not_finished");
}
//-----------------------------------------------------------------------------
std::string MoneroMultisigWallet::prepare() {
    return guarded("prepare", [&] { return wallet->prepare_multisig(); }); // turns on monero's experimental flag
}
//-----------------------------------------------------------------------------
std::string MoneroMultisigWallet::make(const std::vector<std::string>& peers, int threshold) {
    return guarded("make", [&] {
        if(threshold != 2 || peers.empty() || peers.size() > 2) throw MultisigError("unsupported_group"); // 2-of-2 and 2-of-3
        const auto before = snapshot();
        try {
            wallet->prepare_multisig(); // after a restart the experimental flag is off again
            std::string message = wallet->make_multisig(peers, threshold, config.password);
            // monero skips our own message and then makes a smaller group without an error
            const auto info = wallet->get_multisig_info();
            if(info.m_num_participants != peers.size() + 1 || info.m_threshold != static_cast<uint32_t>(threshold)) throw MultisigError("wrong_group_size");
            if(message.empty()) throw MultisigError("make_failed");
            return message;
        } catch(...) { load(before); throw; }
    });
}
//-----------------------------------------------------------------------------
std::string MoneroMultisigWallet::exchange(const std::vector<std::string>& peers) {
    return guarded("exchange", [&] {
        const auto info = wallet->get_multisig_info();
        if(!info.m_is_multisig || info.m_is_ready) throw MultisigError("wrong_setup_step");
        if(peers.size() + 1 != info.m_num_participants) throw MultisigError("peer_missing");
        const auto before = snapshot();
        try {
            const auto result = wallet->exchange_multisig_keys(peers, config.password);
            if(wallet->get_multisig_info().m_is_ready) return std::string();
            if(!result.m_multisig_hex || result.m_multisig_hex->empty()) throw MultisigError("exchange_failed");
            return std::string(*result.m_multisig_hex);
        } catch(...) { load(before); throw; }
    });
}
//-----------------------------------------------------------------------------
bool MoneroMultisigWallet::ready() const {
    return guarded("ready", [&] {
        const auto info = wallet->get_multisig_info();
        return info.m_is_multisig && info.m_is_ready;
    });
}
//-----------------------------------------------------------------------------
// Before the last round the wallet still shows an address nobody can spend from together
std::string MoneroMultisigWallet::address() const {
    return guarded("address", [&] { return ready() ? wallet->get_primary_address() : std::string(); });
}
//-----------------------------------------------------------------------------
std::string MoneroMultisigWallet::backup_seed() const {
    return guarded("backup_seed", [&] { require_ready(); return wallet->get_seed(); });
}
//-----------------------------------------------------------------------------
uint64_t MoneroMultisigWallet::restore_height() const {
    return guarded("restore_height", [&] { return wallet->get_restore_height(); });
}
//-----------------------------------------------------------------------------
std::string MoneroMultisigWallet::export_info() {
    return guarded("export_info", [&] {
        require_ready();
        sync();
        return wallet->export_multisig_hex();
    });
}
//-----------------------------------------------------------------------------
void MoneroMultisigWallet::import_info(const std::vector<std::string>& peers) {
    guarded("import_info", [&] {
        require_ready();
        sync(); // the data only covers outputs this wallet has already seen
        wallet->import_multisig_hex(peers);
    });
}
//-----------------------------------------------------------------------------
uint64_t MoneroMultisigWallet::unlocked_balance() {
    return guarded("unlocked_balance", [&] {
        require_ready();
        sync();
        return wallet->get_unlocked_balance(0); // payouts are made from this account
    });
}
//-----------------------------------------------------------------------------
uint64_t MoneroMultisigWallet::locked_balance() {
    return guarded("locked_balance", [&] {
        require_ready();
        const uint64_t all = wallet->get_balance(0), unlocked = wallet->get_unlocked_balance(0);
        return all > unlocked ? all - unlocked : 0;
    });
}
//-----------------------------------------------------------------------------
std::string MoneroMultisigWallet::create_payout(const std::vector<Payout>& payouts, bool subtract_fee_from_first) {
    return guarded("create_payout", [&] {
        require_ready();
        if(payouts.empty()) throw MultisigError("no_payout");
        monero::monero_tx_config settings;
        settings.m_account_index = 0;
        settings.m_relay = false;
        settings.m_can_split = false;
        if(subtract_fee_from_first) settings.m_subtract_fee_from = { 0 };
        std::set<std::string> addresses;
        uint64_t total = 0;
        for(const Payout& payout : payouts) {
            if(!is_payout_address(payout.address, config.network)) throw MultisigError("bad_payout_address");
            if(!addresses.insert(payout.address).second) throw MultisigError("duplicate_payout_address");
            if(payout.amount == 0 || payout.amount > std::numeric_limits<uint64_t>::max() - total) throw MultisigError("bad_payout_amount");
            total += payout.amount;
            settings.m_destinations.push_back(std::make_shared<monero::monero_destination>(payout.address, payout.amount));
        }
        const auto tx = wallet->create_tx(settings);
        TxReleaser release { { tx } };
        std::string hex;
        if(tx && tx->m_tx_set && tx->m_tx_set->m_multisig_tx_hex) hex = *tx->m_tx_set->m_multisig_tx_hex;
        file->write(snapshot()); // monero dropped the nonces of our last export_info(), the file has to follow
        if(hex.empty()) throw MultisigError("create_payout_failed");

        const TxSummary made = summarize(hex);
        std::vector<Payout> left = payouts;
        if(subtract_fee_from_first) {
            if(left[0].amount <= made.fee) throw MultisigError("create_payout_failed");
            left[0].amount -= made.fee;
        }
        for(const Payout& output : made.outputs) {
            const auto match = std::find_if(left.begin(), left.end(), [&](const Payout& p) { return p.address == output.address && p.amount == output.amount; });
            if(match == left.end()) throw MultisigError("create_payout_failed");
            left.erase(match);
        }
        if(!left.empty() || !made.change_is_ours) throw MultisigError("create_payout_failed");
        return hex;
    });
}
//-----------------------------------------------------------------------------
TxSummary MoneroMultisigWallet::summarize(const std::string& hex) const {
    if(hex.empty() || hex.size() > max_tx_hex_size) throw MultisigError("unreadable_tx");
    monero::monero_tx_set request;
    request.m_multisig_tx_hex = hex;
    monero::monero_tx_set set;
    try { set = wallet->describe_tx_set(request); }
    catch(const std::exception& error) { throw MultisigError("unreadable_tx", error.what()); }
    TxReleaser release { set.m_txs };
    if(set.m_txs.size() != 1 || !set.m_txs[0]) throw MultisigError("unexpected_tx");
    const monero::monero_tx_wallet& tx = *set.m_txs[0];
    if(!tx.m_input_sum || !tx.m_output_sum || !tx.m_outgoing_transfer || !tx.m_extra_hex) throw MultisigError("unreadable_tx");
    if(*tx.m_output_sum > *tx.m_input_sum) throw MultisigError("unexpected_tx");
    if(tx.m_unlock_time && *tx.m_unlock_time != 0) throw MultisigError("time_locked_tx");
    if(tx.m_payment_id && tx.m_payment_id->find_first_not_of('0') != std::string::npos) throw MultisigError("payment_id_in_tx");
    if(tx.m_extra_hex->size() > 2 * max_tx_extra_size) throw MultisigError("tx_extra_too_long"); // could be signed but never sent

    TxSummary summary;
    uint64_t input_sum = 0;
    std::set<std::string> inputs;
    for(const auto& input : tx.m_inputs) {
        if(!input || !input->m_stealth_public_key || !input->m_amount ||
            *input->m_amount > *tx.m_input_sum - input_sum) throw MultisigError("unreadable_tx");
        std::string key = *input->m_stealth_public_key;
        if(key.size() != 64 || key.find_first_not_of("0123456789abcdefABCDEF") != std::string::npos)
            throw MultisigError("unreadable_tx");
        std::transform(key.begin(), key.end(), key.begin(), [](char c) -> char { return c >= 'A' && c <= 'F' ? c + ('a' - 'A') : c; });
        if(!inputs.insert(key).second) throw MultisigError("unreadable_tx");
        input_sum += *input->m_amount;
    }
    if(inputs.empty() || input_sum != *tx.m_input_sum) throw MultisigError("unreadable_tx");
    summary.inputs.assign(inputs.begin(), inputs.end());
    summary.fee = *tx.m_input_sum - *tx.m_output_sum;
    summary.change = tx.m_change_amount ? *tx.m_change_amount : 0;
    summary.change_is_ours = summary.change == 0 || (tx.m_change_address && *tx.m_change_address == wallet->get_primary_address());
    uint64_t listed = summary.change;
    for(const auto& destination : tx.m_outgoing_transfer->m_destinations) {
        if(!destination || !destination->m_address || !destination->m_amount) throw MultisigError("unreadable_tx");
        summary.outputs.push_back({ *destination->m_address, *destination->m_amount });
        listed += *destination->m_amount;
    }
    if(listed != *tx.m_output_sum) throw MultisigError("unexpected_tx"); // something would be hidden from the caller
    // monero adds one empty output if there would be only one output otherwise
    const size_t visible = summary.outputs.size() + (summary.change > 0 ? 1 : 0);
    if(tx.m_num_dummy_outputs && *tx.m_num_dummy_outputs > (visible < 2 ? 2 - visible : 0)) throw MultisigError("unexpected_tx");
    return summary;
}
//-----------------------------------------------------------------------------
TxSummary MoneroMultisigWallet::describe(const std::string& hex) {
    return guarded("describe", [&] {
        require_ready();
        reviewed.clear();
        TxSummary summary = summarize(hex);
        reviewed = hex;
        return summary;
    });
}
//-----------------------------------------------------------------------------
SignResult MoneroMultisigWallet::sign(const std::string& hex) {
    return guarded("sign", [&] {
        require_ready();
        if(hex.empty() || hex != reviewed) throw MultisigError("not_described");
        const auto result = wallet->sign_multisig_tx_hex(hex);
        file->write(snapshot()); // forget the nonces before anybody sees the signature
        reviewed.clear();
        if(!result.m_signed_multisig_tx_hex || result.m_signed_multisig_tx_hex->empty()) throw MultisigError("sign_failed");
        return SignResult { *result.m_signed_multisig_tx_hex, !result.m_tx_hashes.empty(), result.m_tx_hashes };
    });
}
//-----------------------------------------------------------------------------
std::vector<std::string> MoneroMultisigWallet::submit(const std::string& hex) {
    bool submitting = false;
    std::vector<std::string> ids;
    try {
        ids = guarded("submit", [&] {
            require_ready();
            if(hex.empty() || hex.size() > max_tx_hex_size || !wallet->is_connected_to_daemon()) return std::vector<std::string>{};
            submitting = true;
            auto submitted = wallet->submit_multisig_tx_hex(hex);
            // The payout is out. A full disk must not make that look like a failure.
            try { file->write(snapshot()); } catch(const std::exception&) {}
            return submitted;
        });
    } catch(const std::exception&) {
        // Validation and the connection check precede the call that can relay.
        if(submitting) throw;
    }
    if(!submitting) throw MultisigError("payout_not_sent");
    return ids;
}
//-----------------------------------------------------------------------------
PayoutState MoneroMultisigWallet::payout_state(const std::vector<std::string>& txids) {
    return guarded("payout_state", [&] {
        require_ready();
        if(txids.empty()) throw MultisigError("unreadable_tx");
        // Once an open monero wallet has seen the payout in the pool it only asks for additions
        // and misses that it was dropped. A wallet that was just loaded reads the whole pool.
        if(std::chrono::steady_clock::now() - loaded_at > pool_recheck_interval) load(snapshot());
        sync();
        monero::monero_tx_query query;
        query.m_hashes = txids;
        TxReleaser found;
        found.txs = wallet->get_txs(query);
        if(found.txs.size() != txids.size()) return PayoutState::Missing;
        PayoutState state = PayoutState::Final;
        for(const auto& tx : found.txs) {
            if(!tx || (tx->m_is_failed && *tx->m_is_failed)) return PayoutState::Missing;
            if(!tx->m_is_confirmed || !*tx->m_is_confirmed || !tx->m_num_confirmations || *tx->m_num_confirmations < final_confirmations) state = PayoutState::Pending;
        }
        return state;
    });
}
//-----------------------------------------------------------------------------
std::unique_ptr<MoneroMultisigWallet> open_escrow_wallet(const monero::monero_wallet_full& main_wallet,
    const std::string& directory, const std::string& name, bool accept_experimental_multisig, bool regtest) {
    // the name comes from an order, so it must not be able to leave the directory
    const bool safe = !name.empty() && name.size() <= 128 && std::all_of(name.begin(), name.end(), [](unsigned char c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '-' || c == '_'; });
    if(!safe || directory.empty()) throw MultisigError("bad_wallet_name");

    MultisigWalletConfig config;
    Wiper wipe_password { config.password };
    try {
        std::string spend_key = main_wallet.get_private_spend_key();
        Wiper wipe_key { spend_key };
        if(spend_key.find_first_not_of('0') == std::string::npos) throw MultisigError("main_wallet_is_view_only");
        const std::string label = "neroshop escrow wallet password 1:" + name;
        unsigned char digest[EVP_MAX_MD_SIZE];
        unsigned int length = 0;
        if(!HMAC(EVP_sha256(), spend_key.data(), static_cast<int>(spend_key.size()), reinterpret_cast<const unsigned char *>(label.data()), label.size(), digest, &length)) {
            throw MultisigError("password_missing");
        }
        for(unsigned int i = 0; i < length; ++i) {
            config.password += "0123456789abcdef"[digest[i] >> 4];
            config.password += "0123456789abcdef"[digest[i] & 15];
        }
        OPENSSL_cleanse(digest, sizeof(digest));
        config.network = main_wallet.get_network_type();
        config.daemon = main_wallet.get_daemon_connection();
    } catch(const MultisigError&) { throw; }
    catch(const std::exception& error) { throw MultisigError("main_wallet_not_usable", error.what()); }
    config.path = directory + "/" + name + ".escrow";
    config.regtest = regtest;
    config.accept_experimental_multisig = accept_experimental_multisig;
    return MoneroMultisigWallet::exists(config.path) ? MoneroMultisigWallet::open(config) : MoneroMultisigWallet::create(config);
}

}
