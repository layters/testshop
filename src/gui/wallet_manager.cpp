#include "wallet_manager.hpp"

#include "notification_manager.hpp"
#include "../core/tools/logger.hpp"

#include <QClipboard>
#include <QCryptographicHash>
#include <QFile>
#include <QGuiApplication>
#include <QRegularExpression>
#include <QSaveFile>

#include <algorithm>
#include <set>

neroshop::WalletManager::WalletManager(QObject *parent) : QObject(parent)
{
    _wallet = std::make_unique<neroshop::Wallet>(WalletType::Monero); // TODO: replace with: std::make_unique<neroshop::MoneroWallet>();
    _clipboard_timer.setSingleShot(true);
    _clipboard_timer.setInterval(60000);
    connect(&_clipboard_timer, &QTimer::timeout, this, &WalletManager::clearCopiedSeed);
    connect(qApp, &QCoreApplication::aboutToQuit, this, &WalletManager::clearCopiedSeed);
}

neroshop::WalletManager::~WalletManager() {
    #ifdef NEROSHOP_DEBUG
    std::cout << "wallet manager deleted\n";
    #endif
}

neroshop::Wallet * neroshop::WalletManager::getWallet() const {
    return _wallet.get();
}

// TODO: replace function return type with enum
int neroshop::WalletManager::createRandomWallet(const QString& password, const QString& confirm_pwd, const QString& path) {
    if (!_wallet)
        throw std::runtime_error("neroshop::Wallet is not initialized");
    dropTransfer();
    emit walletAboutToChange();
    auto error = _wallet->create_random(password.toStdString(),
                                        confirm_pwd.toStdString(),
                                        path.toStdString());
    emit walletChanged();
    if(error == static_cast<int>(WalletError::Ok)) emit isOpenedChanged();
    return static_cast<int>(error);
}

int neroshop::WalletManager::restoreFromSeed(const QString& seed, unsigned int restore_height) {
    if (!_wallet)
        throw std::runtime_error("neroshop::Wallet is not initialized");
    dropTransfer();
    emit walletAboutToChange();
    auto error = _wallet->restore_from_seed(seed.toStdString(), restore_height);
    emit walletChanged();
    if(error == static_cast<int>(WalletError::Ok)) emit isOpenedChanged();
    return static_cast<int>(error);
}

int neroshop::WalletManager::restoreFromKeys(const QString& primary_address, const QString& private_view_key, const QString& private_spend_key) {
    if (!_wallet)
        throw std::runtime_error("neroshop::Wallet is not initialized");
    dropTransfer();
    emit walletAboutToChange();
    auto error = _wallet->restore_from_keys(primary_address.toStdString(),
                                               private_view_key.toStdString(),
                                               private_spend_key.toStdString());
    emit walletChanged();
    if(error == static_cast<int>(WalletError::Ok)) emit isOpenedChanged();
    return static_cast<int>(error);
}

int neroshop::WalletManager::open(const QString& path, const QString& password) {
    if (!_wallet)
        throw std::runtime_error("neroshop::Wallet is not initialized");
    dropTransfer();
    emit walletAboutToChange();
    auto error = _wallet->open(path.toStdString(), password.toStdString());
    emit walletChanged();
    if(error == static_cast<int>(WalletError::Ok)) emit isOpenedChanged();
    return static_cast<int>(error);
}

void neroshop::WalletManager::close(bool save) {
    if (!_wallet)
        throw std::runtime_error("neroshop::Wallet is not initialized");
    dropTransfer();
    emit walletAboutToChange();
    _wallet->close(save);
    // set monero_wallet to nullptr so that we know it has been deleted
    _wallet->monero_wallet_obj.reset();
    emit walletChanged();
    emit isOpenedChanged();
}

bool neroshop::WalletManager::verifyPassword(const QString& password) {
    if(!_wallet) throw std::runtime_error("neroshop::Wallet is not initialized");
    return _wallet->verify_password(password.toStdString());
}


QVariantMap neroshop::WalletManager::createUniqueSubaddressObject(unsigned int account_idx, const QString & label) {
    if (!_wallet)
        throw std::runtime_error("neroshop::Wallet is not initialized");
    QVariantMap subaddress_object;
    monero::monero_subaddress subaddress = _wallet->create_subaddress(account_idx,
                                                                      label.toStdString());
    subaddress_object.insert("account_index", subaddress.m_account_index.get());
    subaddress_object.insert("index", subaddress.m_index.get());
    subaddress_object.insert("address", QString::fromStdString(subaddress.m_address.get()));
    subaddress_object.insert("label", QString::fromStdString(subaddress.m_label.get()));
    subaddress_object.insert("balance", (qulonglong(subaddress.m_balance.get()) * PICONERO));
    subaddress_object.insert("unlocked_balance", (qulonglong(subaddress.m_unlocked_balance.get()) * PICONERO));
    subaddress_object.insert("num_unspent_outputs", qulonglong(subaddress.m_num_unspent_outputs.get()));
    subaddress_object.insert("is_used", subaddress.m_is_used.get());
    subaddress_object.insert("num_blocks_to_unlock", qulonglong(subaddress.m_num_blocks_to_unlock.get())); // uint64_t is an unsigned long long so we have to convert it into a qulonglong
    // Usage: console.log("subaddress: ", (!Wallet.isGenerated()) ? "" : Wallet.createUniqueSubaddressObject(0).address)
    return subaddress_object;
}


// Exact conversions between XMR text and piconero, without floating point
static QString piconeroToString(uint64_t piconero) {
    return QString("%1.%2").arg(piconero / 1000000000000ULL)
                           .arg(piconero % 1000000000000ULL, 12, 10, QChar('0'));
}

static bool piconeroFromString(const QString& text, uint64_t& piconero) {
    static const QRegularExpression pattern("^([0-9]{1,8})(?:\\.([0-9]{1,12}))?$");
    const auto match = pattern.match(text.trimmed());
    if(!match.hasMatch()) return false;
    const uint64_t whole = match.captured(1).toULongLong();
    const uint64_t fraction = match.captured(2).leftJustified(12, '0').toULongLong();
    if(whole > (UINT64_MAX - fraction) / 1000000000000ULL) return false;
    piconero = whole * 1000000000000ULL + fraction;
    return true;
}

// A created transaction points back at itself, it has to be freed by hand
static void freeTxs(std::vector<std::shared_ptr<monero_tx_wallet>>& txs) {
    for(const auto& tx : txs) monero_utils::free(std::static_pointer_cast<monero_tx>(tx));
    txs.clear();
}

bool neroshop::WalletManager::isTransferBusy() const {
    return _transfer_busy;
}

void neroshop::WalletManager::setTransferBusy(bool busy) {
    if(_transfer_busy == busy) return;
    _transfer_busy = busy;
    emit transferBusyChanged();
}

// Waits for a running transfer and forgets the unconfirmed one. Called before the wallet changes
void neroshop::WalletManager::dropTransfer() {
    if(_transfer_job.valid()) _transfer_job.wait();
    if(_history_job.valid()) _history_job.wait();
    ++_history_generation;
    _history_busy = _history_again = false;
    ++_transfer_generation;
    freeTxs(_pending_txs);
    setTransferBusy(false);
    clearCopiedSeed();
}

void neroshop::WalletManager::prepareTransfer(const QVariantList &recipients) {
    if(_transfer_busy) { emit transferFailed(tr("The wallet is still busy. Please try again in a moment")); return; }
    freeTxs(_pending_txs);
    const unsigned int generation = ++_transfer_generation;
    monero_wallet_full * wallet = _wallet->get_monero_wallet();
    if(!wallet) { emit transferFailed(tr("No wallet is open")); return; }
    monero_tx_config config;
    config.m_account_index = 0;
    config.m_relay = false;
    QVariantList shown;
    uint64_t total = 0;
    bool sweep = false;
    try {
        if(!wallet->is_synced()) { emit transferFailed(tr("The wallet must be fully synced with the daemon")); return; }

        for(int i = 0; i < recipients.size(); i++) {
            const QVariantMap recipient = recipients[i].toMap();
            const QString address = recipient["address"].toString().trimmed();
            uint64_t amount = 0;
            // Never skip a recipient: one bad entry stops the whole transfer
            if(!monero_utils::is_valid_address(address.toStdString(), wallet->get_network_type())) {
                emit transferFailed(tr("Recipient %1: this is not a valid address for this network").arg(i + 1)); return;
            }
            if(!piconeroFromString(recipient["amount"].toString(), amount) || amount == 0 || amount > UINT64_MAX - total) {
                emit transferFailed(tr("Recipient %1: enter an amount above zero with at most 12 decimals").arg(i + 1)); return;
            }
            total += amount;
            config.m_destinations.push_back(std::make_shared<monero_destination>(address.toStdString(), amount));
            shown.append(QVariantMap{{"address", address}, {"amount", piconeroToString(amount)}});
        }
        if(shown.isEmpty()) { emit transferFailed(tr("There is no recipient")); return; }
        const uint64_t unlocked = wallet->get_unlocked_balance(0);
        if(total > unlocked) { emit transferFailed(tr("The unlocked balance is not enough")); return; }
        // The whole balance: sweep, so that the fee is taken out of the amount
        sweep = (shown.size() == 1 && total == unlocked);
        if(sweep) {
            config.m_address = config.m_destinations[0]->m_address;
            config.m_destinations.clear();
        }
    } catch(const std::exception& e) {
        emit transferFailed(QString::fromStdString(e.what())); return;
    }

    setTransferBusy(true);
    _transfer_job = std::async(std::launch::async, [this, wallet, config, sweep, shown, total, generation]() {
        std::vector<std::shared_ptr<monero_tx_wallet>> txs;
        QString error;
        try {
            if(sweep) txs = wallet->sweep_unlocked(config);
            else txs.push_back(wallet->create_tx(config));
            if(txs.empty()) error = tr("No transaction was created");
        } catch(const std::exception& e) {
            error = QString::fromStdString(e.what());
        }
        QMetaObject::invokeMethod(this, [this, txs, error, sweep, shown, total, generation]() {
            setTransferBusy(false);
            if(generation != _transfer_generation) return; // cancelled
            if(!error.isEmpty()) { emit transferFailed(error); return; }
            uint64_t fee = 0, sent = 0;
            for(const auto& tx : txs) {
                bool complete = tx && tx->m_fee && tx->m_outgoing_transfer;
                if(complete) for(const auto& destination : tx->m_outgoing_transfer->m_destinations) {
                    if(destination->m_amount) sent += *destination->m_amount;
                    else complete = false;
                }
                if(!complete) { emit transferFailed(tr("The created transaction could not be checked. Nothing was sent")); return; }
                fee += *tx->m_fee;
            }
            QVariantList list = shown;
            if(sweep) {
                QVariantMap recipient = list[0].toMap();
                recipient["amount"] = piconeroToString(sent);
                list[0] = recipient;
            } else if(sent != total) {
                emit transferFailed(tr("The created transaction does not match the amounts entered. Nothing was sent")); return;
            }
            _pending_txs = txs;
            emit transferPrepared(QVariantMap{{"recipients", list}, {"amount", piconeroToString(sent)},
                {"fee", piconeroToString(fee)}, {"total", piconeroToString(sent + fee)}, {"count", static_cast<int>(txs.size())}});
        }, Qt::QueuedConnection);
    });
}

void neroshop::WalletManager::confirmTransfer() {
    monero_wallet_full * wallet = _wallet->get_monero_wallet();
    if(_transfer_busy || _pending_txs.empty() || !wallet) return;
    std::vector<std::shared_ptr<monero_tx_wallet>> txs;
    txs.swap(_pending_txs); // can only be relayed once
    const unsigned int generation = _transfer_generation;
    setTransferBusy(true);
    _transfer_job = std::async(std::launch::async, [this, wallet, txs, generation]() mutable {
        QStringList hashes;
        QString error;
        try {
            for(const auto& tx : txs) hashes << QString::fromStdString(wallet->relay_tx(*tx));
        } catch(const std::exception& e) {
            error = QString::fromStdString(e.what());
        }
        if(!hashes.isEmpty()) {
            // keeps the destinations in the history after a restart. In-memory wallets have no file
            try { wallet->save(); } catch(const std::exception& e) { neroshop::log_error("{}", e.what()); }
        }
        const int count = static_cast<int>(txs.size());
        freeTxs(txs);
        QMetaObject::invokeMethod(this, [this, hashes, error, count, generation]() {
            setTransferBusy(false);
            if(generation != _transfer_generation) return;
            emit balanceChanged();
            emit transfersChanged();
            if(error.isEmpty()) emit transferSent(hashes.join(", "));
            else if(hashes.isEmpty()) emit transferFailed(error);
            else emit transferFailed(tr("Only %1 of %2 transactions were sent: %3. Check the history before sending again").arg(hashes.size()).arg(count).arg(error));
        }, Qt::QueuedConnection);
    });
}

void neroshop::WalletManager::cancelTransfer() {
    ++_transfer_generation;
    freeTxs(_pending_txs);
}

QString neroshop::WalletManager::getSpendableBalanceText() const {
    monero_wallet_full * wallet = _wallet->get_monero_wallet();
    try {
        if(wallet) return piconeroToString(wallet->get_unlocked_balance(0));
    } catch(const std::exception& e) { neroshop::log_error("{}", e.what()); }
    return QString();
}

// Addresses the app has labelled for an order or an escrow payout start with this
static bool isOrderLabel(const std::string& label) {
    return label.rfind("neroshop ", 0) == 0;
}

QVariantList neroshop::WalletManager::getSubaddresses() const {
    QVariantList list;
    monero_wallet_full * wallet = _wallet->get_monero_wallet();
    if(!wallet) return list;
    try {
        for(const auto& subaddress : wallet->get_subaddresses(0, {})) {
            if(!subaddress.m_index || !subaddress.m_address) continue;
            const std::string label = subaddress.m_label ? *subaddress.m_label : "";
            list.append(QVariantMap{{"index", *subaddress.m_index},
                {"address", QString::fromStdString(*subaddress.m_address)},
                {"label", QString::fromStdString(label)},
                {"used", subaddress.m_is_used && *subaddress.m_is_used},
                {"order", isOrderLabel(label)}});
        }
    } catch(const std::exception& e) { neroshop::log_error("{}", e.what()); }
    return list;
}

QVariantMap neroshop::WalletManager::addSubaddress() {
    monero_wallet_full * wallet = _wallet->get_monero_wallet();
    if(!wallet) return {{"error", tr("No wallet is open")}};
    if(_transfer_busy) return {{"error", tr("The wallet is still busy. Please try again in a moment")}};
    try {
        // an unsynced wallet can hand out an address that already received money
        if(!wallet->is_synced()) return {{"error", tr("The wallet must be fully synced with the daemon")}};
        // Direct order payments stop after a long run of unused addresses, so don't let it grow
        int unused = 0;
        for(const auto& subaddress : wallet->get_subaddresses(0, {})) {
            if(subaddress.m_is_used && *subaddress.m_is_used) unused = 0;
            else if(subaddress.m_index.get() > 0 && !isOrderLabel(subaddress.m_label ? *subaddress.m_label : "")) unused++;
        }
        if(unused >= 20) return {{"error", tr("There are already 20 unused addresses. Please use one of them")}};
        const auto index = wallet->create_subaddress(0, "").m_index.get();
        // otherwise the same address is "new" again after a restart
        try { wallet->save(); } catch(const std::exception& e) { neroshop::log_error("{}", e.what()); }
        return {{"index", index}};
    } catch(const std::exception& e) {
        return {{"error", QString::fromStdString(e.what())}};
    }
}

bool neroshop::WalletManager::hasWalletFile() const {
    monero_wallet_full * wallet = _wallet->get_monero_wallet();
    try {
        return wallet && !wallet->get_path().empty();
    } catch(const std::exception& e) { neroshop::log_error("{}", e.what()); }
    return false;
}

QVariantMap neroshop::WalletManager::revealSeed(const QString& password) const {
    if(!_wallet->get_monero_wallet()) return {{"error", tr("No wallet is open")}};
    // without a file there is no password that could protect the seed
    if(!hasWalletFile()) return {{"error", tr("This wallet was opened without a wallet file, so it has no password and the seed phrase is not shown here")}};
    try {
        if(!_wallet->verify_password(password.toStdString())) return {{"error", tr("Wrong password")}};
    } catch(const std::exception& e) {
        neroshop::log_error("{}", e.what());
        return {{"error", tr("The password could not be checked")}};
    }
    try {
        const QStringList words = QString::fromStdString(_wallet->get_seed()).split(' ');
        if(words.size() > 1) return {{"words", words}}; // an empty seed still gives one empty word
    } catch(const std::exception& e) { neroshop::log_error("{}", e.what()); }
    return {{"error", tr("This wallet has no seed phrase. It is view-only or was restored from keys")}};
}

void neroshop::WalletManager::copySeed() {
    if(!_wallet->get_monero_wallet()) return;
    try {
        const QString seed = QString::fromStdString(_wallet->get_seed());
        QGuiApplication::clipboard()->setText(seed);
        _copied_seed_hash = QCryptographicHash::hash(seed.toUtf8(), QCryptographicHash::Sha256);
        _clipboard_timer.start();
    } catch(const std::exception& e) { neroshop::log_error("{}", e.what()); }
}

void neroshop::WalletManager::clearCopiedSeed() {
    if(_copied_seed_hash.isEmpty()) return;
    QClipboard * clipboard = QGuiApplication::clipboard();
    if(QCryptographicHash::hash(clipboard->text().toUtf8(), QCryptographicHash::Sha256) == _copied_seed_hash) clipboard->clear();
    _copied_seed_hash.clear();
    _clipboard_timer.stop();
}

static bool writeFile(const QString& path, const QByteArray& data) {
    QSaveFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(data) == data.size() && file.commit();
}

// Returns an empty text if it worked. Whatever fails, the old password has to keep working
static QString changeWalletPassword(neroshop::Wallet * core, monero_wallet_full * wallet, const std::string& current, const std::string& next) {
    const QString not_changed = neroshop::WalletManager::tr("The password was not changed. Your current password still works");
    QString keys_path, cache_path;
    QByteArray keys, cache;
    try {
        cache_path = QString::fromStdString(wallet->get_path());
        keys_path = cache_path + ".keys";
        wallet->save(); // the copy below is current and the folder can be written
    } catch(const std::exception& e) {
        neroshop::log_error("{}", e.what());
        return not_changed;
    }
    // wallet2 writes the keys file and then the cache file: keep both to put them back together
    QFile keys_file(keys_path), cache_file(cache_path);
    if(!keys_file.open(QIODevice::ReadOnly) || !cache_file.open(QIODevice::ReadOnly)) return not_changed;
    keys = keys_file.readAll();
    cache = cache_file.readAll();
    keys_file.close();
    cache_file.close();
    try {
        return core->change_password(current, next) ? QString() : neroshop::WalletManager::tr("The current password is wrong");
    } catch(const std::exception& e) {
        neroshop::log_error("{}", e.what());
    }
    const bool keys_restored = writeFile(keys_path, keys);
    const bool cache_restored = writeFile(cache_path, cache);
    try {
        wallet->change_password(current, current); // the open wallet goes back to the current password too
    } catch(const std::exception& e) {
        neroshop::log_error("{}", e.what());
    }
    if(keys_restored && cache_restored) return not_changed;
    return neroshop::WalletManager::tr("The password could not be changed and the wallet files could not be put back. Write down your seed phrase before you close the app");
}

void neroshop::WalletManager::changePassword(const QString& current_password, const QString& new_password, const QString& confirm_pwd) {
    monero_wallet_full * wallet = _wallet->get_monero_wallet();
    if(!wallet) { emit passwordChangeFinished(tr("No wallet is open")); return; }
    if(!hasWalletFile()) { emit passwordChangeFinished(tr("This wallet has no wallet file, so there is no password to change")); return; }
    if(_transfer_busy || !_pending_txs.empty()) { emit passwordChangeFinished(tr("Finish the transfer first")); return; }
    try {
        if(!_wallet->verify_password(current_password.toStdString())) { emit passwordChangeFinished(tr("The current password is wrong")); return; }
    } catch(const std::exception& e) {
        neroshop::log_error("{}", e.what());
        emit passwordChangeFinished(tr("The password could not be checked")); return;
    }
    // the same rules as at registration
    if(new_password.length() < 8) { emit passwordChangeFinished(tr("The new password is too short (minimum length: 8)")); return; }
    if(new_password != confirm_pwd) { emit passwordChangeFinished(tr("The new passwords do not match")); return; }

    setTransferBusy(true); // no transfer and no change of wallet while the files are written
    const unsigned int generation = _history_generation;
    neroshop::Wallet * core = _wallet.get();
    const std::string current = current_password.toStdString(), next = new_password.toStdString();
    _transfer_job = std::async(std::launch::async, [this, core, wallet, current, next, generation]() {
        const QString error = changeWalletPassword(core, wallet, current, next);
        QMetaObject::invokeMethod(this, [this, error, generation]() {
            if(generation != _history_generation) return; // another wallet by now
            setTransferBusy(false);
            emit passwordChangeFinished(error);
        }, Qt::QueuedConnection);
    });
}

QString neroshop::WalletManager::signMessage(const QString& message) const {
    if (!_wallet)
        throw std::runtime_error("neroshop::Wallet is not initialized");
    return QString::fromStdString(
        _wallet->sign_message(message.toStdString(),
                              monero_message_signature_type::SIGN_WITH_SPEND_KEY));
}

bool neroshop::WalletManager::verifyMessage(const QString& message, const QString& signature) const {
    if (!_wallet)
        throw std::runtime_error("neroshop::Wallet is not initialized");
    return _wallet->verify_message(message.toStdString(), signature.toStdString());
}

QString neroshop::WalletManager::makeUri(const QString& address, double tx_amount, const QString& tx_description, const QString& recipient_name) const {
    if(!_wallet) throw std::runtime_error("neroshop::Wallet is not initialized");
    return QString::fromStdString(_wallet->make_uri(address.toStdString(), tx_amount, tx_description.toStdString(), recipient_name.toStdString()));
}

QVariantMap neroshop::WalletManager::parseUriToObject(const QString& uri) const {
    if(!_wallet) throw std::runtime_error("neroshop::Wallet is not initialized");
    QVariantMap uri_object;
    std::string address;
    double tx_amount;
    std::string tx_description;
    std::string recipient_name;
    
    Wallet::parse_uri(uri.toStdString(), address, tx_amount, tx_description, recipient_name);
    
    uri_object.insert("address", QString::fromStdString(address));
    uri_object.insert("tx_amount", tx_amount);
    uri_object.insert("tx_description", QString::fromStdString(tx_description));
    uri_object.insert("recipient_name", QString::fromStdString(recipient_name));
    
    return uri_object;
}

int neroshop::WalletManager::getWalletType() const {
    if (!_wallet)
        throw std::runtime_error("neroshop::Wallet is not initialized");
    return static_cast<int>(_wallet->get_wallet_type());
}

int neroshop::WalletManager::getNetworkType() const {
    if (!_wallet)
        throw std::runtime_error("neroshop::Wallet is not initialized");
    return static_cast<int>(_wallet->get_wallet_network_type());
}

QString neroshop::WalletManager::getNetworkTypeString() const {
    if (!_wallet)
        throw std::runtime_error("neroshop::Wallet is not initialized");
    return QString::fromStdString(_wallet->get_wallet_network_type_as_string());
}

QString neroshop::WalletManager::getNetworkPort() const {
    if (!_wallet) throw std::runtime_error("neroshop::Wallet is not initialized");
    return QString::fromStdString(_wallet->get_network_port());
}

QString neroshop::WalletManager::getSeed() const {
    if (!_wallet)
        throw std::runtime_error("neroshop::Wallet is not initialized");
    /*if (!_wallet->get_monero_wallet())
        return "";*/
    return QString::fromStdString(_wallet->get_seed());
}

QStringList neroshop::WalletManager::getSeedList() const {
    if (!_wallet)
        throw std::runtime_error("neroshop::Wallet is not initialized");
    QStringList seed_phrase = QString::fromStdString(_wallet->get_seed())
                                  .split(' ');
    return seed_phrase;
}

QString neroshop::WalletManager::getSeedLanguage() const {
    if (!_wallet) throw std::runtime_error("neroshop::Wallet is not initialized");
    return QString::fromStdString(_wallet->get_seed_language());
}

QStringList neroshop::WalletManager::getSeedLanguages() const {
    if (!_wallet) throw std::runtime_error("neroshop::Wallet is not initialized");
    QStringList seed_languages;
    for(const auto& lang : _wallet->get_seed_languages()) {
        seed_languages.append(QString::fromStdString(lang));
    }
    return seed_languages;
}

QString neroshop::WalletManager::getPrimaryAddress() const {
    if (!_wallet)
        throw std::runtime_error("neroshop::Wallet is not initialized");
    return QString::fromStdString(_wallet->get_primary_address());
}

QStringList neroshop::WalletManager::getAddressesAll() const {
    if (!_wallet)
        throw std::runtime_error("neroshop::Wallet is not initialized");
    QStringList addresses;
    for (auto address : _wallet->get_addresses_all(0)) {
        addresses << QString::fromStdString(address.m_address.get());//std::cout << address << std::endl;
    }
    return addresses;
}

QStringList neroshop::WalletManager::getAddressesUsed() const{
    if (!_wallet)
        throw std::runtime_error("neroshop::Wallet is not initialized");
    QStringList addresses;
    for (auto address : _wallet->get_addresses_used(0)) {
        addresses << QString::fromStdString(address.m_address.get());//std::cout << address << " (used)" << std::endl;
    }
    return addresses;    
}

QStringList neroshop::WalletManager::getAddressesUnused() const {
    if (!_wallet)
        throw std::runtime_error("neroshop::Wallet is not initialized");
    QStringList addresses;
    for (auto address : _wallet->get_addresses_unused(0)) {
        addresses << QString::fromStdString(address.m_address.get());//std::cout << address << std::endl;
    }
    return addresses;    
}

double neroshop::WalletManager::getBalanceLocked() const {
    if (!_wallet)
        throw std::runtime_error("neroshop::Wallet is not initialized");
    return _wallet->get_balance();
}

double neroshop::WalletManager::getBalanceLocked(unsigned int account_index) const {
    if (!_wallet)
        throw std::runtime_error("neroshop::Wallet is not initialized");
    return _wallet->get_balance(account_index);
}

double neroshop::WalletManager::getBalanceLocked(unsigned int account_index, unsigned int subaddress_index) const {
    if (!_wallet)
        throw std::runtime_error("neroshop::Wallet is not initialized");
    return _wallet->get_balance(account_index, subaddress_index);
}

double neroshop::WalletManager::getBalanceUnlocked() const {
    if (!_wallet)
        throw std::runtime_error("neroshop::Wallet is not initialized");
    return _wallet->get_unlocked_balance();
}

double neroshop::WalletManager::getBalanceUnlocked(unsigned int account_index) const {
    if (!_wallet)
        throw std::runtime_error("neroshop::Wallet is not initialized");
    return _wallet->get_unlocked_balance(account_index);
}

double neroshop::WalletManager::getBalanceUnlocked(unsigned int account_index, unsigned int subaddress_index) const {
    if (!_wallet)
        throw std::runtime_error("neroshop::Wallet is not initialized");
    return _wallet->get_unlocked_balance(account_index, subaddress_index);
}


// Newest first. A field the wallet does not know stays empty
using HistoryRows = std::vector<std::pair<std::pair<uint64_t, uint64_t>, QVariantMap>>; // {height, time}, row

// Adds the transfers that meet the query. Only a query that includes incoming pool payments asks the node
static void readTransfers(monero_wallet_full * wallet, const monero_transfer_query& query, HistoryRows& rows) {
    const auto transfers = wallet->get_transfers(query);
    std::set<std::shared_ptr<monero_tx_wallet>> txs;
    for (const auto& transfer : transfers) {
        const auto tx = transfer->m_tx;
        if (!tx) continue;
        txs.insert(tx);
        const bool incoming = transfer->is_incoming().get();
        const bool confirmed = tx->m_is_confirmed && *tx->m_is_confirmed;
        uint64_t height = 0, timestamp = 0;
        if (tx->m_block) {
            if (tx->m_block->m_height) height = *tx->m_block->m_height;
            if (tx->m_block->m_timestamp) timestamp = *tx->m_block->m_timestamp;
        }
        if (!timestamp && tx->m_received_timestamp) timestamp = *tx->m_received_timestamp;

        QVariantList destinations;
        auto add = [&destinations](const std::string& address, const boost::optional<uint64_t>& amount) {
            destinations.append(QVariantMap{{"address", QString::fromStdString(address)},
                {"amount", amount ? piconeroToString(*amount) : QString()}});
        };
        if (incoming) { // the own address that received it
            const auto in = std::dynamic_pointer_cast<monero_incoming_transfer>(transfer);
            if (in && in->m_address) add(*in->m_address, in->m_amount);
        } else { // only known to the wallet that created the transaction
            const auto out = std::dynamic_pointer_cast<monero_outgoing_transfer>(transfer);
            if (out) for (const auto& destination : out->m_destinations) {
                if (destination->m_address) add(*destination->m_address, destination->m_amount);
            }
        }

        const QString hash = tx->m_hash ? QString::fromStdString(*tx->m_hash) : QString();
        QVariantMap row;
        // stays the same when the list is loaded again; one tx can pay several own addresses
        row.insert("key", hash + (incoming && !destinations.isEmpty() ? destinations[0].toMap()["address"].toString() : QString("out")));
        row.insert("is_incoming", incoming);
        row.insert("amount", transfer->m_amount ? piconeroToString(*transfer->m_amount) : QString());
        row.insert("fee", tx->m_fee ? piconeroToString(*tx->m_fee) : QString());
        row.insert("tx_id", hash);
        row.insert("destinations", destinations);
        row.insert("height", height ? QString::number(height) : QString());
        row.insert("timestamp", static_cast<double>(timestamp)); // seconds, 0 if unknown
        row.insert("note", tx->m_note ? QString::fromStdString(*tx->m_note) : QString());
        row.insert("confirmations", static_cast<double>(tx->m_num_confirmations ? *tx->m_num_confirmations : 0));
        row.insert("pending", !confirmed);
        row.insert("failed", tx->m_is_failed && *tx->m_is_failed);
        row.insert("locked", tx->m_is_locked && *tx->m_is_locked);
        rows.push_back({{confirmed ? height : UINT64_MAX, timestamp}, row});
    }
    for (const auto& tx : txs) monero_utils::free(std::static_pointer_cast<monero_tx>(tx));
}

static QVariantList sortedRows(HistoryRows rows) {
    std::stable_sort(rows.begin(), rows.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    QVariantList list;
    for (const auto& row : rows) list.append(row.second);
    return list;
}

// What the wallet file knows: everything sent from this wallet, and the payments that are in a block
static HistoryRows readStoredTransfers(monero_wallet_full * wallet) {
    HistoryRows rows;
    monero_transfer_query sent;
    sent.m_is_incoming = false;
    readTransfers(wallet, sent, rows);

    const auto received = std::make_shared<monero_transfer_query>();
    received->m_is_incoming = true;
    received->m_tx_query = std::make_shared<monero_tx_query>();
    received->m_tx_query->m_is_confirmed = true;
    received->m_tx_query->m_transfer_query = received;
    readTransfers(wallet, *received, rows);
    monero_utils::free(std::static_pointer_cast<monero_tx>(received->m_tx_query));
    return rows;
}

// Payments to this wallet that are not in a block yet
static void readPoolTransfers(monero_wallet_full * wallet, HistoryRows& rows) {
    const auto query = std::make_shared<monero_transfer_query>();
    query->m_is_incoming = true;
    query->m_tx_query = std::make_shared<monero_tx_query>();
    query->m_tx_query->m_in_tx_pool = true;
    query->m_tx_query->m_transfer_query = query;
    readTransfers(wallet, *query, rows);
    monero_utils::free(std::static_pointer_cast<monero_tx>(query->m_tx_query));
}

// The node may be slow or gone, so this runs in the background. "quick" hands over the stored history first
void neroshop::WalletManager::loadTransfers(bool quick) {
    monero_wallet_full * wallet = _wallet->get_monero_wallet();
    if(!wallet) { emit transfersLoaded(QVariantList(), false); return; }
    if(_history_busy) { _history_again = true; return; }
    _history_busy = true;
    const unsigned int generation = _history_generation;
    _history_job = std::async(std::launch::async, [this, wallet, generation, quick]() {
        // hands a result over to the window's thread
        auto deliver = [this, generation](const QVariantList& list, bool connected, bool failed, bool done) {
            QMetaObject::invokeMethod(this, [this, generation, list, connected, failed, done]() {
                if(generation != _history_generation) return; // another wallet by now
                if(done) _history_busy = false;
                if(failed) emit transfersLoadFailed();
                else emit transfersLoaded(list, connected);
                if(done && _history_again) { _history_again = false; loadTransfers(); }
            }, Qt::QueuedConnection);
        };
        HistoryRows rows;
        try {
            rows = readStoredTransfers(wallet);
        } catch(const std::exception& e) {
            neroshop::log_error("{}", e.what());
            deliver(QVariantList(), false, true, true); return;
        }
        // not known yet whether there is a node, so the window is told that there is one
        if(quick && !rows.empty()) deliver(sortedRows(rows), true, false, false);
        bool connected = false;
        try {
            if(wallet->is_connected_to_daemon()) {
                readPoolTransfers(wallet, rows);
                connected = true;
            }
        } catch(const std::exception& e) {
            neroshop::log_error("{}", e.what());
        }
        deliver(sortedRows(rows), connected, false, true);
    });
}


void neroshop::WalletManager::nodeConnect(const QString& ip, const QString& port, const QString& username, const QString& password) {
    if (!_wallet) throw std::runtime_error("neroshop::Wallet is not initialized");
    _wallet->daemon_connect_remote(ip.toStdString(),
                                   port.toStdString(),
                                   username.toStdString(),
                                   password.toStdString(),
                                   this);//_wallet.get());
}

void neroshop::WalletManager::daemonConnect(const QString& username, const QString& password) {
    if (!_wallet) throw std::runtime_error("neroshop::Wallet is not initialized");
    _wallet->daemon_connect_local(username.toStdString(), password.toStdString());
}

void neroshop::WalletManager::daemonExecute(const QString& daemon_dir, bool confirm_external_bind, bool restricted_rpc, QString data_dir, unsigned int restore_height) {//const {
    if (!_wallet) throw std::runtime_error("neroshop::Wallet is not initialized");
    _wallet->daemon_open(daemon_dir.toStdString(),
                         confirm_external_bind,
                         restricted_rpc,
                         data_dir.toStdString(),
                         restore_height);
}


double neroshop::WalletManager::getSyncPercentage() const {
    std::lock_guard<std::mutex> lock(_wallet->wallet_data_mutex);
    return _wallet->percentage; //wallet->get_sync_percentage();
}

unsigned int neroshop::WalletManager::getSyncHeight() const {
    std::lock_guard<std::mutex> lock(_wallet->wallet_data_mutex);
    return _wallet->height; //wallet->get_sync_height();
}

unsigned int neroshop::WalletManager::getSyncStartHeight() const {
    std::lock_guard<std::mutex> lock(_wallet->wallet_data_mutex);
    return _wallet->start_height; //wallet->get_sync_start_height();
}

unsigned int neroshop::WalletManager::getSyncEndHeight() const {
    std::lock_guard<std::mutex> lock(_wallet->wallet_data_mutex);
    return _wallet->end_height; //wallet->get_sync_end_height();
}

QString neroshop::WalletManager::getSyncMessage() const {
    std::lock_guard<std::mutex> lock(_wallet->wallet_data_mutex);
    return QString::fromStdString(
        _wallet->message); //QString::fromStdString(wallet->get_sync_message());
}

void neroshop::WalletManager::setWalletType(unsigned int wallet_type) {
    if (!_wallet)
        throw std::runtime_error("neroshop::Wallet is not initialized");
    _wallet->set_wallet_type(static_cast<WalletType>(wallet_type));
}

void neroshop::WalletManager::setNetworkTypeByString(const QString& network_type) {
    if (!_wallet)
        throw std::runtime_error("neroshop::Wallet is not initialized");
    _wallet->set_network_type_by_string(network_type.toLower().toStdString());
}


bool neroshop::WalletManager::isConnectedToDaemon() const {
    if (!_wallet)
        throw std::runtime_error("neroshop::Wallet is not initialized");
    return _wallet->is_connected_to_daemon();
}

bool neroshop::WalletManager::isSynced() const {
    if (!_wallet)
        throw std::runtime_error("neroshop::Wallet is not initialized");
    return _wallet->is_synced();
}

bool neroshop::WalletManager::isDaemonSynced() const {
    if (!_wallet)
        throw std::runtime_error("neroshop::Wallet is not initialized");
    return _wallet->is_daemon_synced();
}

bool neroshop::WalletManager::isOpened() const {
    if (!_wallet)
        throw std::runtime_error("neroshop::Wallet is not initialized");
    return _wallet->is_opened();
}

bool neroshop::WalletManager::fileExists(const QString& filename) const {
    if (!_wallet)
        throw std::runtime_error("neroshop::Wallet is not initialized");
    return _wallet->file_exists(filename.toStdString());
}

bool neroshop::WalletManager::isValidAddress(const QString& address) const {
    if (!_wallet) throw std::runtime_error("neroshop::Wallet is not initialized");
    return _wallet->is_valid_address(address.toStdString());
}

bool neroshop::WalletManager::isValidOpenAliasAddress(const QString& address) const {
    if (!_wallet) throw std::runtime_error("neroshop::Wallet is not initialized");
    return _wallet->is_valid_openalias_address(address.toStdString());
}

// Callbacks
void neroshop::WalletManager::on_sync_progress(uint64_t height, uint64_t start_height, uint64_t end_height, double percent_done, const std::string& message) {
    std::lock_guard<std::mutex> lock(_wallet->wallet_data_mutex);

    _wallet->percentage = percent_done;
    _wallet->height = height;
    _wallet->start_height = start_height;
    _wallet->end_height = end_height;
    _wallet->message = message;

    //if(percent_done >= 1.0) emit daemonSynced();
}

void neroshop::WalletManager::on_new_block (uint64_t height) {
}

void neroshop::WalletManager::on_balances_changed(uint64_t new_balance, uint64_t new_unlocked_balance) {
    if(isSynced()) {
        double balance = (new_balance * PICONERO);
        double unlocked_balance = (new_unlocked_balance * PICONERO);
        
        if(unlocked_balance == balance) {
            QString message = "Wallet balance is now fully unlocked";
            NotificationManager::instance()->showToast(message);
        }
    }
    
    emit balanceChanged();
}

void neroshop::WalletManager::on_output_received(const monero_output_wallet& output) {
    if(isSynced()) {
        uint64_t amount = output.m_amount.get();
        bool is_confirmed = output.m_tx->m_is_confirmed.get(); // unlocked_balance (can be spent)
        bool is_locked = std::dynamic_pointer_cast<monero_tx_wallet>(output.m_tx)->m_is_locked.get(); // balance (locked - still processing)
        double balance = (amount * PICONERO);
        int account_index = output.m_account_index.get(); // should always be 0 (default)
        int subaddress_index = output.m_subaddress_index.get();
        
        // Convert balance to QString with desired precision (e.g., 12 decimals)
        QString balanceStr = QString::number(balance, 'f', 12);
        
        if(is_locked) {
            QString message = QString("TX incoming: %1 XMR").arg(balanceStr);
            NotificationManager::instance()->showToast(message);
        }

        if(is_confirmed) {
            QString message = QString("Received +%1 XMR").arg(balanceStr);
            NotificationManager::instance()->showToast(message);
        }
    }
    
    emit transfersChanged();
}

void neroshop::WalletManager::on_output_spent (const monero_output_wallet &output) {
    emit transfersChanged();
}

