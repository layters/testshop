// Runs the search command from the GUI on the table from the daemon. No daemon or network needed. To build it on its own:
// gcc -c -O2 -DSQLITE_ENABLE_FTS5 external/sqlite/sqlite3.c -o sqlite3.o
// g++ -std=c++17 -fPIC -Iexternal/sqlite $(pkg-config --cflags Qt5Core) tests/search_query_test.cpp sqlite3.o -o search_query_test $(pkg-config --libs Qt5Core) -ldl -lpthread
#include "../src/gui/search_query.hpp"

#include <sqlite3.h>

#include <cstdlib>
#include <iostream>
#include <set>

static sqlite3 * db = nullptr;
static int failures = 0;

static void execute(const std::string& command, const std::vector<std::string>& args = {}) {
    sqlite3_stmt * stmt = nullptr;
    if(sqlite3_prepare_v2(db, command.c_str(), -1, &stmt, nullptr) != SQLITE_OK) { std::cerr << sqlite3_errmsg(db) << "\n"; exit(1); }
    for(size_t i = 0; i < args.size(); i++) sqlite3_bind_text(stmt, i + 1, args[i].c_str(), args[i].length(), SQLITE_STATIC);
    if(sqlite3_step(stmt) != SQLITE_DONE) { std::cerr << sqlite3_errmsg(db) << "\n"; exit(1); }
    sqlite3_finalize(stmt);
}

// Each value is a separate row, same as in KeyMapper::sync()
static void add(const std::string& key, const std::vector<std::string>& search_terms, const std::string& content = "listing") {
    for(const auto& search_term : search_terms) execute("INSERT INTO mappings (search_term, key, content) VALUES (?, ?, ?);", { search_term, key, content });
}

static std::vector<std::string> search(const QString& text) {
    std::vector<std::string> keys;
    auto words = neroshop::get_search_words(text);
    if(words.empty()) return keys;
    sqlite3_stmt * stmt = nullptr;
    if(sqlite3_prepare_v2(db, neroshop::get_search_command(words.size()).c_str(), -1, &stmt, nullptr) != SQLITE_OK) return { sqlite3_errmsg(db) };
    sqlite3_bind_int(stmt, 1, 1000);
    for(size_t i = 0; i < words.size(); i++) sqlite3_bind_text(stmt, i + 2, words[i].c_str(), words[i].length(), SQLITE_STATIC);
    int result;
    while((result = sqlite3_step(stmt)) == SQLITE_ROW) keys.push_back(reinterpret_cast<const char *>(sqlite3_column_text(stmt, 0)));
    if(result != SQLITE_DONE) keys = { sqlite3_errmsg(db) };
    sqlite3_finalize(stmt);
    return keys;
}

static void check(const QString& text, const std::set<std::string>& expected) {
    auto keys = search(text);
    bool passed = (std::set<std::string>(keys.begin(), keys.end()) == expected) && (keys.size() == expected.size());
    if(!passed) failures++;
    std::cout << (passed ? "ok    " : "FAIL  ") << text.left(60).toStdString() << " ->";
    for(const auto& key : keys) std::cout << " " << key;
    std::cout << "\n";
}

int main() {
    sqlite3_open(":memory:", &db);
    // Same as in src/daemon/main.cpp
    execute("CREATE VIRTUAL TABLE mappings USING fts5(search_term, key, content, tokenize = \"porter unicode61 remove_diacritics 1 tokenchars '-_:'\");");
    
    add("shoes", { "Red Running Shoes", "Clothing", "footwear", "SKU-1234", "Germany" });
    add("blue", { "Blue Shoes", "Clothing" });
    add("mouse", { "Wireless Mouse", "Electronics" });
    add("case", { "iPhone 15 Pro Case", "Electronics" });
    add("album", { "Joyner's album", "Music" });
    add("salt", { "Salt & Pepper – Set", "Food" });
    add("shirt", { "T-Shirt black", "Clothing" });
    add("cafe", { "Café Mug", "Kitchen" });
    add("colon", { "urn:isbn:12345", "Books" });
    add("carpet", { "Carpet", "Home" });
    add("car", { "Car", "Toys" });
    add("user", { "Red Shoes Shop" }, "user"); // not a listing
    
    // One word
    check("shoes", { "shoes", "blue" });
    check("RUNNING", { "shoes" });
    check("wirel", { "mouse" });         // prefix
    check("runs", { "shoes" });          // porter
    check("T-Shirt", { "shirt" });       // hyphen
    check("sku-12", { "shoes" });
    check("Joyner's", { "album" });      // apostrophe
    check("urn:isbn:12345", { "colon" }); // colon
    check("urn:isbn", { "colon" });
    check("cafe", { "cafe" });
    if(search("car") != std::vector<std::string>{ "car", "carpet" }) { failures++; std::cout << "FAIL  whole words come before prefixes\n"; }
    // More than one word
    check("red shoes", { "shoes" });
    check("shoes red", { "shoes" });
    check("mouse wireless", { "mouse" });
    check("red sho", { "shoes" });
    check("shoes footwear germany", { "shoes" }); // name + tag + location
    check("clothing black", { "shirt" });         // category + name
    check("sku-1234 running", { "shoes" });       // code + name
    check("joyner's music", { "album" });
    check("isbn urn:isbn:12345", {});
    check("red mouse", {});
    check("red red RED shoes", { "shoes" });
    // Quotes and other symbols
    check("15\" case", { "case" });
    check("\"red shoes\"", { "shoes" });
    check("salt & pepper", { "salt" });
    check(QString::fromUtf8("Salt & Pepper – Set"), { "salt" });
    check("shoes OR mouse", {});
    check("NOT shoes*", {});
    check("shoes'); DROP TABLE mappings;--", {});
    check("%", {});
    check("", {});
    check(" \t\n ", {});
    check("\"", {});
    check("\"\"\" & * ( ) ^ + - _ :", {});
    check(QString::fromUtf8("–"), {});
    check(QString::fromUtf8("red\u3000shoes"), { "shoes" }); // full-width space
    check(QString("shoes") + QChar(0) + "red", { "shoes", "blue" }); // same as before, the text ends at a null character
    check(QString(QChar(0xD800)) + " shoes", { "shoes", "blue" });
    // Long input
    check(QString("shoes ").repeated(100000), { "shoes", "blue" });
    QString many_words;
    for(int i = 0; i < 5000; i++) many_words += QString("word%1 ").arg(i);
    check(many_words, {});
    
    sqlite3_close(db);
    std::cout << (failures ? "FAILED: " + std::to_string(failures) : std::string("all passed")) << "\n";
    return failures ? 1 : 0;
}
