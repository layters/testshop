#include "order.hpp"
#include "order_store.hpp"

#include "cart.hpp"
#include "../price_api/currency_converter.hpp" // currency converter, enums.hpp
#include "../settings.hpp" // neroshop::lua_state
#include "../database/database.hpp"
#include "../crypto/sha3.hpp"
#include "../tools/logger.hpp"
#include "../tools/string.hpp"
#include "../tools/uuid.hpp" // neroshop::uuid::generate()
#include "../protocol/p2p/serializer.hpp"
#include "../protocol/transport/client.hpp"
#include "../protocol/transport/put_result.hpp"
#include "../tools/timestamp.hpp"
#include "../protocol/rpc/protobuf.hpp"

#include <cmath>
#include <map>
#include <unordered_map>
#include <unordered_set>

#include <nlohmann/json.hpp>

namespace neroshop {
////////////////////
Order::Order() : status(OrderStatus::New), subtotal(0.00), discount(0.00), shipping_cost(0.00), total(0.00), 
    payment_method(PaymentMethod::Crypto), payment_option(PaymentOption::Escrow), payment_coin(PaymentCoin::XMR),
    delivery_option(DeliveryOption::Shipping), shipping_option(ShippingOption::Standard)
{}

Order::Order(const std::string& id, const std::string& date, OrderStatus status, const std::string& customer_id,
	    double subtotal, double discount, double shipping_cost, double total, PaymentOption payment_option,
	    PaymentCoin payment_coin, DeliveryOption delivery_option, const std::string& notes,
	    const std::vector<OrderItem>& items)
	: id(id), date(date), status(status), customer_id(customer_id), subtotal(subtotal), discount(discount),
	  shipping_cost(shipping_cost), total(total), payment_method(PaymentMethod::Crypto), payment_option(payment_option),
	  payment_coin(payment_coin), delivery_option(delivery_option), shipping_option(ShippingOption::Standard),
	  notes(notes), items(items)
{}

Order::~Order() {
#ifdef NEROSHOP_DEBUG
    std::cout << "order deleted\n";
#endif    
}
////////////////////
////////////////////
static nlohmann::json get_listing_object(const std::string& listing_key) {
    neroshop::Client * client = neroshop::Client::get_main_client();
    
    // Get the value of the corresponding key from the DHT
    std::vector<uint8_t> response;
    client->get(listing_key, response);
    // Skip empty and invalid responses
    if(response.empty()) return nlohmann::json();
    #if defined(NEROSHOP_USE_PROTOBUF)
    neroshop::DhtMessage resp_msg;
    if (!resp_msg.ParseFromArray(response.data(), static_cast<int>(response.size()))) {
        return nlohmann::json(); // Parsing error, return empty object
    }
    if (resp_msg.has_error()) {
        log_trace("Received error (get): {}", resp_msg.error().DebugString());
        return nlohmann::json(); // The seller may just be offline, so keep the key
    } else if(resp_msg.has_response()) {
        log_trace("Received response (get): {}", resp_msg.response().DebugString());
    }
    
    const auto& payload = resp_msg.response().response();
    const auto& data_map = payload.data();
    if (data_map.find("value") != data_map.end()) {
        std::string value = data_map.at("value");
    #endif
        nlohmann::json value_obj = nlohmann::json::parse(value);
        if(!value_obj.is_object() || !order_seal::is_shallow(value_obj, 16)) return nullptr;
        std::string metadata = value_obj["metadata"].get<std::string>();
        if (metadata != "listing") { std::cerr << "Invalid metadata. \"listing\" expected, got \"" << metadata << "\" instead\n"; return nlohmann::json(); }
        return value_obj;
    }
    return nlohmann::json(); // Return an empty JSON object if "value" is not found or not a string
}
////////////////////
static bool publish_order(const Order& order, const std::string& key, const std::string& value) {
    std::vector<uint8_t> response;
    #if defined(NEROSHOP_USE_PROTOBUF)
    const PutResult result = put_with_retry([&] {
        response.clear();
        // Over Tor the daemon takes longer than usual if one of its peers is gone. A repeated put waits for the same answer
        Client::get_main_client()->put(key, value, response, 15000);
        return put_result(response);
    });
    if(result == PutResult::Sent) {
        confirm_order(neroshop::get_client_database(), order.get_id(), order.get_customer_id());
        return true;
    }
    if(result == PutResult::OnlyHere) return true; // no other node has it yet, so it stays unconfirmed
    if(result == PutResult::Unknown) { // the seller may have it, so the buyer must not lose it
        neroshop::log_error("Order {} may have been sent. Check it before you order again", order.get_id());
        return false;
    }
    #else
    Client::get_main_client()->put(key, value, response);
    if(!response.empty()) return true;
    #endif
    neroshop::get_client_database()->execute_params("DELETE FROM my_order WHERE order_id = ?1 AND user_id = ?2;", { order.get_id(), order.get_customer_id() });
    neroshop::get_client_database()->execute_params("DELETE FROM my_order_names WHERE order_id = ?1 AND user_id = ?2;", { order.get_id(), order.get_customer_id() });
    neroshop::log_error("Order request failed (Reason: the order could not be sent)");
    return false;
}
////////////////////
static bool send_order(const Order& order, const std::string& key, const std::string& value,
                       const std::string& names = {}) {
    return store_and_publish_order(get_client_database(), order.get_id(), order.get_customer_id(), value,
        [&] { return publish_order(order, key, value); }, names);
}
////////////////////
// RSA public key of the seller's account on the DHT, see agreed_public_key()
static std::string get_seller_public_key(const std::string& seller_id, const order_seal::Verifier& verifier) {
    db::Sqlite3 * database = neroshop::get_database();
    if(!database) return "";
    std::vector<std::string> keys;
    sqlite3_stmt * stmt = nullptr;
    if(sqlite3_prepare_v2(database->get_handle(), "SELECT DISTINCT key FROM mappings WHERE search_term = ?1 AND content = 'user';", -1, &stmt, nullptr) == SQLITE_OK) {
        sqlite3_bind_text(stmt, 1, seller_id.c_str(), seller_id.length(), SQLITE_STATIC);
        while(sqlite3_step(stmt) == SQLITE_ROW) keys.emplace_back(reinterpret_cast<const char *>(sqlite3_column_text(stmt, 0)));
    }
    sqlite3_finalize(stmt);

    std::vector<std::string> records;
    neroshop::Client * client = neroshop::Client::get_main_client();
    for(const auto& key : keys) {
        std::vector<uint8_t> response;
        client->get(key, response);
        #if defined(NEROSHOP_USE_PROTOBUF)
        neroshop::DhtMessage resp_msg;
        if (response.empty() || !resp_msg.ParseFromArray(response.data(), static_cast<int>(response.size())) || resp_msg.has_error()) continue;
        const auto& data_map = resp_msg.response().response().data();
        const auto it = data_map.find("value");
        if (it != data_map.end()) records.push_back(it->second);
        #endif
    }
    return order_seal::agreed_public_key(records, seller_id, verifier);
}
////////////////////
// The key and value to put in the DHT: note encrypted for the seller, signed by the buyer.
// Empty on failure, so that nothing is sent in plain text
static std::pair<std::string, std::string> seal_order(const Order& order, const order_seal::Signer& signer, const order_seal::Verifier& verifier, bool check_total, Checkout* checkout) {
    auto data = Serializer::serialize(order);
    nlohmann::json value = nlohmann::json::parse(data.second, nullptr, false);
    std::string error = "malformed order";
    if(value.is_object() && !order.get_items().empty()) {
        const auto minimum = check_total ? minimum_order_total(order.get_payment_option()) : 0;
        const auto seller = order.get_items().front().seller_id;
        const auto public_key = get_seller_public_key(seller, verifier);
        if(checkout && public_key.empty()) checkout->sellers.at(seller) = "seller";
        error = order_seal::seal(value, public_key, signer, minimum);
    }
    if(!error.empty()) {
        neroshop::log_error("Order request failed (Reason: " + error + ")");
        return {};
    }
    const std::string sealed = value.dump();
    return { neroshop::crypto::sha3_256(sealed), sealed };
}
////////////////////
// Keep the same bounded prefix as the listing cache. JSON strings are valid
// UTF-8. The card applies its final limit in UTF-16 units, including the ellipsis.
static std::string display_name_prefix(const std::string& name) {
    std::string result;
    size_t pos = 0;
    for(int count = 0; count < 161 && pos < name.size(); ++count) {
        const size_t start = pos++;
        while(pos < name.size() && (name[pos] & 0xc0) == 0x80) ++pos;
        const auto ch = name.substr(start, pos - start);
        if(static_cast<unsigned char>(ch[0]) < 0x20 || (ch >= "\x7f" && ch <= u8"\u009f") ||
           (ch >= u8"\u2028" && ch <= u8"\u202e") || (ch >= u8"\u2066" && ch <= u8"\u2069"))
            result += ' ';
        else result += ch;
    }
    return result;
}

// Only after sealing, and only the items in this seller's order.
static std::string purchase_names(const Order& order, const std::unordered_map<std::string, nlohmann::json>& listings) {
    auto names = nlohmann::json::array();
    for(const auto& item : order.get_items()) {
        const auto it = listings.find(item.key);
        if(it == listings.end() || item.seller_id.empty()) continue;
        const auto& listing = it->second;
        if(!listing.contains("seller_id") || listing["seller_id"] != item.seller_id) continue;
        if(!listing.contains("product") || !listing["product"].is_object()) continue;
        const auto name = listing["product"].find("name");
        if(name == listing["product"].end() || !name->is_string()) continue;
        std::string image;
        const auto images = listing["product"].find("images");
        if(images != listing["product"].end() && images->is_array() && !images->empty()) {
            const auto file = images->front().find("name");
            if(file != images->front().end() && file->is_string()) {
                const auto& value = file->get_ref<const std::string&>();
                if(value.size() <= 128 && value.find_first_not_of(
                        "0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ_-.") == std::string::npos)
                    image = value;
            }
        }
        names.push_back({{"key", item.key}, {"seller", item.seller_id}, {"image", image},
                         {"name", display_name_prefix(name->get_ref<const std::string&>())}});
    }
    return names.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace); // never throws, the order comes first
}
////////////////////
void Order::create_order(const neroshop::Cart& cart, const std::string& shipping_address, PaymentOption option, const OrderListings& listings, Checkout* checkout) {
    // Transition from Sqlite to DHT:
    if(cart.is_empty()) {
        neroshop::log_error("You are unable to place an order because your cart is empty");
        return;
    }
    //----------------------------------------------------------------------------
    std::vector<OrderItem> order_items;
    std::map<std::string, double> subtotals; // one per listing currency
    std::unordered_map<std::string, nlohmann::json> listing_cache;
    std::string first_seller_id;
    //----------------------------------------------------------------------------
    for (const auto& [listing_key, listing_qty, seller_id] : cart.contents) {
        nlohmann::json listing_obj = listings.empty() ? get_listing_object(listing_key) : listings.at(listing_key);
        if(listing_obj.contains("metadata")) {
            std::string metadata = listing_obj["metadata"].get<std::string>();
            if(metadata != "listing") { neroshop::log_error("Invalid metadata\n"); return; }
            listing_cache.insert({listing_key, listing_obj});
            std::string product_name = listing_obj["product"]["name"].get<std::string>();
        
            // Make sure there is a seller for the item
            if(seller_id.empty()) {
                neroshop::log_error("No seller found for the following item: " + product_name);
                // TODO: Remove this item from cart
                return;
            }
            
            // Prevent customer from purchasing their own products
            if(cart.owner_id == seller_id) {
                neroshop::log_error("You cannot order from yourself");
                return;
            }
            
            // Save the seller ID of the first item in the cart
            if (first_seller_id.empty()) {
                first_seller_id = seller_id;
            }
            // Compare the seller ID with the seller ID of the first item
            if (seller_id != first_seller_id) {
                ////neroshop::log_error("You cannot order items from different sellers in a single order");
                // TODO: Switch to batch mode (create order in batches)
                std::cout << "Order contains items from different sellers.\n\033[1;35mSwitching to batch mode\033[0m\n";
                create_order_batch(cart, shipping_address, option, listings, checkout);
                return;
            }
            
            // Get currency that product is priced in
            std::string currency = listing_obj["currency"].get<std::string>();
            
            // Get sales price
            double sales_price = listing_obj["price"].get<double>();
            
            // Calculate the subtotal (price of all items combined)
            subtotals[currency] += listing_qty * sales_price;
            // Deal with the discount later ...
        
            // Check again to see if item is still in stock
            int quantity = listing_obj["quantity"].get<int>();
            if(quantity < listing_qty) {
                neroshop::log_error("Order request failed (Reason: Quantity has surpassed the stock available for the following item: " + product_name + ")");
                return;
            }
            if(quantity <= 0) {
                neroshop::log_error("Order request failed (Reason: The following item is out of stock: " + listing_obj["product"]["name"].get<std::string>() + ")");
                return;
            }
            
            // Add each product to order_item of the same order_id
            order_items.emplace_back(OrderItem{listing_key, static_cast<unsigned int>(listing_qty), seller_id});
            // Only the seller can reduce stock quantity of each purchased item
        } else {
            neroshop::log_error("Order request failed: a listing could not be loaded");
            return;
        }
    }
    //----------------------------------------------------------------------------
    // Calculate total
    // Convert price to Monero (XMR), each currency at its own rate
    double subtotal_monero = 0.00;
    for(const auto& [currency, amount] : subtotals) {
        const double converted = checkout ? amount / checkout->rates.at(currency)
            : (currency == "XMR") ? amount : neroshop::Converter::convert_to_xmr(amount, currency);
        if(converted <= 0.0 || !std::isfinite(subtotal_monero + converted)) {
            neroshop::log_error("Cannot price this order in XMR. Check the price and exchange rate for " + currency);
            return;
        }
        subtotal_monero += converted;
    }
    double discount_monero = 0.00, shipping_cost_monero = 0.00; // not implemented yet
    double total_monero = (subtotal_monero - discount_monero) + shipping_cost_monero;
    //----------------------------------------------------------------------------
    // Construct the order
    std::string order_id = neroshop::uuid::generate();
    std::string created_at = neroshop::timestamp::get_current_utc_timestamp();
    auto order_status = OrderStatus::New;
    std::string customer_id = cart.owner_id;
    auto payment_option = option;
    auto payment_coin = PaymentCoin::XMR;
    auto delivery_option = DeliveryOption::Shipping;
    std::string notes = shipping_address;
    
    /*std::string signature = wallet->sign_message(order_id, monero_message_signature_type::SIGN_WITH_SPEND_KEY);//std::cout << "signature: " << signature << "\n\n";
    
    #ifdef NEROSHOP_DEBUG
    auto result = wallet->verify_message(order_id, signature);
    std::cout << "\033[1mverified: " << (result == 1 ? "\033[32mpass" : "\033[91mfail") << "\033[0m\n";
    assert(result == true);
    #endif*/
    
    Order order = {
        order_id, created_at, order_status, customer_id, 
        subtotal_monero, discount_monero, shipping_cost_monero, total_monero, 
        payment_option, payment_coin, delivery_option, 
        notes, order_items
    };

    auto data = seal_order(order, signer, verifier, !listings.empty(), checkout);
    if(data.first.empty()) return;
    std::string key = data.first;
    std::string value = data.second;
    
    if(!send_order(order, key, value, purchase_names(order, listing_cache))) return; // the cart stays as it is
    if(checkout) {
        checkout->sellers.at(first_seller_id) = "ok";
        const_cast<neroshop::Cart&>(cart).empty();
        return; // the page has the totals, no second exchange-rate lookup for the log
    }
    //----------------------------------------------------------------------------
    // Print order message
    neroshop::log_info("Thank you for using neroshop.");
    neroshop::log_info("You have ordered: ");
    for (const auto& [listing_key, listing_qty, seller_id] : cart.contents) {
        nlohmann::json listing_obj = listing_cache.at(listing_key);
        std::string product_name = listing_obj["product"]["name"].get<std::string>();
        std::cout << "\033[0;94m" + product_name << " (x" << listing_qty << ")\033[0m" << std::endl;
    }    
    // Display order details
    nlohmann::json json = nlohmann::json::parse(neroshop::load_json(), nullptr, false); // allow_exceptions set to false
    const auto preferred = json.find("preferred_currency");
    std::string your_currency = preferred != json.end() && preferred->is_string() ? preferred->get<std::string>() : "USD";
    if(your_currency.empty() || !neroshop::Converter::is_supported_currency(your_currency)) your_currency = "USD"; // default //neroshop::Converter::from_xmr(neroshop::Converter::to_xmr(, currency), your_currency);
    neroshop::log_info("Sit tight as we notify the seller(s) about your order.");
    const double rate = your_currency == "XMR" ? 0.0 :
        Converter::get_price(Converter::get_currency_enum("XMR"), Converter::get_currency_enum(your_currency));
    const auto print_amount = [&](const char* label, double amount) {
        std::cout << label << std::fixed << std::setprecision(12) << amount << " xmr";
        if(rate > 0.0 && std::isfinite(rate * amount)) std::cout << " (" << std::setprecision(2) << Converter::get_currency_sign(your_currency)
                                << rate * amount << " " << string_tools::upper(your_currency) << ")";
        std::cout << std::endl;
    };
    print_amount("Subtotal: ", subtotal_monero);
    if(discount_monero > 0) print_amount("Discount: ", -discount_monero);
    print_amount("Shipping: ", shipping_cost_monero);
    print_amount("Order total: ", total_monero);
    //std::cout << "Estimated delivery date: " << delivery_date_est << std::endl;    

    // Empty cart after completing order
    const_cast<neroshop::Cart&>(cart).empty();
}
////////////////////
void Order::create_order_batch(const neroshop::Cart& cart, const std::string& shipping_address, PaymentOption option, const OrderListings& listings, Checkout* checkout) {
    if(cart.is_empty()) {
        neroshop::log_error("You are unable to place an order because your cart is empty");
        return;
    }
    //----------------------------------------------------------------------------
    std::unordered_map<std::string, std::vector<std::tuple<std::string, int>>> orders_by_seller;
    //----------------------------------------------------------------------------
    // Grouped the items by seller_id so each seller has a separate vector containing their items.
    for (const auto& [listing_key, listing_qty, seller_id] : cart.contents) {
        // Check if the seller_id is already a key in the orders_by_seller map
        if (orders_by_seller.count(seller_id) == 0) {
            // Seller_id not found in the map, so this is a new seller
            // Create a new entry in the map for the seller and initialize the vector
            orders_by_seller[seller_id] = std::vector<std::tuple<std::string, int>>();
        }
        // Add the item to the corresponding seller's vector in the map
        orders_by_seller[seller_id].emplace_back(listing_key, listing_qty);
        ////std::cout << seller_id << "(" << listing_key << ", x" << listing_qty << ")\n";
    }
    //----------------------------------------------------------------------------
    // Create a separate order for each seller and store them in a vector
    std::vector<Order> orders;
    std::unordered_map<std::string, nlohmann::json> listing_cache;
    //----------------------------------------------------------------------------
    for (const auto& [seller_id, items] : orders_by_seller) {
        ////std::cout << "Seller ID: " << seller_id << std::endl;
        // Create a separate order for each seller
        // Process each item in the seller's order_items vector
        std::vector<OrderItem> order_items;
        std::map<std::string, double> subtotals; // one per listing currency

        for (const auto& [listing_key, listing_qty] : items) {
            ////std::cout << "\tItem: " << listing_key << " Quantity: " << listing_qty << std::endl;
            // Look up listing_obj and perform calculations for each item in the seller's vector
            nlohmann::json listing_obj = listings.empty() ? get_listing_object(listing_key) : listings.at(listing_key);
            if(!listing_obj.contains("metadata")) { std::cout << "No metadata found"; return; }
            std::string metadata = listing_obj["metadata"].get<std::string>();
            if(metadata != "listing") { neroshop::log_error("Invalid metadata\n"); return; }
            listing_cache.insert({listing_key, listing_obj});
            // Get product name
            std::string product_name = listing_obj["product"]["name"].get<std::string>();
            
            // Get currency that product is priced in
            std::string currency = listing_obj["currency"].get<std::string>();
            
            // Get sales price
            double sales_price = listing_obj["price"].get<double>();
            
            // Calculate the subtotal (price of all items combined)
            subtotals[currency] += listing_qty * sales_price;
            // Deal with the discount later ...
        
            // Check again to see if item is still in stock
            int quantity = listing_obj["quantity"].get<int>();
            if(quantity < listing_qty) {
                neroshop::log_error("Order request failed (Reason: Quantity has surpassed the stock available for the following item: " + product_name + ")");
                return;
            }
            if(quantity <= 0) {
                neroshop::log_error("Order request failed (Reason: The following item is out of stock: " + listing_obj["product"]["name"].get<std::string>() + ")");
                return;
            }
            
            // Add each product to order_item of the same order_id
            order_items.emplace_back(OrderItem{listing_key, static_cast<unsigned int>(listing_qty), seller_id});
            // Only the seller can reduce stock quantity of each purchased item
        }
        //----------------------------------------------------------------------------
        // Calculate total
        // Convert price to Monero (XMR), each currency at its own rate
        double subtotal_monero = 0.00;
        for(const auto& [currency, amount] : subtotals) {
            const double converted = checkout ? amount / checkout->rates.at(currency)
                : (currency == "XMR") ? amount : neroshop::Converter::convert_to_xmr(amount, currency);
            if(converted <= 0.0 || !std::isfinite(subtotal_monero + converted)) {
                neroshop::log_error("Cannot price this order in XMR. Check the price and exchange rate for " + currency);
                return;
            }
            subtotal_monero += converted;
        }
        double discount_monero = 0.00, shipping_cost_monero = 0.00; // not implemented yet
        double total_monero = (subtotal_monero - discount_monero) + shipping_cost_monero;
        //----------------------------------------------------------------------------
        // Construct the order
        std::string order_id = neroshop::uuid::generate();
        std::string created_at = neroshop::timestamp::get_current_utc_timestamp();
        auto order_status = OrderStatus::New;
        std::string customer_id = cart.owner_id;
        auto payment_option = option;
        auto payment_coin = PaymentCoin::XMR;
        auto delivery_option = DeliveryOption::Shipping;
        std::string notes = shipping_address;
    
        /*std::string signature = wallet->sign_message(order_id, monero_message_signature_type::SIGN_WITH_SPEND_KEY);//std::cout << "signature: " << signature << "\n\n";
    
        #ifdef NEROSHOP_DEBUG
        auto result = wallet->verify_message(order_id, signature);
        std::cout << "\033[1mverified: " << (result == 1 ? "\033[32mpass" : "\033[91mfail") << "\033[0m\n";
        assert(result == true);
        #endif*/
    
        Order order = {
            order_id, created_at, order_status, customer_id, 
            subtotal_monero, discount_monero, shipping_cost_monero, total_monero, 
            payment_option, payment_coin, delivery_option, 
            notes, order_items
        };
        
        orders.push_back(order);
    } // for loop
    //----------------------------------------------------------------------------
    std::vector<std::string> sent; // listing keys
    std::vector<std::pair<std::string, std::string>> sealed; // seal all of them before any is sent
    for (const auto& order : orders) {
        sealed.push_back(seal_order(order, signer, verifier, !listings.empty(), checkout));
        if(sealed.back().first.empty()) return;
    }
    std::size_t next = 0;
    for (const auto& order : orders) {
        auto data = sealed[next++];
        std::string key = data.first;
        std::string value = data.second;

        try {
            if(!send_order(order, key, value, purchase_names(order, listing_cache))) continue; // stays in the cart
        } catch(...) {
            // Stop sending, but still remove orders confirmed before this exception.
            break;
        }
        if(checkout) checkout->sellers.at(order.get_items().front().seller_id) = "ok";
        for(const auto& item : order.get_items()) sent.push_back(item.key);
        if(checkout) continue; // the page reports each seller separately
        //----------------------------------------------------------------------------
        // Print order message
        neroshop::log_info("Thank you for using neroshop.");
        neroshop::log_info("You have ordered: ");
        for (const auto& [listing_key, listing_qty, seller_id] : cart.contents) {
            nlohmann::json listing_obj = listing_cache.at(listing_key);
            std::string product_name = listing_obj["product"]["name"].get<std::string>();
            std::cout << "\033[0;94m" + product_name << " (x" << listing_qty << ")\033[0m" << std::endl;
        }    
        /*// Display order details
        nlohmann::json json = nlohmann::json::parse(neroshop::load_json(), nullptr, false); // allow_exceptions set to false
        std::string your_currency = (json.is_discarded()) ? "USD" : json["preferred_currency"].get<std::string>();
        if(your_currency.empty() || !neroshop::Converter::is_supported_currency(your_currency)) your_currency = "USD"; // default //neroshop::Converter::from_xmr(neroshop::Converter::to_xmr(, currency), your_currency);
        neroshop::log_info("Sit tight as we notify the seller(s) about your order.");
        auto from = Converter::get_currency_enum(currency);
        auto to = Converter::get_currency_enum(your_currency);
        std::cout << "Subtotal: " << std::fixed << std::setprecision(12) << subtotal_monero << " xmr" << std::fixed << std::setprecision(2) << " (" << neroshop::Converter::get_currency_sign(your_currency) << (neroshop::Converter::get_price(from, to) * order.subtotal) << " " << neroshop::string_tools::upper(your_currency) << ")" <<  std::endl; // (() ? : "")
        if(discount > 0) std::cout << "Discount: -" << std::fixed << std::setprecision(12) << discount_monero << " xmr" << std::fixed << std::setprecision(2) << " (-" << neroshop::Converter::get_currency_sign(your_currency) << (neroshop::Converter::get_price(from, to) * order.discount) << " " << neroshop::string_tools::upper(your_currency) << ")" <<  std::endl;
        std::cout << "Shipping: " << std::fixed << std::setprecision(12) << shipping_cost_monero << " xmr" << std::fixed << std::setprecision(2) << " (" << neroshop::Converter::get_currency_sign(your_currency) << (neroshop::Converter::get_price(from, to) * order.shipping_cost) << " " << neroshop::string_tools::upper(your_currency) << ")" <<  std::endl;
        std::cout << "Order total: " << std::fixed << std::setprecision(12) << total_monero << " xmr" << std::fixed << std::setprecision(2) << " (" << neroshop::Converter::get_currency_sign(your_currency) << (neroshop::Converter::get_price(from, to) * order.total) << " " << neroshop::string_tools::upper(your_currency) << ")" <<  std::endl;*/
        //std::cout << "Estimated delivery date: " << delivery_date_est << std::endl;
    }
    //----------------------------------------------------------------------------
    // Only what was ordered leaves the cart
    for(const auto& key : sent) const_cast<neroshop::Cart&>(cart).remove(key);
}
////////////////////
PaymentChoice Order::get_payment_choice(const neroshop::Cart& cart, const order_seal::Verifier& verify, bool has_arbiter) {
    return checkout_listings(cart.contents, get_listing_object, verify, has_arbiter);
}
////////////////////
void Order::set_signer(order_seal::Signer signer) {
    this->signer = std::move(signer);
}
////////////////////
void Order::set_verifier(order_seal::Verifier verifier) {
    this->verifier = std::move(verifier);
}
////////////////////
void Order::cancel_order()
{
    // cannot cancel order if it has been at least 12 hours or more
    // sellers can request that a buyer cancels an order
    // only a buyer can cancel an order
    set_status( OrderStatus::Cancelled );
}
////////////////////
void Order::change_order()
{}
////////////////////
////////////////////
void Order::set_id(const std::string& id) {
    this->id = id;
}

void Order::set_date(const std::string& date) {
    this->date = date;
}

void Order::set_status(OrderStatus status) { 
    this->status = status;
}

void Order::set_status_by_string(const std::string& status) {
    if(status == "New") set_status(OrderStatus::New);
    if(status == "Pending") set_status(OrderStatus::Pending);
    if(status == "Processing") set_status(OrderStatus::Processing);
    if(status == "Shipped") set_status(OrderStatus::Shipped);
    if(status == "Ready For Pickup") set_status(OrderStatus::ReadyForPickup);
    if(status == "Delivered") set_status(OrderStatus::Delivered);
    if(status == "Cancelled") set_status(OrderStatus::Cancelled);
    if(status == "Failed") set_status(OrderStatus::Failed);
    if(status == "Returned") set_status(OrderStatus::Returned);
    if(status == "Disputed") set_status(OrderStatus::Disputed);
    if(status == "Declined") set_status(OrderStatus::Declined);
    //if(status == "") set_status(OrderStatus::);
}

void Order::set_customer_id(const std::string& customer_id) {
    this->customer_id = customer_id;
}

void Order::set_subtotal(double subtotal) {
    this->subtotal = subtotal;
}

void Order::set_discount(double discount) {
    this->discount = discount;
}

void Order::set_shipping_cost(double shipping_cost) {
    this->shipping_cost = shipping_cost;
}

void Order::set_total(double total) {
    this->total = total;
}

void Order::set_payment_method(PaymentMethod payment_method) {
    this->payment_method = payment_method;
}

void Order::set_payment_method_by_string(const std::string& payment_method) {
    if(payment_method == "Crypto") set_payment_method(PaymentMethod::Crypto);
    if(payment_method == "Cash") set_payment_method(PaymentMethod::Cash);
    if(payment_method == "Card") set_payment_method(PaymentMethod::Card);
    if(payment_method == "DigitalApp") set_payment_method(PaymentMethod::DigitalApp);
    if(payment_method == "PreciousMetal") set_payment_method(PaymentMethod::PreciousMetal);
    if(payment_method == "Goldback") set_payment_method(PaymentMethod::Goldback);
}

void Order::set_payment_option(PaymentOption payment_option) {
    this->payment_option = payment_option;
}

void Order::set_payment_option_by_string(const std::string& payment_option) {
    if(payment_option == "Escrow") set_payment_option(PaymentOption::Escrow);
    if(payment_option == "Multisig") set_payment_option(PaymentOption::Multisig);
    if(payment_option == "Finalize") set_payment_option(PaymentOption::Finalize);
}

void Order::set_payment_coin(PaymentCoin payment_coin) {
    this->payment_coin = payment_coin;
}

void Order::set_payment_coin_by_string(const std::string& payment_coin) {
    if(payment_coin == "None") set_payment_coin(PaymentCoin::None);
    if(payment_coin == "XMR") set_payment_coin(PaymentCoin::XMR);
    if(payment_coin == "WOW") set_payment_coin(PaymentCoin::WOW);
    //if(payment_coin == "") set_payment_coin(PaymentCoin::);
}

void Order::set_delivery_option(DeliveryOption delivery_option) {
    this->delivery_option = delivery_option;
}

void Order::set_delivery_option_by_string(const std::string& delivery_option) {
    if(delivery_option == "Shipping") set_delivery_option(DeliveryOption::Shipping);
    if(delivery_option == "Pickup") set_delivery_option(DeliveryOption::Pickup);
    if(delivery_option == "Digital") set_delivery_option(DeliveryOption::Digital);
}

void Order::set_notes(const std::string& notes) {
    this->notes = notes;
}

void Order::set_items(const std::vector<OrderItem>& items) {
    this->items = items;
}
////////////////////
////////////////////
std::string Order::get_id() const {
    return id;
}

neroshop::OrderStatus Order::get_status() const {
    return status;
}

std::string Order::get_status_as_string() const {
    switch(status) {
        case OrderStatus::New: return "New";
        case OrderStatus::Pending: return "Pending";
        case OrderStatus::Processing: return "Processing";
        case OrderStatus::Shipped: return "Shipped";
        case OrderStatus::ReadyForPickup: return "Ready For Pickup"; //case OrderStatus::Ready: return "Ready For Pickup";
        case OrderStatus::Delivered: return "Delivered"; //case OrderStatus::Done: return "Delivered";
        case OrderStatus::Cancelled: return "Cancelled";
        case OrderStatus::Failed: return "Failed";
        case OrderStatus::Returned: return "Returned";
        case OrderStatus::Disputed: return "Disputed";
        case OrderStatus::Declined: return "Declined";
        //case OrderStatus::: return "";
        default: return "New";
    }
}

std::string Order::get_date() const {
    return date;
}

std::string Order::get_customer_id() const {
    return customer_id;
}

double Order::get_subtotal() const {
    return subtotal;
}

double Order::get_discount() const {
    return discount;
}

double Order::get_shipping_cost() const {
    return shipping_cost;
}

double Order::get_total() const {
    return total;
}

PaymentMethod Order::get_payment_method() const {
    return payment_method;
}

neroshop::PaymentOption Order::get_payment_option() const {
    return payment_option;
}

neroshop::PaymentCoin Order::get_payment_coin() const {
    return payment_coin;
}

neroshop::DeliveryOption Order::get_delivery_option() const {
    return delivery_option;
}

std::string Order::get_notes() const {
    return notes;
}

std::vector<neroshop::OrderItem> Order::get_items() const {
    return items;
}
////////////////////
////////////////////
bool Order::is_cancelled() const {
    return (status == OrderStatus::Cancelled);
}
////////////////////
////////////////////
}
