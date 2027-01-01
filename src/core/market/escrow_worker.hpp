#pragma once

// Runs an EscrowController on its own thread, so that DHT and wallet calls never block the
// caller. The thread builds and owns the controller; everybody else only reads snapshots.

#include "escrow_controller.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <set>
#include <thread>

namespace neroshop {

struct EscrowSnapshot {
    std::vector<EscrowRecord> records;
    std::vector<OrderView> orders;
    bool orders_failed = false;
    std::set<std::string> pending;             // orders with a click that is not done yet
    std::map<std::string, std::string> errors; // order -> why the last click failed
};

struct EscrowSchedule {
    std::chrono::milliseconds active{20000}, idle{20000}, retry{1000}, retry_max{60000}, soon{2000};
};

// How long to wait for the next poll. Looking into the mailbox is a local lookup, the daemon is told
// about new messages, so a short wait costs no DHT request. After something was sent or received the
// answer is expected `soon`; then the wait grows to `active`, or `idle` without an order under way.
class EscrowPace {
public:
    explicit EscrowPace(const EscrowSchedule& schedule) : schedule(schedule), retry(schedule.retry) {}
    std::chrono::milliseconds after_poll(bool ok, EscrowController& controller);
    std::chrono::milliseconds after_failure();
private:
    EscrowSchedule schedule;
    std::chrono::milliseconds retry, quiet{0}; // quiet: waited since something happened
    uint64_t activity = 0;
};

class EscrowWorker {
public:
    // Both run on the worker thread
    using Build = std::function<std::shared_ptr<EscrowController>()>;
    using Action = std::function<std::string(EscrowController&)>;

    EscrowWorker(Build build, std::function<void()> changed, const EscrowSchedule& schedule = {},
        EscrowSnapshot previous = {});
    ~EscrowWorker() { stop(); }
    void stop(); // finishes the call in progress and the clicks that wait, without sending anything more, then joins

    bool submit(const std::string& order_id, Action action); // returns at once; false: already busy
    void refresh(); // wake the poller without queuing an order action
    EscrowSnapshot snapshot() const;
private:
    void run();
    void publish(EscrowController& controller);

    Build build;
    std::function<void()> changed;
    EscrowSchedule schedule;
    mutable std::mutex mutex;
    std::condition_variable wake;
    struct Request { std::string id, escrow_ref; Action apply; };
    std::deque<Request> actions;
    bool refresh_requested = false;
    std::chrono::steady_clock::time_point refresh_after{};
    EscrowSnapshot current;
    std::string fingerprint;
    EscrowController * active = nullptr; // protected by mutex, for cancellation only
    std::atomic<bool> stopping{false};
    std::thread thread; // last member: starts when everything else exists
};

}
