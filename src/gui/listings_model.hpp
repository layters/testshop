#pragma once

#ifndef LISTINGS_MODEL_HPP_NEROSHOP
#define LISTINGS_MODEL_HPP_NEROSHOP

#include <map>

#include <QAbstractListModel>
#include <QByteArray>
#include <QHash>
#include <QQmlParserStatus>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>
#include <QVector>

#include "enum_wrapper.hpp"
#include "value_loader.hpp"

namespace neroshop {

bool parseListing(const QString& key, const QByteArray& json, QVariantMap& listing); // Returns false if it is not a listing

// Loads values from the daemon without blocking the GUI. Shared by all models
class ListingsLoader : public QObject {
    Q_OBJECT
public:
    static ListingsLoader * instance();
    QByteArray load(const QString& key); // Returns the last known value. loaded() follows in any case
    void cancel(const QString& key);

signals:
    void loaded(const QString& key, const QByteArray& value, bool lost); // value is empty if there is none

private:
    explicit ListingsLoader(QObject * parent);

    ValueLoader loader;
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
    static QStringList findRatingKeys(const QString& listingUuid);
    void onLoaded(const QString& key, const QByteArray& value, bool lost);
    void setListing(const QString& key, const QByteArray& value);
    void setRating(const QString& key, const QByteArray& value);
    void requestRatings(int row);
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
    int visibleCount = 0;
    QHash<QString, int> positions; // The keys of all listings in the search result
    QHash<QString, QString> ratingListings; // Rating key -> listing key
};

}

#endif
