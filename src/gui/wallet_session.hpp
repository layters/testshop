#pragma once

#include "../core/wallet/wallet.hpp"

#include <QVariant>
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <optional>
#include <stdexcept>
#include <thread>

namespace neroshop {

// A session owns the listener and the wallet until the last RPC has returned.
// Only the GUI drains events. No worker holds a QObject or a pointer to a window.
class WalletSession final : public monero_wallet_listener, public std::enable_shared_from_this<WalletSession> {
public:
    using Probe = std::function<bool(Wallet&)>;
    using Payment = std::function<void(Wallet&)>;
    struct Event {
        enum Kind { Connected, Offline, SyncError, HistoryError, Updated, Paid, Incoming, Received, Unlocked, CloseError, Stopped } kind;
        uint64_t generation;
        PaymentResult result = PaymentResult::NotSent;
        bool synced = false, daemonSynced = false;
        double balance = 0, unlocked = 0;
        std::vector<monero::monero_account> accounts;
        std::optional<QVariantList> history;
        Event(Kind kind, uint64_t id, PaymentResult result = PaymentResult::NotSent)
            : kind(kind), generation(id), result(result) {}
    };

    static std::shared_ptr<WalletSession> create(std::shared_ptr<Wallet> wallet) {
        auto session = std::shared_ptr<WalletSession>(new WalletSession(std::move(wallet)));
        std::thread([session] { session->run(); }).detach();
        return session;
    }

    // An empty probe cancels the current endpoint without closing the wallet.
    uint64_t connect(Probe next) {
        std::lock_guard<std::mutex> lock(mutex);
        if (closing) return generation;
        wallet->cancel_payment = true;
        probe = std::move(next);
        waitingSince.reset();
        ++generation;
        changed.notify_all();
        return generation;
    }

    bool pay(Payment next) {
        std::lock_guard<std::mutex> lock(mutex);
        if (closing || wallet->cancel_payment || payment || paying || !wallet->ready) return false;
        payment = std::move(next);
        changed.notify_all();
        return true;
    }

    void stop(bool save) {
        std::lock_guard<std::mutex> lock(mutex);
        if (closing) return;
        wallet->cancel_payment = true;
        probe = {};
        waitingSince.reset();
        wallet->clear_keys();
        closing = true;
        saveOnClose = save;
        changed.notify_all();
    }

    std::deque<Event> takeEvents() {
        std::deque<Event> result;
        std::lock_guard<std::mutex> lock(mutex);
        result.swap(events);
        return result;
    }

    bool stalled() {
        std::lock_guard<std::mutex> lock(mutex);
        if (!waitingSince || Clock::now() - *waitingSince < std::chrono::seconds(60)) return false;
        wallet->ready = false;
        return true;
    }

    void on_sync_progress(uint64_t height, uint64_t start, uint64_t end, double done,
                          const std::string& message) override {
        std::lock_guard<std::mutex> guard(mutex);
        if (wallet->cancel_payment) return;
        std::lock_guard<std::mutex> lock(wallet->wallet_data_mutex);
        if (done >= 1 || height >= end) waitingSince.reset();
        else watchHeight(height);
        wallet->height = height;
        wallet->start_height = start;
        wallet->end_height = end;
        wallet->percentage = done;
        wallet->message = message;
    }

    void on_balances_changed(uint64_t total, uint64_t unlocked) override {
        if (total == unlocked) notify(Event::Unlocked, 0);
        refresh();
    }
    void on_output_received(const monero_output_wallet& output) override {
        // Copy only values while the library owns the output. Never reenter it.
        const auto tx = std::dynamic_pointer_cast<monero_tx_wallet>(output.m_tx);
        if (tx && output.m_amount) {
            const auto amount = output.m_amount.get();
            if (tx->m_is_locked && tx->m_is_locked.get()) notify(Event::Incoming, amount);
            if (tx->m_is_confirmed && tx->m_is_confirmed.get()) notify(Event::Received, amount);
        }
        refresh();
    }
    void on_output_spent(const monero_output_wallet&) override { refresh(); }

private:
    explicit WalletSession(std::shared_ptr<Wallet> w) : wallet(std::move(w)) {}
    std::shared_ptr<Wallet> wallet;
    std::mutex mutex;
    std::condition_variable changed;
    std::deque<Event> events;
    uint64_t generation = 0;
    bool closing = false, saveOnClose = false, dirty = false, paying = false;
    using Clock = std::chrono::steady_clock;
    std::optional<Clock::time_point> waitingSince;
    uint64_t highest = 0;

    // Called under mutex. Repeated heights and changes of target are not progress.
    void watchHeight(uint64_t height) {
        if (!waitingSince || height > highest) {
            highest = height;
            waitingSince = Clock::now();
        }
    }

    // Worker-only state
    std::shared_ptr<WalletSession> retained;
    bool listening = false, online = false, needHistory = true;
    uint64_t id = 0;
    Probe probe;
    Payment payment;

    void notify(Event::Kind kind, uint64_t amount) {
        std::lock_guard<std::mutex> lock(mutex);
        if (!wallet->ready || wallet->cancel_payment) return;
        events.emplace_back(kind, generation);
        events.back().balance = amount * PICONERO;
    }

    void refresh() {
        std::lock_guard<std::mutex> lock(mutex);
        dirty = true;
        changed.notify_all();
    }

    void post(Event event) {
        std::lock_guard<std::mutex> lock(mutex);
        events.push_back(std::move(event));
    }

    static QVariantList readHistory(Wallet& wallet);

    void disconnect() {
        std::lock_guard<std::mutex> access(wallet->backend_mutex);
        auto* rpc = wallet->get_monero_wallet();
        for (int attempt = 0; attempt < 3; ++attempt) {
            try {
                rpc->stop_syncing();
                if (listening) rpc->remove_listener(*this);
                listening = false;
                return;
            } catch (...) {}
        }
        // A failed detach leaves the library free to call us. Keep this one
        // session alive even after window close. Never register it twice.
        retained = shared_from_this();
    }

    void update(bool sync, bool connecting) {
        Event event{Event::Updated, id};
        try {
            auto* rpc = wallet->get_monero_wallet();
            if (!listening) {
                rpc->add_listener(*this);
                listening = true;
            }
            if (sync) {
                // The first progress callback may arrive only after a whole batch.
                // Check for actual backlog once on connection, never on idle polls.
                if (connecting) {
                    try {
                        const auto height = rpc->get_height();
                        if (height < rpc->get_daemon_height()) {
                            std::lock_guard<std::mutex> lock(mutex);
                            if (closing || id != generation) return;
                            watchHeight(height);
                        }
                    } catch (...) {} // Optional hint. Sync can still report progress.
                }
                if (wallet->cancel_payment) return;
                rpc->sync();
                std::lock_guard<std::mutex> lock(mutex);
                waitingSince.reset(); // Never time the subsequent account or history reads.
            }
            if (wallet->cancel_payment) return;
            if (!rpc->is_connected_to_daemon()) throw std::runtime_error("Daemon disconnected");
            if (wallet->cancel_payment) return;
            event.daemonSynced = rpc->is_daemon_synced();
            event.synced = wallet->is_synced();
            if (wallet->cancel_payment) return;
            event.balance = wallet->get_balance();
            event.unlocked = wallet->get_unlocked_balance();
            event.accounts = rpc->get_accounts(true, "");
            if (needHistory && !wallet->cancel_payment) {
                try {
                    event.history = readHistory(*wallet);
                    needHistory = false;
                } catch (...) {
                    // History can lose the daemon after the earlier connection check.
                    // Keep a malformed record separate from a failed sync.
                    if (wallet->cancel_payment) return;
                    if (!rpc->is_connected_to_daemon()) throw;
                    post({Event::HistoryError, id});
                }
            }
        } catch (...) {
            event = Event{Event::SyncError, id};
        }
        std::lock_guard<std::mutex> lock(mutex);
        if (closing || id != generation) return;
        waitingSince.reset();
        online = event.kind == Event::Updated;
        wallet->node_connected = online;
        if (sync && event.synced) {
            // An already current wallet can finish without a progress callback.
            std::lock_guard<std::mutex> data(wallet->wallet_data_mutex);
            wallet->percentage = 1;
        }
        wallet->ready = event.synced;
        events.push_back(std::move(event));
        if (!wallet->ready) cancelQueuedPayment();
    }

    // Under mutex, resolve only work that has not started broadcasting.
    void cancelQueuedPayment() {
        if (!payment) return;
        payment = {};
        events.emplace_back(Event::Paid, id, PaymentResult::NotSent);
    }

    // Drive sync here instead of starting a second library thread. Only the
    // worker waits for the backend. Never wait for it under the command mutex.
    void run() {
        using namespace std::chrono;
        Probe endpoint;
        auto nextSync = Clock::time_point::max();
        auto backoff = seconds(5);
        bool announced = false;
        std::unique_lock<std::mutex> lock(mutex);
        while (true) {
            auto requested = [&] { return closing || id != generation || (online && (payment || dirty)); };
            if (endpoint) changed.wait_until(lock, nextSync, requested);
            else changed.wait(lock, requested);
            const bool first = id != generation;
            if (closing || first) {
                wallet->node_connected = false;
                wallet->ready = online = false;
                cancelQueuedPayment();
                if (endpoint) {
                    lock.unlock();
                    disconnect();
                    lock.lock();
                    if (retained) events.emplace_back(Event::CloseError, generation);
                }
                if (closing) break;
                id = generation;
                endpoint = std::exchange(probe, {});
                if (!endpoint) continue;
                wallet->cancel_payment = false;
                needHistory = true;
                backoff = seconds(5);
                announced = false;
                nextSync = Clock::now();
            }
            const bool attempt = !online;
            auto send = std::exchange(payment, {});
            paying = bool(send);
            const bool sync = attempt || (!send && Clock::now() >= nextSync);
            needHistory = needHistory || dirty || paying;
            dirty = false;
            lock.unlock();
            {
                std::lock_guard<std::mutex> access(wallet->backend_mutex);
                if (attempt && !wallet->cancel_payment) {
                    if (first) on_sync_progress(0, 0, 0, 0, "");
                    try { online = endpoint(*wallet); } catch (...) { online = false; }
                    wallet->node_connected = online;
                    if (first || (online && !announced))
                        post({online ? Event::Connected : Event::Offline, id});
                    announced = announced || online;
                }
                if (send) {
                    wallet->payment_result = PaymentResult::NotSent;
                    try { send(*wallet); } catch (...) {}
                    std::lock_guard<std::mutex> guard(mutex);
                    paying = false;
                    events.emplace_back(Event::Paid, id, wallet->payment_result);
                }
                if (online && !wallet->cancel_payment) update(sync, attempt);
            }
            lock.lock();
            // Retry only the endpoint. A send is consumed once, even on disconnect.
            if (!online) {
                nextSync = Clock::now() + backoff;
                backoff = std::min(backoff * 2, seconds(30));
            } else if (sync) {
                nextSync = Clock::now() + seconds(5);
                backoff = seconds(5);
            }
        }
        lock.unlock();
        if (!retained) {
            try { wallet->close(saveOnClose); }
            catch (...) { post({Event::CloseError, generation}); }
        }
        post({Event::Stopped, generation});
    }
};

} // namespace neroshop
