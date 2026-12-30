"""Run the buyer's local send and item lookup with memory-only listings and a real client DB."""
import json
import os
from pathlib import Path
import re
import sqlite3
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
source = (root / "src/core/market/order.cpp").read_text()
send = re.search(r"^static bool send_order\(.*?^}", source, re.M | re.S)[0]
send += "\n" + source[source.index("static std::string display_name_prefix("):source.index("void Order::create_order(")]
gui = (root / "src/gui/user_manager.cpp").read_text()
header = (root / "src/gui/user_manager.hpp").read_text()
types = header[header.index("struct OrderNames"):header.index("static OrderNames readOrderNames")]
reader = gui[gui.index("neroshop::UserManager::OrderNames neroshop::UserManager::readOrderNames"):
             gui.index("QVariantList neroshop::UserManager::getOrders")]
items = gui[gui.index("            const auto& peer = view.purchase", gui.index("::getOrders() const")):]
items = items[:items.index('            object.insert("items"')]
program = r'''
#include "core/market/order_store.hpp"
#include <cassert>
#include <map>
#include <tuple>
#include <unordered_map>
#include <nlohmann/json.hpp>
using namespace neroshop;
constexpr auto NEROSHOP_DATABASE_FILENAME = "cache", NEROSHOP_USERDATA_FILENAME = "client";
using Json = nlohmann::json;
struct Db {
    sqlite3 * handle = nullptr;
    int writes = 0;
    int execute(const std::string& sql) { return sqlite3_exec(handle, sql.c_str(), nullptr, nullptr, nullptr); }
    int execute_params(const std::string& sql, const std::vector<std::string>& args) {
        ++writes;
        sqlite3_stmt * stmt = nullptr;
        const int rc = sqlite3_prepare_v2(handle, sql.c_str(), -1, &stmt, nullptr);
        if(rc != SQLITE_OK) return rc;
        for(size_t i = 0; i < args.size(); ++i) sqlite3_bind_text(stmt, i+1, args[i].data(), args[i].size(), SQLITE_STATIC);
        assert(sqlite3_step(stmt) == SQLITE_DONE);
        return sqlite3_finalize(stmt);
    }
} db;
Db * get_client_database() { return &db; }
struct Item { std::string key, seller_id; };
struct Order {
    std::string id;
    std::string get_id() const { return id; }
    std::string get_customer_id() const { return "buyer"; }
    std::vector<Item> get_items() const { return {{"a","seller"},{"b","seller"},{"bad","seller"}}; }
};
bool publish_order(const Order&, const std::string& key, const std::string& value) {
    assert(key == "wire-key" && value == "signed bytes");
    return true;
}
''' + send + '\n' + types + r'''
using QVariantMap = Json;
struct QVariantList : std::vector<Json> { void append(Json row) { push_back(row); } };
struct QString { static std::string fromStdString(const std::string& s) { return s; } };
struct Cart { static int get_max_items() { return 10; } static int get_max_quantity() { return 100; } };
''' + reader.replace("neroshop::UserManager::", "") + r'''
int main(int argc, char**) {
    assert(sqlite3_open("client", &db.handle) == SQLITE_OK);
    assert(db.execute("SELECT * FROM sqlite_master") == SQLITE_OK);
    if(argc == 3) { // the names cannot be saved, the order still goes out
        assert(send_order({"plain"}, "wire-key", "signed bytes", "[]"));
        return sqlite3_close(db.handle);
    }
    if(argc == 2) {
        std::unordered_map<std::string, Json> listings;
        for(const auto& item : Order{}.get_items()) {
            listings[item.key] = {{"metadata","listing"},{"seller_id","seller"},{"product",{{"name","Tea"}}}};
        }
        listings["b"]["product"]["name"] = "<b>\u8336</b>\n" + std::string(3000, 'x');
        assert(display_name_prefix(u8"a\r\t\u0085\u2028\u2029\u202e\u2066b") == "a       b");
        assert(display_name_prefix(std::string(160, 'x') + "\u8336\U0001f375") == std::string(160, 'x') + "\u8336");
        listings["a"]["product"]["images"] = Json::array({{{"name","first.jpg"}},{{"name","second.png"}}});
        listings["b"]["product"]["images"] = Json::array({{{"name","../bad.jpg"}}});
        listings["bad"]["seller_id"] = "other";
        assert(send_order({"first"}, "wire-key", "signed bytes", purchase_names({"first"}, listings)));
        assert(db.writes == 2);
        listings["b"]["product"] = "broken";
        listings["a"]["product"]["images"] = Json::array({nullptr});
        listings["a"]["product"]["name"] = "New tea";
        assert(send_order({"second"}, "wire-key", "signed bytes", purchase_names({"second"}, listings)));
    }
    assert(sqlite3_close(db.handle) == SQLITE_OK);
    OrderNames order_names, retained, missing;
    Json object;
    auto read = [&](std::string id, std::string seller_id = "seller", std::string customer_id = "buyer", bool purchase = true,
                    bool wrong_item_seller = false) {
        object = Json::object();
        struct { bool purchase; } view{purchase};
        Json order = {{"id",id},{"customer_id",customer_id}};
        for(const auto& item : Order{}.get_items()) {
            order["items"].push_back({{"listing_key",item.key},{"quantity",1},{"seller_id",seller_id}});
        }
        if(wrong_item_seller) order["items"][1]["seller_id"] = "other";
''' + re.sub(r'(row|object)\.insert\(("[a-z_]+"), ', r'\1[\2] = (', items) + r'''
        return items;
    };
    read("old-name"); read("first"); read("second"); read("old"); read("first","other"); read("first","seller","other");
    read("first","seller","buyer",false);
    order_names = readOrderNames(".", std::move(missing));
    missing = {};
    assert(order_names.users.size() == 3);
    const auto rows = read("first");
    assert(rows[0]["image"] == "first.jpg" && !rows[1].contains("image"));
    assert(object.value("counterparty_name","") == (argc == 2 ? "" : "Shop"));
    read("first","seller","buyer",false);
    assert(object.value("counterparty_name","") == (argc == 2 ? "" : "Customer"));
    if(argc == 1) {
        auto old = read("old-name");
        assert(old[0]["name"] == "Original" && old[0]["image"] == "current.png");
        assert(missing.users.empty() && retained.users.size() == 2);
    }
    assert(rows[0].value("name","") == "Tea");
    assert(rows[1].value("name","").find("<b>\u8336</b> ") == 0 && rows[1].value("name","").size() < 200);
    assert(!rows[2].contains("name"));
    assert(!read("first","seller","buyer",true,true)[1].contains("name"));
    assert(read("second")[0].value("name","") == "New tea");
    assert(!read("second")[0].contains("image"));
    assert(!read("first","other")[0].contains("name"));
    assert(!object.contains("counterparty_name"));
    for(auto row : {read("old"), read("first","seller","other"), read("first","seller","buyer",false)})
        assert(row[0].value("name","") == (argc == 2 ? "" : "Current tea"));
}
'''
with tempfile.TemporaryDirectory() as work:
    subprocess.run([os.environ.get("CXX", "c++"), "-std=c++17", "-I", root / "src",
                    "-I", root / "external/json/single_include", "-x", "c++", "-", "-lsqlite3", "-o", "check"],
                   input=program, text=True, cwd=work, check=True)
    fresh = Path(work) / "fresh"
    fresh.mkdir()
    subprocess.run([Path(work) / "check", "place"], cwd=fresh, check=True)
    client = Path(work) / "client"
    with sqlite3.connect(client) as db:
        db.execute("CREATE TABLE my_order(order_id TEXT NOT NULL, user_id TEXT NOT NULL, "
                   "value TEXT NOT NULL, PRIMARY KEY(order_id,user_id))")
        db.execute("INSERT INTO my_order VALUES('old','buyer','legacy')")
    subprocess.run(["./check", "place"], cwd=work, check=True)
    assert not (Path(work) / "cache").exists()
    with sqlite3.connect(client) as db:
        assert dict(db.execute("SELECT order_id,value FROM my_order")) == {
            "old": "legacy", "first": "signed bytes", "second": "signed bytes"}
        names = json.loads(db.execute("SELECT names FROM my_order_names WHERE order_id='first'").fetchone()[0])
        assert [item["key"] for item in names] == ["a", "b"]
        assert names[0]["image"] == "first.jpg" and not names[1]["image"]
        db.execute("INSERT INTO my_order_names VALUES('old-name','buyer',?)",
                   (json.dumps([dict(key="a", seller="seller", name="Original")]),))
        assert len(names[1]["name"]) == 161 and "\n" not in names[1]["name"]
        db.execute("INSERT INTO my_order VALUES('older-client','buyer','legacy')")  # the table itself is unchanged
    with sqlite3.connect(Path(work) / "cache") as db:
        db.execute("CREATE VIRTUAL TABLE mappings USING fts5(search_term, key, content)")
        db.executemany("INSERT INTO mappings VALUES(?,?,?)", [
            ("Seller", "wrong", "user"), ("Bad", "wrong", "user"),
            ("seller", "ShopKey", "user"), ("Wrong case", "shopkey", "user"),
            ("Wrong type", "ShopKey", "listing"), ("Shop", "ShopKey", "user"),
            ("buyer", "CustKey", "user"), ("Customer", "CustKey", "user"),
            ("other", "OtherKey", "user"), ("x"*31, "OtherKey", "user")])
        db.execute("CREATE TABLE hash_table(key TEXT PRIMARY KEY, value TEXT)")
        db.execute("INSERT INTO hash_table VALUES('a',?)",
                   ('{"metadata":"listing","seller_id":"seller","product":{"name":"Current tea","images":[{"name":"current.png"}]}}',))
    subprocess.run(["./check"], cwd=work, check=True)
    blocked = Path(work) / "blocked"
    blocked.mkdir()
    with sqlite3.connect(blocked / "client") as db:
        db.execute("CREATE VIEW my_order_names AS SELECT 1")
    subprocess.run([Path(work) / "check", "blocked", "names"], cwd=blocked, check=True)
    with sqlite3.connect(blocked / "client") as db:
        assert db.execute("SELECT order_id FROM my_order").fetchall() == [("plain",)]
print("purchase_names_test: ok")
