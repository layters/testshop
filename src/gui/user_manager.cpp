#include "user_manager.hpp"

#include <QCoreApplication>
#include <QDateTime>
#include <QJsonDocument>
#include <QJsonObject>
#include <QScopedValueRollback>

#include "currency_rate_provider.hpp"

#include <ctime> // std::time

#include "../core/market/cart.hpp"
#include "../core/market/category.hpp"
#include "../core/market/escrow_session_adapter.hpp"
#include "../core/market/escrow_text.hpp"
#include "../core/database/database.hpp"
#include "../core/market/order_seal.hpp"
#include "../core/wallet/monero/signature.hpp"
#include "../core/wallet/wallet.hpp"
#include "../neroshop_config.hpp"
#include "../core/protocol/transport/client.hpp"
#include "../core/tools/logger.hpp"
#include "enum_wrapper.hpp"
#include "../core/protocol/rpc/protobuf.hpp"

neroshop::UserManager::UserManager(QObject *parent) : QObject(parent)
{
    // Should user not be initialized until they are logged in or?
    ////user = std::make_unique<neroshop::Seller>();
    connect(this, &UserManager::userLogged, this, [this] { startEscrow(); });
    if(QCoreApplication * app = QCoreApplication::instance()) {
        connect(app, &QCoreApplication::aboutToQuit, this, [this] { stopEscrow(); });
    }
}

neroshop::UserManager::~UserManager() {
    stopEscrow();
#ifdef NEROSHOP_DEBUG
    std::cout << "user manager deleted\n";
#endif
}
//----------------------------------------------------------------
QString neroshop::UserManager::listProduct(
    const QString& name, 
    const QString& description,
    double weight,
    const QList<QVariantMap>& variants, 
    const QString& productCode, 
    int categoryId, 
    const QList<int>& subcategoryIds, 
    const QStringList& tags, 
    const QList<QVariantMap>& images,

    int quantity, 
    double price, 
    const QString& currency, 
    const QString& condition, 
    const QString& location, 
    int quantityPerOrder, 
    /*int paymentMethod,*/ 
    const QList<int>& paymentCoins, 
    const QList<int>& paymentOptions, 
    const QList<int>& deliveryOptions,
    const QList<int>& shippingOptions,
    const QList<QVariantMap>& shippingCosts,
    const QList<QVariantMap>& customRates
) {
    if (!_user)
        throw std::runtime_error("neroshop::User is not initialized");
    auto seller = dynamic_cast<neroshop::Seller *>(_user.get());
    
    std::vector<ProductVariant> variantsList;
    for (const QVariantMap& variantMap : variants) {
        ProductVariant variant;
        ProductVariantInfo info;
        
        for (auto it = variantMap.begin(); it != variantMap.end(); ++it) {
            std::string key = it.key().toStdString();
            
            if (key == "options" && it.value().canConvert<QVariantMap>()) {
                QVariantMap optionsMap = it.value().toMap();
                for (auto optIt = optionsMap.begin(); optIt != optionsMap.end(); ++optIt) {
                    variant.options[optIt.key().toStdString()] = optIt.value().toString().toStdString();
                }
            }
            else if (key == "condition") {
                info.condition = it.value().toString().toStdString();
            }
            else if (key == "weight") {
                bool ok = false;
                double w = it.value().toDouble(&ok); // .toInt(&ok) or .toDouble(&ok) attempts the conversion and sets ok to true or false based on success
                if (ok) info.weight = w;
            } 
            else if (key == "price") {
                bool ok = false;
                double p = it.value().toDouble(&ok);
                if (ok) info.price = p;
            }
            else if (key == "quantity") {
                bool ok = false;
                int q = it.value().toInt(&ok);
                if (ok) info.quantity = q;
            }
            else if (key == "product_code") {
                info.product_code = it.value().toString().toStdString();
            }
            else if (key == "images") {
                // TODO:
            }
            else if (key == "image_index") {
                bool ok = false;
                int idx = it.value().toInt(&ok);
                if (ok) info.image_index = idx;
            }
            else {
                // Assume it's an option key with a string value (works with non-nested flat options e.g. {"option": "Color", "value": "Red"})
                QString optionValue = it.value().toString();
                if (!optionValue.isEmpty()) {
                    variant.options[key] = optionValue.toStdString();
                }
            }
        }
        variant.info = std::move(info);
        variantsList.push_back(std::move(variant));
    }
    
    std::set<int> subcategoryIdsSet;
    for(const int& subcategoryId : subcategoryIds) {
        subcategoryIdsSet.insert(subcategoryId);
    }
    
    std::set<std::string> tagsSet;
    for (const QString& tag : tags) {
        tagsSet.insert(tag.toStdString());
    }
    
    std::vector<Image> imagesVector;
    for (const QVariantMap& imageMap : images) {
        Image image;
        std::vector<std::string> pieces;
        std::vector<unsigned char> data;
        
        if(imageMap.contains("name")) image.name = imageMap.value("name").toString().toStdString();
        if(imageMap.contains("size")) image.size = imageMap.value("size").toInt();
        if(imageMap.contains("id")) image.id = imageMap.value("id").toInt();
        if(imageMap.contains("source")) image.source = imageMap.value("source").toString().toStdString();
        if(imageMap.contains("pieces") && imageMap.value("pieces").canConvert<QStringList>()) {
            QStringList piecesList = imageMap.value("pieces").toStringList();
            for(const QString& pieceHashStr : piecesList) {
                pieces.push_back(pieceHashStr.toStdString());
            }
            image.pieces = pieces;
        }
        if(imageMap.contains("piece_size")) image.piece_size = imageMap.value("piece_size").toInt();
        if(imageMap.contains("data") && imageMap.value("data").canConvert<QByteArray>()) {
            QByteArray imageData = imageMap.value("data").toByteArray();
            data.reserve(imageData.size());  // Reserve space to avoid reallocations
            for (int i = 0; i < imageData.size(); ++i) {
                data.push_back(static_cast<unsigned char>(imageData.at(i)));
            }
            image.data = data;
        }
        if(imageMap.contains("width")) image.width = imageMap.value("width").toInt();
        if(imageMap.contains("height")) image.height = imageMap.value("height").toInt();
        
        imagesVector.push_back(image);
    }
    
    std::set<PaymentCoin> paymentCoinsSet;
    for(const int& paymentCoin : paymentCoins) {
        paymentCoinsSet.insert(static_cast<PaymentCoin>(paymentCoin));
    }
    
    std::set<PaymentOption> paymentOptionsSet;
    for(const int& paymentOption : paymentOptions) {
        paymentOptionsSet.insert(static_cast<PaymentOption>(paymentOption));
    }
    
    std::set<DeliveryOption> deliveryOptionsSet;
    for(const int& deliveryOption : deliveryOptions) {
        deliveryOptionsSet.insert(static_cast<DeliveryOption>(deliveryOption));
    }
    
    std::set<ShippingOption> shippingOptionsSet;
    for(const int& shippingOption : shippingOptions) {
        shippingOptionsSet.insert(static_cast<ShippingOption>(shippingOption));
    }
    
    std::map<ShippingOption, double> shippingCostsMap;
    for (const QVariantMap& shippingCost : shippingCosts) {
        if(shippingCost.contains("shipping_option") && shippingCost.contains("cost")) {
            QVariant shipping_option = shippingCost.value("shipping_option");
            QVariant cost = shippingCost.value("cost");
            if(shipping_option.canConvert<int>() && cost.canConvert<double>()) {
                shippingCostsMap.insert({
                    static_cast<ShippingOption>(shipping_option.toInt()),
                    cost.toDouble()
                });
            }
        }
    }
    
    std::map<PaymentCoin, double> customRatesMap;
    for (const QVariantMap& customRate : customRates) {
        if(customRate.contains("payment_coin") && customRate.contains("rate")) {
            QVariant payment_coin = customRate.value("payment_coin");
            QVariant rate = customRate.value("rate");
            if(payment_coin.canConvert<int>() && rate.canConvert<double>()) {
                customRatesMap.insert({
                    static_cast<PaymentCoin>(payment_coin.toInt()),
                    rate.toDouble()
                });
            }
        }
    }
    
    auto listing_key = seller->list_item(
        name.toStdString(), 
        description.toStdString(),
        weight,
        variantsList, 
        productCode.toStdString(),
        categoryId, 
        subcategoryIdsSet,
        tagsSet,
        imagesVector,
        
        quantity, 
        price, 
        currency.toStdString(), 
        condition.toStdString(), 
        location.toStdString(), 
        quantityPerOrder, 
        /*static_cast<PaymentMethod>(paymentMethod),*/ 
        paymentCoinsSet, 
        paymentOptionsSet, 
        deliveryOptionsSet, 
        shippingOptionsSet,
        shippingCostsMap,
        customRatesMap
    );
    emit productsCountChanged();
    emit inventoryChanged();
    
    return QString::fromStdString(listing_key);
}
//----------------------------------------------------------------
void neroshop::UserManager::delistProduct(const QString& listing_key) {
    if (!_user) throw std::runtime_error("neroshop::User is not initialized");
    auto seller = dynamic_cast<neroshop::Seller *>(_user.get());
    seller->delist_item(listing_key.toStdString());
    emit productsCountChanged();
    emit inventoryChanged();
}
//----------------------------------------------------------------
void neroshop::UserManager::delistProducts(const QStringList& listing_keys) {
    if (!_user) throw std::runtime_error("neroshop::User is not initialized");
    auto seller = dynamic_cast<neroshop::Seller *>(_user.get());
    for(const auto& listing_key : listing_keys) {
        seller->delist_item(listing_key.toStdString());//std::cout << listing_key.toStdString() << " has been delisted\n";// <- may be "undefined"
    }
    emit productsCountChanged(); // Only emit the signal once we're done delisting all the products
    emit inventoryChanged();
}
//----------------------------------------------------------------
//----------------------------------------------------------------
int neroshop::UserManager::addToCart(const QString& listing_key, int quantity) {
    if (!_user) throw std::runtime_error("neroshop::User is not initialized");
    int error = _user->add_to_cart(listing_key.toStdString(), quantity);
    emit cartQuantityChanged();
    return error;
}
//----------------------------------------------------------------
bool neroshop::UserManager::removeFromCart(const QString& listing_key, int quantity) {
    try {
        if (!_user || !_user->remove_from_cart(listing_key.toStdString(), quantity)) return false;
    } catch (const std::exception& error) {
        log_error("Could not update cart: {}", error.what());
        return false;
    }
    emit cartQuantityChanged();
    return true;
}
//----------------------------------------------------------------
//----------------------------------------------------------------
QVariantList neroshop::UserManager::getOrders() const {
    if (!_user) throw std::runtime_error("neroshop::User is not initialized");
    const std::string user_id = _user->get_id();
    QVariantList orders;
    const auto verify = [&](const std::string& message, const std::string& address, const std::string& signature) {
        return verifySpendKey(message, address, signature);
    };
    const auto add = [&](const std::string& value, const QString& role) {
        const nlohmann::json order = nlohmann::json::parse(value, nullptr, false);
        if(!order.is_object() || order.value("metadata", "") != "order" || !order.contains("items") || !order["items"].is_array() || order["items"].empty()) return;
        try {
            const std::string seller_id = order["items"][0].at("seller_id").get<std::string>();
            const std::string customer_id = order.at("customer_id").get<std::string>();
            if((role == "seller" ? seller_id : customer_id) != user_id) return;
            const order_seal::Status signature = order_seal::check(order, verify);
            if(signature == order_seal::Status::Invalid || !order_seal::has_usual_labels(order)) return; // altered or forged
            QVariantMap object;
            object.insert("id", QString::fromStdString(order.at("id").get<std::string>()));
            object.insert("role", role);
            // The buyer wrote the status. It never changes afterwards, so to the seller an order that says "Paid" is just new
            object.insert("status", role == "seller" ? QString("New") : QString::fromStdString(order.at("status").get<std::string>()));
            object.insert("created_at", QString::fromStdString(order.at("created_at").get<std::string>()));
            const QString total = signature == order_seal::Status::Signed
                ? QString::fromStdString(order_seal::format_piconero(order.at("total_piconero").get<uint64_t>()))
                : QString::number(order.at("total").get<double>(), 'f', 12); // unsigned legacy order
            object.insert("total", total);
            object.insert("signed", signature == order_seal::Status::Signed);
            if(role == "seller") {
                const auto notes = order_seal::open_notes(order, _user->get_private_key());
                object.insert("shipping_address", notes ? QString::fromStdString(*notes) : QString());
            }
            const std::string payment_option = order.at("payment_option").get<std::string>();
            object.insert("payment_option", QString::fromStdString(payment_option));
            if(payment_option == "Finalize" && signature == order_seal::Status::Signed) {
                // Direct payment. The seller's id is their Monero address, createOrder() checked that they signed
                // the listing with it, and the buyer's signature protects it since
                object.insert("pay_amount", total);
                if(role == "buyer") object.insert("pay_address", QString::fromStdString(seller_id));
            }
            object.insert("seller_id", QString::fromStdString(seller_id));
            object.insert("customer_id", QString::fromStdString(customer_id));
            orders.append(object);
        } catch(const std::exception&) {} // malformed order from the network
    };

    // Purchases are kept locally
    db::Sqlite3 * client_database = neroshop::get_client_database();
    sqlite3_stmt * stmt = nullptr;
    if(client_database->table_exists("my_order") &&
        sqlite3_prepare_v2(client_database->get_handle(), "SELECT value FROM my_order WHERE user_id = ?1;", -1, &stmt, nullptr) == SQLITE_OK) {
        sqlite3_bind_text(stmt, 1, user_id.c_str(), user_id.length(), SQLITE_STATIC);
        while(sqlite3_step(stmt) == SQLITE_ROW) add(reinterpret_cast<const char *>(sqlite3_column_text(stmt, 0)), "buyer");
    }
    sqlite3_finalize(stmt);
    stmt = nullptr;

    // Sales are found through the DHT mapping from seller id to order keys
    db::Sqlite3 * database = neroshop::get_database();
    if(!database) throw std::runtime_error("database is NULL");
    if(sqlite3_prepare_v2(database->get_handle(), "SELECT DISTINCT key FROM mappings WHERE search_term = ?1 AND content = 'order';", -1, &stmt, nullptr) != SQLITE_OK) {
        return orders;
    }
    sqlite3_bind_text(stmt, 1, user_id.c_str(), user_id.length(), SQLITE_STATIC);
    std::vector<std::string> keys;
    while(sqlite3_step(stmt) == SQLITE_ROW) keys.emplace_back(reinterpret_cast<const char *>(sqlite3_column_text(stmt, 0)));
    sqlite3_finalize(stmt);
    Client * client = Client::get_main_client();
    const auto get = [client](const std::string& key) -> std::string {
        if (const std::string late = client->take_late_value(key); !late.empty()) return late; // orders never change
        std::vector<uint8_t> response;
        client->get(key, response);
        #if defined(NEROSHOP_USE_PROTOBUF)
        neroshop::DhtMessage resp_msg;
        if (response.empty() || !resp_msg.ParseFromArray(response.data(), static_cast<int>(response.size())) || resp_msg.has_error()) return "";
        const auto& data_map = resp_msg.response().response().data();
        const auto it = data_map.find("value");
        if (it != data_map.end()) return it->second;
        #endif
        return "";
    };
    // This runs on the GUI thread. What does not fit into the time is there after the next refresh
    for(const auto& [key, value] : order_inbox.collect(keys, get, std::chrono::seconds(2))) add(value, "seller");
    return orders;
}
//----------------------------------------------------------------
void neroshop::UserManager::startEscrow() {
    stopEscrow(); // another account may have logged in
    if (!_user) return;
    try {
        // Switched off or with a broken settings file, escrows that exist still have to be finished
        const std::string path = neroshop::get_default_database_path() + "/escrow.db"; // its own file and connection
        const bool enabled = experimental_escrow_enabled();
        if (!enabled && !has_stored_escrows(path, _user->get_id())) return;
        auto identity = std::make_shared<UserEscrowIdentity>(*_user);
        const EscrowArbiter arbiter = configured_escrow_arbiter();
        const monero::monero_wallet_full * wallet = _user->get_wallet()->get_monero_wallet();
        if(!wallet) throw std::runtime_error("no wallet is open");
        const EscrowSessionFactory sessions = default_escrow_session_factory(*wallet, neroshop::get_default_config_path() + "/escrow");
        const auto build = [identity, arbiter, path, sessions, enabled]() -> std::shared_ptr<EscrowController> {
            struct State {
                std::shared_ptr<UserEscrowIdentity> identity;
                DhtEscrowTransport transport;
                sqlite3 * database = nullptr;
                std::unique_ptr<EscrowController> controller;
                ~State() { controller.reset(); sqlite3_close(database); }
            };
            auto state = std::make_shared<State>();
            state->identity = identity;
            state->transport.set_order_verifier([identity](const std::string& message, const std::string& address, const std::string& signature) {
                return identity->verify(message, address, signature);
            });
            state->database = open_escrow_database(path);
            state->controller = std::make_unique<EscrowController>(state->database, *state->identity, state->transport,
                sessions, enabled, arbiter);
            return std::shared_ptr<EscrowController>(state, state->controller.get());
        };
        escrow_worker = std::make_unique<EscrowWorker>(build, [this] {
            QMetaObject::invokeMethod(this, [this] { emit escrowsChanged(); }, Qt::QueuedConnection);
        });
    } catch (const std::exception& e) {
        log_error("escrow: {}", e.what());
    }
}
//----------------------------------------------------------------
void neroshop::UserManager::stopEscrow() {
    escrow_worker.reset();
}
//----------------------------------------------------------------
bool neroshop::UserManager::isEscrowEnabled() const {
    return _user && experimental_escrow_enabled();
}
//----------------------------------------------------------------
bool neroshop::UserManager::isEscrowActive() const {
    return static_cast<bool>(escrow_worker);
}
//----------------------------------------------------------------
QVariantList neroshop::UserManager::getEscrows() const {
    QVariantList list;
    if (!escrow_worker) return list;
    const EscrowSnapshot snapshot = escrow_worker->snapshot();
    for (const auto& record : snapshot.records) {
        const auto error = snapshot.errors.find(record.ref);
        QVariantMap object;
        object.insert("order_id", QString::fromStdString(record.ref)); // what the escrow functions take, names the buyer too
        QString title = QString::fromStdString(record.terms.order_id); // for people, the reference is too long
        if (record.role != EscrowRole::Buyer) title += "  |  buyer " + QString::fromStdString(record.terms.buyer_id.substr(0, 8));
        object.insert("title", title);
        object.insert("role", record.role == EscrowRole::Buyer ? "buyer" : (record.role == EscrowRole::Seller ? "seller" : "arbiter"));
        object.insert("mode", record.terms.mode == EscrowMode::TwoOfTwo ? "2-of-2" : "2-of-3");
        object.insert("amount", QString::fromStdString(order_seal::format_piconero(record.terms.amount)));
        object.insert("arbiter_id", QString::fromStdString(record.terms.arbiter_id));
        object.insert("arbiter_fee", QString::fromStdString(order_seal::format_piconero(record.terms.arbiter_fee)));
        object.insert("arbiter_fee_always", record.arbiter_fee_always);
        // For an order that was paid in full, before the network fee
        const auto receives = [&](EscrowPath path, EscrowRole winner) {
            return QString::fromStdString(order_seal::format_piconero(escrow_payouts(record.terms, path, winner, record.terms.amount, record.arbiter_fee_always)[0].amount));
        };
        object.insert("release_amount", receives(EscrowPath::Release, EscrowRole::Seller));
        object.insert("refund_amount", receives(EscrowPath::Refund, EscrowRole::Buyer));
        object.insert("ruling_amount", receives(EscrowPath::Ruling, EscrowRole::Buyer)); // the same for the seller
        object.insert("stage", QString::fromStdString(record.stage));
        object.insert("state", QString::fromStdString(record.status.state));
        object.insert("address", QString::fromStdString(record.status.address));
        object.insert("alarm", QString::fromStdString(escrow_text::explain(record.status.alarm)));
        object.insert("error", QString::fromStdString(escrow_text::explain(error != snapshot.errors.end() ? error->second : record.error)));
        object.insert("notice", QString::fromStdString(escrow_text::explain_notice(record.status.notice)));
        object.insert("needs_confirmation", record.status.needs_confirmation);
        object.insert("phase", QString::fromStdString(record.status.phase));
        object.insert("hint", QString::fromStdString(record.status.hint));
        QVariantList actions;
        for(const auto& action : record.status.actions) actions.append(QString::fromStdString(action));
        object.insert("actions", actions);
        object.insert("finished", record.finished);
        object.insert("pending", snapshot.pending.count(record.ref) > 0);
        list.append(object);
    }
    return list;
}
//----------------------------------------------------------------
bool neroshop::UserManager::isEscrowPending(const QString& order_id) const {
    return escrow_worker && escrow_worker->snapshot().pending.count(order_id.toStdString()) > 0;
}
//----------------------------------------------------------------
QString neroshop::UserManager::escrowError(const QString& order_id) const {
    if (!escrow_worker) return "";
    const EscrowSnapshot snapshot = escrow_worker->snapshot();
    const auto it = snapshot.errors.find(order_id.toStdString());
    return it != snapshot.errors.end() ? QString::fromStdString(escrow_text::explain(it->second)) : QString();
}
//----------------------------------------------------------------
QString neroshop::UserManager::submitEscrow(const QString& order_id, EscrowWorker::Action action) {
    if (!escrow_worker) return "Escrow is turned off, so nothing was sent.";
    return escrow_worker->submit(order_id.toStdString(), std::move(action)) ? "" : "Still working on your last action. Wait a moment.";
}
//----------------------------------------------------------------
QString neroshop::UserManager::escrowOpen(const QString& order_id) {
    if (!_user) return "You are not logged in. Log in and try again.";
    // Purchases are stored locally, so this does not touch the network
    nlohmann::json order;
    sqlite3_stmt * stmt = nullptr;
    const std::string user_id = _user->get_id();
    db::Sqlite3 * database = neroshop::get_client_database();
    if(database->table_exists("my_order") &&
        sqlite3_prepare_v2(database->get_handle(), "SELECT value FROM my_order WHERE user_id = ?1;", -1, &stmt, nullptr) == SQLITE_OK) {
        sqlite3_bind_text(stmt, 1, user_id.c_str(), user_id.length(), SQLITE_STATIC);
        while(sqlite3_step(stmt) == SQLITE_ROW) {
            auto value = nlohmann::json::parse(reinterpret_cast<const char *>(sqlite3_column_text(stmt, 0)), nullptr, false);
            if(value.is_object() && value.value("id", "") == order_id.toStdString()) order = value;
        }
    }
    sqlite3_finalize(stmt);
    if (order.is_null()) return "This order was not found on this computer, so escrow was not opened.";
    try {
        const std::string option = order.at("payment_option").get<std::string>();
        if (option != "Escrow" && option != "Multisig") return "This order does not use escrow.";
        if (!order.contains("signature")) return "This order is too old for escrow. Do not pay through it, place a new order.";
        const uint64_t amount = order.at("total_piconero").get<uint64_t>();
        if (amount == 0) return "This order has no total, so escrow was not opened. Place a new order.";
        const std::string seller_id = order.at("items").at(0).at("seller_id").get<std::string>();
        const EscrowMode mode = option == "Escrow" ? EscrowMode::TwoOfThree : EscrowMode::TwoOfTwo;
        const EscrowArbiter arbiter = configured_escrow_arbiter();
        const std::string id = order_id.toStdString();
        const int64_t created_at = std::time(nullptr);
        return submitEscrow(order_id, [=](EscrowController& c) {
            return c.offer(id, amount, mode, seller_id, arbiter, created_at);
        });
    } catch (const std::exception&) {
        return "The saved order is damaged, so escrow was not opened. Place a new order.";
    }
}
//----------------------------------------------------------------
QString neroshop::UserManager::escrowAccept(const QString& order_id) {
    return submitEscrow(order_id, [id = order_id.toStdString()](EscrowController& c) { return c.accept(id); });
}
//----------------------------------------------------------------
QString neroshop::UserManager::escrowDecline(const QString& order_id) {
    return submitEscrow(order_id, [id = order_id.toStdString()](EscrowController& c) { return c.decline(id); });
}
//----------------------------------------------------------------
QString neroshop::UserManager::escrowApproveRelease(const QString& order_id) {
    return submitEscrow(order_id, [id = order_id.toStdString()](EscrowController& c) { return c.approve_release(id); });
}
//----------------------------------------------------------------
QString neroshop::UserManager::escrowRequestRefund(const QString& order_id) {
    return submitEscrow(order_id, [id = order_id.toStdString()](EscrowController& c) { return c.request_refund(id); });
}
//----------------------------------------------------------------
QString neroshop::UserManager::escrowOpenDispute(const QString& order_id) {
    return submitEscrow(order_id, [id = order_id.toStdString()](EscrowController& c) { return c.open_dispute(id); });
}
//----------------------------------------------------------------
QString neroshop::UserManager::escrowConfirmRuling(const QString& order_id) {
    return submitEscrow(order_id, [id = order_id.toStdString()](EscrowController& c) { return c.confirm_ruling(id); });
}
//----------------------------------------------------------------
QString neroshop::UserManager::escrowCancelAttempt(const QString& order_id) {
    return submitEscrow(order_id, [id = order_id.toStdString()](EscrowController& c) { return c.cancel_attempt(id); });
}
//----------------------------------------------------------------
QString neroshop::UserManager::escrowBackup(const QString& order_id) {
    return submitEscrow(order_id, [this, order_id](EscrowController& c) {
        std::string seed;
        const std::string error = c.backup_seed(order_id.toStdString(), seed);
        if(error.empty()) QMetaObject::invokeMethod(this, [this, order_id, text = QString::fromStdString(seed)] { emit escrowBackupReady(order_id, text); }, Qt::QueuedConnection);
        return error;
    });
}
//----------------------------------------------------------------
QString neroshop::UserManager::escrowRuleDispute(const QString& order_id, bool buyer_wins) {
    const EscrowRole winner = buyer_wins ? EscrowRole::Buyer : EscrowRole::Seller;
    return submitEscrow(order_id, [id = order_id.toStdString(), winner](EscrowController& c) { return c.rule_dispute(id, winner); });
}
//----------------------------------------------------------------
bool neroshop::UserManager::verifySpendKey(const std::string& message, const std::string& address, const std::string& signature) const {
    return is_signed_by(*_user->get_wallet()->get_monero_wallet(), monero_utils::is_valid_address, message, address, signature);
}
//----------------------------------------------------------------
neroshop::PaymentChoice neroshop::UserManager::paymentChoice(bool check_options) const {
    if (!_user) throw std::runtime_error("neroshop::User is not initialized");
    const EscrowArbiter arbiter = configured_escrow_arbiter();
    return Order::get_payment_choice(*_user->get_cart(), [this](const std::string& message, const std::string& address, const std::string& signature) {
        return verifySpendKey(message, address, signature);
    }, !arbiter.id.empty() && !arbiter.fee_address.empty(), check_options);
}
//----------------------------------------------------------------
namespace {

QVariantMap checkoutProblem(const QString& code, const QString& problem) {
    return {{"code", code}, {"refused", QVariantMap{}}, {"problem", problem}};
}

QVariantMap checkoutReadiness(const neroshop::User* user) {
    if(!user || !user->get_wallet() || !user->get_wallet()->is_opened())
        return checkoutProblem("wallet", "Open your wallet to place an order.");
    if(!user->get_wallet()->is_connected_to_daemon())
        return checkoutProblem("node", "Connect your wallet to a node first.");
    if(!user->get_wallet()->is_synced())
        return checkoutProblem("sync", "Wait for your wallet to finish syncing.");
    if(!user->is_online())
        return checkoutProblem("network", "The connection to neroshop was lost. Reconnect and try again.");
    return {};
}

QVariantMap paymentDetails(const neroshop::PaymentChoice& choice) {
    QVariantMap refused;
    for(const auto& [option, reason] : choice.refused)
        refused.insert(QString::fromStdString(neroshop::get_payment_option_as_string(option)), QString::fromStdString(reason));
    return {{"code", choice.problem.empty() ? "ok" : choice.missing_listing ? "unknown" : "payment"}, {"refused", refused},
            {"problem", QString::fromStdString(choice.problem)}};
}

} // namespace
//----------------------------------------------------------------
QVariantMap neroshop::UserManager::getPaymentChoice() const try {
    const auto problem = checkoutReadiness(_user.get());
    if(!problem.isEmpty()) return problem;
    const auto choice = paymentChoice();
    if(!choice.problem.empty() && !_user->is_online()) return checkoutReadiness(_user.get());
    return paymentDetails(choice);
} catch(...) {
    return checkoutProblem("unknown", "We couldn't check the payment options. Try again later.");
}
//----------------------------------------------------------------
QVariantMap neroshop::UserManager::checkout(const QString& shipping_address, int payment_option, const QVariantList& reviewed) try {
    const QVariantMap unknown{{"code", "unknown"}};
    if(placing_order) return unknown;
    // The sealed note allows two RSA-OAEP blocks, including all JSON punctuation.
    constexpr int max_bytes = 2 * (NEROSHOP_RSA_DEFAULT_BITS / 8 - 42);
    const auto note = shipping_address.toUtf8();
    if(note.size() > max_bytes) return {{"code", "address"}};
    const auto fields = QJsonDocument::fromJson(note).object();
    for(const auto* field : {"name", "address", "city", "zip_code", "country"}) {
        if(fields.value(field).toString().trimmed().isEmpty()) return {{"code", "address"}};
    }
    QScopedValueRollback<bool> guard(placing_order, true);
    const auto problem = checkoutReadiness(_user.get());
    if(!problem.isEmpty()) return problem;
    const auto* cart = _user->get_cart();
    if(!cart || cart->is_empty() || cart->get_owner_id() != _user->get_id()) return unknown;

    std::map<std::string, CheckoutItem> seen;
    for(const auto& row : reviewed) {
        const auto item = row.toMap();
        const auto key = item.value("key").toString().toStdString();
        if(key.empty() || !seen.emplace(key, CheckoutItem{key, item.value("seller_id").toString().toStdString(),
                item.value("currency").toString().toStdString(), item.value("quantity").toUInt(),
                item.value("stock").toInt(), item.value("price").toDouble(), item.value("rate").toDouble()}).second)
            return unknown;
    }

    Checkout attempt(experimental_escrow_enabled());
    const auto option = static_cast<PaymentOption>(payment_option);
    const auto choice = paymentChoice(attempt.escrow);
    if(!choice.problem.empty()) return _user->is_online() ? paymentDetails(choice) : checkoutReadiness(_user.get());
    if(!choice.allows(option) || (!attempt.escrow && option != PaymentOption::Escrow))
        return checkoutProblem("payment", "This payment method is no longer available. Choose another one.");

    const auto code = attempt.review(cart->get_items(), choice.listings, seen,
        [](const std::string& currency) {
            const QString code = QString::fromStdString(currency).toUpper();
            return code == "XMR" ? 1.0 : CurrencyExchangeRatesProvider::instance()->getPrice("XMR", code);
        },
        [](const nlohmann::json& listing) {
            const auto expiry = QDateTime::fromString(QString::fromStdString(listing.value("expiration_date", "")), Qt::ISODate);
            return expiry.isValid() && expiry <= QDateTime::currentDateTimeUtc();
        });
    if(code == "unavailable") return {{"code", "unavailable"}, {"key", QString::fromStdString(attempt.expired_key)}};
    if(code != "ok") {
        QVariantList changes;
        for(const auto& item : attempt.changes)
            changes.append(QVariantMap{{"key", QString::fromStdString(item.key)}, {"quantity", item.stock},
                {"currency", QString::fromStdString(item.currency)}, {"price", item.price}, {"rate", item.rate}});
        return {{"code", QString::fromStdString(code)}, {"changes", changes}};
    }

    _user->create_order(note.toStdString(), option, choice.listings, &attempt);
    QVariantList sellers;
    for(const auto& [seller, result] : attempt.sellers)
        sellers.append(QVariantMap{{"seller_id", QString::fromStdString(seller)}, {"code", QString::fromStdString(result)}});
    emit cartQuantityChanged();
    return {{"code", QString::fromStdString(attempt.result())}, {"sellers", sellers}};
} catch(...) {
    // Do not pass exception text (which can include user input) to QML or the log.
    return {{"code", "unknown"}};
}
//----------------------------------------------------------------
Q_INVOKABLE QString neroshop::UserManager::createOrder(const QString& shipping_address, int payment_option) try {
    if(placing_order) return "An order is already in progress.";
    QScopedValueRollback<bool> guard(placing_order, true);
    if(!_user || !_user->get_wallet() || !_user->get_wallet()->is_opened()) return "Open your wallet first.";
    if (_user->get_cart()->is_empty()) return "Your cart is empty.";
    const auto option = static_cast<PaymentOption>(payment_option);
    PaymentChoice choice;
    if (experimental_escrow_enabled()) { // again, the page may be old
        choice = paymentChoice();
        if (!choice.problem.empty()) return QString::fromStdString(choice.problem);
        if (!choice.allows(option)) return "A seller in your cart does not accept this payment option. Choose another one.";
    }
    _user->create_order(shipping_address.toStdString(), option, choice.listings);
    emit cartQuantityChanged();
    return _user->get_cart()->is_empty() ? "" : "The order could not be placed completely. Look at your orders before you try again.";
} catch(...) {
    return "Check Orders before trying again.";
}
//----------------------------------------------------------------
//----------------------------------------------------------------
void neroshop::UserManager::rateItem(const QString& product_id, int stars, const QString& comments)
{
    if (!_user) throw std::runtime_error("neroshop::User is not initialized");
    _user->rate_item(product_id.toStdString(), stars, comments.toStdString());
}
//----------------------------------------------------------------
void neroshop::UserManager::rateSeller(const QString& seller_id, int score, const QString& comments)
{
    if (!_user) throw std::runtime_error("neroshop::User is not initialized");
    _user->rate_seller(seller_id.toStdString(), score, comments.toStdString());
}
//----------------------------------------------------------------
//----------------------------------------------------------------
void neroshop::UserManager::addToFavorites(const QString& listing_key) {
    if (!_user) throw std::runtime_error("neroshop::User is not initialized");
    _user->add_to_favorites(listing_key.toStdString());
}
//----------------------------------------------------------------
void neroshop::UserManager::removeFromFavorites(const QString& listing_key) {
    if (!_user) throw std::runtime_error("neroshop::User is not initialized");
    _user->remove_from_favorites(listing_key.toStdString());
}
//----------------------------------------------------------------
bool neroshop::UserManager::hasFavorited(const QString& listing_key) {
    if (!_user) throw std::runtime_error("neroshop::User is not initialized");
    return _user->has_favorited(listing_key.toStdString());
}
//----------------------------------------------------------------
//----------------------------------------------------------------
void neroshop::UserManager::uploadAvatar(const QString& filename) {
    if (!_user)
        throw std::runtime_error("neroshop::User is not initialized");
    _user->upload_avatar(filename.toStdString());
}
//----------------------------------------------------------------
void neroshop::UserManager::sendMessage(const QString& recipient_id, const QString& content, 
    const QString& public_key) {
    if (!_user) throw std::runtime_error("neroshop::User is not initialized");
    _user->send_message(recipient_id.toStdString(), content.toStdString(), public_key.toStdString());
}
//----------------------------------------------------------------
QVariantMap neroshop::UserManager::decryptMessage(const QString& content_encoded, const QString& sender_encoded) {
    if (!_user) throw std::runtime_error("neroshop::User is not initialized");
    std::pair<std::string, std::string> message_decrypted = _user->decrypt_message(content_encoded.toStdString(), sender_encoded.toStdString());
    
    QVariantMap message;
    message["content"] = QString::fromStdString(message_decrypted.first);
    message["sender_id"] = QString::fromStdString(message_decrypted.second);
    return message;
}
//----------------------------------------------------------------
//----------------------------------------------------------------
void neroshop::UserManager::setStockQuantity(const QString& listing_key, int quantity) {
    if (!_user) throw std::runtime_error("neroshop::User is not initialized");
    auto seller = dynamic_cast<neroshop::Seller *>(_user.get());
    seller->set_stock_quantity(listing_key.toStdString(), quantity);
    emit productsCountChanged();
    emit inventoryChanged();
}
//----------------------------------------------------------------
//----------------------------------------------------------------    
neroshop::User * neroshop::UserManager::getUser() const {
    return _user.get();
}
//----------------------------------------------------------------
neroshop::Seller * neroshop::UserManager::getSeller() const {
    return static_cast<neroshop::Seller *>(_user.get());
}
//----------------------------------------------------------------
QString neroshop::UserManager::getId() const {
    if (!_user)
        throw std::runtime_error("neroshop::User is not initialized");
    return QString::fromStdString(_user->get_id());
}
//----------------------------------------------------------------
int neroshop::UserManager::getProductsCount() const {
    if (!_user)
        throw std::runtime_error("neroshop::User is not initialized");
    auto seller = dynamic_cast<neroshop::Seller *>(_user.get());
    return seller->get_products_count();
}
//----------------------------------------------------------------
int neroshop::UserManager::getReputation() const {
    if (!_user) throw std::runtime_error("neroshop::User is not initialized");
    auto seller = dynamic_cast<neroshop::Seller *>(_user.get());
    return seller->get_reputation();
}
//----------------------------------------------------------------
//----------------------------------------------------------------
QVariantList neroshop::UserManager::getCartItems() const {
    QVariantList rows;
    if (!_user || !_user->get_cart()) return rows;
    const auto* cart = _user->get_cart();
    for (const auto& item : cart->get_items()) {
        QVariantMap row;
        row.insert("key", QString::fromStdString(item.key));
        row.insert("name", QString::fromStdString(cart->get_listing_name(item.key)));
        row.insert("quantity", item.quantity);
        row.insert("seller_id", QString::fromStdString(item.seller_id));
        rows.append(row);
    }
    return rows;
}
//----------------------------------------------------------------
int neroshop::UserManager::getCartQuantity() const {
    if (!_user) throw std::runtime_error("neroshop::User is not initialized");
    return _user->get_cart()->get_quantity();//(_user->get_id());
}
//----------------------------------------------------------------
//----------------------------------------------------------------
// This code causes the images to not load for some reason unless the app is restarted. Edit: fixed
QVariantList neroshop::UserManager::getInventory(int sorting) const {
    if (!_user) throw std::runtime_error("neroshop::User is not initialized");
    
    Client * client = Client::get_main_client();
    
    neroshop::db::Sqlite3 * database = neroshop::get_database();
    if(!database) throw std::runtime_error("database is NULL");
    std::string command = "SELECT DISTINCT key FROM mappings WHERE search_term = ?1 AND content = 'listing'";
    sqlite3_stmt * stmt = nullptr;
    // Prepare (compile) statement
    if(sqlite3_prepare_v2(database->get_handle(), command.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
        neroshop::log_error("sqlite3_prepare_v2: " + std::string(sqlite3_errmsg(database->get_handle())));
        return {};
    }
    // Bind user_id to TEXT
    std::string user_id = _user->get_id();
    if(sqlite3_bind_text(stmt, 1, user_id.c_str(), user_id.length(), SQLITE_STATIC) != SQLITE_OK) {
        neroshop::log_error("sqlite3_bind_text (arg: 1): " + std::string(sqlite3_errmsg(database->get_handle())));
        sqlite3_finalize(stmt);
        return {};
    }    
    // Check whether the prepared statement returns no data (for example an UPDATE)
    if(sqlite3_column_count(stmt) == 0) {
        neroshop::log_error("No data found. Be sure to use an appropriate SELECT statement");
        return {};
    }
    
    QVariantList inventory_array;
    // Get all table values row by row
    while(sqlite3_step(stmt) == SQLITE_ROW) {
        QVariantMap inventory_object; // Create an object for each row
        QVariantList product_images;
        QStringList product_categories;

        for(int i = 0; i < sqlite3_column_count(stmt); i++) {
            std::string column_value = (sqlite3_column_text(stmt, i) == nullptr) ? "NULL" : reinterpret_cast<const char *>(sqlite3_column_text(stmt, i));//std::cout << column_value  << " (" << i << ")" << std::endl;
            if(column_value == "NULL") continue; // Skip invalid columns
            QString key = QString::fromStdString(column_value);
            
            // Get the value of the corresponding key from the DHT
            std::vector<uint8_t> response;
            client->get(key.toStdString(), response);
            // Skip empty and invalid responses
            if(response.empty()) continue;
            #if defined(NEROSHOP_USE_PROTOBUF)
            neroshop::DhtMessage resp_msg;
            if (!resp_msg.ParseFromArray(response.data(), static_cast<int>(response.size()))) {
                continue; // Parsing error, skip to next iteration
            }
            if (resp_msg.has_error()) {
                log_trace("Received error (get): {}", resp_msg.error().DebugString());
                // Remove obsolete keys from our datastore
                std::vector<uint8_t> response2;
                client->remove(key.toStdString(), response2);
                neroshop::DhtMessage resp_msg2;
                if (resp_msg2.ParseFromArray(response2.data(), static_cast<int>(response2.size()))) {
                    if(resp_msg2.has_response()) log_info("Removed key {}", key.toStdString());//log_trace("Received response (remove): {}", resp_msg2.response().DebugString());
                }
                //emit productsCountChanged();
                //emit inventoryChanged();
                continue; // Key is lost or missing from DHT, skip to next iteration
            } else if(resp_msg.has_response()) {
                log_trace("Received response (get): {}", resp_msg.response().DebugString());
            }
            
            const auto& payload = resp_msg.response().response();
            const auto& data_map = payload.data();
            if (data_map.find("value") != data_map.end()) {
                std::string value = data_map.at("value");
            #endif
                nlohmann::json value_obj = nlohmann::json::parse(value);
                assert(value_obj.is_object());//std::cout << value_obj.dump(4) << "\n";
                std::string metadata = value_obj["metadata"].get<std::string>();
                if (metadata != "listing") { std::cerr << "Invalid metadata. \"listing\" expected, got \"" << metadata << "\" instead\n"; continue; }
                inventory_object.insert("key", key);
                inventory_object.insert("listing_uuid", QString::fromStdString(value_obj["id"].get<std::string>()));
                inventory_object.insert("seller_id", QString::fromStdString(value_obj["seller_id"].get<std::string>()));
                inventory_object.insert("quantity", value_obj["quantity"].get<int>());
                inventory_object.insert("price", value_obj["price"].get<double>());
                inventory_object.insert("currency", QString::fromStdString(value_obj["currency"].get<std::string>()));
                inventory_object.insert("condition", QString::fromStdString(value_obj["condition"].get<std::string>()));
                if(value_obj.contains("location") && value_obj["location"].is_string()) {
                    inventory_object.insert("location", QString::fromStdString(value_obj["location"].get<std::string>()));
                }
                inventory_object.insert("date", QString::fromStdString(value_obj["date"].get<std::string>()));
                if(value_obj.contains("quantity_per_order") && value_obj["quantity_per_order"].is_number_integer()) {
                    inventory_object.insert("quantity_per_order", value_obj["quantity_per_order"].get<int>());
                }
                if(value_obj.contains("payment_coins") && value_obj["payment_coins"].is_array()) {
                    const auto& payment_coins_array = value_obj["payment_coins"];
                    QStringList paymentCoinsList;
                    for (const auto& payment_coin : payment_coins_array) {
                        if(payment_coin.is_string()) {
                            paymentCoinsList << QString::fromStdString(payment_coin);
                        }
                    }
                    inventory_object.insert("payment_coins", paymentCoinsList);
                }
                if(value_obj.contains("payment_options") && value_obj["payment_options"].is_array()) {
                    const auto& payment_options_array = value_obj["payment_options"];
                    QStringList paymentOptionsList;
                    for (const auto& payment_option : payment_options_array) {
                        if(payment_option.is_string()) {
                            paymentOptionsList << QString::fromStdString(payment_option);
                        }
                    }
                    inventory_object.insert("payment_options", paymentOptionsList);
                }
                if(value_obj.contains("delivery_options") && value_obj["delivery_options"].is_array()) {
                    const auto& delivery_options_array = value_obj["delivery_options"];
                    QStringList deliveryOptionsList;
                    for (const auto& delivery_option : delivery_options_array) {
                        if(delivery_option.is_string()) {
                            deliveryOptionsList << QString::fromStdString(delivery_option);
                        }
                    }
                    inventory_object.insert("delivery_options", deliveryOptionsList);
                }                
                if(value_obj.contains("shipping_options") && value_obj["shipping_options"].is_array()) {
                    const auto& shipping_options_array = value_obj["shipping_options"];
                    QStringList shippingOptionsList;
                    for (const auto& shipping_option : shipping_options_array) {
                        if(shipping_option.is_string()) {
                            shippingOptionsList << QString::fromStdString(shipping_option);
                        }
                    }
                    inventory_object.insert("shipping_options", shippingOptionsList);
                }
                if(value_obj.contains("expiration_date") && value_obj["expiration_date"].is_string()) {
                    inventory_object.insert("expiration_date", QString::fromStdString(value_obj["expiration_date"].get<std::string>()));
                }
                assert(value_obj["product"].is_object());
                const auto& product_obj = value_obj["product"];
                ////inventory_object.insert("product_uuid", QString::fromStdString(product_obj["id"].get<std::string>()));
                inventory_object.insert("product_name", QString::fromStdString(product_obj["name"].get<std::string>()));
                inventory_object.insert("product_description", QString::fromStdString(product_obj["description"].get<std::string>()));
                // product category and subcategories
                std::string category = product_obj["category"].get<std::string>();
                product_categories.append(QString::fromStdString(category));
                if (product_obj.contains("subcategories") && product_obj["subcategories"].is_array()) {
                    const auto& subcategories_array = product_obj["subcategories"];
                    for (const auto& subcategory : subcategories_array) {
                        if (subcategory.is_string()) {
                            product_categories.append(QString::fromStdString(subcategory.get<std::string>()));
                        }
                    }
                }
                inventory_object.insert("product_categories", product_categories);
                //inventory_object.insert("", QString::fromStdString(product_obj[""].get<std::string>()));
                // product variant_options
                if (product_obj.contains("variants") && product_obj["variants"].is_array()) {
                    QVariantList variantList;
                    const auto& variants_array = product_obj["variants"];
    
                    for (const auto& variant_obj : variants_array) {
                        if (!variant_obj.is_object()) continue;

                        QVariantMap variantMap;

                        // Parse "options" map
                        if (variant_obj.contains("options") && variant_obj["options"].is_object()) {
                            QVariantMap optionsMap;
                            for (auto it = variant_obj["options"].begin(); it != variant_obj["options"].end(); ++it) {
                                if (it.value().is_string()) {
                                    optionsMap.insert(QString::fromStdString(it.key()), QString::fromStdString(it.value().get<std::string>()));
                                } else {
                                    // Just in case, convert other types to string too
                                    optionsMap.insert(QString::fromStdString(it.key()), QString::fromStdString(it.value().dump()));
                                }
                            }
                            variantMap.insert("options", optionsMap);
                        }
        
                        // Parse variant info fields
                        if (variant_obj.contains("weight")) {
                            if (variant_obj["weight"].is_number()) {
                                variantMap.insert("weight", variant_obj["weight"].get<double>());
                            } else if (variant_obj["weight"].is_string()) {
                                bool ok = false;
                                double w = QString::fromStdString(variant_obj["weight"].get<std::string>()).toDouble(&ok);
                                if (ok) variantMap.insert("weight", w);
                            }
                        }
                        
                        if (variant_obj.contains("price")) {
                            if (variant_obj["price"].is_number()) {
                                variantMap.insert("price", variant_obj["price"].get<double>());
                            }
                        }

                        if (variant_obj.contains("quantity")) {
                            if (variant_obj["quantity"].is_number_integer()) {
                                variantMap.insert("quantity", variant_obj["quantity"].get<int>());
                            }
                        }

                        if (variant_obj.contains("product_code") && variant_obj["product_code"].is_string()) {
                            variantMap.insert("product_code", QString::fromStdString(variant_obj["product_code"].get<std::string>()));
                        }

                        if (variant_obj.contains("image_index")) {
                            if (variant_obj["image_index"].is_number_integer()) {
                                variantMap.insert("image_index", variant_obj["image_index"].get<int>());
                            }
                        }

                        if (variant_obj.contains("images") && variant_obj["images"].is_array()) {
                            /*QStringList imagesList;
                            for (const auto& img : variant_obj["images"]) {
                                if (img.is_string()) {
                                    imagesList.append(QString::fromStdString(img.get<std::string>()));
                                }
                            }
                            variantMap.insert("images", imagesList);*/ // <-- will deal with this another time...
                        }

                        variantList.append(variantMap);
                    }
                    inventory_object.insert("product_variants", variantList);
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
                    inventory_object.insert("product_images", product_images);
                }
                if (product_obj.contains("thumbnail") && product_obj["thumbnail"].is_string()) {
                    inventory_object.insert("product_thumbnail", QString::fromStdString(product_obj["thumbnail"].get<std::string>()));
                }
            }
            if(inventory_object.isEmpty()) continue; // the answer had no value
            inventory_array.append(inventory_object);
        }
    }
        
    sqlite3_finalize(stmt);
        
    switch(sorting) {
        case static_cast<int>(EnumWrapper::Sorting::SortNone):
            std::cout << "SortNone (" << static_cast<int>(EnumWrapper::Sorting::SortNone) << ") selected\n";
            break;
        case static_cast<int>(EnumWrapper::Sorting::SortByAvailability): // Filter items with quantity less than 1
            std::cout << "SortByAvailability (" << static_cast<int>(EnumWrapper::Sorting::SortByAvailability) << ") selected\n";
            inventory_array.erase(std::remove_if(inventory_array.begin(), inventory_array.end(), [](const QVariant& variant) {
                const QVariantMap& inventory_object = variant.toMap();
                return inventory_object.value("quantity").toInt() < 1;
            }), inventory_array.end());
            break;
        case static_cast<int>(EnumWrapper::Sorting::SortByQuantitySmallest):
            std::sort(inventory_array.begin(), inventory_array.end(), [](const QVariant& a, const QVariant& b) {
                const QVariantMap& itemA = a.toMap();
                const QVariantMap& itemB = b.toMap();
                return itemA.value("quantity").toInt() < itemB.value("quantity").toInt();
            });
            break;            
        case static_cast<int>(EnumWrapper::Sorting::SortByQuantityBiggest):
            std::sort(inventory_array.begin(), inventory_array.end(), [](const QVariant& a, const QVariant& b) {
                const QVariantMap& itemA = a.toMap();
                const QVariantMap& itemB = b.toMap();
                return itemA.value("quantity").toInt() > itemB.value("quantity").toInt();
            });     
            break;
        case static_cast<int>(EnumWrapper::Sorting::SortByDateOldest):
            std::sort(inventory_array.begin(), inventory_array.end(), [](const QVariant& a, const QVariant& b) {
                QVariantMap listingA = a.toMap();
                QVariantMap listingB = b.toMap();
                QString dateA = listingA["date"].toString();
                QString dateB = listingB["date"].toString();
                
                // Convert 'Z' to UTC+0 offset
                if (dateA.endsWith("Z")) {
                    dateA.replace(dateA.length() - 1, 1, "+00:00");
                }
                if (dateB.endsWith("Z")) {
                    dateB.replace(dateB.length() - 1, 1, "+00:00");
                }
                
                QDateTime dateTimeA = QDateTime::fromString(dateA, Qt::ISODateWithMs);
                QDateTime dateTimeB = QDateTime::fromString(dateB, Qt::ISODateWithMs);

                return dateTimeA < dateTimeB;
            });
            break;
        case static_cast<int>(EnumWrapper::Sorting::SortByDateNewest):
            std::sort(inventory_array.begin(), inventory_array.end(), [](const QVariant& a, const QVariant& b) {
                QVariantMap listingA = a.toMap();
                QVariantMap listingB = b.toMap();
                QString dateA = listingA["date"].toString();
                QString dateB = listingB["date"].toString();
                
                // Convert 'Z' to UTC+0 offset
                if (dateA.endsWith("Z")) {
                    dateA.replace(dateA.length() - 1, 1, "+00:00");
                }
                if (dateB.endsWith("Z")) {
                    dateB.replace(dateB.length() - 1, 1, "+00:00");
                }
                
                QDateTime dateTimeA = QDateTime::fromString(dateA, Qt::ISODateWithMs);
                QDateTime dateTimeB = QDateTime::fromString(dateB, Qt::ISODateWithMs);

                return dateTimeA > dateTimeB;
            });
            break;            
        case static_cast<int>(EnumWrapper::Sorting::SortByPriceLowest):
            std::sort(inventory_array.begin(), inventory_array.end(), [](const QVariant& a, const QVariant& b) {
                QVariantMap listingA = a.toMap();
                QVariantMap listingB = b.toMap();
                return listingA["price"].toDouble() < listingB["price"].toDouble();
            });
            break;
        case static_cast<int>(EnumWrapper::Sorting::SortByPriceHighest):
            std::sort(inventory_array.begin(), inventory_array.end(), [](const QVariant& a, const QVariant& b) {
                QVariantMap listingA = a.toMap();
                QVariantMap listingB = b.toMap();
                return listingA["price"].toDouble() > listingB["price"].toDouble();
            });
            break;             
        /*case static_cast<int>(EnumWrapper::Sorting::SortByName):
            std::cout << "SortByName (" << SortByName << ") selected\n";
            command = "SELECT DISTINCT * FROM listings JOIN products ON products.uuid = listings.product_id JOIN images ON images.product_id = listings.product_id WHERE seller_id = $1 GROUP BY images.product_id;";
            break;*/
        /*case static_cast<int>(EnumWrapper::Sorting::) :
            std::cout << "Sort? (" << ? << ") selected\n";
            break;*/
        default:
            std::cout << "default: SortNone (" << static_cast<int>(EnumWrapper::Sorting::SortNone) << ") selected\n";
            break;
    }

    return inventory_array;
}
//----------------------------------------------------------------
//----------------------------------------------------------------
QVariantList neroshop::UserManager::getMessages() const {
    if (!_user) throw std::runtime_error("neroshop::User is not initialized");
    Client * client = Client::get_main_client();
    
    neroshop::db::Sqlite3 * database = neroshop::get_database();
    if(!database) throw std::runtime_error("database is NULL");
    std::string command = "SELECT DISTINCT key FROM mappings WHERE search_term = ?1 AND content = 'message'";
    sqlite3_stmt * stmt = nullptr;
    // Prepare (compile) statement
    if(sqlite3_prepare_v2(database->get_handle(), command.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
        neroshop::log_error("sqlite3_prepare_v2: " + std::string(sqlite3_errmsg(database->get_handle())));
        return {};
    }
    // Bind user_id to TEXT
    std::string user_id = _user->get_id();
    if(sqlite3_bind_text(stmt, 1, user_id.c_str(), user_id.length(), SQLITE_STATIC) != SQLITE_OK) {
        neroshop::log_error("sqlite3_bind_text (arg: 1): " + std::string(sqlite3_errmsg(database->get_handle())));
        sqlite3_finalize(stmt);
        return {};
    }    
    
    QVariantList messages_array;
    // Get all table values row by row
    while(sqlite3_step(stmt) == SQLITE_ROW) {
        QVariantMap message_object; // Create an object for each row

        for(int i = 0; i < sqlite3_column_count(stmt); i++) {
            std::string column_value = (sqlite3_column_text(stmt, i) == nullptr) ? "NULL" : reinterpret_cast<const char *>(sqlite3_column_text(stmt, i));//std::cout << column_value  << " (" << i << ")" << std::endl;
            if(column_value == "NULL") continue; // Skip invalid columns
            QString key = QString::fromStdString(column_value);
            
            // Get the value of the corresponding key from the DHT
            std::vector<uint8_t> response;
            client->get(key.toStdString(), response);
            // Skip empty and invalid responses
            if(response.empty()) continue;
            #if defined(NEROSHOP_USE_PROTOBUF)
            neroshop::DhtMessage resp_msg;
            if (!resp_msg.ParseFromArray(response.data(), static_cast<int>(response.size()))) {
                continue; // Parsing error, skip to next iteration
            }
            if (resp_msg.has_error()) {
                log_trace("Received error (get): {}", resp_msg.error().DebugString());
                // Remove obsolete keys from our datastore
                std::vector<uint8_t> response2;
                client->remove(key.toStdString(), response2);
                neroshop::DhtMessage resp_msg2;
                if (resp_msg2.ParseFromArray(response2.data(), static_cast<int>(response2.size()))) {
                    if(resp_msg2.has_response()) log_info("Removed key {}", key.toStdString());//log_trace("Received response (remove): {}", resp_msg2.response().DebugString());
                }
                continue; // Key is lost or missing from DHT, skip to next iteration
            } else if(resp_msg.has_response()) {
                log_trace("Received response (get): {}", resp_msg.response().DebugString());
            }
            
            const auto& payload = resp_msg.response().response();
            const auto& data_map = payload.data();
            if (data_map.find("value") != data_map.end()) {
                std::string value = data_map.at("value");
            #endif
                nlohmann::json value_obj = nlohmann::json::parse(value);
                assert(value_obj.is_object());//std::cout << value_obj.dump(4) << "\n";
                std::string metadata = value_obj["metadata"].get<std::string>();
                if (metadata != "message") { std::cerr << "Invalid metadata. \"message\" expected, got \"" << metadata << "\" instead\n"; continue; }
                message_object.insert("key", key);
                std::string content = value_obj["content"].get<std::string>();
                std::string sender_id = value_obj["sender_id"].get<std::string>();
                auto message_decrypted = _user->decrypt_message(content, sender_id);
                message_object.insert("content", QString::fromStdString(message_decrypted.first));
                message_object.insert("sender_id", QString::fromStdString(message_decrypted.second));
                message_object.insert("recipient_id", QString::fromStdString(value_obj["recipient_id"].get<std::string>()));
                message_object.insert("timestamp", QString::fromStdString(value_obj["timestamp"].get<std::string>()));
                std::string signature = value_obj["signature"].get<std::string>();
                const auto * wallet = _user->get_wallet()->get_monero_wallet();
                const bool verified = monero_utils::is_valid_address(message_decrypted.second, wallet->get_network_type())
                    && wallet->verify_message(message_decrypted.first, message_decrypted.second, signature).m_is_good;
                message_object.insert("verified", verified);
            }
            if(message_object.isEmpty()) continue; // the answer had no value
            messages_array.append(message_object);
        }
    }
    
    std::sort(messages_array.begin(), messages_array.end(), [](const QVariant& a, const QVariant& b) {
        QVariantMap mapA = a.toMap();
        QVariantMap mapB = b.toMap();
        QString timestampA = mapA.value("timestamp").toString();
        QString timestampB = mapB.value("timestamp").toString();
        
        // Convert 'Z' to UTC+0 offset
        if (timestampA.endsWith("Z")) {
            timestampA.replace(timestampA.length() - 1, 1, "+00:00");
        }
        if (timestampB.endsWith("Z")) {
            timestampB.replace(timestampB.length() - 1, 1, "+00:00");
        }
                
        QDateTime dateTimeA = QDateTime::fromString(timestampA, Qt::ISODateWithMs);
        QDateTime dateTimeB = QDateTime::fromString(timestampB, Qt::ISODateWithMs);
        
        return dateTimeA > dateTimeB;
    });
    
    sqlite3_finalize(stmt);
    
    return messages_array;
}
//----------------------------------------------------------------
QVariantList neroshop::UserManager::getMessages(const QString& sender_id) const {
    QVariantList allMessages = getMessages();
    QVariantList filteredMessages;

    // Filter the messages based on the specified sender_id
    for (const QVariant &message : allMessages) {
        QVariantMap messageMap = message.toMap();
        if (messageMap["sender_id"].toString() == sender_id) {
            filteredMessages.append(messageMap);
        }
    }

    return filteredMessages;
}
//----------------------------------------------------------------
QVariantList neroshop::UserManager::getMessages(const QString& sender_id, const QVariantList& messages) const {
    QVariantList filteredMessages;

    // Filter the messages based on the specified sender_id
    for (const QVariant &message : messages) {
        QVariantMap messageMap = message.toMap();
        if (messageMap["sender_id"].toString() == sender_id) {
            filteredMessages.append(messageMap);
        }
    }

    return filteredMessages;
}
//----------------------------------------------------------------
int neroshop::UserManager::getMessagesCount() const {
    neroshop::db::Sqlite3 * database = neroshop::get_database();
    if(!database) throw std::runtime_error("database is NULL");
    std::string command = "SELECT COUNT(DISTINCT key) FROM mappings WHERE search_term = ?1 AND content = 'message'";
    int messages_count = database->get_integer_params(command, { _user->get_id() });
    //emit messagesCountChanged();
    return messages_count;
}
//----------------------------------------------------------------
//----------------------------------------------------------------
bool neroshop::UserManager::isUserLogged() const {
    return (_user.get() != nullptr);
}
//----------------------------------------------------------------
// to allow seller to use user functions: dynamic_cast<Seller *>(user)
