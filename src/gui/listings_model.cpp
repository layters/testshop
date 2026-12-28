#include "listings_model.hpp"

#include "../core/database/database.hpp"
#include "../core/market/category.hpp"
#include "../core/tools/logger.hpp"
#include "../neroshop_config.hpp"
#include "backend.hpp"
#include "currency_rate_provider.hpp"
#include "search_query.hpp"
#include "seller_keys.hpp"

#include <QCoreApplication>
#include <QDateTime>
#include <QTimer>
#include <QFutureWatcher>
#include <QJsonDocument>
#include <QJsonObject>
#include <QtConcurrent>

#include <nlohmann/json.hpp>

#include <cctype>
#include <iterator>
#include <limits>
#include <algorithm>
#include <cmath>

namespace neroshop {

//-----------------------------------------------------------------------------

static bool parseListing(const QString& key, const QByteArray& json, QVariantMap& listing) {
    QVariantList product_images;
    QStringList product_categories;
    const std::string value = json.toStdString();
    try {
        nlohmann::json value_obj = nlohmann::json::parse(value);
        std::string metadata = value_obj["metadata"].get<std::string>();
        if (metadata != "listing") { std::cerr << "Invalid metadata. \"listing\" expected, got \"" << metadata << "\" instead\n"; return false; }
        listing.insert("key", key);
        listing.insert("listing_uuid", QString::fromStdString(value_obj["id"].get<std::string>()));
        listing.insert("seller_id", QString::fromStdString(value_obj["seller_id"].get<std::string>()));
        const auto& stock = value_obj["quantity"];
        if (!stock.is_number_unsigned() || stock.get<uint64_t>() > std::numeric_limits<int>::max()
            || !value_obj["price"].is_number() || value_obj["price"].get<double>() < 0
            || listing.value("seller_id").toString().isEmpty()) return false;
        listing.insert("quantity", stock.get<int>());
        listing.insert("price", value_obj["price"].get<double>());
        listing.insert("currency", QString::fromStdString(value_obj["currency"].get<std::string>()));
        if (listing.value("currency").toString().trimmed().isEmpty()) return false;
        listing.insert("condition", QString::fromStdString(value_obj["condition"].get<std::string>()));
        if(value_obj.contains("location") && value_obj["location"].is_string()) {
            listing.insert("location", QString::fromStdString(value_obj["location"].get<std::string>()));
        }
        listing.insert("date", QString::fromStdString(value_obj["date"].get<std::string>()));
        if(value_obj.contains("quantity_per_order") && value_obj["quantity_per_order"].is_number_integer()) {
            listing.insert("quantity_per_order", value_obj["quantity_per_order"].get<int>());
        }
        if(value_obj.contains("payment_coins") && value_obj["payment_coins"].is_array()) {
            const auto& payment_coins_array = value_obj["payment_coins"];
            QStringList paymentCoinsList;
            for (const auto& payment_coin : payment_coins_array) {
                if(payment_coin.is_string()) {
                    paymentCoinsList << QString::fromStdString(payment_coin);
                }
            }
            listing.insert("payment_coins", paymentCoinsList);
        }
        if(value_obj.contains("payment_options") && value_obj["payment_options"].is_array()) {
            const auto& payment_options_array = value_obj["payment_options"];
            QStringList paymentOptionsList;
            for (const auto& payment_option : payment_options_array) {
                if(payment_option.is_string()) {
                    paymentOptionsList << QString::fromStdString(payment_option);
                }
            }
            listing.insert("payment_options", paymentOptionsList);
        }
        if(value_obj.contains("delivery_options") && value_obj["delivery_options"].is_array()) {
            const auto& delivery_options_array = value_obj["delivery_options"];
            QStringList deliveryOptionsList;
            for (const auto& delivery_option : delivery_options_array) {
                if(delivery_option.is_string()) {
                    deliveryOptionsList << QString::fromStdString(delivery_option);
                }
            }
            listing.insert("delivery_options", deliveryOptionsList);
        }                
        if(value_obj.contains("shipping_options") && value_obj["shipping_options"].is_array()) {
            const auto& shipping_options_array = value_obj["shipping_options"];
            QStringList shippingOptionsList;
            for (const auto& shipping_option : shipping_options_array) {
                if(shipping_option.is_string()) {
                    shippingOptionsList << QString::fromStdString(shipping_option);
                }
            }
            listing.insert("shipping_options", shippingOptionsList);
        }
        if(value_obj.contains("expiration_date") && value_obj["expiration_date"].is_string()) {
            listing.insert("expiration_date", QString::fromStdString(value_obj["expiration_date"].get<std::string>()));
        }
        auto& product_obj = value_obj["product"];
        ////listing.insert("product_uuid", QString::fromStdString(product_obj["id"].get<std::string>()));
        listing.insert("product_name", QString::fromStdString(product_obj["name"].get<std::string>()));
        listing.insert("product_description", QString::fromStdString(product_obj["description"].get<std::string>()));
        // product category and subcategories
        std::string category = product_obj["category"].get<std::string>();//int product_category_id = get_category_id_by_name(product_category_name);
        product_categories.append(QString::fromStdString(category));
        if (product_obj.contains("subcategories") && product_obj["subcategories"].is_array()) {
            const auto& subcategories_array = product_obj["subcategories"];
            for (const auto& subcategory : subcategories_array) {
                if (subcategory.is_string()) {
                    product_categories.append(QString::fromStdString(subcategory.get<std::string>()));
                }
            }
        }
        listing.insert("product_categories", product_categories);
        //listing.insert("", QString::fromStdString(product_obj[""].get<std::string>()));
        // product tags
        if (product_obj.contains("tags") && product_obj["tags"].is_array()) {
            const auto& tagsArray = product_obj["tags"];
            QStringList tagsList;
            for (const auto& tag : tagsArray) {
                if(tag.is_string()) {
                    tagsList << QString::fromStdString(tag.get<std::string>());
                }
            }
            listing.insert("product_tags", tagsList);
        }
        // product images
        if (product_obj.contains("images") && product_obj["images"].is_array()) {
            const auto& images_array = product_obj["images"];
            for (const auto& image : images_array) {
                if (image.contains("name") && image.contains("id")) {
                    const auto& image_name = image["name"].get<std::string>();
                    const auto& image_id = image["id"].get<int>();
                    QVariantMap image_map;
                    image_map.insert("name", QString::fromStdString(image_name));
                    image_map.insert("id", image_id);
                    product_images.append(image_map);
                }
            }
            listing.insert("product_images", product_images);
        }
        // product thumbnail
        if (product_obj.contains("thumbnail") && product_obj["thumbnail"].is_string()) {
            listing.insert("product_thumbnail", QString::fromStdString(product_obj["thumbnail"].get<std::string>()));
        }
    } catch (const nlohmann::json::exception& e) {
        log_error("Invalid listing {}: {}", key.toStdString(), std::string(e.what()));
        return false;
    }
    return true;
}

//-----------------------------------------------------------------------------

static bool parseRating(const QString& key, const QByteArray& json, QVariantMap& rating) {
    try {
        nlohmann::json value_obj = nlohmann::json::parse(json.toStdString());
        if (value_obj["metadata"].get<std::string>() != "product_rating") return false;
        rating.insert("key", key);
        rating.insert("rater_id", QString::fromStdString(value_obj["rater_id"].get<std::string>()));
        rating.insert("comments", QString::fromStdString(value_obj["comments"].get<std::string>()));
        rating.insert("signature", QString::fromStdString(value_obj["signature"].get<std::string>()));
        rating.insert("stars", value_obj["stars"].get<int>());
        if (value_obj.contains("expiration_date") && value_obj["expiration_date"].is_string()) {
            rating.insert("expiration_date", QString::fromStdString(value_obj["expiration_date"].get<std::string>()));
        }
    } catch (const nlohmann::json::exception& e) {
        log_error("Invalid rating {}: {}", key.toStdString(), std::string(e.what()));
        return false;
    }
    return true;
}

//-----------------------------------------------------------------------------

static QStringList selectKeys(const std::string& command, const QList<QByteArray>& args) {
    db::Sqlite3 * database = get_database();
    if(!database) throw std::runtime_error("database is NULL");
    sqlite3_stmt * stmt = nullptr;
    // Prepare (compile) statement
    if(sqlite3_prepare_v2(database->get_handle(), command.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
        log_error("sqlite3_prepare_v2: " + std::string(sqlite3_errmsg(database->get_handle())));
        return {};
    }
    // Bind value to parameter arguments
    for(int i = 0; i < args.size(); i++) {
        if(sqlite3_bind_text(stmt, i + 1, args[i].constData(), args[i].length(), SQLITE_STATIC) != SQLITE_OK) {
            log_error("sqlite3_bind_text: " + std::string(sqlite3_errmsg(database->get_handle())));
            sqlite3_finalize(stmt);
            return {};
        }
    }
    // Get all table values row by row
    QStringList keys;
    while(sqlite3_step(stmt) == SQLITE_ROW) {
        const auto * key = reinterpret_cast<const char *>(sqlite3_column_text(stmt, 0));
        if(key != nullptr) keys << QString::fromUtf8(key);
    }
    sqlite3_finalize(stmt);
    return keys;
}

//-----------------------------------------------------------------------------

ListingsLoader::ListingsLoader(QObject * parent) : QObject(parent), loader(
    [this](const std::string& key, const std::string& value, ValueLoader::Result result) {
        // Called in a background thread, so Qt delivers this to the models later, in the GUI thread
        emit loaded(QString::fromStdString(key), QByteArray::fromStdString(value), result == ValueLoader::Result::NotFound);
    }, NEROSHOP_IPC_DEFAULT_PORT) {
    connect(this, &ListingsLoader::loaded, this, [this] { loader.acknowledge(); }, Qt::QueuedConnection);
}

//-----------------------------------------------------------------------------

ListingsLoader * ListingsLoader::instance() {
    static ListingsLoader * loader = new ListingsLoader(QCoreApplication::instance()); // Deleted together with the application
    return loader;
}

//-----------------------------------------------------------------------------

quint64 ListingsLoader::loadFresh(const QString& key) {
    return loader.loadFresh(key.toStdString(),
        [this](uint64_t ticket, const std::string& key, const std::string& value, ValueLoader::Result result) {
            emit freshLoaded(ticket, QString::fromStdString(key), QByteArray::fromStdString(value),
                             result == ValueLoader::Result::NotFound);
        });
}

//-----------------------------------------------------------------------------

void ListingsLoader::cancelFresh(quint64 ticket) {
    loader.cancelFresh(ticket);
}

//-----------------------------------------------------------------------------

QByteArray ListingsLoader::load(const QString& key, bool background) {
    return QByteArray::fromStdString(loader.load(key.toStdString(), background));
}

//-----------------------------------------------------------------------------

void ListingsLoader::cancel(const QString& key, bool background) {
    loader.cancel(key.toStdString(), background);
}

//-----------------------------------------------------------------------------

ListingsModel::ListingsModel(QObject * parent) : QAbstractListModel(parent) {
    // Several properties may change at once, so wait until all of them have their new value
    auto * timer = new QTimer(this);
    timer->setSingleShot(true);
    timer->setInterval(0);
    connect(timer, &QTimer::timeout, this, &ListingsModel::reload);
    connect(this, &ListingsModel::activeChanged, this, &ListingsModel::queryChanged);
    retryTimer.setSingleShot(true);
    connect(&retryTimer, &QTimer::timeout, this, &ListingsModel::retryMissing);
    connect(this, &ListingsModel::queryChanged, timer, [this, timer] {
        retryTimer.stop();
        retrying.clear(); // Don't start another round before the reload
        if(complete) timer->start();
    });
    connect(this, &ListingsModel::sortingChanged, this, &ListingsModel::sort);
    connect(CurrencyExchangeRatesProvider::instance(), &CurrencyExchangeRatesProvider::ratesUpdated,
            this, [this] { if(sortsByPrice()) sort(); });
    connect(ListingsLoader::instance(), &ListingsLoader::loaded, this, &ListingsModel::onLoaded);
}

//-----------------------------------------------------------------------------

ListingsModel::~ListingsModel() {
    cancelAll();
}

//-----------------------------------------------------------------------------

void ListingsModel::componentComplete() {
    complete = true;
    reload();
}

//-----------------------------------------------------------------------------

int ListingsModel::rowCount(const QModelIndex& parent) const {
    return parent.isValid() ? 0 : visibleCount;
}

//-----------------------------------------------------------------------------

int ListingsModel::getCount() const {
    return visibleCount;
}

//-----------------------------------------------------------------------------

QHash<int, QByteArray> ListingsModel::roleNames() const {
    return { { ModelDataRole, "modelData" }, { RatingsRole, "ratings" } };
}

//-----------------------------------------------------------------------------

QVariant ListingsModel::data(const QModelIndex& index, int role) const {
    if(!index.isValid() || index.row() >= visibleCount) return {};
    const Row& row = rows[index.row()];
    if(role == ModelDataRole) return row.listing;
    if(role == RatingsRole) {
        if(!row.ratingsRequested) { // Only for listings that are on the screen
            const QString key = row.key;
            auto * model = const_cast<ListingsModel *>(this);
            QTimer::singleShot(0, model, [model, key] { model->requestRatings(model->findRow(key)); });
        }
        return QVariant(row.ratings.values());
    }
    return {};
}

//-----------------------------------------------------------------------------

QVariantMap ListingsModel::get(int row) const {
    return (row >= 0 && row < visibleCount) ? rows[row].listing : QVariantMap();
}

//-----------------------------------------------------------------------------

QStringList ListingsModel::findKeys() const {
    if(!active) return {};
    if(categoryId >= 0) {
        return selectKeys("SELECT DISTINCT key FROM mappings WHERE search_term = ?1 AND content = 'listing';",
            { QByteArray::fromStdString(get_category_name_by_id(categoryId)) });
    }
    if(!searchTerm.isEmpty()) {
        const QList<QByteArray> words = get_search_words(searchTerm);
        if(words.isEmpty()) return {};
        return selectKeys(get_search_command(words.size(), NEROSHOP_MAX_SEARCH_RESULTS), words);
    }
    return selectKeys("SELECT DISTINCT key FROM mappings WHERE content = 'listing';", {});
}

//-----------------------------------------------------------------------------

static QStringList findRatingKeys(const QString& listingUuid) {
    const QByteArray id = listingUuid.toUtf8();
    // Use a quoted phrase for UUIDs. Older indexes split them at the hyphens.
    const auto uuidChar = [](unsigned char c) { return c == '-' || std::isxdigit(c); };
    if(id.size() == 36 && id.at(0) != '-' && std::all_of(id.cbegin(), id.cend(), uuidChar)) {
        return selectKeys("SELECT DISTINCT key FROM mappings WHERE search_term MATCH ?2 "
                          "AND search_term = ?1 AND content = 'product_rating' ORDER BY rowid",
                          { id, '"' + id + '"' });
    }
    return selectKeys("SELECT DISTINCT key FROM mappings WHERE search_term = ?1 AND content = 'product_rating'", { id });
}

//-----------------------------------------------------------------------------

ProductRatings::ProductRatings(QObject * parent) : QObject(parent) {
    connect(this, &ProductRatings::listingUuidChanged, this, &ProductRatings::reload);
    connect(ListingsLoader::instance(), &ListingsLoader::loaded, this, &ProductRatings::onLoaded);
}

ProductRatings::~ProductRatings() {
    cancel();
}

void ProductRatings::cancel() {
    for(const auto& key : keys) ListingsLoader::instance()->cancel(key);
    keys.clear();
}

void ProductRatings::reload() {
    cancel();
    entries.clear();
    if(!listingUuid.isEmpty()) {
        for(const auto& key : findRatingKeys(listingUuid)) {
            keys.insert(key);
            update(key, ListingsLoader::instance()->load(key));
        }
    }
    emit ratingsChanged();
}

bool ProductRatings::update(const QString& key, const QByteArray& value) {
    QVariantMap rating;
    if(value.isEmpty() || !parseRating(key, value, rating) || entries.value(key) == rating) return false;
    entries.insert(key, rating);
    return true;
}

void ProductRatings::onLoaded(const QString& key, const QByteArray& value, bool lost) {
    if(!keys.contains(key)) return;
    if(lost ? entries.remove(key) : update(key, value)) emit ratingsChanged();
}

//-----------------------------------------------------------------------------

static CartListingSessionCache<QVariantMap>& cartSessionCache() {
    static CartListingSessionCache<QVariantMap> cache;
    return cache;
}

CartListings::CartListings(QObject * parent)
    : QObject(parent), loader(ListingsLoader::instance()) {
    connect(this, &CartListings::sessionKeyChanged, this, &CartListings::syncKeys);
    connect(this, &CartListings::keysChanged, this, &CartListings::syncKeys);
    connect(loader.data(), &ListingsLoader::freshLoaded, this, &CartListings::onFreshLoaded, Qt::QueuedConnection);
}

CartListings::~CartListings() {
    cancelTickets(tracker.activeTickets());
}

void CartListings::cancelTickets(const std::vector<uint64_t>& tickets) {
    if (!loader) return;
    for (uint64_t ticket : tickets) loader->cancelFresh(ticket);
}

void CartListings::request(const std::string& key) {
    if (loader) tracker.registerTicket(key, loader->loadFresh(QString::fromStdString(key)));
}

void CartListings::syncKeys() {
    auto& cache = cartSessionCache();
    const auto session = sessionKey.toStdString();
    const bool changed = tracker.sessionId() != session;
    if (changed) {
        cache.switchSession(session);
        cancelTickets(tracker.resetSession(session));
        entries.clear();
        itemStates.clear();
    }

    std::vector<std::string> next;
    if (!session.empty()) {
        next.reserve(keys.size());
        for (const auto& key : keys) next.push_back(key.toStdString());
    }
    const auto diff = tracker.syncKeys(next, [&cache](const std::string& key) { return cache.find(key); });
    cancelTickets(diff.cancelTickets);
    for (const auto& raw : diff.removed) {
        const auto key = QString::fromStdString(raw);
        entries.remove(key);
        itemStates.remove(key);
    }
    for (const auto& raw : diff.toFetch) {
        const auto key = QString::fromStdString(raw);
        if (const auto* cached = cache.find(raw)) entries.insert(key, *cached);
        itemStates.insert(key, QString::fromLatin1(cartListingStatusName(tracker.statusOf(raw))));
        request(raw);
    }
    if (changed || !diff.removed.empty() || !diff.toFetch.empty()) emit listingsChanged();
}

void CartListings::refresh() {
    for (const auto& key : tracker.retryKeys()) request(key);
}

void CartListings::onFreshLoaded(quint64 ticket, const QString& key, const QByteArray& value, bool lost) {
    const auto raw = key.toStdString();
    if (!tracker.accepts(ticket, raw)) return;

    // "lost" is any daemon error. Even "Key not found" can mean a provider
    // timed out. Neither that nor an empty or malformed reply proves removal.
    QVariantMap listing;
    const bool valid = !lost && !value.isEmpty() && parseListing(key, value, listing);
    const auto expiry = QDateTime::fromString(listing.value("expiration_date").toString(), Qt::ISODate);
    const bool expired = expiry.isValid() && expiry <= QDateTime::currentDateTimeUtc();
    if (!tracker.onReply(ticket, raw, cartSessionCache(), valid ? &listing : nullptr, expired)) return;
    const auto result = tracker.statusOf(raw);
    if (result == CartListingStatus::Ready) entries.insert(key, listing);
    if (result == CartListingStatus::Unavailable) entries.remove(key);
    itemStates.insert(key, QString::fromLatin1(cartListingStatusName(result)));
    emit listingsChanged();
}

//-----------------------------------------------------------------------------

void ListingsModel::cancelAll() {
    auto * loader = ListingsLoader::instance();
    for(auto it = positions.constBegin(); it != positions.constEnd(); ++it) loader->cancel(it.key(), background);
    for(auto it = ratingListings.constBegin(); it != ratingListings.constEnd(); ++it) loader->cancel(it.key());
    positions.clear();
    ratingListings.clear();
    keys.clear();
    retryTimer.stop();
    missing.clear();
    retrying.clear();
    retryRound = 0;
    retryFrom = 0;
}

//-----------------------------------------------------------------------------

void ListingsModel::reload() {
    QStringList newKeys = findKeys();
    newKeys.removeDuplicates(); // Different bytes can still become the same QString. Subscribe only once
    QHash<QString, int> newPositions;
    for(int i = 0; i < newKeys.size(); i++) newPositions.insert(newKeys[i], i);

    // The mappings have no dates, so the newest few are only known after asking for all of them.
    // Do that in the background, or a search has to wait until it is done.
    const bool inBackground = limit > 0 && categoryId < 0 && searchTerm.isEmpty();
    // Request the new keys before the old ones are cancelled, so that those in both lists keep their place
    QVector<Row> next;
    next.reserve(newKeys.size());
    QVector<QByteArray> known;
    for(const QString& key : newKeys) known << ListingsLoader::instance()->load(key, inBackground);
    cancelAll();
    background = inBackground;
    keys = newKeys;
    positions = newPositions;
    hasRow.fill(false, keys.size());
    if(keys.isEmpty()) scheduleRetry();
    for(int i = 0; i < keys.size(); i++) {
        Row row;
        if(!known[i].isEmpty() && readRow(keys[i], known[i], row) && accepted(row)) next.append(row);
    }
    // The loader can evict its cache before the next refresh. Keep a matching
    // listing until its reply arrives, but always apply the current filters.
    for(const auto& old : rows) {
        if(!positions.contains(old.key)) continue;
        const int i = positions.value(old.key);
        if(!known[i].isEmpty() || !accepted(old)) continue;
        Row row;
        row.key = old.key;
        row.position = i;
        row.listing = old.listing;
        row.date = old.date;
        next.append(row);
    }
    for(const auto& row : next) hasRow.setBit(row.position);
    publish(std::move(next));
}

//-----------------------------------------------------------------------------

// The daemon can answer before it has any peers. Back off through one
// heartbeat so a seller coming back can announce its listings again.
void ListingsModel::scheduleRetry() {
    static constexpr int seconds[] = { 3, 9, 20, 40, 60, 90, 90 };
    if(active && !retryTimer.isActive() && retrying.isEmpty() && retryRound < static_cast<int>(std::size(seconds)))
        retryTimer.start(1000 * seconds[retryRound]);
}

//-----------------------------------------------------------------------------

void ListingsModel::retryMissing() {
    if(keys.isEmpty()) {
        if(!findKeys().isEmpty()) { // The first announcements may have arrived since the query
            reload();
        } else {
            ++retryRound;
            scheduleRetry();
        }
        return;
    }
    // Ask for a few, after everything else. Go around all of them, so that the
    // same offline sellers don't use up every round.
    static constexpr int batch = 24;
    auto * loader = ListingsLoader::instance();
    retryCount = std::min(batch, static_cast<int>(missing.size()));
    retryFound = 0;
    for(int i = 0; i < retryCount; i++) {
        auto next = missing.lower_bound(retryFrom);
        if(next == missing.end()) next = missing.begin();
        const QString& key = keys.at(*next);
        retryFrom = *next + 1;
        missing.erase(next);
        retrying.insert(key);
        loader->load(key, true);
        loader->cancel(key, true); // Keep the one subscription from reload()
    }
}

//-----------------------------------------------------------------------------

void ListingsModel::finishRetry() {
    if(missing.empty()) return;
    // Go on as long as enough of them arrive. Only the other rounds count, so
    // this ends after a few batches while most sellers are offline.
    if(retryFound * 4 >= retryCount) {
        retryMissing();
    } else {
        ++retryRound;
        scheduleRetry();
    }
}

//-----------------------------------------------------------------------------

void ListingsModel::onLoaded(const QString& key, const QByteArray& value, bool lost) {
    if(positions.contains(key)) {
        const int position = positions.value(key);
        const bool retried = retrying.remove(key);
        if(!value.isEmpty()) {
            missing.erase(position);
            if(retried) ++retryFound;
            setListing(key, value);
        } else {
            if(lost && hasRow.testBit(position)) {
                const int row = findRow(key);
                dropRatings(row); // They are requested again if the listing comes back
                removeRow(row);
            }
            if(!hasRow.testBit(position)) missing.insert(position);
        }
        if(retried && retrying.isEmpty()) finishRetry();
        else if(!missing.empty()) scheduleRetry();
    } else if(!value.isEmpty() && ratingListings.contains(key)) {
        setRating(key, value);
    }
}

//-----------------------------------------------------------------------------

bool ListingsModel::accepted(const Row& row) const {
    return !(hideNsfw && Backend::hasNsfwTag(row.listing)) &&
           !(hideIllicit && Backend::isIllicitItem(row.listing));
}

bool ListingsModel::readRow(const QString& key, const QByteArray& value, Row& row) const {
    row.key = key;
    row.position = positions.value(key);
    if(!parseListing(key, value, row.listing)) return false;
    row.date = QDateTime::fromString(row.listing["date"].toString(), Qt::ISODateWithMs).toMSecsSinceEpoch();
    return true;
}

void ListingsModel::setListing(const QString& key, const QByteArray& value) {
    Row row;
    if(!readRow(key, value, row)) return;
    const int old = hasRow.testBit(row.position) ? findRow(key) : -1;
    if(!accepted(row)) {
        removeRow(old);
        return;
    }
    if(old >= 0) {
        if(rows[old].listing == row.listing) return;
        row.ratingKeys = rows[old].ratingKeys;
        row.ratings = rows[old].ratings;
        row.ratingsRequested = rows[old].ratingsRequested;
        auto next = rows;
        next[old] = row;
        publish(std::move(next));
        return;
    }
    hasRow.setBit(row.position);
    insertRow(row);
}

//-----------------------------------------------------------------------------

void ListingsModel::requestRatings(int row) {
    if(row < 0 || rows[row].ratingsRequested) return;
    rows[row].ratingsRequested = true;
    rows[row].ratingKeys = findRatingKeys(rows[row].listing["listing_uuid"].toString());
    const QStringList keys = rows[row].ratingKeys;
    for(const QString& key : keys) {
        if(ratingListings.contains(key)) continue;
        ratingListings.insert(key, rows[row].key);
        const QByteArray value = ListingsLoader::instance()->load(key);
        if(!value.isEmpty()) setRating(key, value);
    }
}

//-----------------------------------------------------------------------------

void ListingsModel::dropRatings(int row) {
    for(const QString& key : rows[row].ratingKeys) {
        if(ratingListings.value(key) != rows[row].key) continue;
        ListingsLoader::instance()->cancel(key);
        ratingListings.remove(key);
    }
}

//-----------------------------------------------------------------------------

void ListingsModel::setRating(const QString& key, const QByteArray& value) {
    const int row = findRow(ratingListings.value(key));
    QVariantMap rating;
    if(row < 0 || !parseRating(key, value, rating) || rows[row].ratings.value(key) == rating) return;
    rows[row].ratings.insert(key, rating);
    if(row < visibleCount) emit dataChanged(index(row), index(row), { RatingsRole });
}

//-----------------------------------------------------------------------------

int ListingsModel::findRow(const QString& key) const {
    for(int i = 0; i < rows.size(); i++) {
        if(rows[i].key == key) return i;
    }
    return -1;
}

//-----------------------------------------------------------------------------

void ListingsModel::insertRow(Row row) {
    if(sortsByPrice()) updatePrice(row);
    const int i = std::upper_bound(rows.begin(), rows.end(), row, [this](const Row& a, const Row& b) { return isBefore(a, b); }) - rows.begin();
    if(limit >= 0 && i >= limit) { // Not shown
        rows.insert(i, row);
        return;
    }
    if(visibleCount == limit) { // The last one has to go
        beginRemoveRows(QModelIndex(), limit - 1, limit - 1);
        visibleCount--;
        endRemoveRows();
    }
    beginInsertRows(QModelIndex(), i, i);
    rows.insert(i, row);
    visibleCount++;
    endInsertRows();
    emit countChanged();
}

//-----------------------------------------------------------------------------

void ListingsModel::removeRow(int row) {
    if(row < 0) return;
    hasRow.clearBit(rows[row].position);
    if(row >= visibleCount) {
        rows.remove(row);
        return;
    }
    beginRemoveRows(QModelIndex(), row, row);
    rows.remove(row);
    visibleCount--;
    endRemoveRows();
    if(visibleCount < rows.size()) { // There is room for the next one
        beginInsertRows(QModelIndex(), visibleCount, visibleCount);
        visibleCount++;
        endInsertRows();
    }
    emit countChanged();
}

//-----------------------------------------------------------------------------

bool ListingsModel::sortsByPrice() const {
    const auto mode = static_cast<EnumWrapper::Sorting>(sorting);
    return mode == EnumWrapper::Sorting::SortByPriceLowest || mode == EnumWrapper::Sorting::SortByPriceHighest;
}

void ListingsModel::updatePrice(Row& row) {
    const auto& listing = row.listing;
    const QString currency = listing["currency"].toString().toUpper();
    row.amount = listing["price"].toDouble();
    row.unconvertedCurrency.clear();
    if(currency == "XMR" || row.amount == 0) return;

    if(currency.isEmpty()) {
        row.unconvertedCurrency = "?";
        return;
    }
    auto [it, inserted] = priceRates.try_emplace(currency, 0.0);
    if(inserted) it->second = CurrencyExchangeRatesProvider::instance()->getPrice("XMR", currency);
    const double converted = it->second > 0 ? row.amount / it->second : 0;
    if(converted != 0 && std::isfinite(converted)) row.amount = converted;
    else row.unconvertedCurrency = currency;
}

//-----------------------------------------------------------------------------

void ListingsModel::sort() {
    publish(rows);
}

// The views display fixed positions. Replace the contents of shared positions
// and add or remove only the tail, so a refresh never publishes an empty list.
void ListingsModel::publish(QVector<Row> next) {
    priceRates.clear();
    if(sortsByPrice()) {
        for(auto& row : next) updatePrice(row);
    }
    auto before = [this](const Row& a, const Row& b) { return isBefore(a, b); };
    if(!std::is_sorted(next.cbegin(), next.cend(), before))
        std::sort(next.begin(), next.end(), before);
    const int count = limit < 0 ? next.size() : std::min(limit, next.size());
    const int shared = std::min(visibleCount, count);
    int first = shared, last = -1;
    for(int i = 0; i < shared; ++i) {
        const auto& a = rows.at(i);
        const auto& b = next.at(i);
        if(a.key != b.key || a.listing != b.listing || a.ratingsRequested != b.ratingsRequested ||
           a.ratings != b.ratings) {
            first = std::min(first, i);
            last = i;
        }
    }
    const int previous = visibleCount;
    if(count > previous) beginInsertRows(QModelIndex(), previous, count - 1);
    if(count < previous) beginRemoveRows(QModelIndex(), count, previous - 1);
    rows.swap(next);
    visibleCount = count;
    if(count > previous) endInsertRows();
    if(count < previous) endRemoveRows();
    if(last >= first) emit dataChanged(index(first), index(last));
    // Search suggestions bind to count and call get(), even for equal-sized results.
    if(count != previous || last >= first) emit countChanged();
}

//-----------------------------------------------------------------------------

bool ListingsModel::isBefore(const Row& a, const Row& b) const {
    switch(static_cast<EnumWrapper::Sorting>(sorting)) {
        case EnumWrapper::Sorting::SortByMostRecent:
            if(a.date != b.date) return a.date > b.date;
            break;
        case EnumWrapper::Sorting::SortByOldest:
            if(a.date != b.date) return a.date < b.date;
            break;
        case EnumWrapper::Sorting::SortByAlphabeticalOrder: {
            const int order = QString::compare(a.listing["product_name"].toString(), b.listing["product_name"].toString(), Qt::CaseInsensitive);
            if(order != 0) return order < 0;
            break;
        }
        case EnumWrapper::Sorting::SortByPriceLowest:
        case EnumWrapper::Sorting::SortByPriceHighest:
            // Unquoted prices follow comparable prices in both directions.
            if(a.unconvertedCurrency != b.unconvertedCurrency)
                return a.unconvertedCurrency < b.unconvertedCurrency;
            if(std::isfinite(a.amount) != std::isfinite(b.amount)) return std::isfinite(a.amount);
            if(std::isfinite(a.amount) && a.amount != b.amount)
                return static_cast<EnumWrapper::Sorting>(sorting) == EnumWrapper::Sorting::SortByPriceLowest
                    ? a.amount < b.amount : a.amount > b.amount;
            break;
        default:
            break;
    }
    return a.position < b.position; // Otherwise keep the order of the search result
}

//-----------------------------------------------------------------------------

SellerProfile::SellerProfile(QObject * parent)
    : QAbstractListModel(parent), loader(ListingsLoader::instance()) {
    // A batch of local answers only needs one update of the rating list and totals.
    feedbackTimer.setSingleShot(true);
    feedbackTimer.setInterval(16);
    connect(&feedbackTimer, &QTimer::timeout, this, &SellerProfile::ratingsChanged);
    connect(this, &SellerProfile::sellerIdChanged, this, &SellerProfile::reload);
    connect(this, &SellerProfile::filtersChanged, this, &SellerProfile::filter);
    connect(loader.data(), &ListingsLoader::freshLoaded, this, &SellerProfile::onLoaded, Qt::QueuedConnection);
}

SellerProfile::~SellerProfile() {
    cancel();
}

int SellerProfile::rowCount(const QModelIndex& parent) const {
    return parent.isValid() ? 0 : visible.size();
}

QHash<int, QByteArray> SellerProfile::roleNames() const {
    return { { ListingsModel::ModelDataRole, "modelData" } };
}

QVariant SellerProfile::data(const QModelIndex& index, int role) const {
    if(role != ListingsModel::ModelDataRole || !index.isValid() || index.row() >= visible.size()) return {};
    return listings.value(visible.at(index.row()));
}

void SellerProfile::cancel() {
    if(loader) {
        for(auto it = pending.cbegin(); it != pending.cend(); ++it) loader->cancelFresh(it.key());
    }
    pending.clear();
}

void SellerProfile::reload() {
    const auto current = ++generation;
    cancel();
    feedbackTimer.stop();
    beginResetModel();
    visible.clear();
    listings.clear();
    account.clear();
    feedback.clear();
    endResetModel();
    emit userChanged();
    emit ratingsChanged();
    if(sellerId.isEmpty() || current != generation) return;

    // The worker only sees copies of the path and address. A page can disappear
    // or change sellers while SQLite is waiting for a lock.
    auto * watcher = new QFutureWatcher<SellerKeys>(this);
    connect(watcher, &QFutureWatcher<SellerKeys>::finished, this, [this, watcher, current] {
        watcher->deleteLater();
        if(current != generation || !loader) return;
        const auto keys = watcher->result();
        if(!keys.user.empty()) request(keys.user, Kind::Account, 0);
        // Give both tabs a chance to fill even if the other has many slow keys.
        for(size_t i = 0; i < std::max(keys.listings.size(), keys.ratings.size()); ++i) {
            if(i < keys.listings.size()) request(keys.listings[i], Kind::Listing, static_cast<int>(i));
            if(i < keys.ratings.size()) request(keys.ratings[i], Kind::Rating, static_cast<int>(i));
        }
    });
    const auto path = get_default_database_path() + "/" + NEROSHOP_DATABASE_FILENAME;
    watcher->setFuture(QtConcurrent::run(readSellerKeys, path, sellerId.toStdString()));
}

void SellerProfile::request(const std::string& key, Kind kind, int position) {
    const auto name = QString::fromStdString(key);
    pending.insert(loader->loadFresh(name), Request{name, kind, position});
}

bool SellerProfile::show(const QVariantMap& listing) const {
    return !(hideNsfw && Backend::hasNsfwTag(listing)) && !(hideIllicit && Backend::isIllicitItem(listing));
}

void SellerProfile::filter() {
    // Keep filtered rows so changing a setting never repeats the requests.
    beginResetModel();
    visible.clear();
    for(auto it = listings.cbegin(); it != listings.cend(); ++it) {
        if(show(it.value())) visible.append(it.key());
    }
    endResetModel();
}

void SellerProfile::onLoaded(quint64 token, const QString& key, const QByteArray& value, bool lost) {
    const auto it = pending.find(token);
    if(it == pending.end() || it->key != key) return;
    const Request item = it.value();
    pending.erase(it);
    if(lost || value.isEmpty()) return;

    if(item.kind == Kind::Listing) {
        QVariantMap listing;
        if(!parseListing(key, value, listing) || listing.value("seller_id").toString() != sellerId) return;
        listings.insert(item.position, listing);
        if(!show(listing)) return;
        const int row = std::lower_bound(visible.cbegin(), visible.cend(), item.position) - visible.cbegin();
        beginInsertRows(QModelIndex(), row, row);
        visible.insert(row, item.position);
        endInsertRows();
        return;
    }

    const auto object = QJsonDocument::fromJson(value).object();
    if(!object["signature"].isString()) return;
    if(item.kind == Kind::Account) {
        if(object["metadata"].toString() != "user" || object["monero_address"].toString() != sellerId ||
           object["public_key"].toString().isEmpty() || !object["created_at"].isString()) return;
        account = {
            {"key", key}, {"monero_address", sellerId}, {"user_id", sellerId},
            {"public_key", object["public_key"].toString()}, {"signature", object["signature"].toString()},
            {"created_at", object["created_at"].toString()}
        };
        if(object["display_name"].isString()) account.insert("display_name", object["display_name"].toString());
        const auto avatar = object["avatar"].toObject();
        if(avatar["name"].isString()) account.insert("avatar", avatar.toVariantMap());
        emit userChanged();
        return;
    }

    if(object["metadata"].toString() != "seller_rating" || object["seller_id"].toString() != sellerId ||
       !object["rater_id"].isString() || !object["comments"].isString()) return;
    const int score = object["score"].toInt(-1);
    if(score != 0 && score != 1) return;
    feedback.insert(item.position, QVariantMap{
        {"key", key}, {"rater_id", object["rater_id"].toString()}, {"comments", object["comments"].toString()},
        {"signature", object["signature"].toString()}, {"score", score}
    });
    if(!feedbackTimer.isActive()) feedbackTimer.start();
}

}
