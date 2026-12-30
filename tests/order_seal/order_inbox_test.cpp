// Keys that strangers add to a seller's list must not keep real orders away. The clock is simulated.

#include "core/market/order_inbox.hpp"
#include "core/crypto/sha3.hpp"

#include <cstdio>
#include <map>
#include <utility>

using namespace neroshop;
using std::chrono::seconds;

static int failures = 0;
#define CHECK(condition) do { if(!(condition)) { std::printf("FAIL line %d: %s\n", __LINE__, #condition); failures++; } } while(0)

int main() {
    OrderInbox::Time now {};
    int calls = 0;
    const std::string first = R"({"id":"first","metadata":"order","notes":"old format"})";
    const std::string second = R"({"id":"second","metadata":"order","signature":"example"})";
    const auto real = crypto::sha3_256(first), late = crypto::sha3_256(second);
    CHECK(!real.empty() && !late.empty() && real != late);
    bool ready = false;
    const auto get = [&](const std::string& key) -> std::string {
        ++calls;
        if(key == real) return first;
        if(key == late && ready) return second;
        now += seconds(5); // the timeout of the daemon connection
        return "";
    };
    OrderInbox cancelled;
    int attempts = 0;
    cancelled.collect({"one", "two"}, [&](const std::string&) {
        ++attempts;
        return std::string{};
    }, seconds(10), [&] { return attempts > 0; });
    CHECK(attempts == 1);
    OrderInbox inbox([&] { return now; });
    std::vector<std::string> keys;
    for(int i = 0; i < 100; i++) keys.push_back("dead " + std::to_string(i)); // all of them before the real one
    keys.push_back(real);

    int rounds = 0;
    bool found = false;
    while(!found && rounds < 1000) {
        const auto start = now;
        found = !inbox.collect(keys, get, seconds(10)).empty();
        CHECK(now - start <= seconds(15)); // the budget and one request
        rounds++;
        now += seconds(1);
    }
    CHECK(found && rounds <= 51);
    std::printf("the real order after %d dead keys: call %d\n", 100, rounds);

    calls = 0;
    for(int i = 0; i < 3; i++) {
        const auto orders = inbox.collect({ real }, get, seconds(10));
        CHECK(orders.size() == 1 && orders[0].first == real && orders[0].second == first);
    }
    CHECK(calls == 0); // downloaded once

    CHECK(inbox.collect({ late }, get, seconds(10)).empty());
    ready = true;
    CHECK(inbox.collect({ late }, get, seconds(10)).empty()); // waits
    now += seconds(15);
    CHECK(inbox.collect({ late }, get, seconds(10)).size() == 1);

    // A timed-out request can leave its reply for the next one on the same connection.
    OrderInbox seller([&] { return now; });
    CHECK(seller.collect({ real }, [](const auto&) { return ""; }, seconds(2)).empty());
    CHECK(seller.collect({ late }, [&](const auto&) { return first; }, seconds(2)).empty());
    now += seconds(15);
    const auto refreshed = seller.collect({ real, late }, get, seconds(2));
    CHECK(refreshed.size() == 2 && refreshed[0].second == first && refreshed[1].second == second);

    { // every reply comes one request late. Each order still ends up under its own key
        OrderInbox shifted([&] { return now; });
        std::map<std::string, std::string> values;
        std::vector<std::string> wanted;
        for(const char * text : { "a", "b", "c" }) { wanted.push_back(crypto::sha3_256(text)); values[wanted.back()] = text; }
        std::string pending = "a listing"; // another part of the program did not wait for this
        const auto orders = shifted.collect(wanted, [&](const std::string& key) { return std::exchange(pending, values[key]); }, seconds(10));
        CHECK(orders.size() == 3);
        for(const auto& [key, value] : orders) CHECK(value == values[key]);
    }

    std::printf(failures ? "%d check(s) failed\n" : "all order_inbox checks passed\n", failures);
    return failures ? 1 : 0;
}
