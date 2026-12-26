#pragma once

#include <sqlite3.h>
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

}
