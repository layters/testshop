#include "value_loader.hpp"

#include "../core/protocol/transport/client.hpp"
#include "../core/protocol/rpc/protobuf.hpp"
#include "../core/tools/logger.hpp"

#include <algorithm>
#include <memory>

namespace {
constexpr std::chrono::minutes LOADER_REFRESH_INTERVAL{5}; // Values from other nodes are requested again after this time
}

namespace neroshop {

//-----------------------------------------------------------------------------

ValueLoader::ValueLoader(Callback callback, uint16_t port, int threadCount, size_t maxValues, int timeout)
    : callback(std::move(callback)), port(port), maxValues(maxValues), timeout(timeout) {
    // The first thread never waits for other nodes. At least one more is needed for network requests.
    for (int i = 0; i < std::max(2, threadCount); ++i) {
        threads.emplace_back([this, i] { run(i == 0); });
    }
}

//-----------------------------------------------------------------------------

ValueLoader::~ValueLoader() {
    {
        std::scoped_lock lock(mutex);
        stopped = true;
        for (auto * client : clients) client->shutdown(); // Ends their requests
    }
    cv.notify_all();
    for (auto& thread : threads) thread.join();
}

//-----------------------------------------------------------------------------

std::string ValueLoader::load(const std::string& key, Callback onReply) {
    std::scoped_lock lock(mutex);
    ++wanted[key];
    if (onReply) replies[key] = std::move(onReply);
    if (pending.insert(key).second) {
        local_queue.push_back(key);
        cv.notify_all();
    }
    auto it = values.find(key);
    return (it != values.end()) ? it->second.text : "";
}

//-----------------------------------------------------------------------------

void ValueLoader::cancel(const std::string& key) {
    std::scoped_lock lock(mutex);
    auto it = wanted.find(key);
    if (it == wanted.end() || --it->second > 0) return;
    wanted.erase(it);
    replies.erase(key);
    auto active = image_clients.find(key);
    if (active != image_clients.end() && active->second) {
        active->second->shutdown();
        active->second = nullptr;
    }
}

//-----------------------------------------------------------------------------

void ValueLoader::run(bool is_first) {
    std::unique_ptr<Client> client;

    std::unique_lock<std::mutex> lock(mutex);
    while (true) {
        // Until the daemon is up only the first thread tries to connect
        cv.wait(lock, [&] {
            return stopped || ((is_first || connected) && (!local_queue.empty() || (!is_first && !network_queue.empty())));
        });
        if (stopped) break;

        const bool local = !local_queue.empty();
        auto& queue = local ? local_queue : network_queue;
        const std::string key = queue.front();
        queue.pop_front();
        if (wanted.count(key) == 0) { // Cancelled
            pending.erase(key);
            continue;
        }

        std::string value;
        Result result = Result::NoReply;
        lock.unlock();
        const bool sent = request(client, key, local, value, result);
        lock.lock();
        if (stopped) break;

        auto active = image_clients.find(key);
        if (active != image_clients.end()) {
            const bool cancelled = !active->second;
            image_clients.erase(active);
            if (cancelled) {
                // A new view may have asked for the same key while shutdown
                // was waking this worker. It needs a fresh connection.
                clients.erase(client.get());
                client.reset();
                if (wanted.count(key)) local_queue.push_back(key);
                else pending.erase(key);
                cv.notify_all();
                continue;
            }
        }
        if (sent && result == Result::NoReply) {
            clients.erase(client.get());
            client.reset(); // Don't use a late reply for the next request.
        }
        // Images have their own retry timer. A failed connection must not
        // leave the other workers asleep with only network requests queued.
        const bool image = !maxValues && key.compare(0, 6, "image:") == 0;
        if (sent || !image) connected = sent;
        if (!sent && !image) {
            local_queue.push_front(key);
            cv.notify_all(); // Only the first worker can reconnect while connected is false.
            cv.wait_for(lock, std::chrono::seconds(1), [&] { return stopped; });
            continue;
        }
        cv.notify_all();

        auto it = values.find(key);
        if (local && result != Result::Found && !(image && result == Result::NoReply)) {
            // If our own node had it before, it was probably removed
            if (it == values.end() || it->second.local || std::chrono::steady_clock::now() - it->second.time > LOADER_REFRESH_INTERVAL) {
                network_queue.push_back(key);
                continue;
            }
            value = it->second.text; // From another node, but still new
            result = Result::Found;
        } else if (result == Result::Found && maxValues) {
            if (values.size() >= maxValues) values.clear();
            values[key] = Value{ value, std::chrono::steady_clock::now(), local };
        } else if (result == Result::NotFound) {
            values.erase(key);
        }
        pending.erase(key);
        auto reply = replies.extract(key);

        lock.unlock();
        if (reply) reply.mapped()(key, value, result);
        else if (callback) callback(key, value, result);
        lock.lock();
    }

    if (client) clients.erase(client.get()); // Still locked, so the destructor can't use it anymore
}

//-----------------------------------------------------------------------------

// Returns false if there is no connection to the daemon
bool ValueLoader::request(std::unique_ptr<Client>& client, const std::string& key, bool local, std::string& value, Result& result) {
    if (!client) {
        auto new_client = std::make_unique<Client>();
        if (!new_client->connect(port, "127.0.0.1")) return false;
        std::scoped_lock lock(mutex);
        if (stopped) return false;
        client = std::move(new_client);
        clients.insert(client.get());
    }

    std::vector<uint8_t> response;
    if (!maxValues && key.compare(0, 6, "image:") == 0) {
        std::scoped_lock lock(mutex);
        if (stopped || !wanted.count(key)) {
            image_clients[key] = nullptr;
            return true;
        }
        image_clients[key] = client.get();
    }
    if (local) client->get_local(key, response);
    else client->get(key, response, timeout);

    #if defined(NEROSHOP_USE_PROTOBUF)
    neroshop::DhtMessage resp_msg;
    if (!response.empty() && resp_msg.ParseFromArray(response.data(), static_cast<int>(response.size()))) {
        if (resp_msg.has_error()) {
            result = Result::NotFound; // The seller may just be offline, so the key is not removed
        } else {
            const auto& data_map = resp_msg.response().response().data();
            auto it = data_map.find("value");
            if (it != data_map.end()) {
                value = it->second;
                result = Result::Found;
            }
        }
    }
    #endif

    return true;
}

//-----------------------------------------------------------------------------

}
