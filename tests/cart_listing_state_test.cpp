#include "../src/gui/cart_listing_state.hpp"

#include <cassert>
#include <cstdint>
#include <iostream>
#include <string>
#include <unordered_map>
#include <vector>

using neroshop::CartListingSessionCache;
using neroshop::CartListingStatus;
using neroshop::CartListingTracker;
using neroshop::cartListingStatusName;

namespace {

// Minimal harness mirroring CartListings's request/reply flow with a request counter.
struct Harness {
    CartListingSessionCache<std::string> cache;
    uint64_t nextTicket = 0;
    int fetchCount = 0;
    int cancelCount = 0;
    std::unordered_map<std::string, uint64_t> lastTicketByKey;

    std::vector<std::string> sync(CartListingTracker& tracker, const std::string& session,
                                  const std::vector<std::string>& keys) {
        if (tracker.sessionId() != session) {
            cache.switchSession(session);
            cancelCount += static_cast<int>(tracker.resetSession(session).size());
        }
        auto res = tracker.syncKeys(keys, [this](const std::string& k) { return cache.find(k) != nullptr; });
        cancelCount += static_cast<int>(res.cancelTickets.size());
        for (const auto& k : res.toFetch) request(tracker, k);
        return res.toFetch;
    }

    int refresh(CartListingTracker& tracker) {
        auto retry = tracker.retryKeys();
        for (const auto& k : retry) request(tracker, k);
        return static_cast<int>(retry.size());
    }

    void request(CartListingTracker& tracker, const std::string& key) {
        lastTicketByKey[key] = ++nextTicket;
        ++fetchCount;
        tracker.registerTicket(key, nextTicket);
    }

    bool deliver(CartListingTracker& tracker, uint64_t ticket, const std::string& key,
                 const std::string& payload, bool lost = false, bool expired = false) {
        return tracker.onReply(ticket, key, cache, lost || payload.empty() ? nullptr : &payload, expired);
    }
};

} // namespace

int main() {
    Harness h;

    // 1. Open cart with 3 items (including duplicate + empty key) -> 1 request per unique item (3 total)
    CartListingTracker page1;
    auto fetched = h.sync(page1, "userA", {"k1", "k2", "k3", "k1", ""});
    assert(fetched.size() == 3);
    assert(h.fetchCount == 3);
    assert(page1.isLoading());

    // Deliver k1, k2 ready; k3 unverified
    assert(h.deliver(page1, h.lastTicketByKey["k1"], "k1", "item1"));
    assert(h.deliver(page1, h.lastTicketByKey["k2"], "k2", "item2"));
    assert(h.deliver(page1, h.lastTicketByKey["k3"], "k3", "", true));
    assert(!page1.isLoading());
    assert(page1.statusOf("k1") == CartListingStatus::Ready);
    assert(page1.statusOf("k2") == CartListingStatus::Ready);
    assert(page1.statusOf("k3") == CartListingStatus::Unknown);
    assert(std::string(cartListingStatusName(page1.statusOf("k3"))) == "unknown");

    // 2. Quantity change on existing item (same key list) -> 0 requests
    int before = h.fetchCount;
    assert(h.sync(page1, "userA", {"k1", "k2", "k3"}).empty());
    assert(h.fetchCount == before);

    // 3. Add 1 new item (k4) -> only 1 request (for k4)
    fetched = h.sync(page1, "userA", {"k1", "k2", "k3", "k4"});
    assert(fetched.size() == 1 && fetched[0] == "k4");
    assert(h.fetchCount == before + 1);
    assert(h.deliver(page1, h.lastTicketByKey["k4"], "k4", "item4"));
    assert(!page1.isLoading());

    // 4. Refresh only retries the unverified key (k3), never ready keys
    before = h.fetchCount;
    assert(h.refresh(page1) == 1);
    assert(h.fetchCount == before + 1);
    assert(page1.statusOf("k3") == CartListingStatus::Unknown);
    assert(h.deliver(page1, h.lastTicketByKey["k3"], "k3", "item3"));

    // 5. Leave CartPage and come back (new tracker instance, same userA):
    CartListingTracker page2;
    before = h.fetchCount;
    fetched = h.sync(page2, "userA", {"k1", "k2", "k3", "k4", "k1"});
    std::cout << "Cached reopen: " << fetched.size() << " requests for 4 keys" << std::endl;
    assert(fetched.size() == 4 && h.fetchCount == before + 4);
    assert(h.cache.find("k1") && *h.cache.find("k1") == "item1");
    assert(page2.statusOf("k1") == CartListingStatus::Checking);
    assert(h.sync(page2, "userA", {"k1", "k2", "k3", "k4"}).empty());
    assert(h.refresh(page2) == 0);
    assert(h.deliver(page2, h.lastTicketByKey["k1"], "k1", "stock=2"));
    assert(*h.cache.find("k1") == "stock=2");
    assert(h.deliver(page2, h.lastTicketByKey["k2"], "k2", "", true));
    assert(h.deliver(page2, h.lastTicketByKey["k3"], "k3", ""));
    for (auto key : {"k2", "k3"}) {
        assert(h.cache.find(key));
        assert(std::string(cartListingStatusName(page2.statusOf(key))) == "unknown");
    }
    assert(h.refresh(page2) == 2 && h.fetchCount == before + 6);
    assert(h.refresh(page2) == 0);
    assert(h.deliver(page2, h.lastTicketByKey["k2"], "k2", "stock=0"));
    assert(*h.cache.find("k2") == "stock=0");
    auto removed = h.lastTicketByKey["k4"];
    before = h.fetchCount;
    assert(h.sync(page2, "userA", {"k1", "k2", "k3"}).empty());
    assert(h.fetchCount == before);
    assert(h.sync(page2, "userA", {"k1", "k2", "k3", "k4"}).size() == 1);
    assert(h.fetchCount == before + 1 && !h.deliver(page2, removed, "k4", "late"));
    assert(*h.cache.find("k4") == "item4");
    assert(h.deliver(page2, h.lastTicketByKey["k4"], "k4", "expired", false, true));
    assert(page2.statusOf("k4") == CartListingStatus::Unavailable && !h.cache.find("k4"));
    assert(page2.retryKeys().size() == 1);
    before = h.fetchCount;
    fetched = h.sync(page2, "userA", {"k1", "k2", "k3", "k4", "k5"});
    assert(fetched.size() == 1 && fetched[0] == "k5");
    assert(h.fetchCount == before + 1);
    uint64_t userATicketK5 = h.lastTicketByKey["k5"];

    // 6. Switch userA -> userB while userA's k5 request is still in flight
    //    Also test when userB has the SAME key k5 in their cart
    before = h.fetchCount;
    fetched = h.sync(page2, "userB", {"k5", "kB"});
    assert(fetched.size() == 2); // userA cache was cleared on switch
    assert(h.fetchCount == before + 2);
    uint64_t userBTicketK5 = h.lastTicketByKey["k5"];
    assert(userBTicketK5 != userATicketK5);

    // Late reply from userA's ticket must be rejected and must not overwrite userB's state
    assert(!h.deliver(page2, userATicketK5, "k5", "stale_from_userA"));
    assert(page2.statusOf("k5") == CartListingStatus::Loading);
    assert(h.cache.find("k5") == nullptr);

    // Late reply for userA's old key k1 must also be rejected
    assert(!h.deliver(page2, h.lastTicketByKey["k1"], "k1", "stale_k1"));
    assert(h.cache.find("k1") == nullptr);

    // userB's own reply succeeds
    assert(h.deliver(page2, userBTicketK5, "k5", "fresh_for_userB"));
    assert(page2.statusOf("k5") == CartListingStatus::Ready);
    assert(h.cache.find("k5") != nullptr && *h.cache.find("k5") == "fresh_for_userB");

    // 7. Removing an in-flight key cancels it and drops its late reply
    fetched = h.sync(page2, "userB", {"k5", "kB", "kDrop"});
    assert(fetched.size() == 1 && fetched[0] == "kDrop");
    uint64_t dropTicket = h.lastTicketByKey["kDrop"];
    int cancelsBeforeDrop = h.cancelCount;
    assert(h.sync(page2, "userB", {"k5", "kB"}).empty());
    assert(h.cancelCount == cancelsBeforeDrop + 1);
    assert(!h.deliver(page2, dropTicket, "kDrop", "stale_removed"));
    assert(h.cache.find("kDrop") == nullptr);

    // 8. Logout clears session and cancels pending kB request; late reply for kB is dropped
    uint64_t userBTicketKB = h.lastTicketByKey["kB"];
    h.sync(page2, "", {});
    assert(!page2.isLoading());
    assert(h.cache.empty());
    assert(!h.deliver(page2, userBTicketKB, "kB", "stale_after_logout"));
    assert(h.cache.find("kB") == nullptr);

    assert(h.fetchCount == 16 && h.cancelCount == 5);
    std::cout << "cart_listing_state_test passed (total fetches=" << h.fetchCount
              << ", cancels=" << h.cancelCount << ")\n";
    return 0;
}
