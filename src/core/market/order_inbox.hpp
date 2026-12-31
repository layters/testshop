#pragma once

#ifndef ORDER_INBOX_HPP_NEROSHOP
#define ORDER_INBOX_HPP_NEROSHOP

#include "../crypto/sha3.hpp"

#include <algorithm>
#include <chrono>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace neroshop {

// Downloads the orders behind a list of DHT keys. Anybody can add keys to such a list, also keys
// that lead nowhere and take seconds to fail. So every value is downloaded once, keys that failed
// come last and wait before they are tried again, and one call stops after `budget`.
// The client gives up on a slow request and then gets its reply with the next one. The key is the hash
// of the order, so what arrives says itself what it is.
class OrderInbox {
public:
    using Time = std::chrono::steady_clock::time_point;
    using Clock = std::function<Time()>;
    explicit OrderInbox(Clock clock = [] { return std::chrono::steady_clock::now(); }) : clock(std::move(clock)) {}

    // `get` returns an empty string if there is no value for the key
    std::vector<std::pair<std::string, std::string>> collect(std::vector<std::string> keys, const std::function<std::string(const std::string&)>& get,
        std::chrono::milliseconds budget, const std::function<bool()>& interrupted = {}) {
        if(values.size() > 5000) values.clear();
        if(misses.size() > 50000) misses.clear();
        const Time until = clock() + budget;
        const auto failed = [this](const std::string& key) { const auto it = misses.find(key); return it == misses.end() ? 0 : it->second.count; };
        std::stable_sort(keys.begin(), keys.end(), [&](const std::string& a, const std::string& b) { return failed(a) < failed(b); });
        const std::set<std::string> wanted(keys.begin(), keys.end());
        for(const auto& key : keys) {
            if(interrupted && interrupted()) return {};
            const auto miss = misses.find(key);
            if(values.count(key) || clock() >= until || (miss != misses.end() && miss->second.retry > clock())) continue;
            // Asked again if something else came: then this reply is the next one
            for(int i = 0; i < 2 && !values.count(key) && clock() < until; i++) {
                std::string text = get(key);
                if(interrupted && interrupted()) return {};
                if(text.empty()) break;
                const std::string arrived = crypto::sha3_256(text);
                if(!arrived.empty() && wanted.count(arrived)) { misses.erase(arrived); values[arrived] = std::move(text); }
            }
            if(values.count(key)) continue;
            Miss& entry = misses[key];
            entry.retry = clock() + std::chrono::seconds(15) * (1 << std::min(entry.count, 8));
            entry.count++;
        }
        std::vector<std::pair<std::string, std::string>> found;
        for(const auto& key : keys) {
            const auto value = values.find(key);
            if(value != values.end()) found.emplace_back(key, value->second);
        }
        return found;
    }
private:
    struct Miss { int count = 0; Time retry; };
    Clock clock;
    std::map<std::string, std::string> values;
    std::map<std::string, Miss> misses;
};

}
#endif
