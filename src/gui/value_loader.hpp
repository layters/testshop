#pragma once

#ifndef VALUE_LOADER_HPP_NEROSHOP
#define VALUE_LOADER_HPP_NEROSHOP

#include <chrono>
#include <cstddef>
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

    explicit ValueLoader(Callback callback, uint16_t port, int threadCount = 13, size_t maxValues = 5000, int timeout = 60000);
    ~ValueLoader(); // Does not wait for unanswered requests

    // Returns the last known value or an empty string. The callback follows in both cases
    // Background requests wait until no page needs anything
    std::string load(const std::string& key, bool background = false, Callback onReply = {});
    void cancel(const std::string& key, bool background = false); // Undoes one load(). The last photo viewer can interrupt its request
    void acknowledge(); // Call once for each callback of load() that was handled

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
        bool background = false;
    };
    struct Pending {
        bool background;
        bool queued = true; // Otherwise it is being requested
    };
    struct Wanted {
        int pages = 0;
        int background = 0;
    };

    // Page reads go before the catalog and searches, and those before the background.
    struct ReadQueue {
        std::deque<Request> page, catalog, background;

        bool hasFresh() const { return !page.empty(); }
        void push(Request item) {
            (item.ticket ? page : item.background ? background : catalog).push_back(std::move(item));
        }
    };

    std::deque<Request> * nextQueue(bool is_first); // nullptr if there is nothing to do for this thread

    Callback callback;
    uint16_t port;
    size_t maxValues;
    int timeout; // Milliseconds to wait for the daemon to answer a network request
    std::mutex mutex; // Guards everything below
    std::condition_variable cv;
    uint64_t lastTicket = 0;
    std::unordered_map<uint64_t, FreshCallback> fresh;
    ReadQueue local_queue; // To be looked up in our own node
    ReadQueue network_queue; // Not found there
    std::unordered_map<std::string, Pending> pending; // Queued or being requested
    std::unordered_map<std::string, Wanted> wanted; // Number of load() calls without a cancel()
    int background_requests = 0; // To other nodes
    int unread = 0; // Callbacks that were not acknowledged yet
    std::unordered_map<std::string, Value> values;
    std::unordered_map<std::string, Callback> replies; // Per-download callback, detached before decoding
    std::set<Client *> clients;
    std::unordered_map<std::string, Client*> image_clients; // null after cancellation
    bool connected = false;
    bool stopped = false;
    std::vector<std::thread> threads; // Last member, since they use the others
};

}

#endif
