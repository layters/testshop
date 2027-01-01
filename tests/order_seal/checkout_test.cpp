// c++ -std=c++17 -Isrc -Iexternal/json/single_include tests/order_seal/checkout_test.cpp -o checkout_test
#include "core/market/order.hpp"

#include <cassert>

using namespace neroshop;

int main() {
    std::vector<OrderItem> cart{{"a", 2, "alice"}, {"b", 1, "bob"}};
    OrderListings listings;
    for(const auto& item : cart) {
        listings[item.key] = {{"metadata", "listing"}, {"id", item.key}, {"seller_id", item.seller_id}, {"price", 10.0},
                              {"currency", "USD"}, {"quantity", 5}, {"signature", "signed"},
                              {"payment_options", {"Finalize"}}, {"product", {{"name", "Mug"}}}};
    }
    auto load = [&](const std::string& key) { return listings.at(key); };
    auto verify = [](const std::string&, const std::string&, const std::string& sig) { return sig == "signed"; };
    // Disabling the payment picker must not disable signature checks.
    assert(checkout_listings(cart, load, verify, false).listings.size() == 2);
    listings.at("b")["signature"] = "wrong";
    assert(checkout_listings(cart, load, verify, false).listings.empty());
    listings.at("b")["signature"] = "signed";

    std::map<std::string, CheckoutItem> seen{
        {"a", {"a", "alice", "USD", 2, 5, 10, 200, "a", "Mug"}},
        {"b", {"b", "bob", "USD", 1, 5, 10, 200, "b", "Mug"}}
    };
    double rate = 200;
    auto check = [&](const std::string& expected) {
        Checkout attempt(true);
        int quotes = 0;
        auto code = attempt.review(cart, listings, seen, [&](const std::string&) {
            ++quotes;
            return rate;
        }, [](const nlohmann::json& l) { return l.value("expired", false); });
        assert(code == expected);
        if(code == "unavailable") assert(attempt.expired_key == "a");
        assert(quotes <= 1);
        return attempt.changes;
    };
    assert(check("ok").empty());
    listings.at("b")["id"] = "other";
    check("unknown");
    listings.at("b")["id"] = "b";
    listings.at("b")["product"]["name"] = "Plate";
    check("unknown");
    listings.at("b")["product"]["name"] = "Mug";
    listings.at("b")["seller_id"] = "alice";
    check("unknown");
    listings.at("b")["seller_id"] = "bob";
    listings.at("b")["price"] = 11;
    auto changed = check("changed");
    assert(changed.size() == 1 && changed.front().key == "b" && changed.front().price == 11);
    seen.at("b") = changed.front();
    check("ok");

    listings.at("a")["quantity"] = 3;
    assert(check("changed").front().stock == 3);
    listings.at("a")["quantity"] = 1;
    assert(check("stock").front().stock == 1);
    listings.at("a")["quantity"] = 0;
    assert(check("stock").front().stock == 0);
    listings.at("a")["quantity"] = -1;
    check("unknown");
    listings.at("a")["quantity"] = 5;
    listings.at("a")["expired"] = true;
    check("unavailable");
    listings.at("a")["expired"] = false;
    rate = 0;
    assert(check("rate").front().key == "a");
    rate = 205;
    changed = check("changed");
    assert(changed.size() == 2 && changed.front().rate == rate);
    for(const auto& item : changed) seen.at(item.key) = item;
    check("ok");

    cart.front().quantity = 3;
    check("unknown");
    cart.front().quantity = 2;
    cart.front().seller_id = "bob";
    check("unknown");
    cart.front().seller_id = "alice";
    cart.erase(cart.begin());
    check("unknown"); // duplicate submission with one seller already confirmed
    cart.clear();
    check("unknown");
    std::cout << "checkout_test: ok\n";
}
