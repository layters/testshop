#include "value_loader.hpp"

#include "../core/protocol/transport/client.hpp"
#include "../core/protocol/rpc/protobuf.hpp"
#include "../core/tools/logger.hpp"

#include <algorithm>
#include <memory>

namespace {
constexpr int LOADER_MAX_BACKGROUND = 10; // Threads that may wait for other nodes in the background. The rest is for pages
constexpr int LOADER_MAX_UNREAD = 16; // Background reads pause while the GUI is behind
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

std::string ValueLoader::load(const std::string& key, bool background, Callback onReply) {
    std::scoped_lock lock(mutex);
    if (onReply) replies[key] = std::move(onReply);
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
    if (it->second.pages || it->second.background) return;
    wanted.erase(it);
    replies.erase(key);
    auto active = image_clients.find(key);
    if (active != image_clients.end() && active->second) {
        active->second->shutdown();
        active->second = nullptr;
    }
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

        auto active = image_clients.find(key);
        if (active != image_clients.end()) {
            const bool cancelled = !active->second;
            image_clients.erase(active);
            if (cancelled) {
                // A new view may have asked for the same key while shutdown
                // was waking this worker. It needs a fresh connection.
                clients.erase(client.get());
                client.reset();
                if (wanted.count(key)) {
                    pending.at(key).queued = true;
                    local_queue.push(std::move(item));
                } else pending.erase(key);
                cv.notify_all();
                continue;
            }
        }
        if (sent && result == Result::NoReply) {
            clients.erase(client.get());
            client.reset(); // Don't use a late reply for the next request.
        }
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
        const bool image = !maxValues && key.compare(0, 6, "image:") == 0;
        if (sent || !image) connected = sent || network_queue.hasFresh();
        auto& state = pending.at(key);
        item.background = state.background; // A page may have asked for it in the meantime
        if (!sent && !image) { // Images have their own retry timer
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
        if (local && result != Result::Found && !(image && result == Result::NoReply)) {
            // If our own node had it before, it was probably removed
            if (it == values.end() || it->second.local || std::chrono::steady_clock::now() - it->second.time > LOADER_REFRESH_INTERVAL) {
                state.queued = true;
                network_queue.push(std::move(item));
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
        if (!reply && callback) ++unread;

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
