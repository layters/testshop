#pragma once

#ifndef VALUE_LOADER_HPP_NEROSHOP
#define VALUE_LOADER_HPP_NEROSHOP

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

namespace neroshop {

class Client;

// Gets values from the daemon in background threads, several at once, each over its own connection.
// What our own node has comes first. Does not use Qt, so that it can be tested without it.
class ValueLoader {
public:
    enum class Result {
        Found,
        NotFound, // Neither we nor any provider has it
        NoReply, // The daemon did not answer, so we don't know
    };
    using Callback = std::function<void(const std::string& key, const std::string& value, Result result)>;

    // One-shot reads bypass the listing cache. Compare the ticket on delivery:
    // cancellation cannot recall a callback that has already been dispatched.
    using FreshCallback = std::function<void(uint64_t, const std::string&, const std::string&, Result)>;
    uint64_t loadFresh(const std::string& key, FreshCallback done);
    void cancelFresh(uint64_t ticket);

    explicit ValueLoader(Callback callback, uint16_t port); // callback is called in the background threads
    ~ValueLoader(); // Does not wait for unanswered requests

    // Returns the last known value or an empty string. The callback follows in both cases
    std::string load(const std::string& key);
    void cancel(const std::string& key); // Undoes one load(). Requests that were already sent are not interrupted

private:
    struct Value {
        std::string text;
        std::chrono::steady_clock::time_point time;
        bool local; // It came from our own node
    };

    void run(bool is_first);
    bool request(std::unique_ptr<Client>& client, const std::string& key, bool local, std::string& value, Result& result);

    struct Request {
        std::string key;
        uint64_t ticket = 0; // Zero selects the original, shared listing subscription.
    };

    // Page reads go before background refreshes, in the order requested.
    struct ReadQueue {
        std::deque<Request> page, catalog;

        bool empty() const { return page.empty() && catalog.empty(); }
        bool hasFresh() const { return !page.empty(); }
        void push(Request item) {
            (item.ticket ? page : catalog).push_back(std::move(item));
        }
        Request take() {
            auto& queue = hasFresh() ? page : catalog;
            auto item = std::move(queue.front());
            queue.pop_front();
            return item;
        }
    };

    Callback callback;
    uint16_t port;
    std::mutex mutex; // Guards everything below
    std::condition_variable cv;
    uint64_t lastTicket = 0;
    std::unordered_map<uint64_t, FreshCallback> fresh;
    ReadQueue local_queue; // To be looked up in our own node
    ReadQueue network_queue; // Not found there
    std::set<std::string> pending; // Queued or being requested
    std::unordered_map<std::string, int> wanted; // Number of load() calls without a cancel()
    std::unordered_map<std::string, Value> values;
    std::set<Client *> clients;
    bool connected = false;
    bool stopped = false;
    std::vector<std::thread> threads; // Last member, since they use the others
};

}

#endif
