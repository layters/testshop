// Whole orders, from the offer to the payout, between three complete clients (see lab.hpp).
// SIMULATED: wallets and chain (fake_multisig_wallet.hpp). No Monero, no network, no real funds.
//   escrow_flow_test [quick | <part>/<parts>]
//   escrow_flow_test chaos <first seed> <last seed>   many power cuts for everybody, see chaos()
//   escrow_flow_test shrink <seed>                    the shortest list of power cuts that still fails

#include "lab.hpp"
#include "../fake_multisig_wallet.hpp"

using namespace lab;

static int checks = 0, failures = 0;
static std::string context, files = "escrow-flow-";
static void check(bool ok, const std::string& what) {
    ++checks;
    if(ok) return;
    ++failures;
    std::cout << "FAIL " << context << ": " << what << "\n";
}

static const uint64_t AMOUNT = 1234567890123;
static bool slow_blocks = false; // payouts stay without 10 confirmations

// Like MoneroMultisigWallet: create_payout() and sign() save before they return
class Wallet : public FakeMultisigWallet {
    FakeChain& chain; Power& power; sqlite3 *& database; bool& stored_first;
public:
    Wallet(FakeChain& chain, const std::string& id, Power& power, sqlite3 *& database, bool& stored_first)
        : FakeMultisigWallet(chain, id), chain(chain), power(power), database(database), stored_first(stored_first) {}
    void save() override {
        if(!sqlite3_get_autocommit(database)) stored_first = false; // the state is not on the disk yet
        if(!power.on()) throw std::runtime_error("power cut");
        FakeMultisigWallet::save();
    }
    std::string create_payout(const std::vector<Payout>& payouts, bool subtract) override {
        std::string hex = FakeMultisigWallet::create_payout(payouts, subtract);
        save();
        return hex;
    }
    SignResult sign(const std::string& hex) override {
        SignResult result = FakeMultisigWallet::sign(hex);
        save();
        return result;
    }
    std::function<void()> before_submit;
    std::vector<std::string> submitted;
    std::vector<std::string> submit(const std::string& hex) override {
        submitted.push_back(hex);
        if(before_submit) before_submit();
        if(!power.on()) throw std::runtime_error("power cut");
        return FakeMultisigWallet::submit(hex);
    }
    PayoutState payout_state(const std::vector<std::string>& txids) override {
        const PayoutState state = FakeMultisigWallet::payout_state(txids);
        return state == PayoutState::Pending && !slow_blocks ? PayoutState::Final : state; // a minute is a long time here
    }
};

// Real key exchange messages and nonces fill several DHT values, so these have to as well
static std::string padded(std::string text) { return text.empty() ? text : text + std::string(3000, '.'); }
static std::vector<std::string> trimmed(std::vector<std::string> texts) {
    for(auto& text : texts) text.erase(text.find_last_not_of('.') + 1);
    return texts;
}

// The controller owns a handle, the wallet itself stays "on the disk"
struct Handle : MultisigWallet {
    Wallet& w; int& open;
    Handle(Wallet& w, int& open) : w(w), open(open) { ++open; }
    ~Handle() override { --open; }
    std::string prepare() override { return padded(w.prepare()); }
    std::string make(const std::vector<std::string>& p, int t) override { return padded(w.make(trimmed(p), t)); }
    std::string exchange(const std::vector<std::string>& p) override { return padded(w.exchange(trimmed(p))); }
    bool ready() const override { return w.ready(); }
    std::string address() const override { return w.address(); }
    std::string export_info() override { return padded(w.export_info()); }
    void import_info(const std::vector<std::string>& p) override { w.import_info(trimmed(p)); }
    uint64_t unlocked_balance() override { return w.unlocked_balance(); }
    uint64_t locked_balance() override { return w.locked_balance(); }
    std::string create_payout(const std::vector<Payout>& p, bool s) override { return w.create_payout(p, s); }
    TxSummary describe(const std::string& h) override { return w.describe(h); }
    SignResult sign(const std::string& h) override { return w.sign(h); }
    std::vector<std::string> submit(const std::string& h) override { return w.submit(h); }
    PayoutState payout_state(const std::vector<std::string>& txids) override { return w.payout_state(txids); }
    void save() override { w.save(); }
};

struct World {
    FakeChain chain;
    Dht dht;
    bool refresh_unavailable = false;
    std::function<void()> on_refresh;
    int open_wallets = 0, opened = 0; // now, and how often
    std::map<std::string, std::unique_ptr<Wallet>> disk; // wallet files
    std::vector<std::unique_ptr<Party>> parties;

    explicit World(const std::vector<std::string>& names = { "buyer", "seller", "arbiter" }) {
        const EscrowArbiter market { "arbiter", "payout-arbiter", 50 };
        for(const std::string& name : names) {
            const size_t index = parties.size();
            EscrowWalletSource source;
            source.refresh = [this](MultisigWallet&) {
                if(on_refresh) on_refresh();
                if(refresh_unavailable) throw std::runtime_error("cannot reach the wallet daemon");
            };
            source.open = [this, name, index](const EscrowTerms& terms, EscrowRole, bool is_new) -> std::unique_ptr<MultisigWallet> {
                Party& p = *parties.at(index);
                const std::string file = name + "-" + escrow_negotiation_hash(terms).substr(0, 8);
                auto& wallet = disk[file];
                if(!wallet) {
                    if(!is_new) throw EscrowError("escrow_wallet_file_missing");
                    if(!p.power.on()) throw std::runtime_error("power cut");
                    wallet = std::make_unique<Wallet>(chain, file, p.power, p.database, p.transport.stored_first);
                }
                wallet->reload();
                ++opened;
                return std::make_unique<Handle>(*wallet, open_wallets);
            };
            parties.push_back(std::make_unique<Party>(dht, std::make_unique<Identity>(dht, name), files + name + ".sqlite3",
                make_escrow_session_factory(source, {}, [] { return now; }), market));
        }
    }
    Party& buyer() { return *parties[0]; }
    Party& seller() { return *parties[1]; }
    Party& arbiter() { return *parties[2]; }

    std::string play(Order& order) { return run(order, buyer(), seller(), arbiter(), dht.drop_percent ? 400 : 60); }
    Order order(const std::string& id, EscrowMode mode, Goal goal) {
        return { id, mode, goal, AMOUNT, [this](const std::string& address, uint64_t amount) { chain.deposit(address, amount); } };
    }

    // Everything that was ever sent, as the recipients can read it, whether it arrived or not
    void reveal_all() {
        std::map<std::string, std::string> slots; // order, sender, type and round -> what was said, receipts aside
        for(const auto& party : parties) {
            EscrowReassembler parts;
            const std::string box = escrow_mailbox(party->identity->id());
            for(const auto& [key, value] : dht.said) if(json::parse(value)["recipient_id"] == box) parts.add(key, value);
            for(const auto& [blob, keys] : parts.complete()) {
                const auto text = escrow_open(party->identity->private_key(), party->identity->id(), blob);
                if(!text) continue;
                const EscrowEnvelope e = escrow_envelope_from_json(json::parse(*text));
                const std::string slot = e.message.order_id + " " + e.message.sender_id + " " + e.message.type + " " + std::to_string(e.message.round);
                if(e.message.type != "ack") check(slots.emplace(slot, e.message.payload).first->second == e.message.payload, "one answer per round, not two different ones: " + slot);
                if(e.message.type.size() > 3 && e.message.type.substr(e.message.type.size() - 3) == ".tx") chain.reveal(json::parse(e.message.payload)["tx"]);
            }
        }
    }

    // However a 2-of-3 order ends, the arbiter gets the agreed fee out of the escrow
    void check_money(Goal goal, EscrowMode mode) {
        const uint64_t fee = mode == EscrowMode::TwoOfThree ? AMOUNT / 200 : 0;
        const bool to_seller = goal == Goal::Release || goal == Goal::RuleForSeller;
        std::map<std::string, uint64_t> expected { { to_seller ? "payout-seller" : "payout-buyer", AMOUNT - fee - chain.fee } };
        if(fee) expected["payout-arbiter"] = fee;
        check(chain.paid == expected, "exactly the agreed payout");
        check(chain.relayed.size() == 1, "paid once");
        reveal_all();
        check(!chain.nonce_reused(), "no nonce was used for two transactions");
        for(const auto& party : parties) check(party->transport.stored_first, party->file + " stored its state before it changed the wallet or sent anything");
        check(open_wallets == 0, "no escrow wallet stays open after the end");
    }
};

struct Case { const char * name; EscrowMode mode; Goal goal; };
static const Case cases[] = {
    { "2-of-2 release", EscrowMode::TwoOfTwo, Goal::Release },
    { "2-of-2 refund", EscrowMode::TwoOfTwo, Goal::Refund },
    { "2-of-3 release", EscrowMode::TwoOfThree, Goal::Release },
    { "2-of-3 refund", EscrowMode::TwoOfThree, Goal::Refund },
    { "2-of-3 dispute, buyer wins", EscrowMode::TwoOfThree, Goal::RuleForBuyer },
    { "2-of-3 dispute, seller wins", EscrowMode::TwoOfThree, Goal::RuleForSeller },
};

// False if the order ended before the power cut was due
static bool play_once(const Case& test, int party, int cut_at, std::vector<int> * events = nullptr) {
    World world;
    world.dht.orders["order-1"].push_back({ "mallory", "seller", 1 }); // a stranger's record with the same id blocks nothing
    if(party >= 0) world.parties[party]->power.cut_at = world.parties[party]->power.events + cut_at;
    std::vector<int> before;
    for(const auto& p : world.parties) before.push_back(p->power.events);
    Order order = world.order("order-1", test.mode, test.goal);
    const std::string problem = world.play(order);
    check(problem.empty(), problem);
    if(party < 0 && problem.empty()) {
        const char * outcome = test.goal == Goal::Release ? "Release to the seller" :
            test.goal == Goal::Refund ? "Refund to the buyer" :
            test.goal == Goal::RuleForBuyer ? "Ruling for the buyer" : "Ruling for the seller";
        for(const auto& p : world.parties) {
            if(p.get() == &world.arbiter() && test.mode == EscrowMode::TwoOfTwo) continue;
            const auto status = p->record(order.id).status;
            check((status.hint == "ruling") == (test.goal == Goal::RuleForBuyer || test.goal == Goal::RuleForSeller),
                p->file + " identifies a ruling after the wallet has closed");
            const auto& shown = status.state;
            check(contains(shown, outcome), p->file + " should show " + outcome + ", saw " + shown);
        }
    }
    if(problem.empty()) world.check_money(test.goal, test.mode);
    if(events) for(size_t i = 0; i < before.size(); ++i) events->push_back(world.parties[i]->power.events - before[i]);
    if(party < 0) std::cout << "  " << test.name << ": " << order.rounds << " rounds, " << world.dht.values.size() << " DHT values\n";
    return party < 0 || world.parties[party]->restarts == 1;
}

// The power fails, and again just after the restart, while what the first cut swallowed is being queued.
// A message of which only some parts were queued would count as known and never be completed.
static void cut_twice(const Case& test, int party, int cut, int again) {
    World world;
    Power& power = world.parties[party]->power;
    power.cut_at = power.events + cut;
    power.again = again;
    Order order = world.order("order-1", test.mode, test.goal);
    const std::string problem = world.play(order);
    check(problem.empty(), problem);
    if(problem.empty()) world.check_money(test.goal, test.mode);
}

static int number(Party& party, const char * sql) {
    sqlite3_stmt * statement = nullptr;
    sqlite3_prepare_v2(party.database, sql, -1, &statement, nullptr);
    const int value = sqlite3_step(statement) == SQLITE_ROW ? sqlite3_column_int(statement, 0) : -1;
    sqlite3_finalize(statement);
    return value;
}

// One party is hardly ever there: after every few rounds it gets as far as step `cut`, then its power fails
// again. What it stored but did not queue is never asked for a second time, so it has to notice by itself.
static void hardly_there(const Case& test, int party, int cut) {
    World world;
    Party& p = *world.parties[party];
    Order order = world.order("order-1", test.mode, test.goal);
    int round = 0;
    order.after_round = [&] {
        p.power.cut_at = 0;
        if(++round < 48) p.power.cut_at = p.power.events + (round % 4 ? 1 : cut);
    };
    const std::string problem = run(order, world.buyer(), world.seller(), world.arbiter(), 120);
    check(problem.empty(), problem);
    if(problem.empty()) world.check_money(test.goal, test.mode);
}

// Both are there, but the DHT lost a message so often that the next repeat is hours away
static void back_after_a_while(bool restart) {
    context = restart ? "restarted after an outage" : "heard from the other side after an outage";
    World world;
    Party &buyer = world.buyer(), &seller = world.seller();
    world.dht.orders["order-1"] = { { "buyer", "seller", AMOUNT } };
    check(buyer.escrow->offer("order-1", AMOUNT, EscrowMode::TwoOfTwo, "seller", buyer.trusted, 1).empty(), "offered");
    seller.escrow->poll();
    check(seller.escrow->accept("order-1@buyer").empty(), "accepted");
    int puts = 0;
    const auto forget = [&](const char * who) { // loses what is in the mailbox
        auto& mail = world.dht.mail[escrow_mailbox(who)];
        puts += static_cast<int>(mail.size());
        for(const auto& key : mail) world.dht.values.erase(key);
        mail.clear();
    };
    // Everything the seller sends is lost for three days
    const auto lose = [&](int64_t until) {
        for(; now < until; now += 60) {
            seller.escrow->poll();
            forget("buyer");
        }
    };
    lose(now + 3 * 86400);
    const int chunks = number(seller, "SELECT COUNT(*) FROM escrow_outbox WHERE acked = 0;");
    check(puts > 0 && puts <= 30 * chunks, "few repeats in three days: " + std::to_string(puts) + " for " + std::to_string(chunks) + " parts");
    seller.escrow->poll();
    check(world.dht.mail[escrow_mailbox("buyer")].empty(), "the next repeat is not due");
    if(restart) {
        seller.restart();
        now += 60;
        seller.escrow->poll();
        check(!world.dht.mail[escrow_mailbox("buyer")].empty(), "a restart repeats it at once");
        // Starting over and over is no reason to send more often than once a minute
        for(int i = 0; i < 20; ++i) { forget("buyer"); seller.restart(); now += 2; seller.escrow->poll(); }
        check(world.dht.mail[escrow_mailbox("buyer")].empty(), "but not at every restart");
    } else {
        // The buyer asks again: that is a sign of life
        check(buyer.escrow->offer("order-1", AMOUNT, EscrowMode::TwoOfTwo, "seller", buyer.trusted, 1).empty(), "offered again");
        now += 60;
        seller.escrow->poll();
        check(!world.dht.mail[escrow_mailbox("buyer")].empty(), "a message from the buyer brings the repeat forward");
        const int64_t began = now;
        Order order = world.order("order-1", EscrowMode::TwoOfTwo, Goal::Release);
        world.dht.orders.clear();
        const std::string problem = run(order, buyer, seller, buyer, 60, 15);
        check(problem.empty(), problem);
        check(now - began < 600, "the whole order took " + std::to_string(now - began) + " s after that");
    }
}

struct Cut { int round, party, event; }; // the power fails at this event, counted from the start of the round
struct Chaos {
    std::string problem;
    std::vector<Cut> cuts; // those that happened
    int rounds = 0;
};

// Everybody loses power again and again, also while still busy recovering from the last time. In two of three
// seeds messages are lost, repeated and out of order as well. Then the power stays on, and the order has to
// end in a limited time, with one payout and one signature per round. `script`: these cuts instead of random ones.
static Chaos chaos(unsigned seed, const std::vector<Cut> * script = nullptr) {
    const Case& test = cases[seed % std::size(cases)];
    std::mt19937 random { seed };
    Chaos result;
    World world;
    world.dht.random.seed(seed);
    world.dht.drop_percent = std::vector<int>{ 0, 10, 25 }[seed / std::size(cases) % 3];
    const int stormy = 10 + static_cast<int>(random() % 70), often = 5 + static_cast<int>(random() % 60);
    const int calm = world.dht.drop_percent ? 1000 : 60; // rounds of a minute; a lost message is repeated ever more slowly
    const size_t count = test.mode == EscrowMode::TwoOfThree ? 3 : 2;
    int round = 0;
    std::vector<int> restarts(3);
    std::vector<Cut> planned(3);
    const auto plan = [&] {
        for(size_t i = 0; i < count; ++i) {
            Party& p = *world.parties[i];
            if(p.restarts > restarts[i]) { result.cuts.push_back(planned[i]); restarts[i] = p.restarts; }
            p.power.cut_at = 0;
            Cut cut { round, static_cast<int>(i), 0 };
            if(script) {
                for(const Cut& c : *script) if(c.round == round && c.party == cut.party) cut.event = c.event;
            } else if(round < stormy) cut.event = 1 + static_cast<int>(random() % (1 + random() % often)); // mostly soon
            planned[i] = cut;
            if(cut.event) p.power.cut_at = p.power.events + cut.event;
        }
        ++round;
    };
    plan();
    Order order = world.order("order-1", test.mode, test.goal);
    order.after_round = plan;
    const int failed = failures;
    try {
        result.problem = run(order, world.buyer(), world.seller(), world.arbiter(), stormy + calm);
    } catch(const std::exception& e) {
        result.problem = std::string("exception: ") + e.what();
    }
    result.rounds = order.rounds;
    for(size_t i = 0; i < count; ++i) if(world.parties[i]->restarts > restarts[i]) result.cuts.push_back(planned[i]);
    context = std::string(test.name) + ", chaos seed " + std::to_string(seed) + ", loss " + std::to_string(world.dht.drop_percent) + "%";
    if(!script) check(result.problem.empty(), result.problem);
    if(result.problem.empty()) world.check_money(test.goal, test.mode);
    if(result.problem.empty() && failures > failed) result.problem = "wrong payout";
    return result;
}

static int chaos_range(unsigned first, unsigned last) {
    int cuts = 0, longest = 0;
    std::string bad;
    for(unsigned seed = first; seed <= last; ++seed) {
        const Chaos c = chaos(seed);
        cuts += static_cast<int>(c.cuts.size());
        longest = std::max(longest, c.rounds);
        if(!c.problem.empty()) bad += " " + std::to_string(seed);
    }
    std::cout << "  seeds " << first << "-" << last << ": " << cuts << " power cuts, longest order " << longest << " rounds" << (bad.empty() ? "" : ", FAILED:" + bad) << "\n";
    return cuts;
}

static int shrink(unsigned seed) {
    // Keys and nonces differ from run to run, so a list counts as failing if it fails once in a few tries
    const auto fails = [&](const std::vector<Cut>& cuts) {
        for(int i = 0; i < 4; ++i) if(!chaos(seed, &cuts).problem.empty()) return true;
        return false;
    };
    std::vector<Cut> cuts;
    for(int i = 0; i < 10 && cuts.empty(); ++i) { const Chaos c = chaos(seed); if(!c.problem.empty()) cuts = c.cuts; }
    if(cuts.empty() || !fails(cuts)) { std::cout << "seed " << seed << " does not fail again\n"; return 1; }
    for(size_t size = cuts.size() / 2; size; size /= 2) {
        for(size_t at = 0; at < cuts.size();) {
            std::vector<Cut> fewer = cuts;
            fewer.erase(fewer.begin() + at, fewer.begin() + std::min(at + size, fewer.size()));
            if(fails(fewer)) cuts = fewer; else at += size;
        }
    }
    std::cout << context << ": " << cuts.size() << " power cuts are enough\n";
    for(const Cut& c : cuts) std::cout << "  round " << c.round << ", party " << c.party << ", event " << c.event << "\n";
    for(int i = 0; i < 6; ++i) { const Chaos c = chaos(seed, &cuts); if(!c.problem.empty()) { std::cout << c.problem << "\n"; break; } }
    return 0;
}

int main(int argc, char ** argv) {
    std::cout << std::unitbuf;
    if(argc == 3 && std::string(argv[1]) == "shrink") return shrink(std::stoul(argv[2]));
    if(argc == 4 && std::string(argv[1]) == "chaos") {
        chaos_range(std::stoul(argv[2]), std::stoul(argv[3]));
        std::cout << checks << " checks, " << failures << " failed\n";
        return failures ? 1 : 0;
    }
    const bool quick = argc > 1 && std::string(argv[1]) == "quick";
    int part = 1, parts = 1, runs = 0;
    if(argc > 1 && !quick && (std::sscanf(argv[1], "%d/%d", &part, &parts) != 2 || parts < 1)) return 2;
    const auto mine = [&] { return ++runs % parts == part % parts; };

    context = "idle polls";
    {
        World world;
        Order order = world.order("order-1", EscrowMode::TwoOfThree, Goal::RuleForBuyer);
        order.deposit = [](const std::string&, uint64_t) {}; // not paid yet
        run(order, world.buyer(), world.seller(), world.arbiter(), 12);
        for(const auto& p : world.parties) {
            p->escrow->poll();
            const int rows = sqlite3_total_changes(p->database), sent = world.dht.values.size();
            p->escrow->poll();
            check(sqlite3_total_changes(p->database) == rows && static_cast<int>(world.dht.values.size()) == sent, p->file + " writes nothing when nothing changed");
        }
    }

    std::cout << "every way an order can end\n";
    std::vector<std::vector<int>> events(std::size(cases));
    for(size_t i = 0; i < std::size(cases); ++i) { context = cases[i].name; play_once(cases[i], -1, 0, &events[i]); }

    std::cout << "power cut before every single database commit, wallet file write, broadcast and DHT put\n";
    int cuts = 0;
    for(size_t i = 0; i < std::size(cases); ++i) for(int party = 0; party < 3; ++party) {
        for(int cut = 1; cut <= events[i][party]; cut += quick ? 7 : 1) {
            if(cut % parts != part % parts) continue; // not mine(): the number of events is a bit random, and each part has to count the same
            ++cuts;
            context = std::string(cases[i].name) + ", party " + std::to_string(party) + ", event " + std::to_string(cut) + "/" + std::to_string(events[i][party]);
            // Keys and nonces are random, so an order takes an event more or less each time. If this one was
            // over too early the same event is tried again, and then the one before it
            bool happened = false;
            for(int attempt = 0; attempt < 12 && !happened; ++attempt) happened = play_once(cases[i], party, attempt < 8 || cut == 1 ? cut : cut - 1);
            check(happened, "the power cut happened");
        }
    }
    std::cout << "  " << cuts << " power cuts\n";

    std::cout << "a second power cut right after the restart\n";
    for(int party = 0; party < 2; ++party) for(int cut = 1; cut <= 60; cut += quick ? 3 : 1) for(int again = 3; again <= 12; ++again) {
        if(!mine()) continue;
        context = std::string(cases[0].name) + ", party " + std::to_string(party) + ", events " + std::to_string(cut) + " and " + std::to_string(again) + " later";
        cut_twice(cases[0], party, cut, again);
    }

    // One cut is repaired by the message that is read again. The next one can come before the answer is
    // stored, so everybody loses power over and over, mostly after a few steps.
    std::cout << "everybody loses power again and again\n";
    int again = 0;
    for(unsigned seed = 1; seed <= (quick ? 5u : 60u); ++seed) for(const Case& test : cases) {
        if(!mine()) continue;
        context = std::string(test.name) + ", power cuts with seed " + std::to_string(seed);
        World world;
        std::mt19937 random { seed };
        Order order = world.order("order-1", test.mode, test.goal);
        order.after_round = [&] {
            for(auto& p : world.parties) if(!p->power.cut_at) p->power.cut_at = p->power.events + 1 + static_cast<int>(random() % (1 + random() % 60));
        };
        order.after_round();
        const std::string problem = run(order, world.buyer(), world.seller(), world.arbiter(), 900);
        check(problem.empty(), problem);
        if(problem.empty()) world.check_money(test.goal, test.mode);
        for(auto& p : world.parties) again += p->restarts;
    }
    std::cout << "  " << again << " power cuts\n";

    std::cout << "somebody is hardly ever there\n";
    for(const Case& test : cases) for(int party = 0; party < (test.mode == EscrowMode::TwoOfThree ? 3 : 2); ++party) for(int cut = 2; cut <= 40; cut += quick ? 5 : 1) {
        if(!mine()) continue;
        context = std::string(test.name) + ", party " + std::to_string(party) + " always stops at step " + std::to_string(cut);
        hardly_there(test, party, cut);
    }
    if(mine()) back_after_a_while(false);
    if(mine()) back_after_a_while(true);

    std::cout << "messages lost, repeated and out of order\n";
    int lost = 0, doubled = 0;
    for(unsigned seed = 1; seed <= (quick ? 3u : 20u); ++seed) for(const Case& test : cases) {
        if(!mine()) continue;
        context = std::string(test.name) + ", seed " + std::to_string(seed);
        World world;
        world.dht.random.seed(seed);
        world.dht.drop_percent = 25;
        Order order = world.order("order-1", test.mode, test.goal);
        const std::string problem = world.play(order);
        check(problem.empty(), problem);
        if(problem.empty()) world.check_money(test.goal, test.mode);
        lost += world.dht.lost;
        doubled += world.dht.doubled;
    }
    std::cout << "  " << lost << " lost, " << doubled << " repeated\n";

    std::cout << "two orders of the same people at the same time\n";
    for(const Case& first : cases) for(const Case& second : cases) {
        if(!mine()) continue;
        context = std::string(first.name) + " next to " + second.name;
        World world;
        Order one = world.order("order-1", first.mode, first.goal), two = world.order("order-2", second.mode, second.goal);
        two.amount = AMOUNT / 3;
        one.after_round = [&] { if(one.rounds % 5 == 0) for(auto& p : world.parties) p->restart(); };
        const std::string problem = run({ &one, &two }, world.buyer(), world.seller(), world.arbiter());
        check(problem.empty(), problem);
        std::map<std::string, uint64_t> expected;
        for(const Order * order : { &one, &two }) {
            const uint64_t fee = order->mode == EscrowMode::TwoOfThree ? order->amount / 200 : 0;
            expected[order->goal == Goal::Release || order->goal == Goal::RuleForSeller ? "payout-seller" : "payout-buyer"] += order->amount - fee - world.chain.fee;
            if(fee) expected["payout-arbiter"] += fee;
        }
        check(one.address != two.address, "each order has its own escrow");
        check(world.chain.paid == expected && world.chain.relayed.size() == 2, "each order is paid once and to the right side");
        check(world.open_wallets == 0, "no escrow wallet stays open after the end");
    }

    context = "failed transaction";
    {
        World world;
        Order order = world.order("order-1", EscrowMode::TwoOfThree, Goal::RuleForBuyer);
        order.deposit = [](const std::string&, uint64_t) {}; // not paid yet
        run(order, world.buyer(), world.seller(), world.arbiter(), 12);
        const int open = world.open_wallets;
        Party& buyer = world.buyer();
        buyer.power.cut_at = buyer.power.events + 1;
        check(open == 3 && !buyer.escrow->offer("order-2", AMOUNT, EscrowMode::TwoOfTwo, "seller", {}, 1790000000).empty(), "the offer was not stored");
        check(world.open_wallets == open, "the wallets of other orders stay open");
    }

    context = "wallet file";
    {
        World world;
        Order order = world.order("order-1", EscrowMode::TwoOfTwo, Goal::Release);
        order.deposit = [&](const std::string&, uint64_t) {}; // never paid
        run(order, world.buyer(), world.seller(), world.arbiter(), 10);
        check(!order.address.empty(), "the address was shown");
        world.disk.clear();
        world.buyer().restart();
        world.buyer().escrow->poll();
        check(world.buyer().record("order-1").error == "escrow_wallet_file_missing", "a lost wallet file is reported");
        check(world.disk.count("buyer") == 0 && world.open_wallets <= 1, "and not replaced by a new wallet");
    }

    std::cout << checks << " checks, " << failures << " failed\n";
    return failures ? 1 : 0;
}
