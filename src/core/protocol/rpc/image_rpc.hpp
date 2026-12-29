#pragma once

#include "../p2p/node.hpp"
#include "../../market/image_transfer.hpp"
#include "../../market/image_timeouts.hpp"

#include <chrono>
#include <condition_variable>
#include <functional>
#include <list>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <random>
#include <thread>

namespace neroshop::images {

inline bool provider_address(std::string_view address, std::uint32_t port) {
    return port > 0 && port <= 65535 && address.size() == 62 && address.substr(56) == ".onion" &&
           address.substr(0, 56).find_first_not_of("abcdefghijklmnopqrstuvwxyz234567") == std::string_view::npos;
}

// One download per onion at a time: the next photo of the same seller waits its turn.
// These limits and the failure history are independent of normal DHT requests.
class DownloadPool {
public:
    using Clock = std::chrono::steady_clock;
    using Time = Clock::time_point;
    explicit DownloadPool(std::function<Time()> clock = Clock::now) : now(std::move(clock)) {}
    const std::function<Time()> now;

    // Limit the number of IPC requests in discovery, in line or downloading.
    class Download {
    public:
        explicit Download(DownloadPool& pool) : pool(pool) {
            std::lock_guard lock(pool.mutex);
            if (pool.active < 8) {
                ++pool.active;
                acquired = true;
            }
        }
        Download(const Download&) = delete;
        Download& operator=(const Download&) = delete;
        ~Download() {
            std::lock_guard lock(pool.mutex);
            if (acquired) --pool.active;
        }
        explicit operator bool() const { return acquired; }
    private:
        DownloadPool& pool;
        bool acquired = false;
    };

    // A peer supplies its own onion name. Use a single rolling window across
    // all peers, before database or disk access, with no per-peer state.
    class Upload {
    public:
        explicit Upload(DownloadPool& pool) : pool(pool) {
            std::lock_guard lock(pool.mutex);
            const auto now = pool.now();
            while (!pool.starts.empty() && now - pool.starts.front() >= std::chrono::seconds(1))
                pool.starts.pop_front();
            if (pool.uploads >= 4 || pool.starts.size() >= 48) return;
            pool.starts.push_back(now);
            ++pool.uploads;
            acquired = true;
        }
        Upload(const Upload&) = delete;
        Upload& operator=(const Upload&) = delete;
        ~Upload() {
            if (!acquired) return;
            std::lock_guard lock(pool.mutex);
            --pool.uploads;
        }
        explicit operator bool() const { return acquired; }
    private:
        DownloadPool& pool;
        bool acquired = false;
    };

    class Slot {
    public:
        Slot(DownloadPool& pool, std::string address, std::string manifest)
            : pool(pool), address(std::move(address)), manifest(std::move(manifest)) {
            std::lock_guard lock(pool.mutex);
            pool.queue.push_back(this);
        }
        Slot(const Slot&) = delete;
        Slot& operator=(const Slot&) = delete;
        ~Slot() {
            std::lock_guard lock(pool.mutex);
            release();
        }

        // Only earlier requests for this onion can hold us up. Enqueue in
        // the constructor so cancellation and exceptions also unlink us.
        bool wait(const std::function<bool()>& stop) {
            std::unique_lock lock(pool.mutex);
            while (!stop()) {
                if (result) return true;
                auto first = std::find_if(pool.queue.begin(), pool.queue.end(),
                    [&](const Slot* s) { return s->address == address; });
                if (*first == this) {
                    auto old = pool.retry.find(address);
                    if (old != pool.retry.end()) {
                        if (pool.now() < old->second) return false;
                        pool.retry.erase(old);
                    }
                    return true;
                }
                pool.freed.wait_for(lock, std::chrono::milliseconds(50));
            }
            return false;
        }

        // Hand off verified bytes and release in one step. No copy if
        // nobody else asked this provider for the same photo.
        void finish(const std::string& image) {
            std::lock_guard lock(pool.mutex);
            std::shared_ptr<const std::string> shared;
            for (auto* other : pool.queue) {
                if (other == this || other->address != address || other->manifest != manifest) continue;
                if (!shared) shared = std::make_shared<const std::string>(image);
                other->result = shared;
            }
            release();
        }
        std::shared_ptr<const std::string> result;

        void backoff() {
            std::lock_guard lock(pool.mutex);
            if (pool.retry.size() >= 128) {
                auto oldest = std::min_element(pool.retry.begin(), pool.retry.end(),
                    [](const auto& a, const auto& b) { return a.second < b.second; });
                pool.retry.erase(oldest);
            }
            pool.retry[address] = pool.now() + std::chrono::seconds(10);
        }
    private:
        DownloadPool& pool;
        const std::string address, manifest;
        bool released = false;
        void release() {
            if (released) return;
            released = true;
            pool.queue.remove(this);
            pool.freed.notify_all();
        }
    };

private:
    std::mutex mutex;
    std::condition_variable freed;
    int active = 0, uploads = 0;
    std::deque<Time> starts;
    std::list<Slot*> queue;
    std::map<std::string, Time> retry;
};

inline DownloadPool& daemon_downloads() {
    static DownloadPool pool;
    return pool;
}

// Only our own GUI can initiate a download. A peer can read one published chunk.
template<class Node, class Args>
std::string dispatch(Node& node, const std::string& method, const Args& args, bool ipc,
                     const std::filesystem::path& listings,
                     const std::function<bool()>& cancelled = {},
                     DownloadPool& pool = daemon_downloads()) {
    const auto key = args.find("key");
    Request request;
    if (key == args.end() || !parse_key(key->second, request)) return {};
    const bool tor = node.get_network_type() == NetworkType::Tor;
    if (!ipc) {
        const auto offset = args.find("offset");
        if (!tor || method != "get_image" || offset == args.end()) return {};
        DownloadPool::Upload upload(pool);
        if (!upload) return "!busy";
        return serve(request, offset->second, node.get_cached(request.listing), listings);
    }
    if (method != "get") return {};
    auto image = local(request, node.get_cached(request.listing), listings);
    if (!image.empty() || !tor || args.count("local")) return image;

    const std::function<bool()> stopped = [&] {
        return !node.is_running() || (cancelled && cancelled());
    };
    DownloadPool::Download download(pool);
    if (!download || stopped()) return {};

    // At 20 KiB/s, 2 MiB encoded as 22 base64 blocks takes 136.53 s before
    // framing and round trips. Limit both the whole transfer and each block.
    using namespace std::chrono;
    const auto limit = pool.now() + queue_timeout + transfer_timeout + discovery_timeout;
    auto deadline = limit;
    steady_clock::duration waiting = queue_timeout;
    const auto manifest = encode(request.manifest);
    std::set<std::string> tried;
    for (bool discover : {false, true}) {
        if (stopped() || pool.now() >= deadline || tried.size() >= 4) break;
        const auto lookup = std::min(deadline, pool.now() + discovery_timeout);
        const auto peers = discover ? node.send_get_providers(request.listing, lookup, stopped)
                                    : node.get_providers(request.listing);
        bool attempted = false;
        for (const auto& peer : peers) {
            if (stopped() || pool.now() >= deadline || tried.size() >= 4) break;
            if (!provider_address(peer.address, peer.port) || peer.address == node.get_address() ||
                !tried.insert(peer.address).second) continue;

            const auto queued = pool.now();
            DownloadPool::Slot provider(pool, peer.address, manifest);
            const bool available = provider.wait([&] { return stopped() || pool.now() - queued >= waiting; });
            const auto ready = pool.now();
            const auto delay = ready - queued;
            if (stopped() || delay >= waiting || ready >= limit) return {};
            waiting -= delay;

            // Start the 180 s clock at the first slot. On fallback only
            // pause that clock for queue time, never restart it.
            deadline = std::min({limit, deadline + delay, ready + transfer_timeout});
            if (ready >= deadline) return {};
            if (!available) continue;
            if (provider.result) return *provider.result;
            attempted = true;
            bool backoff = false, retried = false;
            image = receive(request, [&](std::size_t offset) {
                for (int busy = 0; !stopped() && pool.now() < deadline;) {
                    const auto until = std::min(deadline, pool.now() + seconds(20));
                    auto reply = node.send_get_image(peer, key->second, offset, until, stopped);
                    // After progress, retry one stalled block with a fresh tid.
                    if (!reply && offset && !retried && pool.now() >= until) {
                        retried = true;
                        continue;
                    }
                    if (!reply || pool.now() >= until) {
                        backoff = offset == 0 && pool.now() < until;
                        break;
                    }
                    // A non-base64 marker keeps a busy response distinct from a miss.
                    if (*reply != "!busy") return std::move(*reply);
                    if (++busy > 3) break;
                    thread_local std::mt19937 rng(std::random_device{}());
                    const auto retry = steady_clock::now() + milliseconds(
                        std::uniform_int_distribution<int>(250, 500)(rng) * busy);
                    while (steady_clock::now() < retry && !stopped() && pool.now() < deadline)
                        std::this_thread::sleep_for(milliseconds(50));
                }
                return std::string{};
            });
            if (stopped()) return {};
            if (backoff) provider.backoff();
            else if (!image.empty() && pool.now() < deadline) {
                provider.finish(image);
                return image;
            }
        }
        // Avoid another discovery timeout if all known providers are cooling down.
        if (!attempted && !tried.empty()) break;
    }
    return {};
}

} // namespace neroshop::images
