#pragma once

#include <sqlite3.h>
#include <set>
#include <string>

namespace neroshop {

// Buyers look up purchases locally. Never publish an order they could not save.
template<class Database, class Publish>
bool store_and_publish_order(Database * database, const std::string& order_id,
    const std::string& user_id, const std::string& value, Publish publish) {
    if(!database || database->execute("CREATE TABLE IF NOT EXISTS my_order("
            "order_id TEXT NOT NULL, user_id TEXT NOT NULL, value TEXT NOT NULL, PRIMARY KEY(order_id, user_id));") != SQLITE_OK)
        return false;
    if(database->execute_params("INSERT OR REPLACE INTO my_order(order_id, user_id, value) VALUES(?1, ?2, ?3);",
            { order_id, user_id, value }) != SQLITE_OK)
        return false;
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

}
