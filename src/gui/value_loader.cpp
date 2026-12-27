#include "value_loader.hpp"

#include "../core/protocol/transport/client.hpp"
#include "../core/protocol/rpc/protobuf.hpp"
#include "../core/tools/logger.hpp"

#include <algorithm>
#include <memory>

namespace {
constexpr int LOADER_THREADS = 13; // The first one never waits for other nodes
constexpr int LOADER_MAX_BACKGROUND = 10; // Threads that may wait for other nodes in the background. The rest is for pages
constexpr int LOADER_MAX_UNREAD = 16; // Background reads pause while the GUI is behind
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

uint64_t ValueLoader::loadFresh(const std::string& key, FreshCallback done) {
    std::scoped_lock lock(mutex);
    const auto ticket = ++lastTicket;
    fresh.emplace(ticket, std::move(done));
    // An open page should not wait behind the catalog's offline retries.
    local_queue.push({key, ticket});
    cv.notify_all();
    return ticket;
}

//-----------------------------------------------------------------------------

void ValueLoader::cancelFresh(uint64_t ticket) {
    std::scoped_lock lock(mutex);
    fresh.erase(ticket);
}

//-----------------------------------------------------------------------------

std::string ValueLoader::load(const std::string& key, bool background) {
    std::scoped_lock lock(mutex);
    ++(background ? wanted[key].background : wanted[key].pages);
    auto [entry, added] = pending.try_emplace(key, Pending{background});
    const bool sooner = !added && !background && entry->second.background;
    if (sooner) entry->second.background = false; // run() skips the old place in the queue
    if (added || (sooner && entry->second.queued)) {
        local_queue.push({key, 0, background});
        cv.notify_all();
    }
    auto it = values.find(key);
    return (it != values.end()) ? it->second.text : "";
}

//-----------------------------------------------------------------------------

void ValueLoader::cancel(const std::string& key, bool background) {
    std::scoped_lock lock(mutex);
    auto it = wanted.find(key);
    if (it == wanted.end()) return;
    auto& count = background ? it->second.background : it->second.pages;
    if (count > 0) --count;
    if (!it->second.pages && !it->second.background) wanted.erase(it); // run() skips it
}

//-----------------------------------------------------------------------------

void ValueLoader::acknowledge() {
    std::scoped_lock lock(mutex);
    if (--unread == LOADER_MAX_UNREAD - 1) cv.notify_all();
}

//-----------------------------------------------------------------------------

std::deque<ValueLoader::Request> * ValueLoader::nextQueue(bool is_first) {
    if (!is_first && !connected) return nullptr; // Until the daemon is up only the first thread tries to connect
    // One-shot lookups for an open page finish before ordinary catalog subscriptions
    if (!is_first && !network_queue.page.empty()) return &network_queue.page;
    if (!local_queue.page.empty()) return &local_queue.page;
    if (!local_queue.catalog.empty()) return &local_queue.catalog;
    if (!is_first && !network_queue.catalog.empty()) return &network_queue.catalog;
    if (!is_first && !network_queue.background.empty() && background_requests < LOADER_MAX_BACKGROUND) return &network_queue.background;
    if (!local_queue.background.empty() && unread < LOADER_MAX_UNREAD) return &local_queue.background;
    return nullptr;
}

//-----------------------------------------------------------------------------

void ValueLoader::run(bool is_first) {
    std::unique_ptr<Client> client;

    std::unique_lock<std::mutex> lock(mutex);
    while (true) {
        cv.wait(lock, [&] { return stopped || nextQueue(is_first); });
        if (stopped) break;

        auto * queue = nextQueue(is_first);
        const bool local = queue == &local_queue.page || queue == &local_queue.catalog || queue == &local_queue.background;
        auto item = std::move(queue->front());
        queue->pop_front();
        const auto& key = item.key;
        if (item.ticket) {
            if (!fresh.count(item.ticket)) continue;
        } else {
            const auto entry = pending.find(key);
            if (entry == pending.end() || !entry->second.queued || entry->second.background != item.background) continue; // It has another place
            const auto want = wanted.find(key);
            if (want == wanted.end()) { // Cancelled
                pending.erase(entry);
                continue;
            }
            if (!item.background && !want->second.pages) { // The page that needed it is gone
                item.background = entry->second.background = true;
                (local ? local_queue : network_queue).push(std::move(item));
                cv.notify_all();
                continue;
            }
            entry->second.queued = false;
        }
        const bool in_background = !local && item.background;
        if (in_background) ++background_requests;

        std::string value;
        Result result = Result::NoReply;
        lock.unlock();
        const bool sent = request(client, key, local, value, result);
        lock.lock();
        if (in_background) --background_requests;
        if (stopped) break;
        // Only the first worker can retry a failed connection. It cannot
        // check the queue until we release the lock after requeuing the key.
        if (!sent && !is_first) cv.notify_all();

        if (item.ticket) {
            if (sent) {
                connected = true;
                cv.notify_all();
            }
            auto waiting = fresh.find(item.ticket);
            if (waiting == fresh.end()) continue; // Cancelled while waiting for the daemon
            if (sent && local && result != Result::Found) {
                network_queue.push(std::move(item));
                continue;
            }
            auto done = std::move(waiting->second);
            fresh.erase(waiting);
            lock.unlock();
            done(item.ticket, key, value, result);
            lock.lock();
            continue;
        }

        // A failed catalog read must not put the network workers to sleep
        // with tickets still awaiting their final (possibly NoReply) answer.
        connected = sent || network_queue.hasFresh();
        auto& state = pending.at(key);
        item.background = state.background; // A page may have asked for it in the meantime
        if (!sent) { // The daemon is not running yet, so try again later
            state.queued = true;
            local_queue.push(std::move(item));
            cv.wait_for(lock, std::chrono::seconds(1), [&] {
                return stopped || local_queue.hasFresh()
                    || (!is_first && network_queue.hasFresh());
            });
            continue;
        }
        cv.notify_all();

        auto it = values.find(key);
        if (local && result != Result::Found) {
            // If our own node had it before, it was probably removed
            if (it == values.end() || it->second.local || std::chrono::steady_clock::now() - it->second.time > LOADER_REFRESH_INTERVAL) {
                state.queued = true;
                network_queue.push(std::move(item));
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
        ++unread;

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
