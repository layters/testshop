#pragma once

#ifndef LISTINGS_MODEL_HPP_NEROSHOP
#define LISTINGS_MODEL_HPP_NEROSHOP

#include <map>

#include <QAbstractListModel>
#include <QBitArray>
#include <QByteArray>
#include <QHash>
#include <QQmlParserStatus>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>
#include <QSet>
#include <QVector>
#include <QMap>
#include <QPointer>
#include <QTimer>

#include <set>

#include "cart_listing_state.hpp"
#include "enum_wrapper.hpp"
#include "value_loader.hpp"

namespace neroshop {

// Loads values from the daemon without blocking the GUI. Shared by all models
class ListingsLoader : public QObject {
    Q_OBJECT
public:
    static ListingsLoader * instance();
    quint64 loadFresh(const QString& key);
    void cancelFresh(quint64 ticket);
    QByteArray load(const QString& key, bool background = false); // Returns the last known value. loaded() follows in any case
    void cancel(const QString& key, bool background = false);

signals:
    void freshLoaded(quint64 ticket, const QString& key, const QByteArray& value, bool lost);
    void loaded(const QString& key, const QByteArray& value, bool lost); // value is empty if there is none

private:
    explicit ListingsLoader(QObject * parent);

    ValueLoader loader;
};

// The detail page may outlive the delegate that opened it.
class ProductRatings : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString listingUuid MEMBER listingUuid NOTIFY listingUuidChanged)
    Q_PROPERTY(QVariantList ratings READ ratings NOTIFY ratingsChanged)
public:
    explicit ProductRatings(QObject * parent = nullptr);
    ~ProductRatings() override;
    QVariantList ratings() const { return entries.values(); }

signals:
    void listingUuidChanged();
    void ratingsChanged();

private:
    void cancel();
    void reload();
    bool update(const QString& key, const QByteArray& value);
    void onLoaded(const QString& key, const QByteArray& value, bool lost);

    QString listingUuid;
    QSet<QString> keys;
    QVariantMap entries;
};

// Revalidates each listing on entry while showing the last value for this session.
class CartListings : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString sessionKey MEMBER sessionKey NOTIFY sessionKeyChanged)
    Q_PROPERTY(QStringList keys MEMBER keys NOTIFY keysChanged)
    Q_PROPERTY(QVariantMap listings READ listings NOTIFY listingsChanged)
    Q_PROPERTY(QVariantMap states READ states NOTIFY listingsChanged)
public:
    explicit CartListings(QObject * parent = nullptr);
    ~CartListings() override;

    QVariantMap listings() const { return entries; }
    QVariantMap states() const { return itemStates; }

    Q_INVOKABLE void refresh();

signals:
    void sessionKeyChanged();
    void keysChanged();
    void listingsChanged();

private:
    void request(const std::string& key);
    void syncKeys();
    void cancelTickets(const std::vector<uint64_t>& tickets);
    void onFreshLoaded(quint64 ticket, const QString& key, const QByteArray& value, bool lost);

    QString sessionKey;
    QStringList keys;
    QPointer<ListingsLoader> loader;
    CartListingTracker tracker;
    QVariantMap entries;
    QVariantMap itemStates;
};

// A list of listings that fills up while they are being loaded. The delegates get each listing as "modelData"
// and its product ratings as "ratings"
class ListingsModel : public QAbstractListModel, public QQmlParserStatus {
    Q_OBJECT
    Q_INTERFACES(QQmlParserStatus)
    Q_PROPERTY(bool active MEMBER active NOTIFY activeChanged) // Set to false to keep the list empty
    Q_PROPERTY(QString searchTerm MEMBER searchTerm NOTIFY queryChanged) // All listings if empty
    Q_PROPERTY(int categoryId MEMBER categoryId NOTIFY queryChanged) // -1 for all categories
    Q_PROPERTY(bool hideNsfw MEMBER hideNsfw NOTIFY queryChanged)
    Q_PROPERTY(bool hideIllicit MEMBER hideIllicit NOTIFY queryChanged)
    Q_PROPERTY(int limit MEMBER limit NOTIFY queryChanged) // Shows only the first ones. -1 for no limit
    Q_PROPERTY(int sorting MEMBER sorting NOTIFY sortingChanged)
    Q_PROPERTY(int count READ getCount NOTIFY countChanged)
public:
    enum Roles { ModelDataRole = Qt::UserRole + 1, RatingsRole };

    explicit ListingsModel(QObject * parent = nullptr);
    ~ListingsModel();

    int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    void classBegin() override {}
    void componentComplete() override;

    int getCount() const;
    Q_INVOKABLE QVariantMap get(int row) const;

signals:
    void activeChanged(); // Not queryChanged(), so that it can be bound to the search term
    void queryChanged();
    void sortingChanged();
    void countChanged();

private:
    struct Row {
        QString key;
        QVariantMap listing;
        qint64 date = 0; // For sorting
        int position = 0; // Position of the key in the search result
        double amount = 0;
        QString unconvertedCurrency; // Empty for comparable prices
        QStringList ratingKeys;
        QVariantMap ratings; // By key
        bool ratingsRequested = false;
    };

    void reload(); // Forgets the old results
    void cancelAll();
    bool sortsByPrice() const;
    void updatePrice(Row& row);
    void sort();
    bool isBefore(const Row& a, const Row& b) const;
    QStringList findKeys() const;
    void onLoaded(const QString& key, const QByteArray& value, bool lost);
    void setListing(const QString& key, const QByteArray& value);
    void setRating(const QString& key, const QByteArray& value);
    void requestRatings(int row);
    void dropRatings(int row);
    void scheduleRetry();
    void retryMissing();
    void finishRetry();
    bool accepted(const Row& row) const;
    bool readRow(const QString& key, const QByteArray& value, Row& row) const;
    void publish(QVector<Row> next);
    void insertRow(Row row);
    void removeRow(int row);
    int findRow(const QString& key) const;

    bool active = true;
    QString searchTerm;
    int categoryId = -1;
    bool hideNsfw = false;
    bool hideIllicit = true;
    int limit = -1;
    int sorting = static_cast<int>(EnumWrapper::Sorting::SortNone);

    bool complete = false;
    std::map<QString, double> priceRates; // Shared by sorted rows and later arrivals
    QVector<Row> rows; // Sorted. May contain more than the limit
    QBitArray hasRow; // Indexed by search position, including rows beyond the limit
    int visibleCount = 0;
    bool background = false; // How the listings were requested
    QStringList keys; // By search position
    std::set<int> missing; // Search positions of listings that did not arrive
    QSet<QString> retrying; // Asked for again, but not answered yet
    QTimer retryTimer;
    int retryRound = 0;
    int retryFrom = 0; // The next search position to try
    int retryCount = 0;
    int retryFound = 0;
    QHash<QString, int> positions; // The keys of all listings in the search result
    QHash<QString, QString> ratingListings; // Rating key -> listing key
};

// One instance per profile page. Listings appear in mapping order as they arrive.
class SellerProfile : public QAbstractListModel {
    Q_OBJECT
    Q_PROPERTY(QString sellerId MEMBER sellerId NOTIFY sellerIdChanged)
    Q_PROPERTY(bool hideNsfw MEMBER hideNsfw NOTIFY filtersChanged)
    Q_PROPERTY(bool hideIllicit MEMBER hideIllicit NOTIFY filtersChanged)
    Q_PROPERTY(QVariantMap user READ user NOTIFY userChanged)
    Q_PROPERTY(QVariantList ratings READ ratings NOTIFY ratingsChanged)
public:
    explicit SellerProfile(QObject * parent = nullptr);
    ~SellerProfile() override;

    QVariantMap user() const { return account; }
    QVariantList ratings() const { return feedback.values(); }
    int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

signals:
    void sellerIdChanged();
    void filtersChanged();
    void userChanged();
    void ratingsChanged();

private:
    enum class Kind { Account, Rating, Listing };
    struct Request {
        QString key;
        Kind kind;
        int position;
    };

    void reload();
    void cancel();
    void request(const std::string& key, Kind kind, int position);
    void onLoaded(quint64 token, const QString& key, const QByteArray& value, bool lost);
    bool show(const QVariantMap& listing) const;
    void filter();

    QString sellerId;
    bool hideNsfw = false;
    bool hideIllicit = true;
    QPointer<ListingsLoader> loader;
    quint64 generation = 0;
    QHash<quint64, Request> pending;
    QVariantMap account;
    QMap<int, QVariant> feedback;
    QTimer feedbackTimer;
    QMap<int, QVariantMap> listings;
    QVector<int> visible;
};

}

#endif
