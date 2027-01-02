#pragma once

#include "../../tools/thread_pool.hpp"

#include <map>
#include <memory>

namespace neroshop {

class Socks5Client;

// Photo requests can wait behind a slow buyer. They keep their own workers and
// a short queue, so they never use up the space that other messages need.
class TorUploads {
    using Peer = std::weak_ptr<Socks5Client>;
    std::mutex mutex;
    std::map<Peer, int, std::owner_less<Peer>> waiting; // Queued or being sent, by connection
    std::size_t total = 0;
    ThreadPool pool; // Last, its workers use the counts above

public:
    explicit TorUploads(std::size_t threads = 4) : pool(threads) {}

    // A buyer sends one request at a time, and one more if a block got stuck.
    // The task must not throw.
    bool enqueue(const Peer& peer, std::function<void()> task) {
        {
            std::lock_guard<std::mutex> lock(mutex);
            if (total >= 64) return false;
            int& count = waiting[peer];
            if (count >= 2) return false;
            ++count;
            ++total;
        }
        pool.enqueue([this, peer, task = std::move(task)] {
            task();
            std::lock_guard<std::mutex> lock(mutex);
            --total;
            auto it = waiting.find(peer);
            if (--it->second == 0) waiting.erase(it);
        });
        return true;
    }
};

} // namespace neroshop
