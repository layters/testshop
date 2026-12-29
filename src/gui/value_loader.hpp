#pragma once

#ifndef VALUE_LOADER_HPP_NEROSHOP
#define VALUE_LOADER_HPP_NEROSHOP

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <unordered_map>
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

    // The callback runs in a worker. Pass zero maxValues when the caller caches results itself.
    explicit ValueLoader(Callback callback, uint16_t port, int threadCount = 6, size_t maxValues = 5000, int timeout = 60000);
    ~ValueLoader(); // Does not wait for unanswered requests

    // Returns the last known value or an empty string. The callback follows in both cases
    std::string load(const std::string& key, Callback onReply = {});
    void cancel(const std::string& key); // Undoes one load(). The last viewer can interrupt an image transfer

private:
    struct Value {
        std::string text;
        std::chrono::steady_clock::time_point time;
        bool local; // It came from our own node
    };

    void run(bool is_first);
    bool request(std::unique_ptr<Client>& client, const std::string& key, bool local, std::string& value, Result& result);

    Callback callback;
    uint16_t port;
    size_t maxValues;
    int timeout; // Milliseconds to wait for the daemon to answer a network request
    std::mutex mutex; // Guards everything below
    std::condition_variable cv;
    std::deque<std::string> local_queue; // To be looked up in our own node
    std::deque<std::string> network_queue; // Not found there
    std::set<std::string> pending; // Queued or being requested
    std::unordered_map<std::string, int> wanted; // Number of load() calls without a cancel()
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
