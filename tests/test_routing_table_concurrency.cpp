// test_routing_table_concurrency.cpp
//
// Reproduces the #184 failure mode (concurrent routing-table mutation
// during iteration) against the new thread-safe routing_table and
// verifies the fix under ThreadSanitizer + AddressSanitizer.
//
// Build & run (TSan and ASan cannot be combined; run both):
//   g++ -std=c++17 -Wall -Wextra -g -fsanitize=thread test_routing_table_concurrency.cpp routing_table.cpp -lcrypto -pthread -o test_rt_tsan
//   ./test_rt_tsan
//   g++ -std=c++17 -Wall -Wextra -g -fsanitize=address,undefined test_routing_table_concurrency.cpp routing_table.cpp -lcrypto -pthread -o test_rt_asan
//   ./test_rt_asan
//
// Expected: all PASS lines, no sanitizer reports, exit 0. The same
// workload against an unsynchronized std::vector-based table (the old
// pattern) reports data races under TSan and typically segfaults or
// aborts with heap corruption once buckets start reallocating — the
// "20+ nodes" symptom from the issue.

#include "routing_table.hpp"

#include <atomic>
#include <cassert>
#include <cstdio>
#include <thread>
#include <vector>

namespace {

neroshop::node_id make_id(std::uint32_t n) {
    // Spread IDs across buckets the way hashed onion/b32 addresses do.
    return neroshop::node_id_from_address("node-" + std::to_string(n) + ".b32.i2p");
}

} // namespace

int main() {
    using namespace neroshop;

    // 1. Basic insert / lookup / closest ordering. IDs are crafted with
    //    a single set bit so each lands in its own bucket (hashed IDs
    //    cluster in low buckets and would hit the k=20 cap).
    {
        node_id own{};
        own.fill(0);
        routing_table table(own);
        auto bit_id = [](int bit) {
            node_id id{};
            id.fill(0);
            id[bit / 8] = static_cast<std::uint8_t>(0x80 >> (bit % 8));
            return id;
        };
        for (int i = 0; i < 50; ++i) {
            table.add_or_update(bit_id(i), "addr-" + std::to_string(i));
        }
        assert(table.size() == 50);
        assert(table.contains(bit_id(25)));
        assert(!table.contains(bit_id(200)));
        auto closest = table.find_closest(bit_id(25), 5);
        assert(closest.size() == 5);
        assert(closest.front().id == bit_id(25)); // distance 0 sorts first
        for (std::size_t i = 1; i < closest.size(); ++i) {
            assert(!xor_closer(bit_id(25), closest[i].id, closest[i - 1].id));
        }
        std::printf("PASS 1: insert, lookup, XOR-closest ordering\n");
    }

    // 2. Bucket capacity + replacement cache promotion on eviction.
    {
        routing_table table(make_id(0));
        // Force many IDs into one bucket by using IDs that share the
        // first differing bit position relative to own_id: craft IDs
        // directly instead of hashing.
        node_id own{};
        own.fill(0);
        routing_table t2(own);
        auto crafted = [](std::uint8_t last) {
            node_id id{};
            id.fill(0);
            id[0] = 0x80; // first differing bit = 0 for all of these
            id[31] = last;
            return id;
        };
        for (int i = 0; i < 25; ++i) {
            t2.add_or_update(crafted(static_cast<std::uint8_t>(i)), "a");
        }
        assert(t2.size() == routing_table::BUCKET_SIZE); // 20 live, 5 cached
        // Evict one live entry via failed pings; a cached entry promotes.
        t2.mark_ping_result(crafted(0), false);
        t2.mark_ping_result(crafted(0), false);
        t2.mark_ping_result(crafted(0), false);
        assert(t2.size() == routing_table::BUCKET_SIZE);
        assert(!t2.contains(crafted(0)));
        std::printf("PASS 2: bucket cap, ping eviction, replacement promotion\n");
    }

    // 3. The #184 workload: writers inserting (on_ping path) while
    //    readers iterate snapshots (map/find_node path), plus removers.
    {
        routing_table table(make_id(0));
        constexpr int kWriters = 4;
        constexpr int kReaders = 4;
        constexpr int kOpsPerThread = 50000;
        std::atomic<bool> stop{false};
        std::atomic<long> reads_done{0};

        std::vector<std::thread> threads;
        for (int w = 0; w < kWriters; ++w) {
            threads.emplace_back([&, w] {
                for (int i = 0; i < kOpsPerThread && !stop.load(); ++i) {
                    const std::uint32_t n =
                        static_cast<std::uint32_t>(w * kOpsPerThread + i) % 500 + 1;
                    table.add_or_update(make_id(n), "addr-" + std::to_string(n));
                    if (i % 7 == 0) {
                        table.mark_ping_result(make_id(n), i % 14 != 0);
                    }
                    if (i % 11 == 0) {
                        table.remove(make_id(n));
                    }
                }
            });
        }
        for (int r = 0; r < kReaders; ++r) {
            threads.emplace_back([&] {
                for (int i = 0; i < kOpsPerThread && !stop.load(); ++i) {
                    // map()-style full snapshot iteration
                    auto snapshot = table.all_entries();
                    std::size_t checksum = 0;
                    for (const auto& e : snapshot) {
                        checksum += e.address.size() + e.id[0];
                    }
                    assert(checksum > 0 || snapshot.empty());
                    // find_node-style closest lookup
                    auto closest = table.find_closest(make_id(42), 20);
                    assert(closest.size() <= 20);
                    reads_done.fetch_add(1);
                }
            });
        }
        for (auto& t : threads) {
            t.join();
        }
        std::printf("PASS 3: %d writers + %d readers x %d ops, no races/crashes\n",
                    kWriters, kReaders, kOpsPerThread);
    }

    // 4. Stale eviction.
    {
        routing_table table(make_id(0));
        table.add_or_update(make_id(1), "a1");
        auto future = std::chrono::steady_clock::now() + std::chrono::hours(1);
        assert(table.evict_stale(future) == 1);
        assert(table.size() == 0);
        std::printf("PASS 4: stale eviction\n");
    }

    std::printf("ALL TESTS PASSED\n");
    return 0;
}
