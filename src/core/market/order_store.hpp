#pragma once

#include <sqlite3.h>
#include <map>
#include <set>
#include <string>

namespace neroshop {

// The item names the buyer saw, for the order list on this computer only. They are not part of
// the order, so failing to save them must not stop it.
template<class Database>
void save_order_names(Database * database, const std::string& order_id, const std::string& user_id, const std::string& names) {
    if(names.empty() || database->execute("CREATE TABLE IF NOT EXISTS my_order_names("
            "order_id TEXT NOT NULL, user_id TEXT NOT NULL, names TEXT NOT NULL, PRIMARY KEY(order_id, user_id));") != SQLITE_OK)
        return;
    database->execute_params("INSERT OR REPLACE INTO my_order_names(order_id, user_id, names) VALUES(?1, ?2, ?3);",
        { order_id, user_id, names });
}

// Buyers look up purchases locally. Never publish an order they could not save.
template<class Database, class Publish>
bool store_and_publish_order(Database * database, const std::string& order_id,
    const std::string& user_id, const std::string& value, Publish publish, const std::string& names = {}) {
    if(!database || database->execute("CREATE TABLE IF NOT EXISTS my_order("
            "order_id TEXT NOT NULL, user_id TEXT NOT NULL, value TEXT NOT NULL, PRIMARY KEY(order_id, user_id));") != SQLITE_OK)
        return false;
    if(database->execute_params("INSERT OR REPLACE INTO my_order(order_id, user_id, value) VALUES(?1, ?2, ?3);",
            { order_id, user_id, value }) != SQLITE_OK)
        return false;
    save_order_names(database, order_id, user_id, names);
    return publish();
}

// A row in my_order_sent means the order is known to have been sent: another node answered, or the
// buyer says the seller has it. No row means not known, which includes orders saved by older versions
// and a program that stopped while sending. my_order itself is unchanged.
template<class Database>
bool confirm_order(Database * database, const std::string& order_id, const std::string& user_id) {
    return database && database->execute("CREATE TABLE IF NOT EXISTS my_order_sent("
            "order_id TEXT NOT NULL, user_id TEXT NOT NULL, PRIMARY KEY(order_id, user_id));") == SQLITE_OK
        && database->execute_params("INSERT OR IGNORE INTO my_order_sent(order_id, user_id) "
            "SELECT order_id, user_id FROM my_order WHERE order_id = ?1 AND user_id = ?2;", { order_id, user_id }) == SQLITE_OK;
}

// Empty when nothing was ever confirmed or the table cannot be read
inline std::set<std::string> confirmed_orders(sqlite3 * database, const std::string& user_id) {
    std::set<std::string> ids;
    sqlite3_stmt * statement = nullptr;
    if(sqlite3_prepare_v2(database, "SELECT order_id FROM my_order_sent WHERE user_id = ?1;", -1, &statement, nullptr) == SQLITE_OK) {
        sqlite3_bind_text(statement, 1, user_id.c_str(), user_id.length(), SQLITE_STATIC);
        while(sqlite3_step(statement) == SQLITE_ROW) ids.emplace(reinterpret_cast<const char *>(sqlite3_column_text(statement, 0)));
    }
    sqlite3_finalize(statement);
    return ids;
}

// What the seller says about an order that is paid directly, because nothing reports its payment.
// It stays on this computer. The reference is "order id@customer id", since only both together are unique
template<class Database>
bool set_sale_status(Database * database, const std::string& user_id, const std::string& order_ref, const std::string& status) {
    static const std::set<std::string> known { "New", "Paid", "Shipped", "Completed", "Refunded", "Cancelled" };
    return database && known.count(status) && database->execute("CREATE TABLE IF NOT EXISTS my_sale_status("
            "order_ref TEXT NOT NULL, user_id TEXT NOT NULL, status TEXT NOT NULL, PRIMARY KEY(order_ref, user_id));") == SQLITE_OK
        && database->execute_params("INSERT OR REPLACE INTO my_sale_status(order_ref, user_id, status) VALUES(?1, ?2, ?3);",
            { order_ref, user_id, status }) == SQLITE_OK;
}

// Order reference to status. Empty when nothing was ever set or the table cannot be read
inline std::map<std::string, std::string> sale_statuses(sqlite3 * database, const std::string& user_id) {
    std::map<std::string, std::string> statuses;
    sqlite3_stmt * statement = nullptr;
    if(sqlite3_prepare_v2(database, "SELECT order_ref, status FROM my_sale_status WHERE user_id = ?1;", -1, &statement, nullptr) == SQLITE_OK) {
        sqlite3_bind_text(statement, 1, user_id.c_str(), user_id.length(), SQLITE_STATIC);
        while(sqlite3_step(statement) == SQLITE_ROW) statuses.emplace(reinterpret_cast<const char *>(sqlite3_column_text(statement, 0)),
            reinterpret_cast<const char *>(sqlite3_column_text(statement, 1)));
    }
    sqlite3_finalize(statement);
    return statuses;
}

}
