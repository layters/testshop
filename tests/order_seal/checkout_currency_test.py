"""Exercise the single-seller Order::create_order offline with in-memory settings and cart."""
import os
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
source = (root / "src/core/market/order.cpp").read_text()
constructors = source[source.index("Order::Order()"):source.index("static nlohmann::json get_listing_object(")]
checkout = source[source.index("static std::string display_name_prefix("):source.index("void Order::create_order_batch(")]

# Keep the actual checkout, including everything it does after sending. Stub the
# network, signing, exchange rates and storage so no Qt or wallet is needed.
program = r'''
#include "core/market/order.hpp"
#include <iomanip>
#include <unordered_map>
namespace neroshop {
class Cart {
public:
    std::vector<OrderItem> contents {{"item", 1, "seller"}};
    std::string owner_id = "buyer";
    bool is_empty() const { return contents.empty(); }
    void empty() { contents.clear(); }
};
namespace Converter {
double convert_to_xmr(double n, const std::string&) { return n; }
bool is_supported_currency(const std::string&) { return true; }
int get_currency_enum(const std::string&) { return 1; }
std::string get_currency_sign(const std::string&) { return "$"; }
double get_price(int, int) { return 1; }
}
namespace uuid { std::string generate() { return "order"; } }
namespace timestamp { std::string get_current_utc_timestamp() { return "now"; } }
namespace string_tools { std::string upper(const std::string& s) { return s; } }
void log_info(const std::string&) {}
void log_error(const std::string&) {}
std::string settings;
std::string load_json() { return settings; }
nlohmann::json get_listing_object(const std::string&) { return nullptr; }
void Order::create_order_batch(const Cart&, const std::string&, PaymentOption, const OrderListings&, Checkout*) {}
std::pair<std::string, std::string> seal_order(const Order&, const order_seal::Signer&, const order_seal::Verifier&, bool, Checkout*) { return {"key","value"}; }
std::vector<OrderItem> Order::get_items() const { return items; }
bool delivered;
int sends;
bool send_order(const Order&, const std::string&, const std::string&, const std::string&) { ++sends; return delivered; }
''' + constructors + checkout + r'''
}
int main() {
    using namespace neroshop;
    const OrderListings listings {{"item", {{"metadata","listing"}, {"product",{{"name","Mug"}}},
        {"currency","XMR"}, {"price",1}, {"quantity",1}}}};
    int failures = 0;
    for(const auto* config : {R"({"experimental_escrow":true,"preferred_currency":"USD"})",
                              R"({"experimental_escrow":true})",
                              R"({"experimental_escrow":true,"preferred_currency":42})",
                              R"({"experimental_escrow":true,"preferred_currency":null})", "[]"}) {
        settings = config;
        for(bool ok : {true, false}) {
            Cart cart;
            sends = 0;
            delivered = ok;
            try { Order().create_order(cart, "shipping", PaymentOption::Multisig, listings); }
            catch(const std::exception& e) { std::cerr << e.what() << '\n'; }
            // User catches exceptions and the GUI reports success iff the cart is empty.
            if(sends != 1 || cart.is_empty() != ok) {
                std::cerr << "FAIL " << settings << " sends=" << sends << " delivered=" << ok
                          << " cart_empty=" << cart.is_empty() << '\n';
                ++failures;
            }
        }
    }
    return failures != 0;
}
'''
with tempfile.TemporaryDirectory() as directory:
    binary = Path(directory) / "checkout_currency"
    subprocess.run([os.environ.get("CXX", "c++"), "-std=c++17", "-Isrc", "-Iexternal/json/single_include",
                    "-x", "c++", "-", "-o", str(binary)], cwd=root, input=program, text=True, check=True)
    raise SystemExit(subprocess.run([str(binary)], cwd=directory).returncode)
