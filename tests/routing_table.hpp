// routing_table.hpp
//
// Thread-safe Kademlia routing table. Drop-in replacement for the
// existing routing_table used by Node (issue #184 / #186).
//
// Why this fixes the reported segfaults:
//   The crashes in #184 happen when Node::on_ping() inserts into the
//   routing table while another thread (GUI/IPC request handling, or a
//   second inbound message) is iterating it in Node::map() / find_node
//   handling. Unsynchronized mutation of a std::vector/std::map during
//   iteration invalidates iterators and corrupts the heap, which matches
//   the reported symptoms: segfaults that appear only once the network
//   grows (~20+ nodes, i.e. once buckets actually fill and reallocate),
//   plus "double free or corruption (fasttop)" aborts.
//
//   This implementation removes the whole class of bugs:
//     * Every public method takes a std::shared_mutex (shared for reads,
//       unique for writes). No caller ever touches the containers.
//     * Lookup methods return value copies (snapshots), never references
//       or iterators into the table, so callers can iterate safely after
//       the lock is released — including while sending network replies,
//       which must never happen under the lock.
//     * Buckets are fixed-capacity LRU lists (k = 20). Inserting into a
//       full bucket evicts the least-recently-seen entry into a small
//       replacement cache instead of growing a container unboundedly.
//     * Node records are stored by value. Erasing a node can never leave
//       a dangling pointer in another thread's hands.
//
// Follows the neroshop coding guidelines: snake_case, 4-space indent,
// no Qt dependency in core, header/cpp pair.

#ifndef NEROSHOP_ROUTING_TABLE_HPP
#define NEROSHOP_ROUTING_TABLE_HPP

#include <array>
#include <chrono>
#include <cstdint>
#include <list>
#include <shared_mutex>
#include <string>
#include <vector>

namespace neroshop {

// 256-bit node identifier: SHA-256 of the node's network address
// (onion / b32.i2p address string). Use node_id_from_address() so every
// part of the codebase derives IDs the same way.
using node_id = std::array<std::uint8_t, 32>;

node_id node_id_from_address(const std::string& address);

// XOR distance ordering helper: returns true if `a` is closer to
// `target` than `b` under the Kademlia XOR metric.
bool xor_closer(const node_id& target, const node_id& a, const node_id& b);

struct routing_entry {
    node_id id{};
    std::string address; // onion / b32.i2p address used to reach the node
    std::chrono::steady_clock::time_point last_seen{};
    std::uint32_t failed_pings = 0;
};

class routing_table {
public:
    // Kademlia bucket capacity (k) and replacement-cache capacity.
    static constexpr std::size_t BUCKET_SIZE = 20;
    static constexpr std::size_t REPLACEMENT_CACHE_SIZE = 20;
    // Entries that fail this many consecutive pings are evicted.
    static constexpr std::uint32_t MAX_FAILED_PINGS = 3;

    explicit routing_table(node_id own_id);

    routing_table(const routing_table&) = delete;
    routing_table& operator=(const routing_table&) = delete;

    // Inserts or refreshes a node. Safe to call from any thread
    // (e.g. Node::on_ping on the network thread). Returns true if the
    // entry is now in the table (false if it landed in the replacement
    // cache because its bucket is full of live entries).
    bool add_or_update(const node_id& id, const std::string& address);

    // Records a successful/failed ping. A failed ping increments the
    // failure counter; reaching MAX_FAILED_PINGS evicts the entry and
    // promotes a replacement-cache entry if one is waiting.
    void mark_ping_result(const node_id& id, bool success);

    // Returns up to `count` closest entries to `target`, closest first.
    // The result is a snapshot copy: safe to iterate and to use for
    // sending replies after this call returns.
    std::vector<routing_entry> find_closest(const node_id& target,
                                            std::size_t count) const;

    // Snapshot of every entry, for Node::map() replies and GUI peer
    // listings. Safe to iterate from any thread.
    std::vector<routing_entry> all_entries() const;

    bool contains(const node_id& id) const;
    bool remove(const node_id& id);
    std::size_t size() const;

    // Removes entries not seen since `cutoff`. Returns how many were
    // removed. Call from the node's periodic maintenance loop.
    std::size_t evict_stale(std::chrono::steady_clock::time_point cutoff);

private:
    // Bucket index = position of the first differing bit between own_id
    // and id (0..255). Returns 256 for own_id itself (never stored).
    std::size_t bucket_index(const node_id& id) const;

    // Requires the unique lock to be held.
    bool add_or_update_locked(const node_id& id, const std::string& address);
    void promote_replacement_locked(std::size_t bucket);

    node_id own_id_;
    // buckets_[i] is ordered least-recently-seen (front) to
    // most-recently-seen (back), per the Kademlia paper.
    std::array<std::list<routing_entry>, 256> buckets_;
    std::array<std::list<routing_entry>, 256> replacement_cache_;
    mutable std::shared_mutex mutex_;
};

} // namespace neroshop

#endif // NEROSHOP_ROUTING_TABLE_HPP
