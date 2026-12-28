#pragma once

#include <sqlite3.h>

#include <memory>
#include <string>
#include <vector>

namespace neroshop {

struct SellerKeys {
    std::string user;
    std::vector<std::string> ratings;
    std::vector<std::string> listings;
};

inline SellerKeys findSellerKeys(sqlite3 * db, const std::string& seller) {
    if(!db || seller.empty()) return {};

    // Scan the mappings once. An address can also occur in a product name, so
    // the model checks the seller in each returned value before displaying it.
    const char * query =
        "SELECT DISTINCT key, content FROM mappings WHERE search_term = ?1 "
        "AND content IN ('user', 'seller_rating', 'listing')";
    sqlite3_stmt * stmt = nullptr;
    if(sqlite3_prepare_v2(db, query, -1, &stmt, nullptr) != SQLITE_OK) return {};
    std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)> statement(stmt, sqlite3_finalize);
    if(sqlite3_bind_text(stmt, 1, seller.data(), static_cast<int>(seller.size()), SQLITE_STATIC) != SQLITE_OK) return {};

    SellerKeys keys;
    int status;
    while((status = sqlite3_step(stmt)) == SQLITE_ROW) {
        const auto * key = reinterpret_cast<const char *>(sqlite3_column_text(stmt, 0));
        const auto * content = reinterpret_cast<const char *>(sqlite3_column_text(stmt, 1));
        if(!key || !*key || !content) continue;
        const std::string kind(content);
        if(kind == "user" && keys.user.empty()) keys.user = key;
        if(kind == "seller_rating") keys.ratings.emplace_back(key);
        if(kind == "listing") keys.listings.emplace_back(key);
    }
    if(status != SQLITE_DONE) return {};
    return keys;
}

inline SellerKeys readSellerKeys(const std::string& path, const std::string& seller) {
    // A private handle keeps lock waits and statement lifetimes off the GUI connection.
    sqlite3 * db = nullptr;
    const int status = sqlite3_open_v2(path.c_str(), &db, SQLITE_OPEN_READONLY, nullptr);
    std::unique_ptr<sqlite3, decltype(&sqlite3_close)> connection(db, sqlite3_close);
    if(status != SQLITE_OK) return {};
    sqlite3_busy_timeout(db, 5000);
    return findSellerKeys(db, seller);
}

}
