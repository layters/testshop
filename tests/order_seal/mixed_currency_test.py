"""Listings in one cart can have different currencies. Runs the real Order::create_order and create_order_batch offline."""
import os
from pathlib import Path
import re
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
source = (root / "src/core/market/order.cpp").read_text()
constructors = source[source.index("Order::Order()"):source.index("static nlohmann::json get_listing_object(")]
getters = "".join(re.search(rf"^[^\n]*Order::{name}\(\) const \{{.*?^\}}\n", source, re.M | re.S)[0] for name in ("get_subtotal", "get_total", "get_items"))
checkout = source[source.index("static std::string display_name_prefix("):source.index("PaymentChoice Order::get_payment_choice(")]

converter = (root / "src/core/price_api/currency_converter.cpp").read_text()
convert = converter[converter.index("double Converter::convert_to_xmr"):converter.index("std::vector<std::string> Converter::get_currency_list")]
# Stub the network, signing, exchange rates and storage so no Qt or wallet is needed.
program = r'''
#include "core/market/order.hpp"
#include <algorithm>
#include <cmath>
#include <iomanip>
#include <map>
#include <unordered_map>
namespace neroshop {
class Cart {
public:
    std::vector<OrderItem> contents;
    std::string owner_id = "buyer";
    bool is_empty() const { return contents.empty(); }
    void empty() { contents.clear(); }
    void remove(const std::string& key) {
        contents.erase(std::remove_if(contents.begin(), contents.end(),
            [&](const OrderItem& item) { return item.key == key; }), contents.end());
    }
};
enum class Currency { XMR, USD, EUR, GBP };
const std::map<std::string, std::tuple<Currency>> CurrencyMap {
    {"XMR", {Currency::XMR}}, {"USD", {Currency::USD}}, {"EUR", {Currency::EUR}}, {"GBP", {Currency::GBP}}
};
int display_quotes;
namespace Converter {
double convert_to_xmr(double, const std::string&);
double get_price(Currency, Currency to) {
    if(to == Currency::USD) return 200;
    if(to == Currency::EUR) return 160;
    return 0;
}
bool is_supported_currency(const std::string& code) { return CurrencyMap.count(code); }
int get_currency_enum(const std::string&) { return 1; }
std::string get_currency_sign(const std::string&) { return "$"; }
double get_price(int, int) { ++display_quotes; return 1; }
}
namespace uuid { std::string generate() { return "order"; } }
namespace timestamp { std::string get_current_utc_timestamp() { return "now"; } }
namespace string_tools { std::string upper(const std::string& s) { return s; } }
void log_info(const std::string&) {}
void log_error(const std::string& s) { std::cerr << s << '\n'; }
std::string load_json() { return "{}"; }
nlohmann::json get_listing_object(const std::string&) { return nullptr; }
std::pair<std::string, std::string> seal_order(const Order&, const order_seal::Signer&, const order_seal::Verifier&, bool, Checkout*) { return {"key","value"}; }
std::map<std::string, double> totals; // by seller
std::string unconfirmed;
bool throw_on_second = false;
bool send_order(const Order& order, const std::string&, const std::string& value, const std::string& saved_names) {
    assert(value == "value");
    auto names = nlohmann::json::parse(saved_names);
    size_t expected = 0;
    for(const auto& item : order.get_items()) {
        // The last case deliberately reuses seller a's USD key for seller b.
        if(item.seller_id == "b" && item.key == "usd") continue;
        const auto& row = names.at(expected++);
        assert(row.at("seller") == item.seller_id && row.at("key") == item.key);
        assert(row.at("name") == (item.key == "usd" ? "USD" : item.key == "eur" ? "EUR" : "XMR"));
    }
    assert(names.size() == expected);
    if(order.get_subtotal() != order.get_total()) std::cerr << "subtotal and total differ\n";
    totals[order.get_items().front().seller_id] = order.get_total();
    if(throw_on_second && totals.size() == 2) throw std::runtime_error("no reply");
    return order.get_items().front().seller_id != unconfirmed;
}
''' + convert + constructors + getters + checkout + r'''
}
int main() {
    using namespace neroshop;
    auto listing = [](const char* currency, double price) {
        return nlohmann::json{{"metadata","listing"}, {"product",{{"name",currency}}}, {"currency",currency}, {"price",price}, {"quantity",9}};
    };
    OrderListings listings {{"big", listing("XMR", 1e308)}, {"missing", listing("GBP", 10)}, {"unknown", listing("XYZ", 5)}, {"gone", nullptr}, {"usd", listing("USD", 100)}, {"eur", listing("EUR", 40)}, {"xmr", listing("XMR", 0.5)}};
    struct Case { const char* name; std::vector<OrderItem> items; std::map<std::string, double> expected; };
    const std::vector<Case> cases {
        {"overflow", {{"big",2,"a"}}, {}},
        {"no quote", {{"missing",1,"a"}}, {}},
        {"unsupported part", {{"usd",1,"a"}, {"unknown",1,"a"}}, {}},
        {"one missing quote in batch", {{"usd",1,"a"}, {"missing",1,"b"}}, {}},
        {"gone listing", {{"gone",1,"a"}, {"usd",1,"a"}}, {}},
        {"one currency", {{"usd",2,"a"}}, {{"a",1.0}}},
        {"USD then EUR", {{"usd",1,"a"}, {"eur",1,"a"}}, {{"a",0.75}}},
        {"EUR then USD", {{"eur",1,"a"}, {"usd",1,"a"}}, {{"a",0.75}}},
        {"USD then XMR", {{"usd",1,"a"}, {"xmr",2,"a"}}, {{"a",1.5}}},
        {"XMR then USD", {{"xmr",2,"a"}, {"usd",1,"a"}}, {{"a",1.5}}},
        {"two sellers", {{"usd",1,"a"}, {"eur",2,"b"}, {"xmr",1,"a"}, {"usd",1,"b"}}, {{"a",1.0}, {"b",1.0}}},
    };
    int failures = 0;
    for(const auto& test : cases) {
        Cart cart;
        cart.contents = test.items;
        for(const auto& item : cart.contents)
            if(!listings.at(item.key).is_null()) listings.at(item.key)["seller_id"] = item.key == "usd" ? "a" : item.seller_id;
        totals.clear();
        display_quotes = 0;
        bool ok = true;
        try { Order().create_order(cart, "shipping", PaymentOption::Multisig, listings); }
        catch(const std::exception& e) { ok = false; std::cerr << e.what() << '\n'; }
        ok = ok && display_quotes <= 1 && (!test.expected.empty() || cart.contents.size() == test.items.size()) && totals.size() == test.expected.size();
        for(const auto& [seller, total] : test.expected) ok = ok && totals.count(seller) && std::fabs(totals[seller] - total) < 1e-12;
        std::cerr << (ok ? "ok   " : "FAIL ") << test.name;
        for(const auto& [seller, total] : totals) std::cerr << "  " << seller << "=" << total;
        std::cerr << '\n';
        failures += !ok;
    }
    // Use the reviewed rate (not the converter's 200) and only remove confirmed orders.
    Cart cart;
    cart.contents = {{"usd",1,"a"}, {"xmr",1,"b"}, {"eur",1,"a"}};
    totals.clear();
    for(const auto& item : cart.contents) listings.at(item.key)["seller_id"] = item.seller_id;
    unconfirmed = "b";
    Checkout attempt(false);
    attempt.rates = {{"USD",100}, {"EUR",160}, {"XMR",1}};
    attempt.sellers = {{"a","unknown"}, {"b","unknown"}};
    Order().create_order(cart, "shipping", PaymentOption::Escrow, listings, &attempt);
    if(attempt.result() != "partial" || attempt.sellers.at("a") != "ok" || attempt.sellers.at("b") != "unknown"
        || cart.contents.size() != 1 || cart.contents.front().key != "xmr"
        || totals.size() != 2 || totals.at("a") != 1.25 || totals.at("b") != 0.5) {
        std::cerr << "FAIL reviewed rates or partial checkout\n";
        ++failures;
    }
    unconfirmed.clear();
    Checkout retry(false);
    retry.rates = {{"XMR",1}};
    retry.sellers = {{"b","unknown"}};
    totals.clear();
    Order().create_order(cart, "shipping", PaymentOption::Escrow, listings, &retry);
    if(retry.result() != "ok" || !cart.is_empty() || totals.size() != 1 || !totals.count("b")) {
        std::cerr << "FAIL retried an already confirmed seller\n";
        ++failures;
    }
    cart.contents = {{"usd",1,"a"}, {"xmr",1,"b"}};
    totals.clear();
    throw_on_second = true;
    Checkout interrupted(false);
    interrupted.rates = {{"USD",100}, {"XMR",1}};
    interrupted.sellers = {{"a","unknown"}, {"b","unknown"}};
    Order().create_order(cart, "shipping", PaymentOption::Escrow, listings, &interrupted);
    if(interrupted.result() != "partial" || cart.contents.size() != 1
        || interrupted.sellers.at(cart.contents.front().seller_id) != "unknown") {
        std::cerr << "FAIL exception lost a confirmed order\n";
        ++failures;
    }
    return failures != 0;
}
'''
with tempfile.TemporaryDirectory() as directory:
    binary = Path(directory) / "mixed_currency"
    subprocess.run([os.environ.get("CXX", "c++"), "-std=c++17", "-Isrc", "-Iexternal/json/single_include",
                    "-x", "c++", "-", "-o", str(binary)], cwd=root, input=program, text=True, check=True)
    raise SystemExit(subprocess.run([str(binary)], cwd=directory, stdout=subprocess.DEVNULL).returncode)
