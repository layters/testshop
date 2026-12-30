"""Run from the repo root. A buyer is shown where to pay only for an order known to have been sent.

The real functions are cut out of order.cpp and user_manager.cpp; network and daemon are stand-ins.
Each step is its own process, so what one step leaves on disk is what a restart sees. POSIX only.
"""
from pathlib import Path
import os
import re
import sqlite3
import subprocess
import tempfile

if os.name != "posix":
    raise SystemExit("order_confirm_test: skipped, needs SIGKILL")

root = Path.cwd()
read = lambda path: (root / path).read_text()
def cut(source, head):
    return re.search(r"^" + head + r".*?^}", source, re.M | re.S).group()

order = read("src/core/market/order.cpp")
retry = cut(read("src/core/protocol/transport/put_result.hpp"), r"template<class Put>\nPutResult put_with_retry")
send = cut(order, r"static bool publish_order\(") + "\n" + cut(order, r"static bool send_order\(")
users = read("src/gui/user_manager.cpp")
orders = users[users.index("QVariantList neroshop::UserManager::getOrders() const {"):]
payment = orders[orders.index('if(payment_option == "Finalize"'):orders.index('object.insert("seller_id"')]
loaded = re.search(r"^ *const auto confirmed = confirmed_orders\(.*?;$", orders, re.M)

program = r'''
#define NEROSHOP_USE_PROTOBUF
#include <sqlite3.h>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <map>
#include <set>
#include <string>
#include <type_traits>
#include <vector>
#include "core/market/order_store.hpp"

enum class PutResult { Sent, OnlyHere, Failed, Unknown };
''' + retry + r'''
static std::string mode;
static PutResult put_result(const std::vector<uint8_t>&) {
    if(mode == "sent" || mode == "killed_after_answer") return PutResult::Sent;
    if(mode == "only_here") return PutResult::OnlyHere;
    if(mode == "failed") return PutResult::Failed;
    return PutResult::Unknown;
}
struct Db {
    sqlite3 * handle = nullptr;
    sqlite3 * get_handle() { return handle; }
    int execute(const std::string& sql) { return sqlite3_exec(handle, sql.c_str(), nullptr, nullptr, nullptr); }
    int execute_params(const std::string& sql, const std::vector<std::string>& args) {
        sqlite3_stmt * statement = nullptr;
        if(sqlite3_prepare_v2(handle, sql.c_str(), -1, &statement, nullptr) != SQLITE_OK) return SQLITE_ERROR;
        for(size_t i = 0; i < args.size(); ++i) sqlite3_bind_text(statement, i + 1, args[i].c_str(), -1, SQLITE_TRANSIENT);
        const int result = sqlite3_step(statement);
        sqlite3_finalize(statement);
        return result == SQLITE_DONE ? SQLITE_OK : result;
    }
} db;
namespace neroshop {
Db * get_client_database() { return &db; }
template<class... A> void log_error(const char *, A&&...) {}
struct Order {
    std::string id;
    std::string get_id() const { return id; }
    std::string get_customer_id() const { return "buyer"; }
};
struct Client {
    static Client * get_main_client() { static Client client; return &client; }
    void put(const std::string&, const std::string&, std::vector<uint8_t>& reply, int) {
        if(mode == "killed_while_sending") raise(SIGKILL);
        reply.assign(1, 1);
    }
};
}
using neroshop::Order; using neroshop::Client; using neroshop::get_client_database;
using neroshop::store_and_publish_order;
#ifdef HAS_CONFIRM
using neroshop::confirm_order;
#endif
''' + send + r'''
// The part of getOrders() that decides what a direct order shows
struct QString { static std::string fromStdString(const std::string& text) { return text; } };
struct QVariant { std::string text; QVariant(const std::string& s) : text(s) {} QVariant(bool b) : text(b ? "yes" : "no") {} };
struct Wallet { static bool is_valid_monero_address(const std::string&) { return true; } };
namespace order_seal { std::string format_piconero(uint64_t n) { return std::to_string(n); } }
struct Json {
    std::string id;
    const Json& at(const char *) const { return *this; }
    template<class T> T get() const {
        if constexpr(std::is_same_v<T,uint64_t>) return 9007199254740993ULL;
        else return id;
    }
};
static void show(const std::string& id, const std::string& role) {
    using namespace neroshop;
    auto * client_database = &db;
    const std::string user_id = "buyer", payment_option = "Finalize", seller_id = "seller", total = "1.5";
    struct View { std::string direct, address; uint64_t received=0, extra=0, locked=0; };
    const View view{id == "old" ? "legacy" : id == "partial" || id == "paid" ? id : "ready", "subaddress",
        id == "partial" ? 9007199254740992ULL : 0};
    const Json order { id };
''' + (loaded.group() if loaded else "") + r'''
    struct Object { std::map<std::string, std::string> fields; void insert(const std::string& k, const QVariant& v) { fields[k] = v.text; } } object;
    [&] {
''' + payment + r'''
    }();
    if(id == "partial" || id == "paid") {
        std::printf("%s/%s/%s/%s", object.fields["received"].c_str(), object.fields["pay_amount"].c_str(),
            object.fields["pay_address"].c_str(), object.fields["payment_address"].c_str());
        return;
    }
    std::printf("address=%d amount=%d unconfirmed=%d\n", (int)object.fields.count("pay_address"),
        (int)object.fields.count("pay_amount"), (int)object.fields.count("unconfirmed"));
}
int main(int, char ** argv) {
    const std::string step = argv[1], id = argv[2];
    sqlite3_open("data.db", &db.handle);
    if(step == "show") { show(id, argv[3]); return 0; }
#ifdef HAS_CONFIRM
    if(step == "confirm") { neroshop::confirm_order(&db, id, "buyer"); return 0; }
#endif
    mode = argv[3];
    const bool ok = send_order({ id }, "key", "value of " + id, "names");
    if(mode == "killed_after_answer") raise(SIGKILL);
    std::printf("ok=%d\n", ok);
}
'''

with tempfile.TemporaryDirectory() as temp:
    temp = Path(temp)
    (temp / "test.cpp").write_text(program)
    flags = ["-DHAS_CONFIRM"] if "confirm_order(" in read("src/core/market/order_store.hpp") else []
    subprocess.run(["c++", "-std=c++17", *flags, "-I", str(root / "src"), "test.cpp", "-lsqlite3", "-o", "test"], cwd=temp, check=True)

    def run(*args, killed=False):
        done = subprocess.run([str(temp / "test"), *args], cwd=temp, capture_output=True, text=True)
        assert done.returncode == (-9 if killed else 0), (args, done.returncode, done.stderr)
        return done.stdout.strip()

    hidden = "address=0 amount=0 unconfirmed=1"
    shown = "address=1 amount=1 unconfirmed=0"
    def buyer(id):
        return run("show", id, "buyer")

    # Saved by an older version: only the old table, which stays as it was
    old = sqlite3.connect(temp / "data.db")
    old.execute("CREATE TABLE my_order(order_id TEXT NOT NULL, user_id TEXT NOT NULL, value TEXT NOT NULL, PRIMARY KEY(order_id, user_id))")
    old.execute("INSERT INTO my_order VALUES('old', 'buyer', 'old value')")
    old.commit()
    legacy = "address=0 amount=0 unconfirmed=0"
    assert buyer("old") == legacy

    run("send", "killed", "killed_while_sending", killed=True)
    assert buyer("killed") == hidden, "killed while sending"
    run("send", "late", "killed_after_answer", killed=True)
    assert buyer("late") == shown, "the answer was recorded before the process died"
    for id, mode in (("silent", "no_answer"), ("alone", "only_here")):
        run("send", id, mode)
        assert buyer(id) == hidden, mode
    assert run("send", "good", "sent") == "ok=1"
    assert buyer("good") == shown, "still confirmed after a restart"
    run("send", "partial", "sent")
    assert buyer("partial") == "9007199254740992/1/subaddress/"
    run("send", "paid", "sent")
    assert buyer("paid") == "///subaddress"
    # The seller never needs the mark: the order reached them
    assert run("show", "silent", "seller") == "address=0 amount=0 unconfirmed=0"
    # A second try does not make the first one look sent
    assert buyer("silent") == hidden

    run("confirm", "old")
    run("confirm", "killed")
    run("confirm", "nobody")
    assert buyer("old") == legacy and buyer("killed") == shown and buyer("nobody") == hidden
    assert run("send", "refused", "failed") == "ok=0"

    columns = [row[1] for row in old.execute("PRAGMA table_info(my_order)")]
    assert columns == ["order_id", "user_id", "value"]
    assert old.execute("SELECT value FROM my_order WHERE order_id = 'old'").fetchone() == ("old value",)
    assert old.execute("SELECT COUNT(*) FROM my_order WHERE order_id = 'refused'").fetchone() == (0,)
    names = {row[0] for row in old.execute("SELECT order_id FROM my_order_names")}
    assert "silent" in names and "refused" not in names, "the names go with the order"
    assert old.execute("SELECT COUNT(*) FROM my_order_sent WHERE order_id IN ('nobody', 'refused')").fetchone() == (0,)
    old.close()
print("order_confirm_test: ok")
