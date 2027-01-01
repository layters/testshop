#pragma once

#ifndef WALLET_MANAGER_HPP_NEROSHOP
#define WALLET_MANAGER_HPP_NEROSHOP

#if defined(NEROSHOP_USE_QT)
#include <QObject>
#include <QByteArray>
#include <QString>
#include <QStringList>
#include <QVariant>
#include <QTimer>
#endif
#include <future>
#include <memory> // std::unique_ptr
#include <vector>

#include "../core/wallet/wallet.hpp"

namespace neroshop {

class WalletManager : public QObject, public monero_wallet_listener
{
    Q_OBJECT 
    // properties (for use in QML)
    Q_PROPERTY(neroshop::Wallet* wallet READ getWallet NOTIFY walletChanged);
    Q_PROPERTY(bool opened READ isOpened NOTIFY isOpenedChanged);
    Q_PROPERTY(double balanceLocked READ getBalanceLocked NOTIFY balanceChanged);
    Q_PROPERTY(double balanceUnlocked READ getBalanceUnlocked NOTIFY balanceChanged);
    Q_PROPERTY(bool transferBusy READ isTransferBusy NOTIFY transferBusyChanged);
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
    // Sending takes two steps: prepareTransfer creates the transaction without relaying it and reports
    // the fee with transferPrepared, confirmTransfer relays exactly that transaction
    Q_INVOKABLE void prepareTransfer(const QVariantList &recipients); // [{address, amount as text}]
    Q_INVOKABLE void confirmTransfer();
    Q_INVOKABLE void cancelTransfer();
    Q_INVOKABLE QString getSpendableBalanceText() const; // exact unlocked balance of account 0
    Q_INVOKABLE QVariantList getSubaddresses() const; // account 0
    Q_INVOKABLE QVariantMap addSubaddress(); // {index} or {error}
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
    Q_INVOKABLE void loadTransfers(bool quick = false); // the history comes with transfersLoaded
    Q_INVOKABLE bool hasWalletFile() const; // wallets restored in memory have no file and no password
    Q_INVOKABLE QVariantMap revealSeed(const QString& password) const; // {words} or {error}
    Q_INVOKABLE void copySeed(); // cleared from the clipboard after a minute
    Q_INVOKABLE void changePassword(const QString& current_password, const QString& new_password, const QString& confirm_pwd);
    Q_INVOKABLE neroshop::Wallet * getWallet() const;
    bool isTransferBusy() const;
    
    Q_INVOKABLE void setWalletType(unsigned int wallet_type);
    Q_INVOKABLE void setNetworkTypeByString(const QString& network_type);
    //Q_INVOKABLE <type> <function_name>() const {}
    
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
    // Callbacks
    void on_sync_progress(uint64_t height, uint64_t start_height, uint64_t end_height, double percent_done, const std::string& message);
    void on_new_block (uint64_t height);
    void on_balances_changed(uint64_t new_balance, uint64_t new_unlocked_balance);
    void on_output_received(const monero_output_wallet& output);
    void on_output_spent (const monero_output_wallet &output);
public slots:
signals:
    void walletAboutToChange(); // the wallet object is about to be replaced or closed, stop using it
    void walletChanged();
    void isOpenedChanged();
    void balanceChanged();
    void transfersChanged();
    void transferBusyChanged();
    void transfersLoaded(const QVariantList& transfers, bool connected);
    void transfersLoadFailed();
    void passwordChangeFinished(const QString& error); // empty if it worked
    void transferPrepared(const QVariantMap& details); // {recipients: [{address, amount}], amount, fee, total, count}
    void transferSent(const QString& tx_ids);
    void transferFailed(const QString& message);
private:
    std::unique_ptr<neroshop::Wallet> _wallet;
    // The transaction(s) waiting for the confirmation
    std::vector<std::shared_ptr<monero::monero_tx_wallet>> _pending_txs;
    unsigned int _transfer_generation = 0;
    bool _transfer_busy = false;
    QTimer _clipboard_timer;
    QByteArray _copied_seed_hash; // to clear the clipboard only if it still holds the seed
    void clearCopiedSeed();
    std::future<void> _history_job; // reads the history, away from the window
    bool _history_busy = false, _history_again = false;
    unsigned int _history_generation = 0;
    std::future<void> _transfer_job; // declared after _wallet so that it is waited for first
    void dropTransfer();
    void setTransferBusy(bool busy);

public:
    WalletManager(QObject *parent = nullptr);
    ~WalletManager();
};

}

#endif
