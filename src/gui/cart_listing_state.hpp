#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace neroshop {

enum class CartListingStatus { Loading, Checking, Ready, Unknown, Unavailable };

inline const char* cartListingStatusName(CartListingStatus status) {
    switch (status) {
    case CartListingStatus::Loading: return "loading";
    case CartListingStatus::Checking: return "checking";
    case CartListingStatus::Ready: return "ready";
    case CartListingStatus::Unavailable: return "unavailable";
    case CartListingStatus::Unknown: return "unknown";
    }
    return "unknown";
}

template <typename T>
class CartListingSessionCache {
public:
    void switchSession(const std::string& nextSession) {
        if (nextSession != sessionId_) {
            sessionId_ = nextSession;
            entries_.clear();
        }
    }
    const T* find(const std::string& key) const {
        auto it = entries_.find(key);
        return it == entries_.end() ? nullptr : &it->second;
    }
    bool empty() const { return entries_.empty(); }
    void put(const std::string& key, T value) { entries_[key] = std::move(value); }
    void erase(const std::string& key) { entries_.erase(key); }
private:
    std::string sessionId_;
    std::unordered_map<std::string, T> entries_;
};

struct CartListingSyncResult {
    std::vector<std::string> removed, toFetch;
    std::vector<uint64_t> cancelTickets;
};

// A key enters the page once per visit. A cached value changes what we show
// while waiting, never whether we ask. A removed key loses its ticket.
class CartListingTracker {
public:
    std::vector<uint64_t> resetSession(const std::string& nextSession) {
        auto tickets = activeTickets();
        sessionId_ = nextSession;
        status_.clear();
        pending_.clear();
        return tickets;
    }
    const std::string& sessionId() const { return sessionId_; }
    bool isLoading() const { return !pending_.empty(); }

    template <typename IsCached>
    CartListingSyncResult syncKeys(const std::vector<std::string>& nextKeys, IsCached isCached) {
        CartListingSyncResult res;
        std::unordered_set<std::string> target(nextKeys.begin(), nextKeys.end());
        target.erase("");
        for (auto it = status_.begin(); it != status_.end(); ) {
            if (!target.count(it->first)) {
                res.removed.push_back(it->first);
                if (auto pit = pending_.find(it->first); pit != pending_.end()) {
                    res.cancelTickets.push_back(pit->second);
                    pending_.erase(pit);
                }
                it = status_.erase(it);
            } else {
                ++it;
            }
        }
        for (const auto& key : nextKeys) {
            if (key.empty() || status_.count(key)) continue;
            const bool cached = isCached(key);
            status_[key] = cached ? CartListingStatus::Checking : CartListingStatus::Loading;
            res.toFetch.push_back(key);
        }
        return res;
    }

    void registerTicket(const std::string& key, uint64_t ticket) {
        if (!status_.count(key) || ticket == 0) return;
        pending_[key] = ticket;
    }

    bool accepts(uint64_t ticket, const std::string& key) const {
        auto it = pending_.find(key);
        return it != pending_.end() && it->second == ticket;
    }

    template <typename T>
    bool onReply(uint64_t ticket, const std::string& key, CartListingSessionCache<T>& cache,
                 const T* listing, bool expired = false) {
        if (!accepts(ticket, key)) return false;
        pending_.erase(key);
        if (!listing) {
            status_[key] = CartListingStatus::Unknown;
        } else if (expired) {
            status_[key] = CartListingStatus::Unavailable;
            cache.erase(key);
        } else {
            status_[key] = CartListingStatus::Ready;
            cache.put(key, *listing);
        }
        return true;
    }

    std::vector<std::string> retryKeys() const {
        std::vector<std::string> retry;
        for (const auto& [key, status] : status_) {
            if ((status == CartListingStatus::Unknown || status == CartListingStatus::Unavailable)
                && !pending_.count(key)) retry.push_back(key);
        }
        return retry;
    }

    std::vector<uint64_t> activeTickets() const {
        std::vector<uint64_t> tickets;
        tickets.reserve(pending_.size());
        for (const auto& kv : pending_) tickets.push_back(kv.second);
        return tickets;
    }

    CartListingStatus statusOf(const std::string& key) const {
        auto it = status_.find(key);
        return it == status_.end() ? CartListingStatus::Unknown : it->second;
    }
private:
    std::string sessionId_;
    std::unordered_map<std::string, CartListingStatus> status_;
    std::unordered_map<std::string, uint64_t> pending_;
};

} // namespace neroshop
