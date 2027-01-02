#pragma once

#ifndef USER_MANAGER_HPP_NEROSHOP
#define USER_MANAGER_HPP_NEROSHOP

#if defined(NEROSHOP_USE_QT)
#include <QObject>
#include <QFutureWatcher>
#include <map>
#include <tuple>
#include <QSet>
#include <QString>
#include <QVariant>
#endif
#include <memory> // std::unique_ptr

#include "wallet_manager.hpp"
#include "escrow_dht.hpp"

#include "../core/market/seller.hpp"////"../core/market/user.hpp"

namespace neroshop {

class UserManager : public QObject, public neroshop::Seller {
    Q_OBJECT
public:
    UserManager(QObject *parent = nullptr);
    ~UserManager();

    Q_PROPERTY(neroshop::User* user READ getUser NOTIFY userChanged);
    Q_PROPERTY(bool logged READ isUserLogged NOTIFY userLogged);
    Q_PROPERTY(int productsCount READ getProductsCount NOTIFY productsCountChanged);
    Q_PROPERTY(int cartQuantity READ getCartQuantity NOTIFY cartQuantityChanged);
    Q_PROPERTY(int messagesCount READ getMessagesCount NOTIFY messagesCountChanged);
    Q_PROPERTY(QVariantList favorites READ getFavorites NOTIFY favoritesChanged);

    Q_PROPERTY(QVariantList inventory READ getInventory NOTIFY inventoryChanged);
    //Q_PROPERTY(QVariantList cart READ getCart NOTIFY cartQuantityChanged);

    Q_INVOKABLE QString listProduct(
        const QString& name, 
        const QString& description,
        double weight,
        const QList<QVariantMap>& variants, 
        const QString& product_code,
        int category_id, 
        const QList<int>& subcategory_ids, 
        const QStringList& tags,
        const QList<QVariantMap>& images,
        
        int quantity, 
        double price, 
        const QString& currency, 
        const QString& condition, 
        const QString& location, 
        int quantity_per_order, 
        /*int payment_method,*/ 
        const QList<int>& payment_coins, 
        const QList<int>& payment_options, 
        const QList<int>& delivery_options,
        const QList<int>& shipping_options,
        const QList<QVariantMap>& shipping_costs,
        const QList<QVariantMap>& custom_rates
    );
    Q_INVOKABLE void delistProduct(const QString& listing_key);
    Q_INVOKABLE void delistProducts(const QStringList& listing_keys);
    Q_INVOKABLE int addToCart(const QString& listing_key, int quantity);
    //Q_INVOKABLE void removeFromCart(const QString& listing_key, int quantity);
    // Returns why the order was not placed. With escrow off, only Finalize is allowed.
    Q_INVOKABLE QString createOrder(const QString& shipping_address, int payment_option = 0); // PaymentOption
    // { "refused": { option name: reason }, "problem": why nothing can be ordered }. Downloads the listings in the cart
    Q_INVOKABLE QVariantMap getPaymentChoice() const;
    Q_INVOKABLE QVariantList getOrders() const; // own purchases and incoming sales

    Q_INVOKABLE bool ordersFailed() const;
    void stopEscrow(); // before the user or the wallet goes away
    void pauseEscrow(); // before another wallet is opened
    void resumeEscrow(); // if that failed and the user's wallet is still open
    // Experimental escrow. The action methods return an empty string or the reason for the failure
    Q_INVOKABLE bool isEscrowEnabled() const; // new escrows can be opened
    Q_INVOKABLE bool isEscrowActive() const;  // enabled, or escrows from before have to be finished
    // These never wait for the network: they read the worker's snapshot or queue a job
    Q_INVOKABLE QVariantList getEscrows() const;
    Q_INVOKABLE void refreshEscrows();
    Q_INVOKABLE bool isEscrowPending(const QString& order_id) const;
    Q_INVOKABLE QString escrowError(const QString& order_id) const; // why the last action failed
    Q_INVOKABLE bool confirmOrder(const QString& order_id); // the buyer says the seller has it
    Q_INVOKABLE QString markAsShipped(const QString& content_id, const QString& tracking);
    Q_INVOKABLE QString confirmReceived(const QString& content_id);
    Q_INVOKABLE QString escrowOpen(const QString& order_id);
    Q_INVOKABLE QString escrowAccept(const QString& order_id);
    Q_INVOKABLE QString escrowDecline(const QString& order_id);
    Q_INVOKABLE QString escrowApproveRelease(const QString& order_id);
    Q_INVOKABLE QString escrowRequestRefund(const QString& order_id);
    Q_INVOKABLE QString escrowOpenDispute(const QString& order_id);
    Q_INVOKABLE QString escrowRuleDispute(const QString& order_id, bool buyer_wins); // arbiter
    Q_INVOKABLE QString escrowConfirmRuling(const QString& order_id);
    Q_INVOKABLE QString escrowCancelAttempt(const QString& order_id);
    Q_INVOKABLE QString escrowBackup(const QString& order_id); // answers with escrowBackupReady
    Q_INVOKABLE void rateItem(const QString& product_id, int stars, const QString& comments);//, const QString& signature);
    Q_INVOKABLE void rateSeller(const QString& seller_id, int score, const QString& comments);//, const QString& signature);
    
    Q_INVOKABLE void addToFavorites(const QString& listing_key);
    Q_INVOKABLE void removeFromFavorites(const QString& listing_key);
    Q_INVOKABLE bool hasFavorited(const QString& listing_key);
    Q_INVOKABLE void loadFavorites(); // Loads their listings in the background. favorites changes as they arrive
    QVariantList getFavorites() const; // Listings. Those that were not found only have a "key", and "loading" until that is known
    Q_INVOKABLE QVariantList getWrittenRatings() const; // The product and seller ratings by this user that our node has, newest first
    
    //Q_INVOKABLE void exportCartData();
    //Q_INVOKABLE void exportFavoritesData();
    
    //Q_INVOKABLE void setID(const QString& id);
    //Q_INVOKABLE void setWallet(neroshop::WalletManager * wallet); // get the actual wallet from the controller then set it as the wallet
    Q_INVOKABLE void setStockQuantity(const QString& listing_key, int quantity);
    
    Q_INVOKABLE void sendMessage(const QString& recipient_id, const QString& content, const QString& recipient_public_key);
    Q_INVOKABLE QVariantMap decryptMessage(const QString& content_encoded, const QString& sender_encoded);
        
    Q_INVOKABLE QString getId() const;//Q_INVOKABLE neroshop::WalletManager * getWallet() const;
    Q_INVOKABLE int getProductsCount() const;
    Q_INVOKABLE int getReputation() const;
    //Q_INVOKABLE <type> <function_name>() const;
    Q_INVOKABLE int getCartQuantity() const;
    
    Q_INVOKABLE QVariantList getInventory(int sorting = 0) const;

    Q_INVOKABLE QVariantList getMessages() const;
    Q_INVOKABLE QVariantList getMessages(const QString& sender_id) const;
    Q_INVOKABLE QVariantList getMessages(const QString& sender_id, const QVariantList& messages) const;
    Q_INVOKABLE int getMessagesCount() const;

    Q_INVOKABLE neroshop::User * getUser() const;
    neroshop::Seller * getSeller() const;    
    
    Q_INVOKABLE bool isUserLogged() const;
    //Q_INVOKABLE void onLogin();
    friend class Backend;
signals:
    void userChanged();
    void userLogged();
    void inventoryChanged(); // for inventory sorting
    void productsCountChanged();
    void cartQuantityChanged();
    void messagesCountChanged();
    void escrowsChanged();
    void escrowBackupReady(const QString& order_id, const QString& seed); // secret
    void favoritesChanged();
private:
    void onFavoriteLoaded(const QString& key, const QByteArray& value, bool lost);

    QSet<QString> favorites_loading;
    QVariantMap favorite_listings; // By key
    std::unique_ptr<neroshop::User> _user;
    bool escrow_active = false;
    PaymentChoice paymentChoice() const;
    bool verifySpendKey(const std::string& message, const std::string& address, const std::string& signature) const;
    void startEscrow(EscrowSnapshot previous = {}); // after login
    QString submitEscrow(const QString& order_id, EscrowWorker::Action action);
    struct OrderNames {
        struct Item {
            std::string name, image;
            bool imageKnown = false; // Older snapshots have no image field.
        };
        // Listing, seller, buyer and order. Sales only use the listing cache.
        std::map<std::tuple<std::string, std::string, std::string, std::string>, Item> items;
        std::map<std::string, std::string> users;
    };
    static OrderNames readOrderNames(const std::string& directory, OrderNames names);
    mutable OrderNames order_names;
    mutable QFutureWatcher<OrderNames> name_reader;
    mutable bool reading_names = false;
    EscrowSnapshot paused_escrow;
    std::unique_ptr<EscrowWorker> escrow_worker; // after _user: stopped before the user goes away
    //std::unique_ptr<neroshop::WalletManager> wallet_manager;
};

}

#endif
