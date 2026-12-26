#include "value_loader.hpp"

#include "../core/protocol/transport/client.hpp"
#include "../core/protocol/rpc/protobuf.hpp"
#include "../core/tools/logger.hpp"

#include <algorithm>
#include <memory>

namespace {
constexpr int LOADER_THREADS = 6; // The first one never waits for other nodes
constexpr int LOADER_TIMEOUT = 60000; // In milliseconds. The daemon needs this long if it has to ask many nodes that are offline
constexpr size_t LOADER_MAX_VALUES = 5000;
constexpr std::chrono::minutes LOADER_REFRESH_INTERVAL{5}; // Values from other nodes are requested again after this time
}

namespace neroshop {

//-----------------------------------------------------------------------------

ValueLoader::ValueLoader(Callback callback, uint16_t port) : callback(std::move(callback)), port(port) {
    for (int i = 0; i < LOADER_THREADS; ++i) {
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

std::string ValueLoader::load(const std::string& key) {
    std::scoped_lock lock(mutex);
    ++wanted[key];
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
    if (it != wanted.end() && --it->second <= 0) wanted.erase(it); // run() skips it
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

        connected = sent;
        if (!sent) { // The daemon is not running yet, so try again later
            local_queue.push_front(key);
            cv.wait_for(lock, std::chrono::seconds(1), [&] { return stopped; });
            continue;
        }
        cv.notify_all();

        auto it = values.find(key);
        if (local && result != Result::Found) {
            // If our own node had it before, it was probably removed
            if (it == values.end() || it->second.local || std::chrono::steady_clock::now() - it->second.time > LOADER_REFRESH_INTERVAL) {
                network_queue.push_back(key);
                continue;
            }
            value = it->second.text; // From another node, but still new
            result = Result::Found;
        } else if (result == Result::Found) {
            if (values.size() >= LOADER_MAX_VALUES) values.clear();
            values[key] = Value{ value, std::chrono::steady_clock::now(), local };
        } else if (result == Result::NotFound) {
            values.erase(key);
        }
        pending.erase(key);

        lock.unlock();
        callback(key, value, result);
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
    if (local) {
        client->get_local(key, response);
    } else {
        client->get(key, response, LOADER_TIMEOUT);
    }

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

    if (response.empty()) { // A late answer must not end up at the next request, so use a new connection for that
        std::scoped_lock lock(mutex);
        clients.erase(client.get());
        client.reset();
    }
    return true;
}

//-----------------------------------------------------------------------------

}
