#pragma once

#ifndef WALLET_MANAGER_HPP_NEROSHOP
#define WALLET_MANAGER_HPP_NEROSHOP

#if defined(NEROSHOP_USE_QT)
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariant>
#endif
#include <limits>
#include <memory>

#include "../core/wallet/wallet.hpp"

namespace neroshop {

class WalletSession;

class WalletManager : public QObject
{
    Q_OBJECT 
    // properties (for use in QML)
    Q_PROPERTY(neroshop::Wallet* wallet READ getWallet NOTIFY walletChanged);
    Q_PROPERTY(bool syncWaiting READ syncWaiting NOTIFY syncWaitingChanged)
    Q_PROPERTY(bool paymentPending READ paymentPending NOTIFY paymentPendingChanged)
    Q_PROPERTY(bool opened READ isOpened NOTIFY isOpenedChanged);
    Q_PROPERTY(double balanceLocked READ getBalanceLocked NOTIFY balanceChanged);
    Q_PROPERTY(double balanceUnlocked READ getBalanceUnlocked NOTIFY balanceChanged);
    Q_PROPERTY(QVariantList transfers READ getTransfers NOTIFY transfersChanged);
    //Q_PROPERTY(<type> <variable_name> READ <get_function_name> NOTIFY)
public:
    // functions (for use in QML)
    Q_INVOKABLE int createRandomWallet(const QString& password, const QString& confirm_pwd, const QString& path);
    Q_INVOKABLE int restoreFromSeed(const QString& seed, unsigned int restore_height);
    Q_INVOKABLE int restoreFromKeys(const QString& primary_address, const QString& private_view_key, const QString& private_spend_key);
    Q_INVOKABLE int open(const QString& path, const QString& password);
    Q_INVOKABLE void close(bool save = false);
    Q_INVOKABLE bool verifyPassword(const QString& password);
    Q_INVOKABLE QVariantMap/*QMap<QString, QVariant>*/ createUniqueSubaddressObject(unsigned int account_idx, const QString & label = "");
    Q_INVOKABLE void transfer(const QString& address, double amount);
    Q_INVOKABLE void transfer(const QVariantList &recipients);
    Q_INVOKABLE QString signMessage(const QString& message) const;
    Q_INVOKABLE bool verifyMessage(const QString& message, const QString& signature) const;
    Q_INVOKABLE QString makeUri(const QString& address, double tx_amount, const QString& tx_description, const QString& recipient_name) const;
    Q_INVOKABLE QVariantMap parseUriToObject(const QString& uri) const;
    
    Q_INVOKABLE double getSyncPercentage() const;
    Q_INVOKABLE unsigned int getSyncHeight() const;
    Q_INVOKABLE unsigned int getSyncStartHeight() const;
    Q_INVOKABLE unsigned int getSyncEndHeight() const;
    Q_INVOKABLE QString getSyncMessage() const;
    Q_INVOKABLE int getWalletType() const;
    Q_INVOKABLE int getNetworkType() const;
    Q_INVOKABLE QString getNetworkTypeString() const;
    Q_INVOKABLE QString getNetworkPort() const;
    Q_INVOKABLE QString getSeed() const;
    Q_INVOKABLE QStringList getSeedList() const;
    Q_INVOKABLE QString getSeedLanguage() const;
    Q_INVOKABLE QStringList getSeedLanguages() const;
    Q_INVOKABLE QString getPrimaryAddress() const;
    // todo: change getAddresses* functions to return a QVariantList (array) containing QVariantMaps (objects) that represent a monero subaddress
    Q_INVOKABLE QStringList getAddressesAll() const;
    Q_INVOKABLE QStringList getAddressesUsed() const;
    Q_INVOKABLE QStringList getAddressesUnused() const;
    Q_INVOKABLE double getBalanceLocked() const;
    Q_INVOKABLE double getBalanceLocked(unsigned int account_index) const;
    Q_INVOKABLE double getBalanceLocked(unsigned int account_index, unsigned int subaddress_index) const;
    Q_INVOKABLE double getBalanceUnlocked() const;
    Q_INVOKABLE double getBalanceUnlocked(unsigned int account_index) const;
    Q_INVOKABLE double getBalanceUnlocked(unsigned int account_index, unsigned int subaddress_index) const;
    Q_INVOKABLE QVariantList getTransfers() const;
    Q_INVOKABLE neroshop::Wallet * getWallet() const;
    
    Q_INVOKABLE void setWalletType(unsigned int wallet_type);
    Q_INVOKABLE void setNetworkTypeByString(const QString& network_type);
    //Q_INVOKABLE <type> <function_name>() const {}
    
    Q_INVOKABLE void cancelNodeSync();
    Q_INVOKABLE void nodeConnect(const QString& ip, const QString& port, const QString& username = "", const QString& password = "");
    Q_INVOKABLE void daemonConnect(const QString& username = "", const QString& password = "");
    Q_INVOKABLE void daemonExecute(const QString& daemon_dir, bool confirm_external_bind, bool restricted_rpc, QString data_dir, unsigned int restore_height);

    Q_INVOKABLE bool isOpened() const;
    Q_INVOKABLE bool isConnectedToDaemon() const;
    Q_INVOKABLE bool isSynced() const;
    Q_INVOKABLE bool isDaemonSynced() const;
    Q_INVOKABLE bool fileExists(const QString& filename) const;
    Q_INVOKABLE bool isValidAddress(const QString& address) const;
    Q_INVOKABLE bool isValidOpenAliasAddress(const QString& address) const;
    bool syncWaiting() const { return waiting; }
    bool paymentPending() const { return pendingPayment; }
    void shutdown();
    bool drained() const { return !session && retired.empty(); }
public slots:
signals:
    void walletAboutToChange(); // the wallet object is about to be replaced or closed, stop using it
    void walletChanged();
    void isOpenedChanged();
    void balanceChanged();
    void walletError(const QString& message);
    void localConnectionFinished(bool connected);
    void remoteConnectionFinished(bool connected, const QString& address);
    void syncWaitingChanged();
    void paymentPendingChanged();
    void clearPaymentForm();
    void transfersChanged();
private:
    std::shared_ptr<Wallet> _wallet;
    std::shared_ptr<WalletSession> session;
    std::vector<std::shared_ptr<WalletSession>> retired;
    bool connected = false, synced = false, daemonSynced = false;
    bool local = false, pendingPayment = false;
    bool syncError = false, historyError = false, shuttingDown = false;
    uint64_t generation = 0;
    QString node;
    std::vector<monero::monero_account> accounts;
    QStringList addresses(int used) const;
    QVariantList history;
    double balance = std::numeric_limits<double>::quiet_NaN(), unlocked = balance;
    bool waiting = false;
    void setWaiting(bool value);
    void collect();
    void retire(bool save);
    void install(std::shared_ptr<Wallet> next);
    void requestConnection(bool isLocal, const QString& address, std::function<bool(Wallet&)> probe);
    void submit(std::function<void(Wallet&)> payment);
    void finishPayment(PaymentResult result);

public:
    WalletManager(QObject *parent = nullptr);
    ~WalletManager();
};

}

#endif
