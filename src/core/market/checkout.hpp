#pragma once

#include "payment_choice.hpp"

#include <cmath>
#include <limits>

namespace neroshop {

// The buyer's copy is only for comparison. Order amounts come from the signed
// listings and a single independent quote per currency for this attempt.
struct CheckoutItem {
    std::string key, seller_id, currency;
    unsigned int quantity;
    int stock;
    double price, rate;
    std::string listing_uuid, product_name;
};

struct Checkout {
    bool escrow;
    std::map<std::string, double> rates;
    std::vector<CheckoutItem> changes;
    std::string expired_key;
    std::map<std::string, std::string> sellers;

    explicit Checkout(bool escrow) : escrow(escrow) {}

    template<class Items, class GetRate, class Expired>
    std::string review(const Items& cart, const OrderListings& listings,
                       const std::map<std::string, CheckoutItem>& reviewed, GetRate get_rate, Expired expired) {
        if(cart.empty() || cart.size() != reviewed.size() || cart.size() != listings.size()) return "unknown";
        bool short_stock = false;
        for(const auto& item : cart) {
            const auto seen = reviewed.find(item.key);
            const auto found = listings.find(item.key);
            if(seen == reviewed.end() || found == listings.end()) return "unknown";
            const auto& before = seen->second;
            const nlohmann::json& listing = found->second;
            if(before.key != item.key || !item.quantity || before.quantity != item.quantity || before.seller_id != item.seller_id
                || listing.at("seller_id") != item.seller_id || listing.at("id") != before.listing_uuid
                || listing.at("product").at("name") != before.product_name) return "unknown";
            if(expired(listing)) {
                expired_key = item.key;
                return "unavailable";
            }
            const auto& quantity = listing.at("quantity");
            if(!quantity.is_number_integer() || quantity < 0 || quantity > std::numeric_limits<int>::max()) return "unknown";
            const int stock = quantity.get<int>();
            const double price = listing.at("price").get<double>();
            const auto currency = listing.at("currency").get<std::string>();
            auto [rate, added] = rates.try_emplace(currency);
            if(added) rate->second = currency == "XMR" ? 1.0 : get_rate(currency);
            if(static_cast<unsigned int>(stock) < item.quantity) short_stock = true;
            if(stock != before.stock || price != before.price || currency != before.currency || rate->second != before.rate)
                changes.push_back({item.key, item.seller_id, currency, item.quantity, stock, price, rate->second,
                                   before.listing_uuid, before.product_name});
            if(!(rate->second > 0) || !std::isfinite(rate->second)) return "rate";
            sellers.emplace(item.seller_id, "unknown");
        }
        if(short_stock) return "stock";
        return changes.empty() ? "ok" : "changed";
    }

    std::string result() const {
        std::size_t placed = 0;
        for(const auto& [seller, code] : sellers) {
            if(code == "ok") ++placed;
            if(code == "seller") return "seller"; // all orders must be sealed before sending any
        }
        if(!placed) return "unknown";
        return placed == sellers.size() ? "ok" : "partial";
    }
};

} // namespace neroshop
