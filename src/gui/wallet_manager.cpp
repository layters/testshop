#include "wallet_manager.hpp"

#include "wallet_session.hpp"
#include "notification_manager.hpp"
#include <QTimer>
#include <QCoreApplication>
#include "../core/tools/string.hpp"

neroshop::WalletManager::WalletManager(QObject *parent) : QObject(parent)
{
    _wallet = std::make_shared<Wallet>(WalletType::Monero);
    auto* timer = new QTimer(this);
    connect(timer, &QTimer::timeout, this, &WalletManager::collect);
    timer->start(40);
    connect(QCoreApplication::instance(), &QCoreApplication::aboutToQuit, this, &WalletManager::shutdown);
}

neroshop::WalletManager::~WalletManager() {
    shutdown();
}

void neroshop::WalletManager::shutdown() {
    if (shuttingDown) return;
    shuttingDown = true;
    retire(false);
}

void neroshop::WalletManager::retire(bool save) {
    if (session) {
        // Escrow still borrows this wallet. Stop it before revoking keys or closing the backend.
        emit walletAboutToChange();
        session->stop(save);
        retired.push_back(std::move(session));
    }
    connected = synced = daemonSynced = false;
    setWaiting(false);
    syncError = historyError = false;
    accounts.clear();
    balance = unlocked = std::numeric_limits<double>::quiet_NaN();
    history.clear();
}

void neroshop::WalletManager::install(std::shared_ptr<Wallet> next) {
    // These are local wallet2 reads. Capture the file balance before the first sync.
    std::vector<monero::monero_account> initial;
    double total, available;
    try {
        total = next->get_balance();
        available = next->get_unlocked_balance();
        initial = next->get_monero_wallet()->get_accounts(true, "");
    } catch (...) {
        total = available = std::numeric_limits<double>::quiet_NaN();
    }
    auto jobs = WalletSession::create(next);
    retire(false);
    accounts = std::move(initial);
    balance = total;
    unlocked = available;
    _wallet = std::move(next);
    session = std::move(jobs);
    if (accounts.empty()) emit walletError(tr("Could not read wallet balances. Sync to refresh them."));
    emit walletChanged();
    emit isOpenedChanged();
    emit balanceChanged();
    emit transfersChanged();
}

neroshop::Wallet * neroshop::WalletManager::getWallet() const {
    return _wallet.get();
}

// TODO: replace function return type with enum
int neroshop::WalletManager::createRandomWallet(const QString& password, const QString& confirm_pwd, const QString& path) {
    if (!_wallet)
        throw std::runtime_error("neroshop::Wallet is not initialized");
    if (shuttingDown) return static_cast<int>(WalletError::IsNotOpened);
    auto next = std::make_shared<Wallet>(_wallet->get_wallet_type());
    auto error = next->create_random(password.toStdString(),
                                        confirm_pwd.toStdString(),
                                        path.toStdString());
    if (error == static_cast<int>(WalletError::Ok)) install(std::move(next));
    return static_cast<int>(error);
}

int neroshop::WalletManager::restoreFromSeed(const QString& seed, unsigned int restore_height) {
    if (!_wallet)
        throw std::runtime_error("neroshop::Wallet is not initialized");
    if (shuttingDown) return static_cast<int>(WalletError::IsNotOpened);
    auto next = std::make_shared<Wallet>(_wallet->get_wallet_type());
    auto error = next->restore_from_seed(seed.toStdString(), restore_height);
    if (error == static_cast<int>(WalletError::Ok)) install(std::move(next));
    return static_cast<int>(error);
}

int neroshop::WalletManager::restoreFromKeys(const QString& primary_address, const QString& private_view_key, const QString& private_spend_key) {
    if (!_wallet)
        throw std::runtime_error("neroshop::Wallet is not initialized");
    if (shuttingDown) return static_cast<int>(WalletError::IsNotOpened);
    auto next = std::make_shared<Wallet>(_wallet->get_wallet_type());
    auto error = next->restore_from_keys(primary_address.toStdString(),
                                               private_view_key.toStdString(),
                                               private_spend_key.toStdString());
    if (error == static_cast<int>(WalletError::Ok)) install(std::move(next));
    return static_cast<int>(error);
}

int neroshop::WalletManager::open(const QString& path, const QString& password) {
    if (!_wallet)
        throw std::runtime_error("neroshop::Wallet is not initialized");
    if (shuttingDown) return static_cast<int>(WalletError::IsNotOpened);
    auto next = std::make_shared<Wallet>(_wallet->get_wallet_type());
    auto error = next->open(path.toStdString(), password.toStdString());
    if (error == static_cast<int>(WalletError::Ok)) install(std::move(next));
    return static_cast<int>(error);
}

void neroshop::WalletManager::close(bool save) {
    if (!session) return;
    retire(save);
    _wallet = std::make_shared<Wallet>(_wallet->get_wallet_type());
    emit walletChanged();
    emit isOpenedChanged();
    emit balanceChanged();
    emit transfersChanged();
}

bool neroshop::WalletManager::verifyPassword(const QString& password) {
    if(!_wallet) throw std::runtime_error("neroshop::Wallet is not initialized");
    return _wallet->verify_password(password.toStdString());
}


QVariantMap neroshop::WalletManager::createUniqueSubaddressObject(unsigned int account_idx, const QString & label) {
    if (!session) {
        emit walletError(tr("Wallet is closed."));
        return {};
    }
    std::unique_lock<std::mutex> lock(_wallet->backend_mutex, std::try_to_lock);
    if (!lock) {
        emit walletError(tr("Wallet is busy. Wait for the current operation to finish before creating a subaddress."));
        return {};
    }
    monero::monero_subaddress subaddress;
    try {
        subaddress = _wallet->create_subaddress(account_idx, label.toStdString());
        if (!subaddress.m_index || !subaddress.m_account_index || subaddress.m_account_index.get() != account_idx ||
            !subaddress.m_balance ||
            !subaddress.m_unlocked_balance || !subaddress.m_num_unspent_outputs || !subaddress.m_num_blocks_to_unlock)
            throw std::runtime_error("Incomplete subaddress");
        if (account_idx < accounts.size() && subaddress.m_index.get() == accounts[account_idx].m_subaddresses.size())
            accounts[account_idx].m_subaddresses.push_back(subaddress);
        else
            accounts = _wallet->get_monero_wallet()->get_accounts(true, "");
    } catch (...) {
        lock.unlock();
        emit walletError(tr("Could not load the new subaddress. Check your wallet addresses."));
        return {};
    }
    QVariantMap subaddress_object;
    subaddress_object.insert("account_index", subaddress.m_account_index.get());
    subaddress_object.insert("index", subaddress.m_index.get());
    subaddress_object.insert("address", QString::fromStdString(subaddress.m_address.get()));
    subaddress_object.insert("label", subaddress.m_label ? QString::fromStdString(subaddress.m_label.get()) : QString());
    subaddress_object.insert("balance", (qulonglong(subaddress.m_balance.get()) * PICONERO));
    subaddress_object.insert("unlocked_balance", (qulonglong(subaddress.m_unlocked_balance.get()) * PICONERO));
    subaddress_object.insert("num_unspent_outputs", qulonglong(subaddress.m_num_unspent_outputs.get()));
    subaddress_object.insert("is_used", subaddress.m_is_used.get());
    subaddress_object.insert("num_blocks_to_unlock", qulonglong(subaddress.m_num_blocks_to_unlock.get())); // uint64_t is an unsigned long long so we have to convert it into a qulonglong
    // Usage: console.log("subaddress: ", (!Wallet.isGenerated()) ? "" : Wallet.createUniqueSubaddressObject(0).address)
    return subaddress_object;
}


void neroshop::WalletManager::transfer(const QString& address, double amount) {
    if (!_wallet)
        throw std::runtime_error("neroshop::Wallet is not initialized");
    submit([address = address.toStdString(), amount](Wallet& wallet) {
        wallet.transfer(address, amount);
    });
}

void neroshop::WalletManager::transfer(const QVariantList &recipients) {
    if (!_wallet) throw std::runtime_error("neroshop::Wallet is not initialized");
    
    std::vector<std::pair<std::string, double>> payment_addresses;
    for (const QVariant &recipient : recipients) {
        QVariantMap recipientMap = recipient.toMap();
        QString address = recipientMap["address"].toString();
        double amount = recipientMap["amount"].toDouble();
        payment_addresses.push_back(std::make_pair(address.toStdString(), amount));
    }
    
    submit([recipients = std::move(payment_addresses)](Wallet& wallet) {
        wallet.transfer(recipients);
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
    double tx_amount = 0;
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
    return QString::fromStdString(_wallet->get_seed());
}

QStringList neroshop::WalletManager::getSeedList() const {
    const auto seed = getSeed();
    return seed.isEmpty() ? QStringList{} : seed.split(' ');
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

QStringList neroshop::WalletManager::addresses(int used) const {
    QStringList result;
    if (!accounts.empty()) {
        for (const auto& sub : accounts.front().m_subaddresses) {
            if (!sub.m_address || sub.m_address.get().empty()) continue;
            if (used < 0 || (sub.m_is_used && used == sub.m_is_used.get()))
                result.append(QString::fromStdString(sub.m_address.get()));
        }
    }
    return result;
}

QStringList neroshop::WalletManager::getAddressesAll() const { return addresses(-1); }
QStringList neroshop::WalletManager::getAddressesUsed() const { return addresses(true); }
QStringList neroshop::WalletManager::getAddressesUnused() const { return addresses(false); }

static double snapshotBalance(const std::vector<monero::monero_account>& accounts,
                              bool unlocked, unsigned account, std::optional<unsigned> index = {}) {
    const auto unknown = std::numeric_limits<double>::quiet_NaN();
    auto amount = [=](const auto& item) {
        const auto& value = unlocked ? item.m_unlocked_balance : item.m_balance;
        return value ? value.get() * PICONERO : unknown;
    };
    if (account >= accounts.size()) return unknown;
    const auto& entry = accounts[account];
    if (!index) return amount(entry);
    return *index < entry.m_subaddresses.size() ? amount(entry.m_subaddresses[*index]) : unknown;
}

double neroshop::WalletManager::getBalanceLocked() const { return balance; }

double neroshop::WalletManager::getBalanceLocked(unsigned account) const {
    return snapshotBalance(accounts, false, account);
}

double neroshop::WalletManager::getBalanceLocked(unsigned account, unsigned index) const {
    return snapshotBalance(accounts, false, account, index);
}

double neroshop::WalletManager::getBalanceUnlocked() const { return unlocked; }

double neroshop::WalletManager::getBalanceUnlocked(unsigned account) const {
    return snapshotBalance(accounts, true, account);
}

double neroshop::WalletManager::getBalanceUnlocked(unsigned account, unsigned index) const {
    return snapshotBalance(accounts, true, account, index);
}

QVariantList neroshop::WalletManager::getTransfers() const {
    return history;
}

QVariantList neroshop::WalletSession::readHistory(Wallet& wallet) {
    auto transfers = wallet.get_transfers();
    QVariantList transfers_list;

    for (const auto& transfer : transfers) {
        if (!transfer || !transfer->m_tx || !transfer->m_amount || !transfer->m_account_index ||
            !transfer->is_incoming() || !transfer->is_outgoing()) {
            throw std::runtime_error("Incomplete wallet transfer");
        }
        QVariantMap transfer_object;
        transfer_object.insert("amount", (transfer->m_amount.get() * PICONERO));
        transfer_object.insert("account_index", transfer->m_account_index.get()); // obviously account index 0
        transfer_object.insert("is_incoming", transfer->is_incoming().get());
        transfer_object.insert("is_outgoing", transfer->is_outgoing().get());
        const auto& tx_wallet = transfer->m_tx;
        if (tx_wallet->m_fee) {
            const auto fee = neroshop::string_tools::precision(tx_wallet->m_fee.get() * PICONERO, 12);
            transfer_object.insert("fee", QString::fromStdString(fee));
        }
        if (tx_wallet->m_hash) {
            const auto id = QString::fromStdString(tx_wallet->m_hash.get());
            transfer_object.insert("tx_id", id);
            transfer_object.insert("hash", id);
        }
        transfers_list.append(transfer_object);
    }
    return transfers_list;
}

void neroshop::WalletManager::submit(std::function<void(Wallet&)> payment) {
    if (pendingPayment) return;
    if (!session || !synced || !session->pay(std::move(payment))) {
        finishPayment(PaymentResult::NotSent);
        return;
    }
    pendingPayment = true;
    emit paymentPendingChanged();
}

void neroshop::WalletManager::finishPayment(PaymentResult result) {
    pendingPayment = false;
    if (result != PaymentResult::NotSent) emit clearPaymentForm();
    emit paymentPendingChanged();
    switch (result) {
    case PaymentResult::NotSent:
        emit walletError(tr("Payment not sent. Check the amount, addresses, wallet sync and available balance."));
        break;
    case PaymentResult::Sent:
        emit walletError(tr("Payment sent. Do not send it again. Check your transactions for confirmation."));
        break;
    case PaymentResult::Unknown:
        emit walletError(tr("The payment may have been sent. Do not send it again. Check your transactions after syncing."));
        break;
    }
}

void neroshop::WalletManager::cancelNodeSync() {
    if (!session || shuttingDown) return;
    connected = synced = daemonSynced = false;
    generation = session->connect({});
    setWaiting(false);
}

void neroshop::WalletManager::nodeConnect(const QString& ip, const QString& port, const QString& username, const QString& password) {
    requestConnection(false, ip + ":" + port,
        [host = ip.toStdString(), number = port.toStdString(), user = username.toStdString(),
         pass = password.toStdString()](Wallet& wallet) {
            return wallet.daemon_connect_remote(host, number, user, pass);
        });
}

void neroshop::WalletManager::daemonConnect(const QString& username, const QString& password) {
    requestConnection(true, {}, [user = username.toStdString(), pass = password.toStdString()](Wallet& wallet) {
        return wallet.daemon_connect_local(user, pass);
    });
}

void neroshop::WalletManager::requestConnection(bool isLocal, const QString& address, std::function<bool(Wallet&)> probe) {
    if (shuttingDown) return;
    if (!session) {
        emit walletError(tr("Open a wallet before connecting."));
        return;
    }
    local = isLocal;
    node = address;
    connected = synced = daemonSynced = false;
    syncError = false;
    generation = session->connect(std::move(probe));
    setWaiting(false);
}

void neroshop::WalletManager::setWaiting(bool value) {
    if (waiting == value) return;
    waiting = value;
    if (waiting) synced = false;
    emit syncWaitingChanged();
}

void neroshop::WalletManager::collect() {
    using Event = WalletSession::Event;
    // A late payment result still matters after a switch. A stale probe never does.
    std::vector<PaymentResult> payments;
    bool closeError = false;
    for (auto it = retired.begin(); it != retired.end();) {
        bool done = false;
        for (const auto& event : (*it)->takeEvents()) {
            if (event.kind == Event::Paid) payments.push_back(event.result);
            if (event.kind == Event::CloseError) closeError = true;
            if (event.kind == Event::Stopped) done = true;
        }
        if (done) it = retired.erase(it);
        else ++it;
    }
    if (shuttingDown) return;
    if (closeError) emit walletError(tr("Could not close the wallet. It may remain open until exit."));
    for (auto result : payments) finishPayment(result);
    auto active = session;
    if (!active) return;
    for (auto& event : active->takeEvents()) {
        if (event.kind == Event::Paid) {
            finishPayment(event.result);
            continue;
        }
        if (session != active || event.generation != generation) continue;
        switch (event.kind) {
        case Event::Connected:
        case Event::Offline:
            connected = event.kind == Event::Connected;
            if (local) emit localConnectionFinished(connected);
            else emit remoteConnectionFinished(connected, node);
            break;
        case Event::CloseError:
            emit walletError(tr("Could not detach the previous node. The wallet may remain open until exit."));
            break;
        case Event::SyncError:
            connected = synced = daemonSynced = false;
            if (!syncError) {
                syncError = true;
                emit walletError(tr("Wallet sync failed. Your balance may be out of date."));
            }
            break;
        case Event::HistoryError:
            if (!historyError) {
                historyError = true;
                emit walletError(tr("Could not load the wallet transactions."));
            }
            break;
        case Event::Incoming:
        case Event::Received:
        case Event::Unlocked:
            if (auto* notifications = NotificationManager::instance()) {
                const auto value = QString::number(event.balance, 'f', 12);
                notifications->showToast(event.kind == Event::Unlocked ? tr("Wallet balance is now fully unlocked")
                    : event.kind == Event::Incoming ? tr("TX incoming: %1 XMR").arg(value)
                    : tr("Received +%1 XMR").arg(value));
            }
            break;
        case Event::Updated:
            connected = true;
            syncError = false;
            synced = event.synced;
            daemonSynced = event.daemonSynced;
            accounts = std::move(event.accounts);
            balance = event.balance;
            unlocked = event.unlocked;
            if (event.history) {
                historyError = false;
                history = std::move(*event.history);
                emit transfersChanged();
            }
            emit balanceChanged();
            break;
        default:
            break;
        }
    }
    if (session == active) setWaiting(active->stalled());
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
    if (!drained()) return;
    _wallet->set_wallet_type(static_cast<WalletType>(wallet_type));
}

void neroshop::WalletManager::setNetworkTypeByString(const QString& network_type) {
    if (!_wallet)
        throw std::runtime_error("neroshop::Wallet is not initialized");
    if (!drained()) return;
    _wallet->set_network_type_by_string(network_type.toLower().toStdString());
}


bool neroshop::WalletManager::isConnectedToDaemon() const {
    return session && connected;
}

bool neroshop::WalletManager::isSynced() const {
    return session && synced;
}

bool neroshop::WalletManager::isDaemonSynced() const {
    return session && daemonSynced;
}

bool neroshop::WalletManager::isOpened() const {
    return session != nullptr;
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
