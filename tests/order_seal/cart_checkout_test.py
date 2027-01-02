"""Offline checkout regression. Run with python3 tests/order_seal/cart_checkout_test.py."""
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
cart = (root / "src/core/market/cart.cpp").read_text()
# Keep the production Cart methods and SQLite wrapper. Replace only the GUI,
# network, file logger and UUID dependencies in a temporary translation unit.
unit = r'''
#include "market/cart.hpp"
#include "database/database.hpp"
#define LOGGER_HPP_NEROSHOP
namespace neroshop {
template<class... T> void log_debug(T&&...) {}
template<class... T> void log_info(T&&...) {}
template<class... T> void log_warn(T&&...) {}
template<class... T> void log_error(T&&...) {}
}
#include "database/sqlite3/sqlite3.cpp"

namespace neroshop {
db::Sqlite3* get_client_database() {
    static db::Sqlite3 db(":memory:");
    return &db;
}
namespace uuid {
std::string generate() { static int next = 0; return "cart-" + std::to_string(++next); }
}
static nlohmann::json get_listing_object(const std::string& key) {
    return {{"seller_id", "seller-" + key}, {"quantity", 10u}};
}
class Backend {
public:
    static void login(Cart& cart, const std::string& user) { cart.load(user); }
    static void register_cart(Cart& cart) {
        login(cart, "alice");
        if(get_client_database()->execute("INSERT INTO cart VALUES ('existing','alice')") != SQLITE_OK)
            throw std::runtime_error("register cart");
        cart.set_id("existing");
    }
};
''' + cart[cart.index("Cart::Cart()"):cart.index("static nlohmann::json get_listing_object")] + cart[cart.index("void Cart::load("):] + r'''
using namespace neroshop;

int main() {
    int failures = 0;
    auto check = [&](bool ok, const char* what) {
        if(!ok) { std::cerr << "FAIL: " << what << '\n'; ++failures; }
    };
    if(get_client_database()->execute(
        "CREATE TABLE cart(uuid TEXT PRIMARY KEY, user_id TEXT);"
        "CREATE TABLE cart_item(cart_id TEXT REFERENCES cart(uuid), listing_key TEXT,"
        "quantity INTEGER, seller_id TEXT, UNIQUE(cart_id, listing_key));") != SQLITE_OK) return 1;

    Cart registered, batch, single;
    Backend::register_cart(registered);
    check(registered.add("alice", "a") == CartError::Ok && registered.get_id() == "existing", "registered cart");

    Backend::login(batch, "bob");
    check(batch.get_id().empty() && batch.add("bob", "a") == CartError::Ok, "first local add");
    check(!batch.get_id().empty(), "new cart remembers its id immediately");
    check(batch.add("bob", "b", 2) == CartError::Ok, "second seller");
    batch.remove("a");
    Cart reopened;
    Backend::login(reopened, "bob");
    check(!batch.in_cart("a") && batch.get_quantity() == 2 && batch.in_cart("b"), "partial send in memory");
    check(!reopened.in_cart("a") && reopened.get_quantity() == 2 && reopened.in_cart("b"), "partial send after login");

    Backend::login(single, "carol");
    check(single.add("carol", "a") == CartError::Ok, "first single-seller cart");
    single.empty();
    Cart again, other;
    Backend::login(again, "carol");
    Backend::login(other, "alice");
    check(single.is_empty() && again.is_empty(), "full send in memory and after login");
    check(other.get_id() == "existing" && other.in_cart("a"), "same listing in another account");
    Cart failed;
    Backend::login(failed, "dave");
    if(get_client_database()->execute("PRAGMA query_only = ON") != SQLITE_OK) return 1;
    check(failed.add("dave", "a") == CartError::Missing && failed.is_empty() && failed.get_id().empty(),
          "cannot create a cart on a read-only database");
    return failures ? 1 : 0;
}
'''
with tempfile.TemporaryDirectory() as temp:
    source = Path(temp) / "cart_test.cpp"
    source.write_text(unit)
    binary = Path(temp) / "cart_test"
    subprocess.run([os.environ.get("CXX", "c++"), "-std=c++17", "-Isrc/core",
                    "-Iexternal/json/single_include", *shlex.split(os.environ.get("CXXFLAGS", "")),
                    str(source), "-lsqlite3", "-o", str(binary)], cwd=root, check=True)
    raise SystemExit(subprocess.run([str(binary)], cwd=temp).returncode)
