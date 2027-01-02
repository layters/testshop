"""Read orders from before checkout always wrote the payment coin."""
import os
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
source = (root / "src/core/market/order.cpp").read_text()
reader = (root / "src/core/protocol/p2p/serializer.cpp").read_text()
start = reader.index('if(metadata == "order")', reader.index("Serializer::deserialize("))
program = r'''
#include "core/market/order.hpp"
namespace neroshop {
''' + source[source.index("Order::Order()"):source.index("static nlohmann::json get_listing_object")] + source[source.index("void Order::set_id("):source.index("bool Order::is_cancelled(")] + r'''
using Object = Order;
class Serializer {
public:
    static std::shared_ptr<Order> read(nlohmann::json value) {
        const std::string metadata = value.at("metadata");
        std::shared_ptr<Object> variant_object;
''' + reader[start:reader.index('if(metadata == "product_rating")', start)] + r'''
        return variant_object;
    }
};
}
int main() {
    using namespace neroshop;
    auto value = nlohmann::json::parse(R"({
        "metadata":"order","id":"old","created_at":"2024-02-01T00:00:00Z","status":"New",
        "customer_id":"buyer","subtotal":2,"discount":0,"shipping_cost":0,"total":2,
        "payment_option":"Escrow","delivery_option":"Shipping","notes":"old note",
        "items":[{"listing_key":"book","quantity":2,"seller_id":"seller"}]})");
    try {
        auto order = Serializer::read(value);
        if(order->get_payment_coin() != PaymentCoin::XMR || order->get_total() != 2 ||
           order->get_notes() != "old note" || order->get_items().at(0).key != "book") return 1;
        value["payment_coin"] = "WOW";
        return Serializer::read(value)->get_payment_coin() != PaymentCoin::WOW;
    } catch(const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
'''
with tempfile.TemporaryDirectory() as temp:
    binary = Path(temp) / "legacy"
    subprocess.run([os.environ.get("CXX", "c++"), "-std=c++17", "-Isrc", "-Iexternal/json/single_include",
                    "-x", "c++", "-", "-o", str(binary)], cwd=root, input=program, text=True, check=True)
    subprocess.run([str(binary)], cwd=temp, check=True)
