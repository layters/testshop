// Whole escrow orders with real Monero wallets on a private regtest chain: three complete clients
// (see lab.hpp), each with its own main wallet on the disk. Signatures, payout addresses, escrow
// wallets, the deposit and the payouts are real, and so is every balance that is compared.
// SIMULATED: the DHT, and the clock of the clients (a round counts as a minute).
//
//   escrow_real_flow_test <scenario> <daemon rpc uri> <empty work directory>
//
// The daemon has to be "monerod --regtest --offline", see ../escrow_wallet/run.sh. All wallets are throw-away wallets.

#include "lab.hpp"
#include "core/tools/base64.hpp"
#include "core/wallet/monero/multisig_wallet.hpp"
#include "core/wallet/monero/signature.hpp"

#include <daemon/monero_daemon_rpc.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <set>
#include <thread>

namespace fs = std::filesystem;
using namespace lab;

namespace {

constexpr auto NETWORK = monero::monero_network_type::MAINNET; // regtest uses mainnet address prefixes
constexpr uint64_t AMOUNT = 1234567890123ULL;
constexpr uint64_t ARBITER_FEE = AMOUNT / 200;       // 0.5 %, rounded down
constexpr uint64_t MAX_NETWORK_FEE = 5000000000ULL;  // the limit in EscrowPolicy
constexpr uint64_t CRUMB = 500000000ULL;             // too small to be worth an output, stays in the escrow
constexpr uint64_t SURPLUS = 10000000000ULL;         // goes back to the buyer
constexpr uint64_t SHORT = 234567890123ULL;          // what the buyer forgets to pay
constexpr int REORG = 95;                            // blocks, wallets accept up to 100. Mining rewards are locked for 60 blocks and
                                                     // not used in rings before, so with much less a lost payout would stay valid
enum { BUYER, SELLER, ARBITER };
const std::vector<std::string> ROLES { "buyer", "seller", "arbiter" };

int checks = 0;
void check(bool ok, const std::string& what) {
    if(!ok) throw std::runtime_error("CHECK FAILED: " + what);
    ++checks;
}
void say(const std::string& what) { std::cout << "  ok: " << what << std::endl; }

using MainWallet = std::unique_ptr<monero::monero_wallet_full>;
using Seconds = std::chrono::duration<double>;
double since(std::chrono::steady_clock::time_point start) { return Seconds(std::chrono::steady_clock::now() - start).count(); }

struct Chain {
    std::string uri;
    fs::path dir;
    monero::monero_daemon_rpc daemon;
    MainWallet miner;
    std::ofstream secrets;       // run.sh looks for these in the output
    std::set<std::string> known; // transactions made by this test, not by an escrow

    Chain(const std::string& uri, const fs::path& dir) : uri(uri), dir(dir), daemon(uri), secrets(dir / "secrets.txt") {
        check(daemon.is_connected() && daemon.get_height() < 10, "a new private chain");
        miner = create("");
    }
    std::shared_ptr<monero::monero_rpc_connection> connection() const { return std::make_shared<monero::monero_rpc_connection>(uri); }
    MainWallet create(const std::string& path) {
        monero::monero_wallet_config config;
        config.m_path = path;
        config.m_password = std::string("ordinary");
        config.m_network_type = NETWORK;
        config.m_regtest = true;
        config.m_server = connection();
        MainWallet wallet(monero::monero_wallet_full::create_wallet(config));
        secrets << wallet->get_primary_address() << "\n" << wallet->get_seed() << std::endl;
        return wallet;
    }
    uint64_t height() { return daemon.get_height(); }
    void mine(int blocks) { while(blocks-- > 0) daemon.generate_blocks(miner->get_primary_address(), 1); }
    // An ordinary wallet remembers the height of the daemon for 30 seconds. A new connection makes it ask again.
    void sync(monero::monero_wallet_full& wallet) {
        wallet.set_daemon_connection(connection());
        const uint64_t target = height();
        for(int i = 0; i < 3 && wallet.get_height() < target; ++i) wallet.sync();
        if(wallet.get_height() < target) throw std::runtime_error("an ordinary wallet does not sync");
    }
    // Returns the network fee
    uint64_t pay(monero::monero_wallet_full& from, const std::string& address, uint64_t amount) {
        sync(from);
        monero::monero_tx_config config;
        config.m_account_index = 0;
        config.m_address = address;
        config.m_amount = amount;
        config.m_relay = true;
        const auto tx = from.create_tx(config);
        known.insert(tx->m_hash.get());
        return tx->m_fee.get();
    }
    // Everything in the chain since then that is neither a mining reward nor made by pay()
    std::vector<std::shared_ptr<monero::monero_tx>> payouts(uint64_t since) {
        std::vector<std::string> unknown;
        for(uint64_t h = since, end = height(); h < end; ++h) {
            for(const std::string& hash : daemon.get_block_by_height(h)->m_tx_hashes) if(!known.count(hash)) unknown.push_back(hash);
        }
        return unknown.empty() ? std::vector<std::shared_ptr<monero::monero_tx>>() : daemon.get_txs(unknown);
    }
};

// One person: the main wallet and what neroshop takes from it (compare src/gui/escrow_dht.cpp)
struct Member {
    Chain& chain;
    std::string role, path, payout;
    MainWallet wallet;
    uint64_t before = 0, spent = 0; // piconero

    Member(Chain& chain, const std::string& role, const fs::path& dir) : chain(chain), role(role), path((dir / (role + "-main")).string()) {
        wallet = chain.create(path);
        new_payout();
    }
    void new_payout() {
        payout = wallet->create_subaddress(0, "neroshop escrow").m_address.get();
        chain.secrets << payout << std::endl;
    }
    void reopen() {
        wallet->close(true);
        wallet.reset(monero::monero_wallet_full::open_wallet(path, "ordinary", NETWORK, true));
        wallet->set_daemon_connection(chain.connection());
        new_payout(); // every start of neroshop takes a new one
    }
    uint64_t balance() { chain.sync(*wallet); return wallet->get_balance(); }
};

class WalletIdentity : public EscrowIdentity {
public:
    Member& me;
    explicit WalletIdentity(Member& me) : me(me) {}
    const std::pair<std::string, std::string>& keys() const { // full size, unlike those of lab.hpp
        static std::map<std::string, std::pair<std::string, std::string>> all;
        auto& pair = all[me.role];
        if(pair.first.empty()) {
            EVP_PKEY * key = neroshop::crypto::rsa_generate_keys_get();
            pair = { neroshop::crypto::rsa_get_public_key(key), neroshop::crypto::rsa_get_private_key(key) };
            EVP_PKEY_free(key);
        }
        return pair;
    }
    std::string id() const override { return me.wallet->get_primary_address(); }
    std::string sign(const std::string& text) override { return me.wallet->sign_message(text, monero::monero_message_signature_type::SIGN_WITH_SPEND_KEY, 0, 0); }
    bool verify(const std::string& text, const std::string& address, const std::string& signature) override {
        try { return is_spend_key_signature(me.wallet->verify_message(text, address, signature)); } catch(const std::exception&) { return false; }
    }
    std::string public_key() const override { return keys().first; }
    std::string private_key() const override { return keys().second; }
    std::string payout_address() override { return me.payout; }
};

struct Scenario {
    const char * name; EscrowMode mode; Goal goal;
    enum What { Plain, Reopen, PowerCuts, Lossy, Crumb, Surplus, LateSurplus, TopUp, ShortRefund, Dropped, StaleHeight, TwoOrders, Lost } what = Plain;
    bool reopen = what == Reopen;
};
constexpr auto TWO = EscrowMode::TwoOfTwo;
constexpr auto THREE = EscrowMode::TwoOfThree;
const std::vector<Scenario> SCENARIOS {
    { "release_2of3", THREE, Goal::Release },
    { "refund_2of3", THREE, Goal::Refund },
    { "ruling_buyer", THREE, Goal::RuleForBuyer },
    { "ruling_seller", THREE, Goal::RuleForSeller },
    { "release_2of2", TWO, Goal::Release },
    { "refund_2of2", TWO, Goal::Refund },
    { "reopen_release_2of3", THREE, Goal::Release, Scenario::Reopen },
    { "reopen_ruling_buyer", THREE, Goal::RuleForBuyer, Scenario::Reopen },
    { "reopen_refund_2of2", TWO, Goal::Refund, Scenario::Reopen },
    { "cuts_release_2of3", THREE, Goal::Release, Scenario::PowerCuts },
    { "cuts_ruling_seller", THREE, Goal::RuleForSeller, Scenario::PowerCuts },
    { "cuts_refund_2of2", TWO, Goal::Refund, Scenario::PowerCuts },
    { "lossy_release_2of3", THREE, Goal::Release, Scenario::Lossy },
    { "lossy_ruling_buyer", THREE, Goal::RuleForBuyer, Scenario::Lossy },
    { "crumb_release_2of3", THREE, Goal::Release, Scenario::Crumb },
    { "crumb_refund_2of2", TWO, Goal::Refund, Scenario::Crumb },
    { "surplus_release_2of3", THREE, Goal::Release, Scenario::Surplus },
    { "late_release_2of3", THREE, Goal::Release, Scenario::LateSurplus },
    { "surplus_ruling_seller", THREE, Goal::RuleForSeller, Scenario::Surplus },
    { "topup_release_2of3", THREE, Goal::Release, Scenario::TopUp },
    { "short_refund_2of2", TWO, Goal::Refund, Scenario::ShortRefund },
    { "dropped_release_2of3", THREE, Goal::Release, Scenario::Dropped },
    { "dropped_reopen_2of2", TWO, Goal::Release, Scenario::Dropped, true },
    { "stale_height_2of3", THREE, Goal::Release, Scenario::StaleHeight },
    { "two_orders", THREE, Goal::Release, Scenario::TwoOrders },
    { "lost_release_2of3", THREE, Goal::Release, Scenario::Lost },
    { "lost_refund_2of2", TWO, Goal::Refund, Scenario::Lost, true },
    { "lost_ruling_buyer", THREE, Goal::RuleForBuyer, Scenario::Lost },
};

// The transaction ids this client knows for the payout: its own, or those the winner reported
std::set<std::string> reported_txids(Party& p, const std::string& order) {
    sqlite3_stmt * statement = nullptr;
    sqlite3_prepare_v2(p.database, "SELECT session FROM escrow_session WHERE order_id = ?1;", -1, &statement, nullptr);
    sqlite3_bind_text(statement, 1, order.c_str(), -1, SQLITE_TRANSIENT);
    std::string blob;
    if(sqlite3_step(statement) == SQLITE_ROW) blob = reinterpret_cast<const char *>(sqlite3_column_text(statement, 0));
    sqlite3_finalize(statement);
    const json state = json::parse(json::parse(base64_decode(blob)).at("state").get<std::string>());
    std::set<std::string> ids;
    for(const auto& id : state.at("txids")) ids.insert(id.get<std::string>());
    for(const auto& [slot, value] : state.at("received").items()) if(contains(slot, ".done@")) {
        const json payload = json::parse(value.at(1).get<std::string>());
        for(const auto& id : payload.at("txids")) ids.insert(id.get<std::string>());
    }
    return ids;
}

// Everybody starts neroshop
void install(std::vector<std::unique_ptr<Party>>& parties, std::vector<std::unique_ptr<Member>>& members, Dht& dht, const fs::path& dir) {
    const EscrowArbiter market { members[ARBITER]->wallet->get_primary_address(), members[ARBITER]->payout, 50 };
    for(size_t i = 0; i < 3; ++i) {
        Member& me = *members[i];
        const std::string directory = (dir / (me.role + "-escrow")).string();
        const EscrowSessionFactory factory = [&parties, &me, i, directory](const EscrowTerms& terms, EscrowRole role, const std::string& saved, EscrowPersist persist) {
            if(parties.at(i)->power.off) throw std::runtime_error("power cut");
            return default_escrow_session_factory(*me.wallet, directory, true)(terms, role, saved, std::move(persist));
        };
        parties.push_back(std::make_unique<Party>(dht, std::make_unique<WalletIdentity>(me), (dir / (me.role + ".sqlite3")).string(), factory, market));
    }
}

void play(const Scenario& scenario, Chain& chain, unsigned seed) {
    const fs::path dir = chain.dir / std::to_string(seed);
    fs::create_directory(dir);
    const uint64_t first_block = chain.height();
    const auto start = std::chrono::steady_clock::now();
    const bool stale = scenario.what == Scenario::StaleHeight;
    const size_t count = scenario.mode == THREE ? 3 : 2;
    std::vector<std::unique_ptr<Member>> members;
    const auto enter = [&] { for(const auto& role : ROLES) members.push_back(std::make_unique<Member>(chain, role, dir)); };
    if(stale) enter(); // these main wallets believe for 30 seconds that the chain is empty
    if(seed == 1) chain.mine(130); // 60 blocks to unlock a mining reward, and enough outputs for the rings
    if(!stale) enter();
    for(int i = 0; i < 2; ++i) chain.pay(*chain.miner, members[BUYER]->wallet->get_primary_address(), 2 * AMOUNT);
    chain.mine(11);
    if(!stale) for(auto& m : members) m->before = m->balance();
    else members[BUYER]->before = members[BUYER]->balance();
    check(members[BUYER]->before == 4 * AMOUNT && members[SELLER]->before == 0 && members[ARBITER]->before == 0, "the buyer has money, the others have none");

    Dht dht;
    if(scenario.what == Scenario::Lossy) dht.drop_percent = 20; // lost, doubled, unreadable and in any order
    dht.random.seed(seed);
    std::vector<std::unique_ptr<Party>> parties;
    install(parties, members, dht, dir);
    Party& buyer = *parties[BUYER], & seller = *parties[SELLER];
    const bool to_buyer = scenario.goal == Goal::Refund || scenario.goal == Goal::RuleForBuyer;
    const bool ruling = scenario.goal >= Goal::RuleForBuyer;
    Party& winner = to_buyer ? buyer : seller;
    const std::string from = buyer.identity->id();
    check(seller.identity->verify("text", from, buyer.identity->sign("text")), "a signature of the spend key counts");
    const std::string view = members[BUYER]->wallet->sign_message("text", monero::monero_message_signature_type::SIGN_WITH_VIEW_KEY, 0, 0);
    check(members[SELLER]->wallet->verify_message("text", from, view).m_is_good && !seller.identity->verify("text", from, view), "one of the view key does not");

    uint64_t deposited = 0, mature_at = 0, late_until = 0;
    double address_after = 0, paid_after = 0, dropped_after = 0, resent_after = 0;
    std::chrono::steady_clock::time_point paid_at;
    bool second = false, asked = false;
    std::string lost_payout; // its transaction id
    std::mt19937 random { seed };
    Order order { "order-1", scenario.mode, scenario.goal, AMOUNT };
    const auto pay = [&](const std::string& address, uint64_t amount) {
        members[BUYER]->spent += amount + chain.pay(*members[BUYER]->wallet, address, amount);
        deposited += amount;
        mature_at = chain.height() + 10;
        paid_at = std::chrono::steady_clock::now();
    };
    const auto stranger_pays = [&](uint64_t amount) { chain.pay(*chain.miner, order.address, amount); deposited += amount; };
    order.deposit = [&](const std::string& address, uint64_t amount) {
        address_after = since(start);
        chain.secrets << address << std::endl;
        const bool incomplete = scenario.what == Scenario::TopUp || scenario.what == Scenario::ShortRefund;
        pay(address, incomplete ? amount - SHORT : amount);
        if(scenario.what == Scenario::Crumb) stranger_pays(CRUMB);
        if(scenario.what == Scenario::Surplus) stranger_pays(SURPLUS);
        if(scenario.what == Scenario::Lost) chain.mine(REORG + 15); // the reorganization does not reach the deposit
    };
    order.after_round = [&] {
        const std::string buyer_sees = buyer.record(order.id).status.state, seller_sees = seller.record(order.id).status.state;
        const bool mature = mature_at && chain.height() >= mature_at;
        for(const std::string& text : { buyer_sees, seller_sees }) if(contains(text, "Paid into escrow") || contains(text, "You can ship")) {
            check(mature && deposited >= AMOUNT, "nobody calls the order paid before the whole deposit has 10 confirmations");
        }
        if(mature && !paid_after && !contains(buyer_sees, "Waiting for the deposit")) paid_after = since(paid_at);
        if(scenario.what == Scenario::TopUp && !second && contains(buyer_sees, "too small")) {
            second = true;
            check(buyer.escrow->approve_release(order.id) == "not_funded", "no release while money is missing");
            check(buyer.record(order.id).status.address == order.address, "the buyer still sees where to pay the rest");
            pay(order.address, SHORT);
        }
        if(scenario.what == Scenario::ShortRefund && !second && contains(seller_sees, "too small")) {
            second = true;
            const std::string error = seller.escrow->request_refund(order.id);
            check(error.empty(), "the seller can give back a deposit that is too small: " + error);
        }
        if(scenario.what == Scenario::LateSurplus && mature_at) { // paid twice, the second time shortly before the first is spendable
            if(!late_until && chain.height() >= mature_at - 5) {
                stranger_pays(SURPLUS);
                late_until = chain.height() + 10;
            } else if(!second && late_until && mature && chain.height() < late_until && contains(buyer_sees, "A payment is awaiting confirmation")) {
                const std::string error = buyer.escrow->approve_release(order.id);
                if(error != "not_funded") { // the wallet has seen that the first one is spendable
                    second = true;
                    check(error == "deposit_still_arriving", "no release while the second payment is locked: " + error);
                }
                check(chain.daemon.get_tx_pool().empty(), "nothing was sent meanwhile");
            }
        }
        if(scenario.what == Scenario::Crumb && !second && (contains(buyer_sees, "Releasing") || contains(seller_sees, "Refunding"))) {
            second = true;
            stranger_pays(CRUMB); // in the middle of the payout
        }
        if(scenario.what == Scenario::Dropped && mature && !resent_after) {
            const bool in_pool = !chain.daemon.get_tx_pool().empty();
            if(!dropped_after && in_pool) {
                chain.daemon.flush_tx_pool();
                check(chain.daemon.get_tx_pool().empty(), "the node forgets the payout");
                dropped_after = since(start);
            } else if(dropped_after && in_pool) resent_after = since(start);
            else if(dropped_after) std::this_thread::sleep_for(std::chrono::seconds(5));
            if(dropped_after) check(!winner.record(order.id).finished, "a payout that is not in the chain is not the end for the one who gets it");
        }
        if(scenario.what == Scenario::Lost) {
            const auto pool = chain.daemon.get_tx_pool();
            if(lost_payout.empty() && !pool.empty()) { // everybody closes the order now, or has done so
                check(pool.size() == 1, "one payout in the pool");
                lost_payout = pool[0]->m_hash.get();
                chain.daemon.flush_tx_pool();
                chain.daemon.pop_blocks(REORG);
                chain.mine(REORG + 1); // other rewards: the outputs in the ring of the payout are gone, no node takes it again
            } else if(!lost_payout.empty() && !asked) {
                check(pool.empty(), "the lost payout cannot be sent again"); // or its ring happened to have only older outputs, which should be rare
                const auto actions = winner.record(order.id).status.actions;
                if(std::find(actions.begin(), actions.end(), "cancel") != actions.end()) {
                    const std::string error = winner.escrow->cancel_attempt(order.id);
                    check(error.empty(), "the one who was not paid asks for a new payout: " + error);
                    asked = true;
                } else std::this_thread::sleep_for(std::chrono::seconds(5));
            }
            if(!lost_payout.empty() && !asked) check(!winner.record(order.id).finished, "a lost payout is not the end for the one who gets it");
        }
        if(scenario.what == Scenario::PowerCuts) for(auto& p : parties) if(!p->power.cut_at) p->power.cut_at = p->power.events + 1 + static_cast<int>(random() % (1 + random() % 60)); // mostly soon
        chain.mine(stale && !chain.daemon.get_tx_pool().empty() ? 12 : 1);
        if(scenario.reopen) for(size_t i = 0; i < count; ++i) { // everybody closes and starts neroshop
            parties[i]->stop();
            members[i]->reopen();
            parties[i]->start();
            ++parties[i]->restarts;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
    };
    const std::string problem = run(order, buyer, seller, *parties[ARBITER], 900);
    check(problem.empty(), problem);
    const double total = since(start);
    say("the order ended for everybody after " + std::to_string(order.rounds) + " rounds");

    // What happened in the chain
    chain.mine(11);
    check(chain.daemon.get_tx_pool().empty(), "nothing waits in the pool");
    const auto payouts = chain.payouts(first_block);
    check(payouts.size() == 1, "exactly one payout in the chain, not " + std::to_string(payouts.size()));
    const uint64_t network_fee = payouts[0]->m_fee.get();
    check(network_fee > 0 && network_fee <= MAX_NETWORK_FEE, "a normal network fee");
    say("one payout, network fee " + std::to_string(network_fee));
    if(scenario.what == Scenario::Lost) check(asked && payouts[0]->m_hash.get() != lost_payout, "it is the new one, the first was lost for good");

    // What everybody sees
    const bool quiet = scenario.what != Scenario::PowerCuts && scenario.what != Scenario::Lossy && scenario.what != Scenario::Lost;
    for(size_t i = 0; i < count; ++i) {
        const EscrowRecord r = parties[i]->record(order.id);
        const std::string shown = ROLES[i] + " sees: " + r.status.state + " | " + r.status.notice + " | " + r.error;
        check(r.finished && r.status.finished && r.status.state.compare(0, 7, "Settled") == 0, shown);
        check(r.status.alarm.empty() && r.error.empty() && r.status.address.empty() && !r.status.needs_confirmation, shown);
        check(!contains(r.status.notice, "retrying"), shown);
        if(quiet) check(!contains(r.status.notice, " ("), "no alert: " + shown);
        check(reported_txids(*parties[i], order.id) == std::set<std::string> { payouts[0]->m_hash.get() }, ROLES[i] + " knows the transaction that paid");
        check(parties[i]->transport.stored_first, ROLES[i] + " stored its state before it sent anything");
        std::cout << "  note: " << shown << std::endl;
    }
    say("all clients agree on the end");

    // Who got what
    std::vector<uint64_t> gain(3, 0);
    // Every 2-of-3 order that was paid in full pays the arbiter, however it ends. A short deposit goes back without a fee
    const uint64_t fee = scenario.mode == THREE && scenario.what != Scenario::ShortRefund ? ARBITER_FEE : 0, back = scenario.what == Scenario::Surplus || scenario.what == Scenario::LateSurplus ? SURPLUS : 0;
    const uint64_t share = scenario.what == Scenario::ShortRefund ? AMOUNT - SHORT : AMOUNT;
    gain[to_buyer ? BUYER : SELLER] = share - fee - network_fee;
    gain[BUYER] += back;
    gain[ARBITER] = fee;
    for(size_t i = 0; i < 3; ++i) {
        const uint64_t expected = members[i]->before - members[i]->spent + gain[i], got = members[i]->balance();
        check(got == expected, ROLES[i] + " has " + std::to_string(got) + " piconero instead of " + std::to_string(expected));
    }
    say("every main wallet holds the right amount to the piconero");

    int restarts = 0;
    for(size_t i = 0; i < count; ++i) {
        restarts += parties[i]->restarts;
        if(scenario.what == Scenario::PowerCuts) check(parties[i]->restarts >= 5, ROLES[i] + " lost power at least five times");
    }
    if(scenario.what == Scenario::Lossy) check(dht.lost > 0 && dht.doubled > 0, "messages were lost and doubled");
    if(scenario.what == Scenario::Dropped) check(resent_after > 0, "the payout was dropped and sent again");
    if(scenario.what == Scenario::TopUp || scenario.what == Scenario::ShortRefund || scenario.what == Scenario::Crumb || scenario.what == Scenario::LateSurplus) check(second, "the special case happened");

    // What is left in the escrow
    parties.clear();
    const uint64_t left = deposited - share - back;
    std::vector<std::unique_ptr<MoneroMultisigWallet>> escrow;
    for(size_t i = 0; i < count; ++i) {
        const std::string directory = (dir / (ROLES[i] + "-escrow")).string();
        std::vector<std::string> names;
        for(const auto& file : fs::directory_iterator(directory)) if(file.path().extension() == ".escrow") names.push_back(file.path().stem().string());
        check(names.size() == 1, ROLES[i] + " has one escrow wallet");
        escrow.push_back(open_escrow_wallet(*members[i]->wallet, directory, names[0], true, true));
        check(escrow[i]->address() == order.address, ROLES[i] + "'s escrow wallet has the address that was paid");
        chain.secrets << escrow[i]->backup_seed() << std::endl;
    }
    const std::vector<size_t> signers { size_t(ruling ? ARBITER : to_buyer ? SELLER : BUYER), size_t(to_buyer ? BUYER : SELLER) };
    for(size_t i : signers) check(escrow[i]->unlocked_balance() == left, ROLES[i] + "'s escrow wallet holds " + std::to_string(escrow[i]->unlocked_balance()) + " instead of " + std::to_string(left));
    for(size_t i = 0; i < count; ++i) if(std::find(signers.begin(), signers.end(), i) == signers.end()) { // cannot know which outputs are spent without the others
        std::cout << "  note: the silent " << ROLES[i] << "'s escrow wallet alone shows " << escrow[i]->unlocked_balance() << std::endl;
    }
    std::vector<std::string> info;
    for(auto& wallet : escrow) info.push_back(wallet->export_info());
    for(size_t i = 0; i < count; ++i) {
        std::vector<std::string> others;
        for(size_t j = 0; j < count; ++j) if(j != i) others.push_back(info[j]);
        escrow[i]->import_info(others);
        check(escrow[i]->unlocked_balance() == left, ROLES[i] + " agrees with the others that " + std::to_string(left) + " piconero are left");
    }
    say(std::to_string(left) + " piconero are left in the escrow");

    size_t bytes = 0;
    for(const auto& value : dht.values) bytes += value.second.size();
    std::string memory;
    std::ifstream status("/proc/self/status");
    for(std::string line; std::getline(status, line); ) if(line.compare(0, 6, "VmHWM:") == 0) memory = std::to_string(std::stol(line.substr(6)) / 1024);
    std::cout << "  note: " << int(total) << " s in all, address after " << int(address_after) << " s, deposit seen " << int(paid_after) << " s after paying; peak "
        << memory << " MiB for all three clients and the miner; " << dht.values.size() << " DHT values, " << bytes / 1024 << " KiB; " << restarts << " restarts, "
        << dht.lost << " lost, " << dht.doubled << " doubled" << std::endl;
    chain.known.insert(payouts[0]->m_hash.get());
    if(resent_after) std::cout << "  note: sent again " << int(resent_after - dropped_after) << " s after the node dropped it" << std::endl;
}

// The buyer has two orders with the same seller at the same time and pays both from one wallet. The first
// is released with an arbiter in it, the second one is refunded without. Everybody restarts now and then.
void play_two_orders(Chain& chain) {
    std::vector<std::unique_ptr<Member>> members;
    chain.mine(130);
    for(const auto& role : ROLES) members.push_back(std::make_unique<Member>(chain, role, chain.dir));
    for(int i = 0; i < 2; ++i) chain.pay(*chain.miner, members[BUYER]->wallet->get_primary_address(), 2 * AMOUNT);
    chain.mine(11);
    const uint64_t first_block = chain.height();
    for(auto& m : members) m->before = m->balance();
    Dht dht;
    std::vector<std::unique_ptr<Party>> parties;
    install(parties, members, dht, chain.dir);

    const auto pay = [&](const std::string& address, uint64_t amount) {
        chain.secrets << address << std::endl;
        members[BUYER]->spent += amount + chain.pay(*members[BUYER]->wallet, address, amount);
    };
    Order one { "order-1", THREE, Goal::Release, AMOUNT, pay }, two { "order-2", TWO, Goal::Refund, AMOUNT / 3, pay };
    bool both_paid = false;
    one.after_round = [&] {
        // The text changes as soon as the buyer's own wallet sees the payment
        const auto on_its_way = [&](const Order& order) {
            const std::string state = parties[BUYER]->record(order.id).status.state;
            return !order.address.empty() && (contains(state, "Waiting for the deposit") || contains(state, "A payment is awaiting confirmation"));
        };
        both_paid = both_paid || (on_its_way(one) && on_its_way(two));
        chain.mine(1);
        if(one.rounds % 5 == 0) for(size_t i = 0; i < 3; ++i) {
            parties[i]->stop();
            members[i]->reopen();
            parties[i]->start();
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
    };
    const std::string problem = run({ &one, &two }, *parties[BUYER], *parties[SELLER], *parties[ARBITER], 900);
    check(problem.empty(), problem);
    check(both_paid, "both deposits were on their way at the same time");
    check(one.address != two.address, "each order has its own escrow");
    say("both orders ended for everybody after " + std::to_string(one.rounds) + " rounds");

    chain.mine(11);
    check(chain.daemon.get_tx_pool().empty(), "nothing waits in the pool");
    std::map<std::string, uint64_t> network_fee; // of each payout
    for(const auto& tx : chain.payouts(first_block)) network_fee[tx->m_hash.get()] = tx->m_fee.get();
    check(network_fee.size() == 2, "exactly two payouts in the chain, not " + std::to_string(network_fee.size()));
    std::vector<uint64_t> gain(3, 0);
    std::set<std::string> used;
    for(const Order * order : { &one, &two }) {
        const std::set<std::string> ids = reported_txids(*parties[BUYER], order->id);
        check(ids.size() == 1 && network_fee.count(*ids.begin()) && used.insert(*ids.begin()).second, order->id + " has its own payout");
        const uint64_t fee = order->mode == THREE ? order->amount / 200 : 0;
        gain[order->goal == Goal::Refund ? BUYER : SELLER] += order->amount - fee - network_fee[*ids.begin()];
        gain[ARBITER] += fee;
        for(size_t i = 0; i < (order->mode == THREE ? 3u : 2u); ++i) {
            const EscrowRecord r = parties[i]->record(order->id);
            const std::string shown = ROLES[i] + " sees " + order->id + ": " + r.status.state + " | " + r.status.notice + " | " + r.error;
            check(r.finished && r.status.state.compare(0, 7, "Settled") == 0 && r.status.alarm.empty() && r.error.empty() && !contains(r.status.notice, " ("), shown);
            check(reported_txids(*parties[i], order->id) == ids, ROLES[i] + " knows the transaction that paid " + order->id);
            std::cout << "  note: " << shown << std::endl;
        }
    }
    check(parties[ARBITER]->record(two.id).stage.empty(), "the arbiter never hears of the order without one");
    for(size_t i = 0; i < 3; ++i) {
        const uint64_t expected = members[i]->before - members[i]->spent + gain[i], got = members[i]->balance();
        check(got == expected, ROLES[i] + " has " + std::to_string(got) + " piconero instead of " + std::to_string(expected));
    }
    say("every main wallet holds the right amount to the piconero");
}

}

int main(int argc, char ** argv) {
    if(argc == 4) for(const Scenario& scenario : SCENARIOS) if(scenario.name == std::string(argv[1])) {
        try {
            fs::create_directories(argv[3]);
            Chain chain(argv[2], argv[3]);
            const bool chance = scenario.what == Scenario::PowerCuts || scenario.what == Scenario::Lossy;
            if(scenario.what == Scenario::TwoOrders) play_two_orders(chain);
            else for(unsigned seed = 1; seed <= (chance ? 6u : 1u); ++seed) play(scenario, chain, seed);
            std::cout << "RESULT " << argv[1] << " PASS (" << checks << " checks)" << std::endl;
            return 0;
        } catch(const std::exception& error) {
            std::cout << "RESULT " << argv[1] << " FAIL after " << checks << " checks: " << error.what() << std::endl;
            return 1;
        }
    }
    std::cout << "usage: escrow_real_flow_test <scenario> <daemon rpc uri> <empty work directory>\nscenarios:";
    for(const Scenario& scenario : SCENARIOS) std::cout << " " << scenario.name;
    std::cout << std::endl;
    return 2;
}
