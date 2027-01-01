// How long an order keeps people waiting, and how many DHT requests it costs.
// Real code: everything lab.hpp names, plus the waiting rule of EscrowWorker (EscrowPace).
// SIMULATED: time, the DHT (every get and put takes a fixed time, one at a time per user, like the
// single daemon connection), wallets and chain. Users click at once, deposits unlock at once.
// Message sizes are padded to rough guesses of real ones (see Padded).
//   escrow_latency_test [quick]

#include "lab.hpp"
#include "core/market/escrow_worker.hpp"
#include "../fake_multisig_wallet.hpp"

#include <cmath>
#include <cstring>

using namespace lab;

static int failures = 0;
static void check(bool ok, const std::string& what) { if(!ok) { ++failures; std::cout << "FAIL " << what << "\n"; } }

// Runs one thread at a time: always the one that has to wake up first
class Simulation {
    std::mutex mutex;
    std::condition_variable turn;
    std::map<int, double> due;
    int running = -1;
    bool over = false;
    static inline thread_local int me = -1;
    void next() {
        running = -1;
        for(const auto& [id, at] : due) if(running < 0 || at < due[running]) running = id;
        if(running >= 0) { time = std::max(time, due[running]); lab::now = start + static_cast<int64_t>(time); }
        turn.notify_all();
    }
public:
    struct Over {};
    const int64_t start = lab::now;
    double time = 0;
    void sleep(double seconds) {
        std::unique_lock<std::mutex> lock(mutex);
        due[me] = time + seconds;
        next();
        turn.wait(lock, [&] { return running == me; });
        if(over) throw Over();
    }
    void stop() { over = true; } // everybody else ends at the next sleep()
    void run(const std::vector<std::function<void()>>& bodies) {
        std::vector<std::thread> threads;
        for(size_t i = 0; i < bodies.size(); ++i) due[i] = 0;
        for(size_t i = 0; i < bodies.size(); ++i) threads.emplace_back([&, i] {
            me = i;
            {
                std::unique_lock<std::mutex> lock(mutex);
                turn.wait(lock, [&] { return running == me; });
            }
            try { bodies[i](); } catch(const Over&) {}
            std::lock_guard<std::mutex> lock(mutex);
            due.erase(me);
            next();
        });
        { std::lock_guard<std::mutex> lock(mutex); next(); }
        for(auto& thread : threads) thread.join();
        lab::now = start;
    }
};

// Key exchange, export and transaction texts as long as real ones (guesses, not measured)
class Padded : public MultisigWallet {
    std::shared_ptr<FakeMultisigWallet> w;
    std::function<void()> relayed;
    static std::string pad(std::string text, size_t size) {
        if(text.empty()) return text;
        text += '|';
        for(uint32_t x = 1; text.size() < size; x = x * 1664525 + 1013904223) text += "0123456789abcdef"[x >> 28];
        return text;
    }
    static std::string cut(const std::string& text) { return text.substr(0, text.rfind('|')); }
    static std::vector<std::string> cut(std::vector<std::string> texts) { for(auto& text : texts) text = cut(text); return texts; }
public:
    Padded(std::shared_ptr<FakeMultisigWallet> w, std::function<void()> relayed) : w(std::move(w)), relayed(std::move(relayed)) {}
    std::string prepare() override { return pad(w->prepare(), 300); }
    std::string make(const std::vector<std::string>& p, int t) override { return pad(w->make(cut(p), t), 300); }
    std::string exchange(const std::vector<std::string>& p) override { return pad(w->exchange(cut(p)), 300); }
    bool ready() const override { return w->ready(); }
    std::string address() const override { return w->address(); }
    std::string export_info() override { return pad(w->export_info(), 1000); }
    void import_info(const std::vector<std::string>& p) override { w->import_info(cut(p)); }
    uint64_t unlocked_balance() override { return w->unlocked_balance(); }
    uint64_t locked_balance() override { return w->locked_balance(); }
    std::string create_payout(const std::vector<Payout>& p, bool s) override { return pad(w->create_payout(p, s), 12000); }
    TxSummary describe(const std::string& h) override { return w->describe(cut(h)); }
    SignResult sign(const std::string& h) override { SignResult r = w->sign(cut(h)); r.hex = pad(r.hex, 12000); return r; }
    std::vector<std::string> submit(const std::string& h) override { auto ids = w->submit(cut(h)); relayed(); return ids; }
    PayoutState payout_state(const std::vector<std::string>& ids) override {
        const PayoutState state = w->payout_state(ids);
        return state == PayoutState::Pending ? PayoutState::Final : state;
    }
    void save() override { w->save(); }
};

struct Setup {
    EscrowMode mode;
    double request;       // seconds per get or put
    int drop_percent = 0;
    int orders = 1;
    unsigned seed = 1;
    double seller_away = 0; // seconds the seller is offline, from just before the buyer releases
};

struct Result {
    double pay = 0, paid = 0; // average seconds: order -> address shown, release clicked -> payout relayed
    int requests[3] = {}, polls[3] = {};
    bool complete = false;
};

static Result measure(const Setup& setup) {
    static const uint64_t AMOUNT = 1000000000000;
    static const double DELIVERY = 3600; // between the deposit and the release
    Simulation simulation;
    FakeChain chain;
    Dht dht;
    dht.random.seed(setup.seed);
    dht.drop_percent = setup.drop_percent;
    Result result;
    std::map<std::string, double> address_at, release_at, paid_at;
    std::map<std::string, std::shared_ptr<FakeMultisigWallet>> disk;
    const char * names[] = { "buyer", "seller", "arbiter" };
    const int count = setup.mode == EscrowMode::TwoOfThree ? 3 : 2;
    std::vector<std::unique_ptr<Party>> parties;
    std::vector<std::string> ids;
    for(int i = 0; i < setup.orders; ++i) ids.push_back("order-" + std::to_string(i));
    for(const auto& id : ids) dht.orders[id] = { { "buyer", "seller", AMOUNT } };
    int current = 0; // whose turn it is; only one thread runs at a time
    dht.on_request = [&] {
        const int me = current;
        ++result.requests[me];
        simulation.sleep(setup.request);
        current = me;
    };
    for(int i = 0; i < count; ++i) {
        EscrowWalletSource source;
        source.open = [&, i](const EscrowTerms& terms, EscrowRole, bool) -> std::unique_ptr<MultisigWallet> {
            auto& wallet = disk[names[i] + ("-" + terms.order_id)];
            if(!wallet) wallet = std::make_shared<FakeMultisigWallet>(chain, names[i] + ("-" + terms.order_id));
            wallet->reload();
            return std::make_unique<Padded>(wallet, [&, id = terms.order_id] { paid_at.emplace(id, simulation.time); });
        };
        parties.push_back(std::make_unique<Party>(dht, std::make_unique<Identity>(dht, names[i]), "escrow-latency-" + std::string(names[i]) + ".sqlite3",
            make_escrow_session_factory(source, {}, [] { return now; }), EscrowArbiter{ "arbiter", "payout-arbiter", 50 }));
    }
    int finished = 0;
    std::vector<std::function<void()>> bodies;
    for(int i = 0; i < count; ++i) bodies.push_back([&, i] { // EscrowWorker::run() and a user who clicks at once
        const auto wait = [&](double seconds) { simulation.sleep(std::max(0.0, seconds)); current = i; };
        current = i;
        EscrowController& c = *parties[i]->escrow;
        EscrowPace pace { EscrowSchedule{} };
        std::mt19937 random { setup.seed * 10 + i };
        if(i == 0) for(const auto& id : ids) c.offer(id, AMOUNT, setup.mode, "seller", { "arbiter", "payout-arbiter", 50 }, 1790000000);
        else wait(random() % 120); // the clients were started at different times
        double poll_at = simulation.time;
        bool away = false, counted = false;
        while(true) {
            double click_at = 1e18;
            for(const auto& [id, at] : release_at) if(i == 0 && at > 0) click_at = std::min(click_at, at);
            wait(std::min(poll_at, click_at) - simulation.time);
            if(click_at <= simulation.time) {
                for(auto& [id, at] : release_at) if(at > 0 && at <= simulation.time) {
                    const std::string error = c.approve_release(id);
                    check(error.empty(), "release: " + error);
                    at = 0;
                }
                poll_at = simulation.time;
                continue;
            }
            if(i == 1 && setup.seller_away > 0 && !away && address_at.size() == ids.size() && simulation.time > address_at.begin()->second + DELIVERY - 60) {
                away = true;
                wait(setup.seller_away);
            }
            ++result.polls[i];
            const bool ok = c.poll();
            poll_at = simulation.time + std::chrono::duration<double>(pace.after_poll(ok, c)).count();
            size_t over = 0;
            for(const auto& id : ids) {
                const EscrowRecord r = parties[i]->record(id);
                check(r.status.alarm.empty(), "alarm: " + r.status.alarm + " " + r.status.notice);
                if(i > 0 && r.stage == "offered") {
                    const std::string error = c.accept(id);
                    check(error.empty(), "accept: " + error);
                    poll_at = simulation.time;
                }
                if(i == 0 && !r.status.address.empty() && !address_at.count(id)) {
                    address_at[id] = simulation.time;
                    chain.deposit(r.status.address, AMOUNT);
                    release_at[id] = simulation.time + DELIVERY;
                }
                over += r.finished;
            }
            if(over == ids.size() && !counted) { counted = true; if(++finished == count) result.complete = true; }
            if(result.complete || simulation.time > 30 * 24 * 3600) { simulation.stop(); return; }
        }
    });
    simulation.run(bodies);
    for(const auto& id : ids) {
        result.pay += address_at[id] / ids.size();
        result.paid += (paid_at[id] - address_at[id] - DELIVERY) / ids.size();
    }
    const uint64_t fee = setup.mode == EscrowMode::TwoOfThree ? AMOUNT / 200 : 0;
    std::map<std::string, uint64_t> expected { { "payout-seller", (AMOUNT - fee - chain.fee) * ids.size() } };
    if(fee) expected["payout-arbiter"] = fee * ids.size();
    check(result.complete && chain.relayed.size() == ids.size() && chain.paid == expected, "every order is paid once");
    check(!chain.nonce_reused(), "no nonce was used twice");
    return result;
}

static Result average(Setup setup, int seeds) {
    Result sum;
    for(int i = 1; i <= seeds; ++i) {
        setup.seed = i;
        const Result r = measure(setup);
        sum.pay += r.pay / seeds; sum.paid += r.paid / seeds;
        for(int p = 0; p < 3; ++p) { sum.requests[p] += r.requests[p]; sum.polls[p] += r.polls[p]; }
    }
    for(int p = 0; p < 3; ++p) { sum.requests[p] /= seeds; sum.polls[p] /= seeds; }
    return sum;
}

int main(int argc, char ** argv) {
    const bool quick = argc > 1 && !std::strcmp(argv[1], "quick");
    if(!quick) key_bits = 4096; // as in neroshop, the messages are longer then
    std::printf("%-8s %5s %5s %6s | %9s %9s | requests buyer/seller/arbiter\n", "mode", "s/req", "lost", "orders", "to pay s", "release s");
    const auto row = [&](const Setup& s, int seeds) {
        const Result r = average(s, seeds);
        std::printf("%-8s %5g %4d%% %6d | %9.0f %9.0f | %d/%d/%d\n", s.mode == EscrowMode::TwoOfTwo ? "2-of-2" : "2-of-3", s.request, s.drop_percent, s.orders,
            r.pay, r.paid, r.requests[0], r.requests[1], r.requests[2]);
        std::fflush(stdout);
        return r;
    };
    for(EscrowMode mode : { EscrowMode::TwoOfTwo, EscrowMode::TwoOfThree }) {
        for(double request : { 1.0, 5.0, 12.0 }) for(int drop : { 0, 10 }) {
            if(!quick || request == 5) row({ mode, request, drop }, quick ? 1 : drop ? 12 : 4);
        }
        if(!quick) for(int drop : { 0, 10 }) row({ mode, 5, drop, 10 }, 1);
    }
    Setup away { EscrowMode::TwoOfTwo, 5 };
    away.seller_away = 3 * 24 * 3600;
    const Result r = average(away, 1);
    std::printf("seller offline for 3 days: buyer sends %d requests in %d polls, paid %.0f s after the seller is back\n",
        r.requests[0], r.polls[0], r.paid - (away.seller_away - 60));
    std::printf("%d failed\n", failures);
    return failures ? 1 : 0;
}
