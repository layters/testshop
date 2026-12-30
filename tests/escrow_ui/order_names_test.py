"""Exercise the order item loop and background query with real SQLite and JSON, without Qt."""
import os
import sqlite3
import subprocess
import tempfile
from pathlib import Path

root = Path(__file__).resolve().parents[2]
source = (root / "src/gui/user_manager.cpp").read_text()
reader = source[source.index("neroshop::UserManager::OrderNames neroshop::UserManager::readOrderNames"):
                source.index("QVariantList neroshop::UserManager::getOrders")]
items = source[source.index("            QVariantList items;", source.index("::getOrders() const")):]
items = items[:items.index('            object.insert("items"')]
program = r'''
#include <cassert>
#include <map>
#include <sqlite3.h>
#include <nlohmann/json.hpp>
#include <tuple>
using OrderNames = std::map<std::tuple<std::string, std::string, std::string, std::string>, std::string>;
constexpr auto NEROSHOP_DATABASE_FILENAME = "cache", NEROSHOP_USERDATA_FILENAME = "client";
using QVariantMap = nlohmann::json;
struct QVariantList : std::vector<QVariantMap> { void append(QVariantMap r) { push_back(r); } };
struct QString { static std::string fromStdString(const std::string& s) { return s; } };
int reads = 0;
#define sqlite3_step(stmt) (++reads, sqlite3_step(stmt))
struct Cart { static int get_max_items() { return 10; } static int get_max_quantity() { return 100; } };
''' + reader.replace("neroshop::UserManager::", "") + r'''
int main() {
    struct { bool purchase; } view{false};
    std::string customer_id;
    OrderNames order_names, retained, missing;
    auto read = [&](std::string seller_id, const nlohmann::json& order) {
''' + items.replace('row.insert("name", ', 'row["name"] = (') + r'''
        return items;
    };
    auto order = nlohmann::json::parse(R"({"items":[null,{"listing_key":"bad","quantity":0},
        {"listing_key":"tea","quantity":1},{"listing_key":"tea","quantity":2},
        {"listing_key":"broken","quantity":3}]})");
    assert(read("seller", order).size() == 3);
    read("seller", order);
    assert(missing.size() == 2);
    read("other", order);
    assert(missing.size() == 4);
    auto absent = readOrderNames("absent", missing);
    for(const auto& row : absent) assert(row.second.empty());
    sqlite3 * writer = nullptr;
    assert(sqlite3_open("cache", &writer) == SQLITE_OK);
    assert(sqlite3_exec(writer, "BEGIN EXCLUSIVE", nullptr, nullptr, nullptr) == SQLITE_OK);
    for(const auto& row : readOrderNames(".", missing)) assert(row.second.empty());
    sqlite3_close(writer);
    reads = 0;
    order_names.merge(readOrderNames(".", std::move(missing)));
    assert(reads == 4);
    missing.clear();
    const auto rows = read("seller", order);
    assert(rows[0]["name"] == "Tea" && rows[1]["name"] == "Tea" && !rows[2].contains("name"));
    assert(!read("other", order)[0].contains("name"));
    assert(missing.empty() && retained.size() == 4 && reads == 4);
    for(int i = 0; i < 1000; ++i) order["items"].push_back({{"listing_key",std::to_string(i)},{"quantity",1}});
    assert(read("seller", order).size() == 8 && missing.size() == 5);
}
'''
with tempfile.TemporaryDirectory() as work:
    with sqlite3.connect(Path(work) / "cache") as db:
        db.execute("CREATE TABLE hash_table(key TEXT PRIMARY KEY, value TEXT)")
        db.executemany("INSERT INTO hash_table VALUES(?,?)", [
            ("tea", '{"metadata":"listing","seller_id":"seller","product":{"name":"Tea"}}'),
            ("broken", "{")])
    subprocess.run([os.environ.get("CXX", "c++"), "-std=c++17", "-I", root / "external/json/single_include",
                    "-x", "c++", "-", "-lsqlite3", "-o", "check"], input=program, text=True, cwd=work, check=True)
    subprocess.run(["./check"], cwd=work, check=True)
    assert not (Path(work) / "absent").exists()
print("order_names_test: ok")
