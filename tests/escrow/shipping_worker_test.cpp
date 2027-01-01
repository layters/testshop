// Exercise the queue used by the Orders page with a real worker and a slow mailbox.
#include "shipping_store.hpp"
#include "core/market/escrow_worker.hpp"

#include <future>

using namespace std::chrono_literals;

template<class Ready>
static void wait_until(Ready ready) {
    const auto deadline = std::chrono::steady_clock::now() + 5s;
    while(!ready() && std::chrono::steady_clock::now() < deadline)
        std::this_thread::sleep_for(5ms);
    CHECK(ready());
}

// Pause one publish until the caller has tried a second click.
struct Hold {
    std::atomic<bool> armed{false};
    std::promise<void> entered, resume;

    void operator()() {
        if(!armed.exchange(false)) return;
        entered.set_value();
        resume.get_future().wait_for(5s);
    }
    void wait() { CHECK(entered.get_future().wait_for(5s) == std::future_status::ready); }
};

static void escrow_actions() {
    Store s("Escrow");
    Party arbiter(s.dht, std::make_unique<Identity>(s.dht, "arbiter"), "arbiter.db", s.factory("arbiter"), s.market);
    Order order{"a", EscrowMode::TwoOfThree, Goal::Release, due,
        [&](const auto& address, uint64_t amount) { s.chain.deposit(address, amount); }};
    s.dht.orders["a"].push_back({"buyer", "seller", due});
    for(int i = 0; i < 40 && !card(s.seller).can_ship; ++i) {
        for(auto p : {&s.buyer, &s.seller, &arbiter}) {
            p->escrow->poll();
            if(p->record("a").status.phase != "funded") click(order, *p, s.buyer, s.seller, arbiter);
        }
    }
    CHECK(card(s.seller).can_ship);
    const auto ref = s.seller.record("a").ref;
    CHECK(ref == "a@buyer");
    Hold shipping, refund;
    s.dht.on_request = [&] { shipping(); refund(); };
    auto seller = std::shared_ptr<EscrowController>(std::move(s.seller.escrow));
    EscrowWorker worker([&] { return seller; }, [] {});
    wait_until([&] { return !worker.snapshot().orders.empty(); });

    const auto send = [&](EscrowController& c) {
        shipping.armed = true;
        return c.mark_as_shipped(s.hash, "A");
    };
    const auto request_refund = [&](EscrowController& c) { return c.request_refund(ref); };
    CHECK(worker.submit(s.hash, send));
    shipping.wait();
    const auto busy = worker.snapshot();
    const bool duplicate = worker.submit(s.hash, send);
    const bool refunded = worker.submit(ref, request_refund);
    const bool disputed = worker.submit(ref, [&](EscrowController& c) { return c.open_dispute(ref); });
    shipping.resume.set_value();
    CHECK(!duplicate);
    CHECK(!refunded && !disputed);
    CHECK(busy.pending.count(s.hash) && busy.pending.count(ref));
    wait_until([&] { return worker.snapshot().pending.empty(); });
    CHECK(worker.snapshot().errors.empty() && worker.snapshot().orders.at(0).tracking == "A");

    CHECK(worker.submit(ref, [&](EscrowController& c) {
        refund.armed = true;
        return request_refund(c);
    }));
    refund.wait();
    const bool edited = worker.submit(s.hash, [&](EscrowController& c) { return c.mark_as_shipped(s.hash, "B"); });
    refund.resume.set_value();
    CHECK(!edited);
    wait_until([&] { return worker.snapshot().pending.empty(); });
    CHECK(worker.snapshot().errors.empty() && worker.snapshot().orders.at(0).tracking == "A");
}

static void direct_snapshots() {
    Store s;
    s.pay();
    CHECK(s.ship("First").empty());
    s.buyer.escrow->poll();
    s.seller.escrow->poll();
    CHECK(card(s.buyer).tracking == "First");
    CHECK(s.ship("Other").empty());

    Hold receipt;
    s.dht.on_request = [&] { receipt(); };
    auto buyer = std::shared_ptr<EscrowController>(std::move(s.buyer.escrow));
    std::atomic<int> changes{0};
    EscrowWorker worker([&] { return buyer; }, [&] { ++changes; });
    // Initial snapshot, then a notification for a same-length tracking correction.
    wait_until([&] { return changes >= 2; });
    CHECK(worker.snapshot().orders.at(0).tracking == "Other");
    const auto receive = [&](EscrowController& c) {
        receipt.armed = true;
        return c.confirm_received(s.hash);
    };
    CHECK(worker.submit(s.hash, receive));
    receipt.wait();
    const bool duplicate = worker.submit(s.hash, receive);
    receipt.resume.set_value();
    CHECK(!duplicate);
    wait_until([&] { return worker.snapshot().pending.empty(); });
    CHECK(worker.snapshot().errors.empty() && worker.snapshot().orders.at(0).shipping_status == "completed");
    worker.stop();
    s.seller.escrow->poll();
    CHECK(card(s.seller).shipping_status == "completed");
}

int main() {
    direct_snapshots();
    escrow_actions();
    std::puts("shipping_worker_test: ok");
}
