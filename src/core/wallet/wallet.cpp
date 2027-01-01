#include "wallet.hpp"
#include "monero/signature.hpp"

#include "../tools/logger.hpp"
#include "../tools/string.hpp"
////#include "../tools/process.hpp" // for monerod daemon process
#include "../settings.hpp" // language

#include <algorithm>
#include <cctype>
#include <cmath>
#include <filesystem>

namespace neroshop {

Wallet::Wallet(WalletType wallet_type) : wallet_type(wallet_type), monero_wallet_obj(nullptr),
    /*process(nullptr),*/ percentage(0.0)
{}
//-------------------------------------------------------
neroshop::WalletNetworkType Wallet::network_type(WalletNetworkType::Stagenet);
//-------------------------------------------------------
Wallet::~Wallet() {
    if (!monero_wallet_obj) return;
    try {
        close(false);
    } catch (...) {
        neroshop::log_error("Could not close the wallet");
    }
}

//-------------------------------------------------------
// Only run before publishing the wallet or starting its session. Import both
// secrets so a non-deterministic wallet keeps its actual view key.
int Wallet::init_keys(const std::string& password, bool require_seed) {
    clear_keys();
    if (!monero_wallet_obj) return static_cast<int>(WalletError::IsNotOpened);
    try {
        auto& full = *monero_wallet_obj;
        monero::monero_wallet_config config;
        config.m_network_type = full.get_network_type();
        const auto address = full.get_primary_address();
        config.m_primary_address = address;
        config.m_private_view_key = full.get_private_view_key();
        const auto spend_key = full.is_view_only() ? std::string{} : full.get_private_spend_key();
        if (!spend_key.empty()) {
            config.m_private_spend_key = spend_key;
            config.m_language = full.get_seed_language();
        }
        std::unique_ptr<monero::monero_wallet_keys> local(
            monero::monero_wallet_keys::create_wallet_from_keys(config));
        if (!local || address.empty() || local->get_primary_address() != address ||
            local->is_view_only() != spend_key.empty())
            throw std::runtime_error("Wallet address mismatch");
        if (!local->is_view_only()) {
            // Check both directions against the linked wallet2 before accepting signatures.
            const auto spend = monero_message_signature_type::SIGN_WITH_SPEND_KEY;
            auto signature = local->sign_message(password, spend, 0, 0);
            if (signature.empty() || !full.verify_message(password, address, signature).m_is_good ||
                !local->verify_message(address, address, full.sign_message(address, spend, 0, 0)).m_is_good)
                throw std::runtime_error("Incompatible wallet signatures");
            // Keys alone can encode a spend key even when it cannot restore this wallet.
            try {
                const auto seed = full.get_seed();
                has_seed = !seed.empty() && seed == local->get_seed();
            } catch (const std::exception&) {}
            password_hash = std::move(signature);
        }
        if (require_seed && !has_seed) throw std::runtime_error("Seed unavailable");
        keys = std::move(local);
        return static_cast<int>(WalletError::Ok);
    } catch (...) {
        clear_keys();
        monero_wallet_obj.reset();
        neroshop::log_error("Could not initialize local wallet keys");
        return static_cast<int>(WalletError::IsNotOpened);
    }
}

void Wallet::clear_keys() {
    std::lock_guard<std::mutex> lock(keys_mutex);
    keys.reset();
    password_hash.clear();
    has_seed = false;
}

// 	Thought: account creation date could be used as the wallet's restore height
//-------------------------------------------------------
// Reminder: path is the path and name of the wallet without the .keys extension
int Wallet::create_random(const std::string& password, const std::string& confirm_pwd, const std::string& path) {
    if(confirm_pwd != password) {
        neroshop::log_error("Wallet passwords do not match");
        return static_cast<int>(WalletError::PasswordsDoNotMatch);
    }
    
    if(monero::monero_wallet_full::wallet_exists(path + ".keys")) {//if(std::filesystem::is_regular_file(path + ".keys")) {
        neroshop::log_error("Wallet file with the same name already exists");
        return static_cast<int>(WalletError::AlreadyExists);
    }
    
    monero::monero_wallet_config wallet_config_obj;
    wallet_config_obj.m_path = path;
    wallet_config_obj.m_password = password;
    wallet_config_obj.m_network_type = static_cast<monero::monero_network_type>(Wallet::network_type);
    std::string json_str = neroshop::load_json();
    rapidjson::Document settings;
    wallet_config_obj.m_language = "English";  // default language
    settings.Parse(json_str.c_str());
    if (!settings.HasParseError() && settings.IsObject()) {
        if (settings.HasMember("monero") && settings["monero"].IsObject()) {
            const rapidjson::Value& monero_obj = settings["monero"];

            if (monero_obj.HasMember("wallet") && monero_obj["wallet"].IsObject()) {
                const rapidjson::Value& wallet_obj = monero_obj["wallet"];

                if (wallet_obj.HasMember("seed_language") && wallet_obj["seed_language"].IsString()) {
                    wallet_config_obj.m_language = wallet_obj["seed_language"].GetString();
                }
            }
        }
    }
    
    monero_wallet_obj = std::unique_ptr<monero_wallet_full>(monero_wallet_full::create_wallet (wallet_config_obj, nullptr));
    return init_keys(password, true);
}
//-------------------------------------------------------
int Wallet::create_from_seed(const std::string& seed, const std::string& password, const std::string& confirm_pwd, const std::string& path) {
    if(confirm_pwd != password) {
        neroshop::log_error("Wallet passwords do not match");
        return static_cast<int>(WalletError::PasswordsDoNotMatch);
    }    

    if(monero::monero_wallet_full::wallet_exists(path + ".keys")) {
        neroshop::log_error("Wallet file with the same name already exists");
        return static_cast<int>(WalletError::AlreadyExists);
    }
    
    monero::monero_wallet_config wallet_config_obj;
    wallet_config_obj.m_path = path;
    wallet_config_obj.m_password = password;
    wallet_config_obj.m_network_type = static_cast<monero::monero_network_type>(Wallet::network_type);
    wallet_config_obj.m_seed = seed;
    
    monero_wallet_obj = std::unique_ptr<monero_wallet_full>(monero_wallet_full::create_wallet (wallet_config_obj, nullptr));
    return init_keys(password, true);
}
//-------------------------------------------------------
// To restore a view-only wallet, leave the spend key blank
int Wallet::create_from_keys(const std::string& primary_address, const std::string& view_key, const std::string& spend_key, const std::string& password, const std::string &confirm_pwd, const std::string& path) {
    if(confirm_pwd != password) {
        neroshop::log_error("Wallet passwords do not match");
        return static_cast<int>(WalletError::PasswordsDoNotMatch);
    }  
    
    if(monero::monero_wallet_full::wallet_exists(path + ".keys")) {
        neroshop::log_error("Wallet file with the same name already exists");
        return static_cast<int>(WalletError::AlreadyExists);
    }
    
    monero::monero_wallet_config wallet_config_obj;
    wallet_config_obj.m_path = path;
    wallet_config_obj.m_password = password;
    wallet_config_obj.m_network_type = static_cast<monero::monero_network_type>(Wallet::network_type);
    wallet_config_obj.m_primary_address = primary_address;
    wallet_config_obj.m_private_view_key = view_key;
    wallet_config_obj.m_private_spend_key = spend_key;
    
    monero_wallet_obj = std::unique_ptr<monero_wallet_full>(monero_wallet_full::create_wallet (wallet_config_obj, nullptr));
    return init_keys(password, false);
}
//-------------------------------------------------------
int Wallet::restore_from_seed(const std::string& seed, uint64_t restore_height) 
{
    monero::monero_wallet_config wallet_config_obj;
    wallet_config_obj.m_path = ""; // set path to "" for an in-memory wallet
    wallet_config_obj.m_password = "";
    wallet_config_obj.m_network_type = static_cast<monero::monero_network_type>(Wallet::network_type);
    wallet_config_obj.m_seed = seed;
    wallet_config_obj.m_restore_height = (restore_height == 0) ? 1580000 : restore_height;//1580000 (stagenet);3120000 (mainnet)
    
    try {
        monero_wallet_obj = std::unique_ptr<monero_wallet_full>(monero_wallet_full::create_wallet (wallet_config_obj, nullptr));
    } catch (const std::exception& e) {
        std::string error_msg = e.what();
        if(neroshop::string_tools::contains(error_msg, "Invalid mnemonic")) {
            return static_cast<int>(WalletError::InvalidMnemonic);
        }
        return static_cast<int>(WalletError::IsNotOpened);
    }
    return init_keys("", true);
}
//-------------------------------------------------------
int Wallet::restore_from_keys(const std::string& primary_address, const std::string& view_key, const std::string& spend_key)
{
    // Check validity of primary address
    if(!monero_utils::is_valid_address(primary_address, static_cast<monero::monero_network_type>(Wallet::network_type))) {
        std::cerr << "\033[1;91mInvalid Monero address\033[0m\n";
        return static_cast<int>(WalletError::InvalidAddress);
    }
    
    monero::monero_wallet_config wallet_config_obj;
    wallet_config_obj.m_path = ""; // set path to "" for an in-memory wallet
    wallet_config_obj.m_password = "";
    wallet_config_obj.m_network_type = static_cast<monero::monero_network_type>(Wallet::network_type);
    wallet_config_obj.m_primary_address = primary_address;
    wallet_config_obj.m_private_view_key = view_key;
    wallet_config_obj.m_private_spend_key = spend_key;
    
    monero_wallet_obj = std::unique_ptr<monero_wallet_full>(monero_wallet_full::create_wallet (wallet_config_obj, nullptr));    
    return init_keys("", false);
}
//-------------------------------------------------------
int Wallet::open(const std::string& path, const std::string& password) { 
    if(!monero::monero_wallet_full::wallet_exists(path)) { 
        return static_cast<int>(WalletError::DoesNotExist);
    }

    try {
        monero_wallet_obj = std::unique_ptr<monero_wallet_full>(monero::monero_wallet_full::open_wallet(path, password, static_cast<monero::monero_network_type>(Wallet::network_type)));
    } catch (const std::exception& e) {
        std::string error_msg = e.what();
        if(neroshop::string_tools::contains(error_msg, "wallet cannot be opened as")) {
            return static_cast<int>(WalletError::BadNetworkType);
        } else if(neroshop::string_tools::contains(error_msg, "invalid password")) {
            return static_cast<int>(WalletError::WrongPassword);
        } else if(neroshop::string_tools::contains(error_msg, "Invalid decimal point specification")) {
            return static_cast<int>(WalletError::BadWalletType);
        } else {
            return static_cast<int>(WalletError::IsOpenedByAnotherProgram);
        }
    }
    return init_keys(password, false);
}
//-------------------------------------------------------
void Wallet::close(bool save) 
{
    clear_keys();
    std::lock_guard<std::mutex> lock(backend_mutex);
    switch(wallet_type) {
        case WalletType::Monero:
            if(!monero_wallet_obj.get()) throw std::runtime_error("monero_wallet_full is not opened");
            // Release the backend here even if close throws. Its final destructor
            // must not fall back to the thread that drains the completion event.
            {
                auto backend = std::move(monero_wallet_obj);
                backend->close(save);
            }
            break;
        case WalletType::Wownero:
            break;
        default:
            break;
    }
}
//-------------------------------------------------------
/*std::string Wallet::upload(bool open, std::string password) { // opens the wallet file
    // open file dialog to retrieve walletfile path
    // reminder: use this function for an upload button instead
    //           then call Wallet::open when user presses a "submit" button.
    char file[1024];
#ifdef __gnu_linux__
    FILE *f = popen("zenity --file-selection --title \"Select Wallet\"", "r");//--filename "/home/${USER}/"
    fgets(file, 1024, f);
    // consider https://github.com/AndrewBelt/osdialog/blob/master/osdialog_zenity.c
#endif
    std::string filename(file); // "wallet.keys" file
    filename = filename.substr(0, filename.find(".")); // remove ".keys" extension
    if(!monero::monero_wallet_full::wallet_exists(filename + ".keys")) { neroshop::log_error("wallet not found"); return ""; } // check if wallet file is valid (or exists)
    if(open == true) Wallet::open(filename, password);// will apply ".keys" ext to the wallet file
    return std::string(filename + ".keys");
}*/
//-------------------------------------------------------
bool Wallet::verify_password(const std::string& password) const {
    std::string signature;
    {
        std::lock_guard<std::mutex> lock(keys_mutex);
        signature = password_hash;
    }
    return !signature.empty() && verify_message(password, signature);
}
//-------------------------------------------------------
bool Wallet::change_password(const std::string& old_password, const std::string& new_password) {
    switch(wallet_type) {
        case WalletType::Monero:
            if(!monero_wallet_obj.get()) throw std::runtime_error("monero_wallet_full is not opened");
            if(!verify_password(old_password)) {
                std::cout << "\033[1;91mOld password is incorrect\033[0m\n";
                return false;
            }
            {
                auto signature = sign_message(new_password, monero_message_signature_type::SIGN_WITH_SPEND_KEY);
                if (signature.empty()) return false;
                monero_wallet_obj->change_password(old_password, new_password);
                std::lock_guard<std::mutex> lock(keys_mutex);
                if (!keys) return false;
                password_hash = std::move(signature);
                return true;
            }
        case WalletType::Wownero:
            return false;
        default:
            return false;
    }
}
//-------------------------------------------------------
// refer to https://woodser.github.io/monero-cpp/doxygen/structmonero_1_1monero__tx__config.html
//-------------------------------------------------------
// Called only by the session worker. A result is final even if cleanup fails.
void Wallet::start_transfer(std::function<bool(bool&)> send) {
    bool broadcasting = false;
    payment_result = PaymentResult::NotSent;
    try {
        if (monero_wallet_obj && !cancel_payment && monero_wallet_obj->is_synced() && send(broadcasting)) {
            payment_result = PaymentResult::Sent;
            return;
        }
    } catch (...) {
        // The daemon can accept a transaction and then lose the reply.
    }
    if (broadcasting) payment_result = PaymentResult::Unknown;
}

static uint64_t atomic_amount(double amount) {
    if (!std::isfinite(amount) || amount < PICONERO) return 0;
    const double units = amount / PICONERO;
    if (units >= std::ldexp(1.0, 64)) return 0;
    return static_cast<uint64_t>(units);
}

struct PaymentTransactions {
    std::vector<std::shared_ptr<monero_tx_wallet>> items;
    ~PaymentTransactions() {
        for (auto& tx : items) {
            if (!tx) continue;
            try { monero_utils::free(tx); } catch (...) {}
        }
    }
};

void Wallet::transfer(const std::string& address, double amount) {
    start_transfer([&](bool& broadcasting) {
        const auto units = atomic_amount(amount);
        if (!units || !monero_utils::is_valid_address(address, monero_wallet_obj->get_network_type())) return false;
        const auto balance = monero_wallet_obj->get_unlocked_balance();
        if (balance < units) return false;
        monero_tx_config config;
        config.m_account_index = 0;
        config.m_address = address;
        if (balance == units) {
            config.m_amount = boost::none;
            config.m_relay = false;
            PaymentTransactions sweep{monero_wallet_obj->sweep_unlocked(config)};
            if (sweep.items.empty()) return false;
            for (const auto& tx : sweep.items) if (!tx) return false;
            // A sweep may split into several transactions. A partial relay is uncertain.
            for (const auto& tx : sweep.items) {
                if (cancel_payment) return false;
                broadcasting = true;
                if (monero_wallet_obj->relay_tx(*tx).empty()) return false;
            }
            return true;
        }
        config.m_amount = units;
        return relay_payment(config, broadcasting);
    });
}

void Wallet::transfer(const std::vector<std::pair<std::string, double>>& payment_addresses) {
    start_transfer([this, &payment_addresses](bool& broadcasting) {
        monero_tx_config config;
        config.m_account_index = 0;
        uint64_t remaining = monero_wallet_obj->get_unlocked_balance();
        for (const auto& recipient : payment_addresses) {
            const auto units = atomic_amount(recipient.second);
            if (!units || units > remaining) return false;
            if (!monero_utils::is_valid_address(recipient.first, monero_wallet_obj->get_network_type())) return false;
            remaining -= units;
            config.m_destinations.push_back(std::make_shared<monero_destination>(recipient.first, units));
        }
        return !config.m_destinations.empty() && relay_payment(config, broadcasting);
    });
}

bool Wallet::relay_payment(monero_tx_config& config, bool& broadcasting) {
    config.m_relay = false;
    PaymentTransactions payment{{monero_wallet_obj->create_tx(config)}};
    auto& tx = payment.items.front();
    if (!tx || cancel_payment) return false;
    broadcasting = true;
    return !monero_wallet_obj->relay_tx(*tx).empty();
}
//-------------------------------------------------------
void Wallet::transfer(const std::string& uri) {
    if(!monero_wallet_obj.get()) throw std::runtime_error("monero_wallet_full is not opened");
    if(!monero_wallet_obj.get()->is_synced()) throw std::runtime_error("wallet is not synced with a daemon");
    
    std::string address;
    double tx_amount = 0.000000000000;
    std::string tx_description;
    std::string recipient_name;
    
    parse_uri(uri, address, tx_amount, tx_description, recipient_name);
    
    std::packaged_task<void(void)> transfer_task([this, address, tx_amount, tx_description, recipient_name]() -> void {
    // Check if address is valid
    if(!monero_utils::is_valid_address(address, monero_wallet_obj->get_network_type())) {
        std::cerr << "\033[1;91mMonero address is invalid" << "\033[0m\n"; return;
    }
    // Convert monero to piconero
    uint64_t monero_to_piconero = tx_amount / PICONERO; //std::cout << neroshop::string_tools::precision(amount, 12) << " xmr to piconero: " << monero_to_piconero << "\n";
    // Check if amount is zero or too low
    if((tx_amount < PICONERO) || (monero_to_piconero == 0)) {
        std::cerr << "\033[1;91mNothing to send (amount is zero)" << "\033[0m\n"; return;
    }
    // Check if balance is sufficient
    std::cout << "Wallet balance (spendable): " << monero_wallet_obj->get_unlocked_balance() << " (picos)\n";
    std::cout << "Amount to send: " << monero_to_piconero << " (picos)\n";
    if(monero_wallet_obj->get_unlocked_balance() < monero_to_piconero) {
        std::cerr << "\033[1;91mWallet balance is insufficient" << "\033[0m\n"; return;
    }
    // Send funds from this wallet to the specified address
    monero_tx_config tx_config;
    tx_config.m_account_index = 0; // withdraw funds from account at index 0
    tx_config.m_address = address; // address that will be receiving the funds
    tx_config.m_amount = monero_to_piconero;
    tx_config.m_note = tx_description;
    tx_config.m_recipient_name = recipient_name;
    tx_config.m_relay = true;
    // Sweep unlocked balance?
    if(monero_wallet_obj->get_unlocked_balance() == monero_to_piconero) {
        std::cout << "\033[1;37mSweeping unlocked balance ...\033[0m\n";
        tx_config.m_amount = boost::none;
        monero_wallet_obj->sweep_unlocked(tx_config);return;
    }    
    // Create the transaction
    std::shared_ptr<monero_tx_wallet> sent_tx = monero_wallet_obj->create_tx(tx_config);
    bool in_pool = sent_tx->m_in_tx_pool.get();  // true
    // Get tx fee and hash    
    uint64_t fee = sent_tx->m_fee.get(); // "Are you sure you want to send ...?"
    std::cout << "Estimated fee: " << (fee * PICONERO) << "\n";
    //uint64_t deducted_amount = (monero_to_piconero + fee);
    std::string tx_hash = monero_wallet_obj->relay_tx(*sent_tx); // recipient receives notification within 5 seconds    
    std::cout << "Tx hash: " << tx_hash << "\n";
    monero_utils::free(sent_tx);
    });
    
    std::future<void> future_result = transfer_task.get_future();
    // move the task (function) to a separate thread to prevent blocking of the main thread
    std::thread worker(std::move(transfer_task));
    worker.detach();
}
//-------------------------------------------------------
//-------------------------------------------------------
std::string Wallet::sign_message(const std::string& message, monero_message_signature_type signature_type) const {
    return with_keys([&] {
        if (keys->is_view_only()) return std::string{};
        return keys->sign_message(message, signature_type, 0, 0);
    });
}

bool Wallet::verify_message(const std::string& message, const std::string& signature) const {
    return with_keys([&] {
        return keys->verify_message(message, keys->get_primary_address(), signature).m_is_good;
    });
}

bool Wallet::verify_spend_key(const std::string& message, const std::string& address, const std::string& signature) const {
    return with_keys([&] {
        return is_signed_by(*keys, monero_utils::is_valid_address, message, address, signature);
    });
}

bool Wallet::verify_sender(const std::string& message, const std::string& address, const std::string& signature) const {
    // Reject aliases before the library can attempt DNS resolution.
    return with_keys([&] {
        return monero_utils::is_valid_address(address, keys->get_network_type()) &&
               keys->verify_message(message, address, signature).m_is_good;
    });
}

monero::monero_subaddress Wallet::create_subaddress(unsigned int account_idx, const std::string & label) const {
    if(!monero_wallet_obj.get()) throw std::runtime_error("monero_wallet_full is not opened");
    monero_subaddress subaddress = monero_wallet_obj->create_subaddress(account_idx, label);
    // we have to make sure that each newly generated subaddress is unique (meaning it has never been used)
    if(!subaddress.m_is_used || !subaddress.m_address || subaddress.m_address.get().empty()) throw std::runtime_error("Incomplete subaddress");
    if(subaddress.m_is_used.get()) {
        throw std::runtime_error("subaddress " + subaddress.m_address.get() + " was previously used. Is your wallet node properly synced?");////neroshop::print("subaddress " + subaddress.m_address.get() + " was previously used");
    }    
    return subaddress;
}
//-------------------------------------------------------
//-------------------------------------------------------
void Wallet::set_wallet_type(WalletType wallet_type) {
    this->wallet_type = wallet_type;
}
//-------------------------------------------------------
// NOTE: It is IMPOSSIBLE to change the network type of a pre-existing monero wallet, but it can be set before its creation
void Wallet::set_network_type(WalletNetworkType network_type) {
    auto current_network_type = get_wallet_network_type();
    if(current_network_type == network_type) {
        return;
    }
    auto network_type_str = get_wallet_network_type_as_string();
    switch(wallet_type) {
        case WalletType::Monero:
            if(monero_wallet_obj.get()) throw std::runtime_error("cannot change " + network_type_str + " wallet network type");
            break;
        case WalletType::Wownero:
            break;
        default:
            break;
    }
    Wallet::network_type = network_type;
}
//-------------------------------------------------------
void Wallet::set_network_type_by_string(const std::string& network_type) {
    if(network_type == "mainnet") set_network_type(WalletNetworkType::Mainnet);
    if(network_type == "testnet") set_network_type(WalletNetworkType::Testnet);
    if(network_type == "stagenet") set_network_type(WalletNetworkType::Stagenet);
    std::cout << "Monero network type has been set to: " << network_type << std::endl;
}
//-------------------------------------------------------
//-------------------------------------------------------
std::string Wallet::address_new() const {
    if(!monero_wallet_obj.get()) throw std::runtime_error("monero_wallet_full is not opened");
    // Create a subaddress within an account (account 0 to be specific).
    monero_subaddress subaddress = monero_wallet_obj->create_subaddress(0);
#ifdef NEROSHOP_DEBUG
    std::cout << "address_new: " << subaddress.m_address.get() << " (account_idx: " << subaddress.m_account_index.get() << ", subaddress_idx: " << subaddress.m_index.get() << ")" << std::endl;
#endif
    //if subaddress has already been used
    if(subaddress.m_is_used.get()) { std::cout << "subaddress " << subaddress.m_address.get() << " already in use!" << std::endl; return ""; }
    return subaddress.m_address.get();// return the newly created subaddress
    //subaddress_list.push_back(subaddress.m_address.get());
}
//-------------------------------------------------------
unsigned int Wallet::address_book_add(const std::string& address, std::string description) {
    if(!monero_wallet_obj.get()) throw std::runtime_error("monero_wallet_full is not opened");
    return monero_wallet_obj->add_address_book_entry(address, description);
}
//-------------------------------------------------------
void Wallet::address_book_delete(unsigned int index) {
    if(!monero_wallet_obj.get()) throw std::runtime_error("monero_wallet_full is not opened");
    monero_wallet_obj->delete_address_book_entry(index);
}
//-------------------------------------------------------
std::vector<monero::monero_subaddress> Wallet::get_addresses_all(unsigned int account_idx) {
    if(!monero_wallet_obj.get()) throw std::runtime_error("monero_wallet_full is not opened");
    if(!monero_wallet_obj.get()->is_synced()) throw std::runtime_error("wallet is not synced with a daemon");
    std::vector<monero::monero_subaddress> addresses = {};
    std::vector<unsigned int> subaddress_indices = {};
    for(int i = 0; i < monero_wallet_obj->get_account(account_idx, true).m_subaddresses.size(); i++) {
        addresses = monero_wallet_obj->get_subaddresses(account_idx, subaddress_indices);
        std::cout << addresses[i].m_index.get() << " " << addresses[i].m_address.get() << (addresses[i].m_is_used.get() ? " (used)" : "") << std::endl;
    }
    return addresses;
}

std::vector<monero::monero_subaddress> Wallet::get_addresses_used(unsigned int account_idx) {
    if(!monero_wallet_obj.get()) throw std::runtime_error("monero_wallet_full is not opened");
    if(!monero_wallet_obj.get()->is_synced()) throw std::runtime_error("wallet is not synced with a daemon");
    std::vector<monero::monero_subaddress> addresses = {};
    std::vector<unsigned int> subaddress_indices = {};
    for(int i = 0; i < monero_wallet_obj->get_account(account_idx, true).m_subaddresses.size(); i++) {
        addresses = monero_wallet_obj->get_subaddresses(account_idx, subaddress_indices);
        if(addresses[i].m_is_used.get()) {
            std::cout << addresses[i].m_index.get() << " " << addresses[i].m_address.get() << std::endl;
        }
    }
    return addresses;
}

std::vector<monero::monero_subaddress> Wallet::get_addresses_unused(unsigned int account_idx) {
    if(!monero_wallet_obj.get()) throw std::runtime_error("monero_wallet_full is not opened");
    if(!monero_wallet_obj.get()->is_synced()) throw std::runtime_error("wallet is not synced with a daemon");
    std::vector<monero::monero_subaddress> addresses = {};
    std::vector<unsigned int> subaddress_indices = {};
    for(int i = 0; i < monero_wallet_obj->get_account(account_idx, true).m_subaddresses.size(); i++) {
        std::vector<monero::monero_subaddress> unused_addresses = monero_wallet_obj->get_subaddresses(account_idx, subaddress_indices);
        if(!unused_addresses[i].m_is_used.get()) {
            std::cout << ((std::find(recent_address_list.begin(), recent_address_list.end(), unused_addresses[i].m_address.get()) != recent_address_list.end()) ? "\033[91m" : "\033[0m") << unused_addresses[i].m_index.get() << " " << unused_addresses[i].m_address.get() << "\033[0m" << std::endl;// if subaddress is found in recent_address_list, mark it red
            // skip any recently used subaddress (to ensure the uniqueness of a subaddress)
            if(std::find(recent_address_list.begin(), recent_address_list.end(), unused_addresses[i].m_address.get()) != recent_address_list.end()) 
                continue;
            addresses.push_back(unused_addresses[i]); // store unused addresses in vector
        }
    }
    return addresses;
}

//-------------------------------------------------------
std::vector<std::shared_ptr<monero_transfer>> Wallet::get_transfers() {
    if (!monero_wallet_obj) return {};
    monero_transfer_query query;
    return monero_wallet_obj->get_transfers(query);
}
//-------------------------------------------------------
//-------------------------------------------------------
std::string Wallet::make_uri(const std::string& payment_address, double amount, const std::string& description, const std::string& recipient) const {
    bool has_amount = false;
    bool has_recipient = false;
    std::string wallet_tx_uri;
    switch(wallet_type) {
        case WalletType::Monero:
            wallet_tx_uri = "monero:";
            break;
        case WalletType::Wownero:
            wallet_tx_uri = "wownero:";
            break;
        default:
            wallet_tx_uri = ":";
            break;
    }
    if(is_valid_address(payment_address)) {
        wallet_tx_uri = wallet_tx_uri + payment_address;
    }
    if(amount > std::stod(neroshop::string_tools::precision("0.000000000000", 12))) {
        //std::cout << "amount (" << neroshop::string_tools::precision(amount, 12) << ") is greater than 0.000000000000\n";
        has_amount = true;
        wallet_tx_uri = wallet_tx_uri + "?tx_amount=" + neroshop::string_tools::precision(amount, 12);
    }
    if(!recipient.empty()) {
        has_recipient = true;
        std::string recipient_name = neroshop::string_tools::swap_all(recipient, " ", "%20");
        wallet_tx_uri = wallet_tx_uri + ((has_amount) ? "&recipient_name=" : "?recipient_name=") + recipient_name;
    }
    if(!description.empty()) {
        std::string tx_description = neroshop::string_tools::swap_all(description, " ", "%20");
        wallet_tx_uri = wallet_tx_uri + ((has_amount || has_recipient) ? "&tx_description=" : "?tx_description=") + tx_description;
    }
    return wallet_tx_uri;
}
//-------------------------------------------------------
bool Wallet::parse_uri(const std::string& uri, std::string& payment_address, double& amount, std::string& description, std::string& recipient) {
    std::string wallet_tx_uri = uri; // Copy to modify
    // Find position of ":" to determine the end of the coin prefix
    size_t coin_prefix_end = wallet_tx_uri.find(':'); // 6=monero, 7=wownero
    if(coin_prefix_end != std::string::npos) {
        // Extract the coin prefix
        std::string coin_prefix = wallet_tx_uri.substr(0, coin_prefix_end); // Exclude the ':' character
        
        // Find position of ? to separate address and parameters
        size_t pos = wallet_tx_uri.find('?');
        if(pos != std::string::npos) {
            // Extract address
            payment_address = wallet_tx_uri.substr(coin_prefix_end + 1, pos - coin_prefix_end - 1);
        
            // Extract parameters
            std::string parameters = wallet_tx_uri.substr(pos + 1);
        
            // Create a stringstream to parse the parameters
            std::stringstream ss(parameters);
        
            std::string token;
            while (std::getline(ss, token, '&')) {
                // Split each parameter by '=' to separate key and value
                size_t equal_pos = token.find('=');
                if(equal_pos == std::string::npos) {
                    // Invalid parameter format
                    return false;
                }
                std::string key = token.substr(0, equal_pos);
                std::string value = token.substr(equal_pos + 1);

                // URL decode the value
                value = string_tools::url_decode(value);

                // Assign values to variables based on key
                if (key == "tx_amount") {
                    amount = std::stod(neroshop::string_tools::precision(value, 12));
                } else if (key == "recipient_name") {
                    recipient = value;
                } else if (key == "tx_description") {
                    description = value;
                }
            }
            
            // URI parsing successful
            return true;
        }
    }
    
    // URI parsing failed
    return false;
}
//-------------------------------------------------------
//-------------------------------------------------------
//-------------------------------------------------------
// override
//-------------------------------------------------------
void Wallet::on_sync_progress(uint64_t height, uint64_t start_height, uint64_t end_height, double percent_done, const std::string& message) {
	    // all of this takes place in a separate thread
	    // if monero_wallet is already synced, skip this function (this function keeps spamming throughout the entire app session -.-)
	    if(monero_wallet_obj.get()->is_synced()) return;
        std::cout << "Node Sync Thread ID: " << std::this_thread::get_id() << std::endl;
        //std::this_thread::sleep_for(std::chrono::milliseconds(1000));
        std::lock_guard<std::mutex> lock(wallet_data_mutex);
	    auto now = std::chrono::system_clock::now();
        auto in_time_t = std::chrono::system_clock::to_time_t(now); // current time
	    std::stringstream ss;
	    ss << std::put_time(std::localtime(&in_time_t), "[%Y-%m-%d  %l:%M:%S %p]");
	    std::string date = ss.str();
        std::cout << "\033[0;35;49m" << date << " \033[1;33;49m" << "**********************************************************************" << "\033[0m" << std::endl;
        std::cout << "\033[0;35;49m" << date << " \033[1;33;49m" << "Synced " << height << "/" << end_height;//<< "\033[0m" << std::endl;
        unsigned int blocks_to_sync = end_height - height;
        std::cout << "\033[1;33;49m" << " [Your node is " << blocks_to_sync << " block(s) behind]" << "\033[0m" << std::endl;//" blocks (" << blocks_to_sync / 60? << " minutes) behind]" << "\033[0m" << std::endl; // 1 block = 1 minute
        std::cout << "\033[0;35;49m" << date << " \033[1;33;49m" << message << ": " << (percent_done * 100) << "% (actual: " << percent_done << ")\033[0m" << std::endl;
        if((percent_done * 100) == 100) std::cout << "\033[0;35;49m" << date << " \033[1;32;49m" << "SYNCHRONIZATION DONE" << std::endl;
        std::cout << "\033[0;35;49m" << date << std::endl;
        std::cout << "\033[0;35;49m" << date << " \033[1;33;49m" << "**********************************************************************" << "\033[0m" << std::endl;
        
        this->percentage = percent_done;
        this->height = height;
        this->start_height = start_height;
        this->end_height = end_height;
        this->message = message;
        
        if(percent_done == 1) this->height = end_height;
}
//-------------------------------------------------------
void Wallet::on_output_received(const monero_output_wallet& output) {
        // if wallet is not fully synced with a daemon, skip this function
        if(!monero_wallet_obj.get()) return;
        if(!monero_wallet_obj.get()->is_synced()) return;
        uint64_t amount = output.m_amount.get();
        std::string tx_hash = output.m_tx->m_hash.get();
        bool is_confirmed = output.m_tx->m_is_confirmed.get(); // unlocked_balance (can be spent)
        bool is_locked = std::dynamic_pointer_cast<monero_tx_wallet>(output.m_tx)->m_is_locked.get(); // balance (locked - still processing)
        int account_index = output.m_account_index.get(); // should always be 0 (default)
        int subaddress_index = output.m_subaddress_index.get();
        // get balance (actual)
        double balance = (amount * PICONERO);
        // get the subaddress
        // not get_address(): it waits for the sync that is calling this function
        std::string subaddress = monero_wallet_obj->get_address(account_index, subaddress_index);
        // you've received some xmr but it may be unspendable for the meantime
        if(is_locked) {
            std::cout << "\033[1;92;49m" << "TX incoming (amount: " << std::fixed << std::setprecision(12) << balance << std::fixed << std::setprecision(2) << " xmr, txid: " << tx_hash << ", account_idx: " << account_index << ", subaddress_idx: " << subaddress_index << ")" << "\033[0m" << std::endl;
            // store subaddress in recent_address_list (if not yet added)
            if(std::find(recent_address_list.begin(), recent_address_list.end(), subaddress) == recent_address_list.end())
                recent_address_list.push_back(subaddress);//std::cout << "recently used addresses (count): " << recent_address_list.size() << std::endl;
        }
        // your xmr can now be spent freely :)
        // at this point, any recently used subaddress will be removed from vector returned by Wallet::addresses_unused() (this is the final confirmation) - sometimes this message shows twice
        if(is_confirmed) { 
            std::cout << "\033[1;32;49m" << "You have received " << std::fixed << std::setprecision(12) << balance << std::fixed << std::setprecision(2) << " xmr " << "(txid: " << tx_hash << ", account_idx: " << account_index << ", subaddress_idx: " << subaddress_index << ")" << "\033[0m" << std::endl;
        }
}
//-------------------------------------------------------
void Wallet::on_balances_changed(uint64_t new_balance, uint64_t new_unlocked_balance) {
        // if wallet is not fully synced with a daemon, skip this function
        if(!monero_wallet_obj.get()) return;
        if(!monero_wallet_obj.get()->is_synced()) return;
        double balance = (new_balance * PICONERO);
        double unlocked_balance = (new_unlocked_balance * PICONERO);
        // if total balance is still locked, display it
        // but if total balance is fully unlocked, then you already have the balance so no need to keep displaying it 
        if(unlocked_balance != balance) {
            // balance updated (unlocked)
            std::cout << std::fixed << std::setprecision(12) << "\033[1;33;49m" << "balance: " << "\033[0m" << balance << std::fixed << std::setprecision(2);// << std::endl;
            std::cout << std::fixed << std::setprecision(12) << " (unlocked_balance: " << unlocked_balance << std::fixed << std::setprecision(2) << ")" << std::endl;
        }
        if(unlocked_balance == balance) {
            std::cout << "\033[1;35;49m" << "Balance is now fully unlocked" << "\033[0m" << std::endl;// Your full balance can be spent now
            //std::cout << std::fixed << std::setprecision(12) << "balance: " << balance << std::fixed << std::setprecision(2);// << std::endl;
            //std::cout << std::fixed << std::setprecision(12) << " (unlocked_balance: " << unlocked_balance << std::fixed << std::setprecision(2) << ")" << std::endl;//Japanese violet: 91, 50, 86
        }
}
//-------------------------------------------------------
//-------------------------------------------------------
//-------------------------------------------------------
// daemon
//-------------------------------------------------------
// open the daemon before opening the wallet
void Wallet::daemon_open(const std::string& daemon_dir, bool confirm_external_bind, bool restricted_rpc, std::string data_dir, unsigned int restore_height) 
{
    // TODO: Rewrite this function
    /*auto wallet_network_type = get_wallet_network_type();
    const std::string port = WalletNetworkPortMap[wallet_network_type][0];
    // Todo: use QProcess to launch monerod
    // Check if there is another monerod process running in the background first
    int monerod = Process::get_process_by_name("monerod");//(argv[1]);//cout << "pid: " << monerod << endl;
    if(monerod != -1) { std::cout << "\033[1;90;49m" << "monerod is running (ID:" << monerod << ")\033[0m" << std::endl; return; } // daemon that was previously running in the background // exit function
    // search for monero daemon (that is packaged with neroshop executable)
    ////std::string daemon_dir = static_cast<std::string>(std::filesystem::current_path()) + "/external/monero-cpp/external/monero-project/build/release/bin/monerod";
    // If neroshop's built-in Monero daemon does not exist, exit function
    if(!std::filesystem::is_regular_file(daemon_dir)) { std::cout << "monerod not found. Please set the path to monerod or use a remote node instead" << "\n"; return; }
    // if neroshop's daemon exists and remote is set to false //if(File::exists(daemon_dir) && remote == false) {  
	// if no other daemon is running, then use daemon that comes packaged with neroshop executable
    std::string ip = (confirm_external_bind == true) ? "0.0.0.0" : "127.0.0.1";
    std::cout << "\033[1;90;49m" << "daemon found: \"" << daemon_dir << "\"" << "\033[0m" << std::endl;
    std::string program  = daemon_dir;
    std::string args = (" --data-dir=" + data_dir) + (" --rpc-bind-ip=" + ip) + (" --rpc-bind-port=" + port);
    if(confirm_external_bind == true) { args = args + " --confirm-external-bind"; }
    if(confirm_external_bind == true && restricted_rpc == true) { args = args + " --restricted-rpc"; }
    auto network_type_str = get_wallet_network_type_as_string();
    if(neroshop::string_tools::lower(network_type_str) != "mainnet") args = args + (" --" + neroshop::string_tools::lower(network_type_str));
    args = args + (" --detach"); // https://monero.stackexchange.com/questions/12005/what-is-the-difference-between-monerod-detach-and-monerod-non-interactive
    std::cout << "\033[1;95;49m" << "$ " << daemon_dir + args << "\033[0m" << std::endl;
    
    // start the daemon (monerod) as a new process on launch
	process = std::unique_ptr<Process>(new Process(daemon_dir, args));
    monerod = process->get_handle();
    std::cout << "\033[1;90;49m" << "started monerod (ID:" << monerod << ")\033[0m" << std::endl;*/
}
//-------------------------------------------------------
// These single probes run on the session worker. Only a successful probe can start sync.
bool Wallet::daemon_connect_local(const std::string& username, const std::string& password) {
    if (!monero_wallet_obj) return false;
    const auto port = WalletNetworkPortMap.at(get_wallet_network_type()).at(0);
    const auto uri = "http://127.0.0.1:" + port;
    monero_wallet_obj->set_daemon_connection(std::make_shared<monero::monero_rpc_connection>(uri, username, password));
    return monero_wallet_obj->is_connected_to_daemon();
}
//-------------------------------------------------------
bool Wallet::daemon_connect_remote(const std::string& ip, const std::string& port, const std::string& username, const std::string& password) {
    if(!monero_wallet_obj.get()) throw std::runtime_error("monero_wallet_full is not opened");
    
    std::string host = ip;
    const auto scheme = host.find("://");
    if (scheme == std::string::npos) {
        host = "http://" + host;
    } else {
        std::transform(host.begin(), host.begin() + scheme, host.begin(),
                       [](unsigned char ch) { return std::tolower(ch); });
    }
    const auto name = host.substr(host.find("://") + 3);
    if ((host.rfind("http://", 0) != 0 && host.rfind("https://", 0) != 0) ||
        name.empty() || name.find_first_of("@/?# \t\r\n") != std::string::npos ||
        (name.find(':') != std::string::npos && (name.front() != '[' || name.back() != ']')) ||
        port.empty() || port.size() > 5 || port.find_first_not_of("0123456789") != std::string::npos ||
        std::stoi(port) < 1 || std::stoi(port) > 65535) throw std::invalid_argument("Invalid node address");
    const auto node_uri = host + ":" + port;
    auto connection = username.empty() && password.empty()
        ? std::make_shared<monero::monero_rpc_connection>(node_uri)
        : std::make_shared<monero::monero_rpc_connection>(node_uri, username, password);
    monero_wallet_obj->set_daemon_connection(connection);
    
    return monero_wallet_obj->is_connected_to_daemon();
}
//-------------------------------------------------------
void Wallet::daemon_close() {
    // TODO: Rewrite this function
    /*if(!process) throw std::runtime_error("process is not initialized");
#ifdef __gnu_linux__
    int monerod = process->get_handle();
    if(monerod != -1) kill(static_cast<pid_t>(monerod), SIGTERM);
#endif*/
}
//-------------------------------------------------------
//-------------------------------------------------------
void Wallet::wallet_info() {
    if(!monero_wallet_obj.get()) throw std::runtime_error("monero_wallet_full is not opened");
    // wallet must be synced with a daemon in order to get the *most recent* wallet info
    if(!monero_wallet_obj.get()->is_synced()) throw std::runtime_error("wallet is not synced with a daemon");
    // get primary_address, balance, unlocked_balance, etc.
    std::string restored_primary = monero_wallet_obj->get_primary_address(); // same as: monero_wallet_obj->get_account(0, true).m_primary_address.get()
    std::cout << "primary_address: " << restored_primary << std::endl;
    uint64_t balance_raw = monero_wallet_obj->get_balance();    // can specify account and subaddress indices
    double balance = (double)balance_raw * PICONERO;
    std::cout << std::fixed << std::setprecision(12) << "balance: " << balance << std::fixed << std::setprecision(2) << std::endl;
    // account ---------------------------------------------------------------
    // account_0 is the default/main account where the primary address derives from
    monero_account account = monero_wallet_obj->get_account(0, true);       // get account with subaddresses
    uint64_t unlocked_balance_raw = account.m_unlocked_balance.get();
    double unlocked_balance = (double)unlocked_balance_raw * PICONERO;
    std::cout << std::fixed << std::setprecision(12) << "unlocked_balance: " << unlocked_balance << std::fixed << std::setprecision(2) << std::endl; // uint64_t
    // view and spend keys ----------------------------------------------------
    std::cout << "view_key: " << get_view_keys().first << std::endl;
    std::cout << "spend_key: " << "(secret)" << std::endl; // since this is intended to be a view-only wallet
    // subaddress -------------------------------------------------------------
    // generate new subaddresses on the default account 0
    std::cout << std::endl;
    /*for(int i = 0; i < 10; i++) wallet->address_new();
    // get number of subaddresses
    std::cout << std::endl;
    std::cout << "address count: " << wallet->get_address_count() << std::endl;
    std::string last_subaddress = wallet->get_last_subaddress();
    std::cout << "last subaddress created: " << last_subaddress << std::endl;*/
}
//-------------------------------------------------------
//-------------------------------------------------------
// setters
//-------------------------------------------------------
void Wallet::set_tx_note(const std::string& txid, const std::string& tx_note) {}
//-------------------------------------------------------
//-------------------------------------------------------
// getters
//-------------------------------------------------------
neroshop::WalletType Wallet::get_wallet_type() const {
    return wallet_type;
}
//-------------------------------------------------------
neroshop::WalletNetworkType Wallet::get_wallet_network_type() const {
    std::lock_guard<std::mutex> lock(keys_mutex);
    return keys ? static_cast<WalletNetworkType>(keys->get_network_type()) : network_type;
}
//-------------------------------------------------------
neroshop::WalletNetworkType Wallet::get_network_type() {
    return network_type;
}
//-------------------------------------------------------
std::string Wallet::get_wallet_network_type_as_string() const {
    auto wallet_network_type = get_wallet_network_type();
    switch(wallet_network_type) {
        case WalletNetworkType::Mainnet: return "mainnet"; // 0
        case WalletNetworkType::Testnet: return "testnet"; // 1
        case WalletNetworkType::Stagenet: return "stagenet"; // 2
        default: return "mainnet";
    }
}
//-------------------------------------------------------
std::string Wallet::get_network_type_as_string() {
    switch(network_type) {
        case WalletNetworkType::Mainnet: return "mainnet"; // 0
        case WalletNetworkType::Testnet: return "testnet"; // 1
        case WalletNetworkType::Stagenet: return "stagenet"; // 2
        default: return "mainnet";
    }
}
//-------------------------------------------------------
//-------------------------------------------------------
std::string Wallet::get_network_port() const {
    auto wallet_network_type = get_wallet_network_type();
    switch(wallet_type) {
        case WalletType::Monero:
            return WalletNetworkPortMap.at(wallet_network_type).at(0);
        case WalletType::Wownero:
            return WalletNetworkPortMap[wallet_network_type][2];
        default:
            return "";
    }
}
//-------------------------------------------------------
//-------------------------------------------------------
double Wallet::get_sync_percentage() const {
    std::lock_guard<std::mutex> lock(wallet_data_mutex);
    return percentage;
}
//-------------------------------------------------------
unsigned long long Wallet::get_sync_height() const {
    std::lock_guard<std::mutex> lock(wallet_data_mutex);
    return height;
}
//-------------------------------------------------------
unsigned long long Wallet::get_sync_start_height() const {
    std::lock_guard<std::mutex> lock(wallet_data_mutex);
    return start_height;
}
//-------------------------------------------------------
unsigned long long Wallet::get_sync_end_height() const {
    std::lock_guard<std::mutex> lock(wallet_data_mutex);
    return end_height;
}
//-------------------------------------------------------
std::string Wallet::get_sync_message() const {
    std::lock_guard<std::mutex> lock(wallet_data_mutex);
    return message;
}
//-------------------------------------------------------
//-------------------------------------------------------
std::string Wallet::get_primary_address() const {
    return with_keys([&] { return keys->get_primary_address(); });
}
//-------------------------------------------------------
std::string Wallet::get_address(unsigned int index) const {
    switch(wallet_type) {
        case WalletType::Monero:
            if(!monero_wallet_obj.get()) throw std::runtime_error("monero_wallet_full is not opened");
            return monero_wallet_obj->get_account(0, true).m_subaddresses[index].m_address.get(); // account_idx is 0
        case WalletType::Wownero:
            return "";
        default:
            return "";
    }
}
//-------------------------------------------------------
unsigned int Wallet::get_address_count() const {  
    switch(wallet_type) {
        case WalletType::Monero:
            if(!monero_wallet_obj.get()) throw std::runtime_error("monero_wallet_full is not opened");
            return monero_wallet_obj->get_account(0, true).m_subaddresses.size(); // subaddresses will be created on account_idx 0
        case WalletType::Wownero:
            return 0;
        default:
            return 0;
    }
}
//-------------------------------------------------------
//-------------------------------------------------------
uint64_t Wallet::get_balance_raw() const {
    switch(wallet_type) {
        case WalletType::Monero:
            if(!monero_wallet_obj.get()) throw std::runtime_error("monero_wallet_full is not opened");
            return monero_wallet_obj->get_balance(); // get wallet balance
        case WalletType::Wownero:
            return 0;
        default:
            return 0;
    }
}
//-------------------------------------------------------
uint64_t Wallet::get_balance_raw(unsigned int account_index) const {
    switch(wallet_type) {
        case WalletType::Monero:
            if(!monero_wallet_obj.get()) throw std::runtime_error("monero_wallet_full is not opened");
            return monero_wallet_obj->get_balance(account_index); // get balance from account
        case WalletType::Wownero:
            return 0;
        default:
            return 0;
    }
}
//------------------------------------------------------- for some reason, "account.m_subaddresses[i].m_address.get()" fails, but "monero_wallet_obj->get_account(0, true).m_subaddresses.size()" usually succeeds ...-> https://stackoverflow.com/questions/68733975/difficult-to-understand-runtime-error-this-is-initialized-failure-in-boost#comment121472560_68733975
uint64_t Wallet::get_balance_raw(unsigned int account_index, unsigned int subaddress_index) const {
    switch(wallet_type) {
        case WalletType::Monero:
            if(!monero_wallet_obj.get()) throw std::runtime_error("monero_wallet_full is not opened");
            return monero_wallet_obj->get_balance(account_index, subaddress_index); // get balance from subaddress
        case WalletType::Wownero:
            return 0;
        default:
            return 0;
    }
}
//-------------------------------------------------------
uint64_t Wallet::get_unlocked_balance_raw() const {
    switch(wallet_type) {
        case WalletType::Monero:
            if(!monero_wallet_obj.get()) throw std::runtime_error("monero_wallet_full is not opened");
            return monero_wallet_obj->get_unlocked_balance(); // get wallet unlocked balance
        case WalletType::Wownero:
            return 0;
        default:
            return 0;
    }
}
//-------------------------------------------------------
uint64_t Wallet::get_unlocked_balance_raw(unsigned int account_index) const {
    switch(wallet_type) {
        case WalletType::Monero:
            if(!monero_wallet_obj.get()) throw std::runtime_error("monero_wallet_full is not opened");
            return monero_wallet_obj->get_unlocked_balance(account_index); // get unlocked balance from account
        case WalletType::Wownero:
            return 0;
        default:
            return 0;
    }         
}
//-------------------------------------------------------
uint64_t Wallet::get_unlocked_balance_raw(unsigned int account_index, unsigned int subaddress_index) const {
    switch(wallet_type) {
        case WalletType::Monero:
            if(!monero_wallet_obj.get()) throw std::runtime_error("monero_wallet_full is not opened");
            return monero_wallet_obj->get_unlocked_balance(account_index, subaddress_index); // get unlocked balance from subaddress
        case WalletType::Wownero:
            return 0;
        default:
            return 0;
    }
}
//-------------------------------------------------------
//-------------------------------------------------------
double Wallet::get_balance() const {
    switch(wallet_type) {
        case WalletType::Monero:
            return get_balance_raw() * PICONERO;
        case WalletType::Wownero:
            return get_balance_raw() * WOWOSHI;
        default:
            return 0;
    }
}
//-------------------------------------------------------
double Wallet::get_balance(unsigned int account_index) const {
    switch(wallet_type) {
        case WalletType::Monero:
            return get_balance_raw(account_index) * PICONERO;
        case WalletType::Wownero:
            return get_balance_raw(account_index) * WOWOSHI;
        default:
            return 0;
    }
}
//-------------------------------------------------------
double Wallet::get_balance(unsigned int account_index, unsigned int subaddress_index) const {
    switch(wallet_type) {
        case WalletType::Monero:
            return get_balance_raw(account_index, subaddress_index) * PICONERO;
        case WalletType::Wownero:
            return get_balance_raw(account_index, subaddress_index) * WOWOSHI;
        default:
            return 0;
    }
}
//-------------------------------------------------------
double Wallet::get_unlocked_balance() const {
    switch(wallet_type) {
        case WalletType::Monero:
            return get_unlocked_balance_raw() * PICONERO;
        case WalletType::Wownero:
            return get_unlocked_balance_raw() * WOWOSHI;
        default:
            return 0;
    }
}
//-------------------------------------------------------
double Wallet::get_unlocked_balance(unsigned int account_index) const {
    switch(wallet_type) {
        case WalletType::Monero:
            return get_unlocked_balance_raw(account_index) * PICONERO;
        case WalletType::Wownero:
            return get_unlocked_balance_raw(account_index) * WOWOSHI;
        default:
            return 0;
    }
}
//-------------------------------------------------------
double Wallet::get_unlocked_balance(unsigned int account_index, unsigned int subaddress_index) const {
    switch(wallet_type) {
        case WalletType::Monero:
            return get_unlocked_balance_raw(account_index, subaddress_index) * PICONERO;
        case WalletType::Wownero:
            return get_unlocked_balance_raw(account_index, subaddress_index) * WOWOSHI;
        default:
            return 0;
    }
}
//-------------------------------------------------------
std::vector<std::string> Wallet::get_transactions() const {
    std::vector<std::string> txs_list;
    /* ****
    // query incoming transfers to account 0
    /*monero_transfer_query transfer_query;
    transfer_query.m_is_incoming = true;
    transfer_query.m_account_index = 0;
    vector<shared_ptr<monero_transfer>> transfers = monero_wallet_obj->get_transfers(transfer_query);

    // query unspent outputs
    monero_output_query output_query;
    output_query.m_is_spent = false;
    vector<shared_ptr<monero_output_wallet>> outputs = wallet_restored->get_outputs(output_query);

    // query a transaction by hash
    monero_tx_query tx_query;
    tx_query.m_hash = "314a0f1375db31cea4dac4e0a51514a6282b43792269b3660166d4d2b46437ca";
    shared_ptr<monero_tx_wallet> tx = wallet_restored->get_txs(tx_query)[0];
    for (const shared_ptr<monero_transfer> transfer : tx->get_transfers()) {
      bool is_incoming = transfer->is_incoming().get();
      uint64_t in_amount = transfer->m_amount.get();
      int account_index = transfer->m_account_index.get();
    }
    */
    return txs_list;
}
//-------------------------------------------------------
unsigned int Wallet::get_transactions_count() const {return 0;}
//-------------------------------------------------------
//-------------------------------------------------------
//-------------------------------------------------------
//-------------------------------------------------------
//-------------------------------------------------------
//-------------------------------------------------------
std::string Wallet::get_last_subaddress() const 
{
    if(!monero_wallet_obj.get()) throw std::runtime_error("monero_wallet_full is not opened");
    // unless wallet is synced to a daemon, you will not be able to get the *most recent* last subaddress created
    if(!monero_wallet_obj.get()->is_synced()) throw std::runtime_error("wallet is not synced with a daemon");
    unsigned int last = monero_wallet_obj->get_account(0, true).m_subaddresses.size() - 1;
    return monero_wallet_obj->get_account(0, true).m_subaddresses[last].m_address.get();
}
//-------------------------------------------------------
//-------------------------------------------------------
std::string Wallet::get_private_view_key() const {
    switch(wallet_type) {
        case WalletType::Monero:
            if(!monero_wallet_obj.get()) throw std::runtime_error("monero_wallet_full is not opened");
            return monero_wallet_obj->get_private_view_key();
        case WalletType::Wownero:
            return "";
        default:
            return "";
    }
}
//-------------------------------------------------------
std::string Wallet::get_public_view_key() const {
    switch(wallet_type) {
        case WalletType::Monero:
            if(!monero_wallet_obj.get()) throw std::runtime_error("monero_wallet_full is not opened");
            return monero_wallet_obj->get_public_view_key();
        case WalletType::Wownero:
            return "";
        default:
            return "";
    }
}
//-------------------------------------------------------
std::pair<std::string, std::string> Wallet::get_view_keys() const {
    switch(wallet_type) {
        case WalletType::Monero:
            if(!monero_wallet_obj.get()) throw std::runtime_error("monero_wallet_full is not opened");
            return std::make_pair(monero_wallet_obj->get_private_view_key(), monero_wallet_obj->get_public_view_key());
        case WalletType::Wownero:
            return std::make_pair("", "");
        default:
            return std::make_pair("", "");
    }
}
//-------------------------------------------------------
std::string Wallet::get_private_spend_key() const {
    switch(wallet_type) {
        case WalletType::Monero:
            if(!monero_wallet_obj.get()) throw std::runtime_error("monero_wallet_full is not opened");
            return monero_wallet_obj->get_private_spend_key();
        case WalletType::Wownero:
            return "";
        default:
            return "";
    }
}
//-------------------------------------------------------
std::string Wallet::get_public_spend_key() const {
    switch(wallet_type) {
        case WalletType::Monero:
            if(!monero_wallet_obj.get()) throw std::runtime_error("monero_wallet_full is not opened");
            return monero_wallet_obj->get_public_spend_key();
        case WalletType::Wownero:
            return "";
        default:
            return "";
    }
}
//-------------------------------------------------------
std::pair<std::string, std::string> Wallet::get_spend_keys() const {
    switch(wallet_type) {
        case WalletType::Monero:
            if(!monero_wallet_obj.get()) throw std::runtime_error("monero_wallet_full is not opened");
            return std::make_pair(monero_wallet_obj->get_private_spend_key(), monero_wallet_obj->get_public_spend_key());
        case WalletType::Wownero:
            return std::make_pair("", "");
        default:
            return std::make_pair("", "");
    }
}
//-------------------------------------------------------
std::string Wallet::get_seed() const {
    return with_keys([&] { return has_seed ? keys->get_seed() : std::string{}; });
}

std::string Wallet::get_seed_language() const {
    return with_keys([&] { return keys->get_seed_language(); });
}

std::vector<std::string> Wallet::get_seed_languages() const {
    switch(wallet_type) {
        case WalletType::Monero:
            return monero::monero_wallet_full::get_seed_languages();
        case WalletType::Wownero:
            return {};
        default:
            return {};
    }
}
//-------------------------------------------------------
//-------------------------------------------------------
std::string Wallet::get_path() const {
    switch(wallet_type) {
        case WalletType::Monero:
            if(!monero_wallet_obj.get()) throw std::runtime_error("monero_wallet_full is not opened");
            return monero_wallet_obj->monero_wallet_full::get_path(); // returns the path of this wallet's file on disk (without the .keys ext)
        case WalletType::Wownero:
            return "";
        default:
            return "";
    }
}
//-------------------------------------------------------
std::string Wallet::get_type() const {
    if(!monero_wallet_obj.get()) throw std::runtime_error("monero_wallet_full is not opened");
    return "";
}
//-------------------------------------------------------
unsigned int Wallet::get_daemon_height() const {
    switch(wallet_type) {
        case WalletType::Monero:
            if(!monero_wallet_obj.get()) throw std::runtime_error("monero_wallet_full is not opened");
            return monero_wallet_obj->get_daemon_height();
        case WalletType::Wownero:
            return 0;
        default:
            return 0;
    }
}
//-------------------------------------------------------
unsigned int Wallet::get_height() const {
    switch(wallet_type) {
        case WalletType::Monero:
            if(!monero_wallet_obj.get()) throw std::runtime_error("monero_wallet_full is not opened");
            return monero_wallet_obj->get_height();
        case WalletType::Wownero:
            return 0;
        default:
            return 0;
    }
}
//-------------------------------------------------------
unsigned int Wallet::get_height_by_date(int year, int month, int day) const {
    switch(wallet_type) {
        case WalletType::Monero:
            if(!monero_wallet_obj.get()) throw std::runtime_error("monero_wallet_full is not opened");
            return monero_wallet_obj->get_height_by_date(year, month, day);
        case WalletType::Wownero:
            return 0;
        default:
            return 0;
    }
}
//-------------------------------------------------------
std::string Wallet::get_version() const {
    switch(wallet_type) {
        case WalletType::Monero:
            if(!monero_wallet_obj.get()) throw std::runtime_error("monero_wallet_full is not opened");
            return "";//monero_version monero::monero_wallet_full::get_version();
            break;
        case WalletType::Wownero:
            return "";
        default:
            return "";
    }
}
//-------------------------------------------------------
//-------------------------------------------------------
void * Wallet::get_handle() const {
    switch(wallet_type) {
        case WalletType::Monero:
            return monero_wallet_obj.get();
        case WalletType::Wownero:
            return nullptr;//wownero_wallet_obj.get();
        default:
            return nullptr;
    }
}
//-------------------------------------------------------
monero_wallet_full * Wallet::get_monero_wallet() const
{
    return monero_wallet_obj.get();
}
//-------------------------------------------------------
//-------------------------------------------------------
//-------------------------------------------------------
bool Wallet::is_opened() const {
    std::lock_guard<std::mutex> lock(keys_mutex);
    return bool(keys);
}
//-------------------------------------------------------
bool Wallet::is_connected_to_daemon() const {
    switch(wallet_type) {
        case WalletType::Monero:
            if(!monero_wallet_obj.get()) throw std::runtime_error("monero_wallet_full is not opened");
            return monero_wallet_obj->is_connected_to_daemon();
        case WalletType::Wownero:
            return false;
        default:
            return false;
    }
}
//-------------------------------------------------------
bool Wallet::is_synced() const {
    switch(wallet_type) {
        case WalletType::Monero:
            if(!monero_wallet_obj.get()) throw std::runtime_error("monero_wallet_full is not opened");
            return monero_wallet_obj->is_synced();
        case WalletType::Wownero:
            return false;
        default:
            return false;
    }
}
//-------------------------------------------------------
bool Wallet::is_daemon_synced() const {
    switch(wallet_type) {
        case WalletType::Monero:
            if(!monero_wallet_obj.get()) throw std::runtime_error("monero_wallet_full is not opened");
            if(!monero_wallet_obj->is_connected_to_daemon()) {
                return false;
            }
            return monero_wallet_obj->is_daemon_synced(); // will cause crash if wallet is not connected to daemon
        case WalletType::Wownero:
            return false;
        default:
            return false;
    }
}
//-------------------------------------------------------
//-------------------------------------------------------
bool Wallet::file_exists(const std::string& filename) const {
    return monero::monero_wallet_full::wallet_exists(filename + ".keys");
}
//-------------------------------------------------------
bool Wallet::is_valid_address(const std::string& address) const {
    auto wallet_network_type = get_wallet_network_type();
    switch(wallet_type) {
        case WalletType::Monero:
            return monero_utils::is_valid_address(address, static_cast<monero::monero_network_type>(wallet_network_type));
        case WalletType::Wownero:
            return false;
        default:
            return false;
    }
}
//-------------------------------------------------------
bool Wallet::is_valid_monero_address(const std::string& address) {
    return monero_utils::is_valid_address(address, static_cast<monero::monero_network_type>(Wallet::network_type));
}
//-------------------------------------------------------
/*bool Wallet::is_valid_wownero_address(const std::string& address) {
    return ;
}*/
//-------------------------------------------------------
bool Wallet::is_valid_openalias_address(const std::string& address) {
    return (string_tools::is_valid_domain(address) || string_tools::is_email(address));
}
//-------------------------------------------------------
bool Wallet::is_cryptonote_based() const {
    return (wallet_type == WalletType::Monero || wallet_type == WalletType::Wownero);
}
//-------------------------------------------------------

}
