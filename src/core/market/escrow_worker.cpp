#include "escrow_worker.hpp"

#include <algorithm>
#include <stdexcept>

namespace neroshop {

EscrowWorker::EscrowWorker(Build build, std::function<void()> changed, const EscrowSchedule& schedule,
    EscrowSnapshot previous)
    : build(std::move(build)), changed(std::move(changed)), schedule(schedule) {
    current.records = std::move(previous.records);
    current.orders = std::move(previous.orders);
    thread = std::thread([this] { run(); });
}

void EscrowWorker::stop() {
    {
        std::lock_guard<std::mutex> lock(mutex);
        stopping = true;
        if(active) active->cancel_network();
    }
    wake.notify_all();
    if(thread.joinable()) thread.join();
}

bool EscrowWorker::submit(const std::string& order_id, Action action) {
    {
        std::lock_guard<std::mutex> lock(mutex);
        if(stopping || current.pending.count(order_id)) return false;
        // Shipping targets an exact card. Reserve its escrow reference too, so
        // a refund or dispute cannot queue behind it (or vice versa).
        std::string ref;
        for(const auto& order : current.orders) {
            if(order.content_id == order_id) {
                ref = order.escrow_ref;
                break;
            }
        }
        if(!ref.empty() && !current.pending.insert(ref).second) return false;
        current.pending.insert(order_id);
        current.errors.erase(order_id);
        actions.push_back({order_id, std::move(ref), std::move(action)});
    }
    wake.notify_all();
    changed();
    return true;
}

void EscrowWorker::refresh() {
    {
        std::lock_guard<std::mutex> lock(mutex);
        if(stopping || refresh_requested || std::chrono::steady_clock::now() < refresh_after) return;
        refresh_requested = true;
    }
    wake.notify_one();
}

EscrowSnapshot EscrowWorker::snapshot() const {
    std::lock_guard<std::mutex> lock(mutex);
    return current;
}

void EscrowWorker::publish(EscrowController& controller) {
    std::vector<EscrowRecord> records = controller.list();
    std::string print;
    for(const auto& r : records) {
        for(const std::string& field : { r.ref, r.stage, r.status.state, r.status.address, r.status.alarm,
            r.status.notice, r.status.phase, r.status.hint, r.error }) print += std::to_string(field.size()) + ":" + field;
        print += r.status.needs_confirmation ? '1' : '0';
        print += r.finished ? '1' : '0';
        for(const auto& action : r.status.actions) print += std::to_string(action.size()) + ":" + action;
        print += '|';
    }
    // Keep the cards of the last worker until the first read is complete, also after a click cut it short
    auto orders = controller.orders_loaded() ? controller.orders() : current.orders;
    for(const auto& o : orders) {
        print += o.purchase ? "buy" : "sell";
        print += o.shipping_status + ":" + std::to_string(o.tracking.size()) + ":" + o.tracking;
        print += o.can_ship ? '1' : '0';
        print += o.can_receive ? '1' : '0';
        print += o.shipping_pending ? '1' : '0';
        print += std::to_string(o.value.size()) + ":" + o.value + ":" + o.direct + ":" + o.address
            + ":" + std::to_string(o.received) + ":" + std::to_string(o.extra) + ":" + std::to_string(o.locked);
    }
    bool differs = false;
    {
        std::lock_guard<std::mutex> lock(mutex);
        differs = current.orders_failed || print != fingerprint;
        current.orders_failed = false;
        fingerprint = print;
        current.records = std::move(records);
        current.orders = std::move(orders);
    }
    if(differs) changed(); // do not rebuild the page for nothing
}

std::chrono::milliseconds EscrowPace::after_failure() {
    const auto wait = retry;
    retry = std::min(retry * 2, schedule.retry_max);
    return wait;
}

std::chrono::milliseconds EscrowPace::after_poll(bool ok, EscrowController& controller) {
    if(controller.activity() != activity) {
        activity = controller.activity();
        quiet = std::chrono::milliseconds(0);
        retry = schedule.retry;
    }
    auto wait = std::min(std::max(quiet / 8, schedule.soon), controller.has_ongoing() ? schedule.active : schedule.idle);
    if(ok) retry = schedule.retry;
    else wait = after_failure();
    quiet += wait;
    return wait;
}

void EscrowWorker::run() {
    std::shared_ptr<EscrowController> controller;
    EscrowPace pace(schedule);
    auto next_poll = std::chrono::steady_clock::now();
    const auto interrupted = [this] {
        if(stopping) return true;
        std::lock_guard<std::mutex> lock(mutex);
        return !actions.empty();
    };
    for(;;) {
        Request action;
        {
            std::unique_lock<std::mutex> lock(mutex);
            wake.wait_until(lock, next_poll, [this] { return stopping || !actions.empty() || refresh_requested; });
            if(!actions.empty()) { // also when stopping: the user was told that these are being processed
                action = std::move(actions.front());
                actions.pop_front();
            } else if(stopping) break;
            else if(refresh_requested) {
                // Consume only when starting a poll. A click during a slow call survives
                // its result, and repeated clicks cannot interrupt or starve that call.
                refresh_requested = false;
                refresh_after = std::chrono::steady_clock::now() + schedule.soon;
            }
        }
        bool ok = false;
        std::string error;
        try {
            if(!controller) {
                controller = build();
                if(controller) {
                    {
                        std::lock_guard<std::mutex> lock(mutex);
                        active = controller.get();
                        if(stopping) active->cancel_network();
                    }
                    controller->set_interrupt([this] { return stopping.load(); });
                    if(current.orders.empty() && current.records.empty()) publish(*controller);
                    else fingerprint = "restored"; // keep cards until the first poll completes
                }
            }
            if(!controller) throw std::runtime_error("Escrow is still starting, so nothing was sent. Try again in a moment.");
            if(action.apply) {
                error = action.apply(*controller);
                next_poll = std::chrono::steady_clock::now();
                ok = true;
            } else {
                ok = controller->poll(interrupted);
                auto wait = pace.after_poll(ok, *controller);
                if(interrupted()) wait = std::chrono::milliseconds(0); // cut short by a click
                next_poll = std::chrono::steady_clock::now() + wait;
            }
        } catch(const std::exception& e) {
            error = e.what();
            next_poll = std::chrono::steady_clock::now() + pace.after_failure();
        }
        try {
            if(controller) publish(*controller);
            else {
                bool notify;
                {
                    std::lock_guard<std::mutex> lock(mutex);
                    notify = !current.orders_failed;
                    current.orders_failed = true;
                }
                if(notify) changed();
            }
        } catch(const std::exception&) {}
        if(action.apply) {
            {
                std::lock_guard<std::mutex> lock(mutex);
                current.pending.erase(action.id);
                if(!action.escrow_ref.empty()) current.pending.erase(action.escrow_ref);
                if(!error.empty()) current.errors[action.id] = error;
            }
            changed();
        }
    }
    {
        std::lock_guard<std::mutex> lock(mutex);
        active = nullptr;
    }
    controller.reset(); // wallets and database close on this thread
}

}
