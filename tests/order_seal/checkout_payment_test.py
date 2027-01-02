"""Run UserManager::createOrder with real cart payment choices and no wallet or network."""
import os
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
source = (root / "src/gui/user_manager.cpp").read_text()
start = source.index("Q_INVOKABLE QString neroshop::UserManager::createOrder(")
create_order = source[start:source.index("\n}", source.index("} catch(...)", start)) + 2]

program = r'''
#include "core/market/payment_choice.hpp"
#define Q_INVOKABLE
#define emit
template<class T> struct QScopedValueRollback {
    T& target;
    T saved;
    QScopedValueRollback(T& value, T next) : target(value), saved(value) { target = next; }
    ~QScopedValueRollback() { target = saved; }
};
struct QString {
    std::string text;
    QString(const char* s) : text(s) {}
    static QString fromStdString(const std::string& s) { return s.c_str(); }
    std::string toStdString() const { return text; }
};
namespace neroshop {
bool enabled;
bool experimental_escrow_enabled() { return enabled; }
struct User {
    OrderListings listings;
    int placed = -1;
    bool verified_listings = false, refreshed = false;
    User* get_wallet() { return this; }
    bool is_opened() const { return true; }
    User* get_cart() { return this; }
    bool is_empty() const { return placed != -1; }
    void create_order(const std::string&, PaymentOption option, const OrderListings& checked) {
        placed = static_cast<int>(option);
        verified_listings = checked == listings;
    }
};
struct UserManager {
    User* _user;
    bool placing_order = false;
    void cartQuantityChanged() {}
    void refreshEscrows() { _user->refreshed = true; }
    QString createOrder(const QString&, int);
    PaymentChoice paymentChoice() const {
        struct Item { std::string key, seller_id; };
        std::vector<Item> items;
        for(const auto& [key, listing] : _user->listings) items.push_back({key, key});
        return checkout_listings(items, [&](const auto& key) { return _user->listings.at(key); },
            [](const auto&, const auto&, const auto& signature) { return signature == "valid"; }, true);
    }
};
}
''' + create_order + r'''
int main() {
    using namespace neroshop;
    int failures = 0;
    auto check = [&](std::vector<std::vector<std::string>> cart, std::string allowed) {
        OrderListings listings;
        for(const auto& options : cart) {
            auto id = std::to_string(listings.size());
            listings[id] = {{"seller_id", id}, {"metadata", "listing"}, {"product", {{"name", "Mug"}}},
                {"price", 1}, {"currency", "XMR"}, {"payment_options", options}, {"signature", "valid"}};
        }
        for(bool on : {false, true}) for(int option : {0, 1, 2}) {
            enabled = on;
            User user{listings};
            const auto reason = UserManager{&user}.createOrder("shipping", option).text;
            const bool blocked = !on && option != 2;
            const bool ok = !blocked && allowed.find("EMF"[option]) != std::string::npos;
            if(user.placed != (ok ? option : -1) || reason.empty() != ok || user.verified_listings != ok || user.refreshed != ok ||
               (blocked && reason != "Enable escrow in Settings, then sign in again.")) {
                std::cerr << "FAIL cart=" << nlohmann::json(cart) << " enabled=" << on << " option=" << option
                          << " placed=" << user.placed << " checked=" << user.verified_listings << " reason=" << reason << '\n';
                ++failures;
            }
        }
    };
    check({{"Finalize"}}, "F");
    check({{"Escrow"}}, "E");
    check({{"Multisig"}}, "M");
    check({{"Escrow", "Multisig", "Finalize"}}, "EMF");
    check({{"Finalize"}, {"Escrow"}}, "");
    check({{"Finalize"}, {"Escrow", "Finalize"}}, "F");
    check({{"Escrow"}, {"Escrow", "Finalize"}}, "E");
    check({{"Multisig", "Finalize"}, {"Escrow", "Finalize"}}, "F");
    return failures != 0;
}
'''
with tempfile.TemporaryDirectory() as directory:
    binary = Path(directory) / "checkout_payment"
    subprocess.run([os.environ.get("CXX", "c++"), "-std=c++17", "-Isrc", "-Iexternal/json/single_include",
                    "-x", "c++", "-", "-o", str(binary)], cwd=root, input=program, text=True, check=True)
    raise SystemExit(subprocess.run([str(binary)], cwd=directory).returncode)
