// routing_table.cpp — see routing_table.hpp for the design rationale.

#include "routing_table.hpp"

#include <algorithm>
#include <mutex>

#include <openssl/sha.h>

namespace neroshop {

node_id node_id_from_address(const std::string& address) {
    node_id id{};
    SHA256(reinterpret_cast<const std::uint8_t*>(address.data()), address.size(),
           id.data());
    return id;
}

bool xor_closer(const node_id& target, const node_id& a, const node_id& b) {
    for (std::size_t i = 0; i < target.size(); ++i) {
        const std::uint8_t da = static_cast<std::uint8_t>(a[i] ^ target[i]);
        const std::uint8_t db = static_cast<std::uint8_t>(b[i] ^ target[i]);
        if (da != db) {
            return da < db;
        }
    }
    return false; // equal distance
}

routing_table::routing_table(node_id own_id) : own_id_(own_id) {}

std::size_t routing_table::bucket_index(const node_id& id) const {
    for (std::size_t i = 0; i < own_id_.size(); ++i) {
        const std::uint8_t diff = static_cast<std::uint8_t>(own_id_[i] ^ id[i]);
        if (diff != 0) {
            // Position of the most significant set bit.
            int bit = 7;
            while (bit > 0 && ((diff >> bit) & 1) == 0) {
                --bit;
            }
            return i * 8 + static_cast<std::size_t>(7 - bit);
        }
    }
    return 256; // own id
}

bool routing_table::add_or_update_locked(const node_id& id, const std::string& address) {
    const std::size_t bucket = bucket_index(id);
    if (bucket >= 256) {
        return false; // never store ourselves
    }
    auto& entries = buckets_[bucket];
    const auto now = std::chrono::steady_clock::now();

    for (auto it = entries.begin(); it != entries.end(); ++it) {
        if (it->id == id) {
            it->address = address;
            it->last_seen = now;
            it->failed_pings = 0;
            // Move to the back: most-recently-seen.
            entries.splice(entries.end(), entries, it);
            return true;
        }
    }

    routing_entry entry;
    entry.id = id;
    entry.address = address;
    entry.last_seen = now;

    if (entries.size() < BUCKET_SIZE) {
        entries.push_back(entry);
        return true;
    }

    // Bucket full of live entries: park the newcomer in the replacement
    // cache (Kademlia §4.1). It is promoted when a live entry is evicted.
    auto& cache = replacement_cache_[bucket];
    for (auto it = cache.begin(); it != cache.end(); ++it) {
        if (it->id == id) {
            it->address = address;
            it->last_seen = now;
            cache.splice(cache.end(), cache, it);
            return false;
        }
    }
    cache.push_back(entry);
    while (cache.size() > REPLACEMENT_CACHE_SIZE) {
        cache.pop_front();
    }
    return false;
}

bool routing_table::add_or_update(const node_id& id, const std::string& address) {
    std::unique_lock<std::shared_mutex> lock(mutex_);
    return add_or_update_locked(id, address);
}

void routing_table::promote_replacement_locked(std::size_t bucket) {
    auto& cache = replacement_cache_[bucket];
    if (cache.empty() || buckets_[bucket].size() >= BUCKET_SIZE) {
        return;
    }
    buckets_[bucket].push_back(cache.back());
    cache.pop_back();
}

void routing_table::mark_ping_result(const node_id& id, bool success) {
    std::unique_lock<std::shared_mutex> lock(mutex_);
    const std::size_t bucket = bucket_index(id);
    if (bucket >= 256) {
        return;
    }
    auto& entries = buckets_[bucket];
    for (auto it = entries.begin(); it != entries.end(); ++it) {
        if (it->id != id) {
            continue;
        }
        if (success) {
            it->failed_pings = 0;
            it->last_seen = std::chrono::steady_clock::now();
            entries.splice(entries.end(), entries, it);
        } else if (++it->failed_pings >= MAX_FAILED_PINGS) {
            entries.erase(it);
            promote_replacement_locked(bucket);
        }
        return;
    }
}

std::vector<routing_entry> routing_table::find_closest(const node_id& target,
                                                       std::size_t count) const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    std::vector<routing_entry> result;
    result.reserve(count);
    // Collect every entry, then partial-sort by XOR distance. Table
    // sizes here are small (<= 256 * 20), so a full collect is cheap
    // and keeps the code obviously correct.
    std::vector<routing_entry> all;
    for (const auto& bucket : buckets_) {
        all.insert(all.end(), bucket.begin(), bucket.end());
    }
    const std::size_t take = std::min(count, all.size());
    std::partial_sort(all.begin(), all.begin() + take, all.end(),
                      [&target](const routing_entry& a, const routing_entry& b) {
                          return xor_closer(target, a.id, b.id);
                      });
    result.assign(all.begin(), all.begin() + take);
    return result;
}

std::vector<routing_entry> routing_table::all_entries() const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    std::vector<routing_entry> result;
    for (const auto& bucket : buckets_) {
        result.insert(result.end(), bucket.begin(), bucket.end());
    }
    return result;
}

bool routing_table::contains(const node_id& id) const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    const std::size_t bucket = bucket_index(id);
    if (bucket >= 256) {
        return false;
    }
    for (const auto& entry : buckets_[bucket]) {
        if (entry.id == id) {
            return true;
        }
    }
    return false;
}

bool routing_table::remove(const node_id& id) {
    std::unique_lock<std::shared_mutex> lock(mutex_);
    const std::size_t bucket = bucket_index(id);
    if (bucket >= 256) {
        return false;
    }
    auto& entries = buckets_[bucket];
    for (auto it = entries.begin(); it != entries.end(); ++it) {
        if (it->id == id) {
            entries.erase(it);
            promote_replacement_locked(bucket);
            return true;
        }
    }
    return false;
}

std::size_t routing_table::size() const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    std::size_t total = 0;
    for (const auto& bucket : buckets_) {
        total += bucket.size();
    }
    return total;
}

std::size_t routing_table::evict_stale(std::chrono::steady_clock::time_point cutoff) {
    std::unique_lock<std::shared_mutex> lock(mutex_);
    std::size_t removed = 0;
    for (std::size_t b = 0; b < buckets_.size(); ++b) {
        auto& entries = buckets_[b];
        for (auto it = entries.begin(); it != entries.end();) {
            if (it->last_seen < cutoff) {
                it = entries.erase(it);
                ++removed;
            } else {
                ++it;
            }
        }
        while (entries.size() < BUCKET_SIZE && !replacement_cache_[b].empty()) {
            promote_replacement_locked(b);
        }
    }
    return removed;
}

} // namespace neroshop
