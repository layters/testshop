// Tests MoneroMultisigWallet with real Monero wallets on a private regtest chain.
//
//   escrow_wallet_test <scenario> <daemon rpc uri> <empty work directory>
//
// The daemon has to be "monerod --regtest --offline", see run.sh. All wallets are throw-away
// wallets. A failed check throws, so the exit code is 0 only if every check passed.

#include "core/wallet/monero/multisig_wallet.hpp"

#include <daemon/monero_daemon_rpc.h>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <map>
#include <thread>

namespace fs = std::filesystem;
using namespace neroshop;

namespace {

constexpr auto NETWORK = monero::monero_network_type::MAINNET; // regtest uses mainnet address prefixes
constexpr uint64_t AMOUNT = 2000000000000ULL;                  // 2 regtest XMR
constexpr uint64_t ARBITER_FEE = AMOUNT / 200;                 // 0.5 %
constexpr uint64_t MAX_NETWORK_FEE = 20000000000ULL;           // 0.02 regtest XMR
enum { BUYER = 0, SELLER = 1, ARBITER = 2 };
const std::vector<std::string> ROLES { "buyer", "seller", "arbiter" };

int checks = 0;

void check(bool ok, const std::string& what) {
    if(!ok) throw std::runtime_error("CHECK FAILED: " + what);
    ++checks;
    std::cout << "  ok: " << what << std::endl;
}

// The action has to fail with exactly this code
void fails(const std::string& code, const std::string& what, const std::function<void()>& action) {
    std::string got = "no error";
    try { action(); } catch(const MultisigError& error) { got = error.what(); }
    check(got == code, what + " [" + got + "]");
}

// It has to fail, and the reason is up to monero
void refused(const std::string& what, const std::function<void()>& action) {
    std::string code;
    try { action(); } catch(const MultisigError& error) { code = error.what(); }
    check(!code.empty(), what + " [" + code + "]");
}

using MainWallet = std::unique_ptr<monero::monero_wallet_full>;

struct Party {
    std::string role;
    MultisigWalletConfig config;
    std::unique_ptr<MoneroMultisigWallet> escrow;
    MainWallet personal; // where this party gets paid
    uint32_t subaddress = 0;
    std::string paid_to() const { return personal->get_address(0, subaddress); }
};
using Parties = std::vector<Party>;

struct Lab {
    std::string uri;
    fs::path dir;
    std::unique_ptr<monero::monero_daemon_rpc> daemon;
    MainWallet miner;
    std::ofstream secrets; // run.sh looks for these in the output

    void secret(const std::string& text) { if(!text.empty()) secrets << text.substr(0, 90) << std::endl; }

    std::shared_ptr<monero::monero_rpc_connection> connection() const { return std::make_shared<monero::monero_rpc_connection>(uri); }

    MainWallet ordinary_wallet(const std::string& path = "") {
        monero::monero_wallet_config config;
        config.m_path = path;
        config.m_password = std::string("ordinary");
        config.m_network_type = NETWORK;
        config.m_regtest = true;
        config.m_server = connection();
        MainWallet wallet(monero::monero_wallet_full::create_wallet(config));
        secret(wallet->get_primary_address());
        secret(wallet->get_seed());
        return wallet;
    }

    void mine(uint64_t blocks) const {
        for(; blocks > 0; blocks -= std::min<uint64_t>(blocks, 10)) daemon->generate_blocks(miner->get_primary_address(), std::min<uint64_t>(blocks, 10));
    }

    // sync() of an ordinary wallet may skip without an error, see MoneroMultisigWallet::sync()
    void sync(monero::monero_wallet_full& wallet) const {
        const uint64_t height = daemon->get_height();
        for(int i = 0; i < 3; ++i) {
            wallet.sync();
            if(wallet.get_height() >= height) return;
        }
        throw std::runtime_error("an ordinary wallet does not sync");
    }

    void pay(const std::string& address, uint64_t amount) const {
        sync(*miner);
        monero::monero_tx_config config;
        config.m_account_index = 0;
        config.m_address = address;
        config.m_amount = amount;
        config.m_relay = true;
        miner->create_tx(config);
    }

    void start() {
        secrets.open(dir / "secrets.txt");
        daemon = std::make_unique<monero::monero_daemon_rpc>(uri);
        check(daemon->is_connected() && daemon->get_height() < 1000, "regtest daemon answers and has a short private chain");
        miner = ordinary_wallet();
        mine(130); // 60 blocks to unlock a coinbase output, and enough outputs for the rings
        // The wallet remembers the height of the daemon for 30 seconds, and monero-cpp skips
        // sync() without an error while that is still 1. A new connection makes it ask again.
        miner->set_daemon_connection(connection());
        sync(*miner);
        check(miner->get_unlocked_balance() > 2 * AMOUNT, "the miner has coins to spend");
    }

    Parties parties(int count, const std::string& prefix = "") {
        Parties all(count);
        for(int i = 0; i < count; ++i) {
            Party& p = all[i];
            p.role = ROLES[i];
            p.config.path = (dir / "escrow" / (prefix + p.role)).string();
            p.config.password = "password-of-" + prefix + p.role;
            p.config.network = NETWORK;
            p.config.regtest = true;
            p.config.daemon = connection();
            p.config.accept_experimental_multisig = true;
            p.escrow = MoneroMultisigWallet::create(p.config);
            p.personal = ordinary_wallet();
            secret(p.config.password);
        }
        return all;
    }
};

// The program dies: everything since the last save is lost
void restart(Party& p) {
    p.escrow.reset();
    p.escrow = MoneroMultisigWallet::open(p.config);
}

std::vector<std::string> others(const std::vector<std::string>& messages, size_t self) {
    std::vector<std::string> peers;
    for(size_t i = 0; i < messages.size(); ++i) if(i != self) peers.push_back(messages[i]);
    return peers;
}

// With crash set, every party dies twice in every round: once before the result was
// saved, so that it has to repeat the round, and once right after saving it.
std::string setup(Lab& lab, Parties& all, bool crash = false) {
    std::vector<std::string> messages(all.size());
    for(size_t i = 0; i < all.size(); ++i) {
        messages[i] = all[i].escrow->prepare();
        if(crash) restart(all[i]);
        check(all[i].escrow->address().empty() && !all[i].escrow->ready(), all[i].role + " shows no address before the setup is finished");
    }
    for(int round = 0; ; ++round) {
        check(round < 4, "the setup ends");
        std::vector<std::string> next(all.size());
        size_t finished = 0;
        for(size_t i = 0; i < all.size(); ++i) {
            Party& p = all[i];
            const auto step = [&] { return round == 0 ? p.escrow->make(others(messages, i), 2) : p.escrow->exchange(others(messages, i)); };
            next[i] = step();
            if(crash) {
                restart(p); // not saved: this round never happened
                check(!p.escrow->ready(), p.role + " is back before round " + std::to_string(round));
                next[i] = step();
            }
            p.escrow->save();
            if(crash) restart(p);
            check(next[i].empty() == p.escrow->ready(), p.role + " has a message for the next round unless it is ready");
            finished += p.escrow->ready();
            lab.secret(next[i]);
        }
        messages = next;
        if(finished == all.size()) break;
        check(finished == 0, "all parties need the same number of rounds");
    }
    const std::string address = all[0].escrow->address();
    lab.secret(address);
    for(Party& p : all) {
        check(!address.empty() && p.escrow->address() == address, p.role + " has the common address");
        lab.secret(p.escrow->backup_seed());
    }
    return address;
}

void fund(Lab& lab, Parties& all, const std::string& address, uint64_t amount = AMOUNT) {
    lab.pay(address, amount);
    lab.mine(11);
    for(Party& p : all) {
        check(p.escrow->unlocked_balance() == amount, p.role + " sees the exact amount");
        p.escrow->save();
    }
}

void exchange_info(Parties& all, int first, int second) {
    const std::string a = all[first].escrow->export_info(), b = all[second].escrow->export_info();
    all[first].escrow->import_info({ b });
    all[second].escrow->import_info({ a });
    all[first].escrow->save();
    all[second].escrow->save();
}

// The comparison a co-signer has to make before signing. The first payout carries the network fee.
std::string problem(const TxSummary& tx, std::vector<Payout> expected) {
    if(tx.fee == 0 || tx.fee > MAX_NETWORK_FEE) return "fee";
    // Anybody can pay a little extra into the escrow. Change may exist, but only back to the escrow.
    if(!tx.change_is_ours) return "foreign change";
    expected[0].amount -= tx.fee;
    if(tx.outputs.size() != expected.size()) return "number of outputs";
    for(const Payout& output : tx.outputs) {
        const auto match = std::find_if(expected.begin(), expected.end(), [&](const Payout& p) { return p.address == output.address; });
        if(match == expected.end()) return "address";
        if(match->amount != output.amount) return "amount";
    }
    return "";
}

uint64_t personal_balance(Lab& lab, Party& p) { lab.sync(*p.personal); return p.personal->get_balance(); }

// propose, review, sign, send, and compare every balance to the piconero
void settle(Lab& lab, Parties& all, int proposer, int signer, const std::vector<Payout>& payouts, bool crash = false, uint64_t left_over = 0) {
    std::map<std::string, uint64_t> before;
    for(Party& p : all) before[p.paid_to()] = personal_balance(lab, p);
    const auto maybe_restart = [&] { if(crash) for(Party& p : all) restart(p); };

    exchange_info(all, proposer, signer);
    maybe_restart();
    const std::string half = all[proposer].escrow->create_payout(payouts, true);
    maybe_restart();
    check(lab.daemon->get_tx_pool().empty(), "create_payout does not send anything");
    const TxSummary summary = all[signer].escrow->describe(half);
    check(problem(summary, payouts).empty(), all[signer].role + " sees exactly the agreed payout");
    const SignResult full = all[signer].escrow->sign(half);
    check(full.complete, "two signatures are enough");
    maybe_restart();
    check(lab.daemon->get_tx_pool().empty(), "sign does not send anything");
    const auto signed_summary = all[proposer].escrow->describe(full.hex);
    check(problem(signed_summary, payouts).empty(), "the signed payout is still the agreed one");
    check(!summary.inputs.empty() && summary.inputs == signed_summary.inputs, "signing keeps the same input public keys");
    check(all[signer].escrow->payout_state(full.txids) == PayoutState::Missing, "nobody has seen the payout yet");
    check(all[signer].escrow->submit(full.hex) == full.txids && full.txids.size() == 1, "one transaction was sent, with the id known since signing");
    maybe_restart();
    check(all[signer].escrow->payout_state(full.txids) == PayoutState::Pending, "sent is not final");
    lab.mine(5);
    for(const int i : { proposer, signer }) check(all[i].escrow->payout_state(full.txids) == PayoutState::Pending, all[i].role + ": 5 blocks are not final");
    lab.mine(6);
    for(const int i : { proposer, signer }) check(all[i].escrow->payout_state(full.txids) == PayoutState::Final, all[i].role + ": 11 blocks are final");
    for(Party& p : all) {
        uint64_t expected = before[p.paid_to()];
        for(size_t i = 0; i < payouts.size(); ++i) if(payouts[i].address == p.paid_to()) expected += payouts[i].amount - (i == 0 ? summary.fee : 0);
        check(personal_balance(lab, p) == expected, p.role + " was paid to the piconero");
    }
    check(all[signer].escrow->unlocked_balance() == left_over, "the escrow holds " + std::to_string(left_over) + " piconero");
    std::cout << "  note: network fee " << summary.fee << " piconero, " << half.size() << " hex digits" << std::endl;
}

//----------------------------------------------------------------- scenarios

void replacement_inputs(Lab& lab) {
    Parties all = lab.parties(2);
    fund(lab, all, setup(lab, all));
    const std::vector<Payout> payouts { { all[SELLER].paid_to(), AMOUNT } };
    exchange_info(all, BUYER, SELLER);
    const auto first = all[BUYER].escrow->create_payout(payouts, true);
    const auto inputs = all[SELLER].escrow->describe(first).inputs;
    check(inputs.size() == 1, "the payout describes its one deposit");
    const auto signed_first = all[SELLER].escrow->sign(first);
    check(signed_first.complete && all[SELLER].escrow->describe(signed_first.hex).inputs == inputs,
        "the input public key stays the same after signing");

    exchange_info(all, BUYER, SELLER);
    const auto second = all[BUYER].escrow->create_payout(payouts, true);
    check(second != first && all[SELLER].escrow->describe(second).inputs == inputs,
        "two proposals for the same deposit describe the same input public key");
}

void two_of_two(Lab& lab) {
    Parties all = lab.parties(2);
    fund(lab, all, setup(lab, all));
    settle(lab, all, BUYER, SELLER, { { all[SELLER].paid_to(), AMOUNT } });
}

// Every pair of signers, with the third party silent after the setup
void two_of_three(Lab& lab) {
    {
        std::cout << " buyer and seller: release minus the arbiter's fee" << std::endl;
        Parties all = lab.parties(3, "release-");
        fund(lab, all, setup(lab, all));
        settle(lab, all, BUYER, SELLER, { { all[SELLER].paid_to(), AMOUNT - ARBITER_FEE }, { all[ARBITER].paid_to(), ARBITER_FEE } });
    }
    {
        std::cout << " arbiter and buyer: refund minus the arbiter's fee" << std::endl;
        Parties all = lab.parties(3, "refund-");
        fund(lab, all, setup(lab, all));
        settle(lab, all, ARBITER, BUYER, { { all[BUYER].paid_to(), AMOUNT - ARBITER_FEE }, { all[ARBITER].paid_to(), ARBITER_FEE } });
    }
    {
        std::cout << " seller and arbiter: release minus the arbiter's fee" << std::endl;
        Parties all = lab.parties(3, "ruling-");
        fund(lab, all, setup(lab, all));
        settle(lab, all, SELLER, ARBITER, { { all[SELLER].paid_to(), AMOUNT - ARBITER_FEE }, { all[ARBITER].paid_to(), ARBITER_FEE } });
    }
}

// What wallets hand out today is a subaddress. Exchanges like integrated addresses.
void subaddresses(Lab& lab) {
    const auto integrated = lab.miner->get_integrated_address("", "1122334455667788").m_integrated_address;
    check(MoneroMultisigWallet::is_payout_address(lab.miner->get_primary_address(), NETWORK), "a primary address is fine");
    check(MoneroMultisigWallet::is_payout_address(lab.miner->get_address(0, 1), NETWORK), "a subaddress is fine");
    check(!MoneroMultisigWallet::is_payout_address(integrated, NETWORK), "an integrated address is not");
    check(!MoneroMultisigWallet::is_payout_address("", NETWORK) && !MoneroMultisigWallet::is_payout_address("somewhere", NETWORK), "nor is something else");
    {
        std::cout << " one subaddress" << std::endl;
        Parties all = lab.parties(2, "one-");
        all[SELLER].subaddress = 1;
        fund(lab, all, setup(lab, all));
        exchange_info(all, BUYER, SELLER);
        fails("bad_payout_address", "no payout to an integrated address", [&] { all[BUYER].escrow->create_payout({ { integrated, AMOUNT } }, true); });
        settle(lab, all, BUYER, SELLER, { { all[SELLER].paid_to(), AMOUNT } });
    }
    for(const uint32_t arbiter : { 0u, 2u }) {
        std::cout << (arbiter ? " two subaddresses" : " a subaddress and a primary address") << std::endl;
        Parties all = lab.parties(3, "two-" + std::to_string(arbiter) + "-");
        all[SELLER].subaddress = 1;
        all[ARBITER].subaddress = arbiter;
        fund(lab, all, setup(lab, all));
        settle(lab, all, ARBITER, SELLER, { { all[SELLER].paid_to(), AMOUNT - ARBITER_FEE }, { all[ARBITER].paid_to(), ARBITER_FEE } });
    }
}

void restarts(Lab& lab, int count) {
    Parties all = lab.parties(count);
    fund(lab, all, setup(lab, all, true));
    settle(lab, all, BUYER, SELLER, { { all[SELLER].paid_to(), AMOUNT } }, true);
}

void nobody_was_paid(Lab& lab, Parties& all) {
    check(lab.daemon->get_tx_pool().empty(), "nothing waits in the transaction pool");
    lab.mine(2);
    for(Party& p : all) check(personal_balance(lab, p) == 0, p.role + " received nothing");
}

void one_signature(Lab& lab, int count) {
    Parties all = lab.parties(count);
    fund(lab, all, setup(lab, all));
    const std::vector<Payout> greedy { { all[BUYER].paid_to(), AMOUNT } };
    refused("one party alone cannot even prepare a payout", [&] { all[BUYER].escrow->create_payout(greedy, true); });

    exchange_info(all, BUYER, SELLER);
    const std::string half = all[BUYER].escrow->create_payout(greedy, true);
    for(Party& p : all) refused(p.role + " cannot send a payout with one signature", [&] { p.escrow->submit(half); });
    all[BUYER].escrow->describe(half);
    fails("already_signed", "the proposer cannot give the second signature", [&] { all[BUYER].escrow->sign(half); });
    nobody_was_paid(lab, all);

    // Two payouts from the same export_info(). The seller has nonces for one signature only.
    const std::vector<Payout> fair { { all[SELLER].paid_to(), AMOUNT } };
    const std::string other = all[BUYER].escrow->create_payout(fair, true);
    const uint64_t fee = all[SELLER].escrow->describe(other).fee;
    const SignResult full = all[SELLER].escrow->sign(other);
    check(full.complete, "the seller signs one of two payouts");
    for(int i = 0; i < 2; ++i) {
        all[SELLER].escrow->describe(half);
        fails("export_needed", i == 0 ? "but not the other one" : "not after a restart without save() either", [&] { all[SELLER].escrow->sign(half); });
        restart(all[SELLER]);
    }
    check(all[SELLER].escrow->submit(full.hex) == full.txids, "the signed payout goes out");
    lab.mine(11);
    check(personal_balance(lab, all[SELLER]) == AMOUNT - fee && personal_balance(lab, all[BUYER]) == 0, "only the seller was paid");
}

void changed_payout(Lab& lab) {
    Parties all = lab.parties(3);
    fund(lab, all, setup(lab, all));
    const std::string seller = all[SELLER].paid_to(), arbiter = all[ARBITER].paid_to(), stranger = lab.miner->get_primary_address();
    const uint64_t rest = AMOUNT - ARBITER_FEE;
    const std::vector<Payout> agreed { { seller, rest }, { arbiter, ARBITER_FEE } };
    const std::vector<std::pair<std::string, std::vector<Payout>>> attempts {
        { "address", { { stranger, rest }, { arbiter, ARBITER_FEE } } },
        { "amount", { { seller, rest - 1 }, { arbiter, ARBITER_FEE + 1 } } },
        { "number of outputs", { { seller, rest - 1 }, { arbiter, ARBITER_FEE }, { stranger, 1 } } },
        { "number of outputs", { { seller, AMOUNT } } },
        { "amount", { { seller, rest / 2 }, { arbiter, ARBITER_FEE } } },
    };
    for(const auto& attempt : attempts) {
        exchange_info(all, BUYER, SELLER);
        const std::string hex = all[BUYER].escrow->create_payout(attempt.second, true);
        fails("not_described", "nothing is signed unseen", [&] { all[SELLER].escrow->sign(hex); });
        const TxSummary tx = all[SELLER].escrow->describe(hex);
        const std::string found = problem(tx, agreed);
        check(found == attempt.first, "describe() shows the changed payout: " + found);
        uint64_t sum = tx.fee + tx.change;
        for(const Payout& output : tx.outputs) sum += output.amount;
        check(sum == AMOUNT && tx.change_is_ours, "every piconero is accounted for");
    }
    exchange_info(all, BUYER, SELLER);
    const std::string good = all[BUYER].escrow->create_payout(agreed, true);
    std::string damaged = good;
    char& digit = damaged[damaged.size() / 2];
    digit = digit == '0' ? '1' : '0';
    fails("unreadable_tx", "one changed digit", [&] { all[SELLER].escrow->describe(damaged); });
    fails("unreadable_tx", "half a message", [&] { all[SELLER].escrow->describe(good.substr(0, good.size() / 2)); });
    fails("unreadable_tx", "an empty message", [&] { all[SELLER].escrow->describe(""); });
    all[SELLER].escrow->describe(good);
    fails("not_described", "signing something else than what was described", [&] { all[SELLER].escrow->sign(damaged); });
    nobody_was_paid(lab, all);

    fails("duplicate_payout_address", "the same address twice", [&] { all[BUYER].escrow->create_payout({ { seller, 1000 }, { seller, 1000 } }, true); });
    fails("bad_payout_amount", "an amount of zero", [&] { all[BUYER].escrow->create_payout({ { seller, 0 } }, true); });
    fails("bad_payout_amount", "amounts that overflow", [&] { all[BUYER].escrow->create_payout({ { seller, UINT64_MAX }, { arbiter, 2 } }, true); });
    fails("bad_payout_address", "not an address", [&] { all[BUYER].escrow->create_payout({ { "somewhere", 1000 } }, true); });
    settle(lab, all, BUYER, SELLER, agreed);
}

void two_deposits(Lab& lab) {
    Parties all = lab.parties(2);
    const std::string address = setup(lab, all);
    lab.pay(address, AMOUNT / 4);
    lab.mine(1);
    check(all[SELLER].escrow->unlocked_balance() == 0, "a deposit with one confirmation does not count");
    lab.mine(10);
    check(all[SELLER].escrow->unlocked_balance() == AMOUNT / 4, "the first deposit counts after its lock time");
    lab.pay(address, AMOUNT - AMOUNT / 4);
    lab.mine(1);
    check(all[SELLER].escrow->unlocked_balance() == AMOUNT / 4, "the second one does not count yet");
    lab.mine(10);
    for(Party& p : all) check(p.escrow->unlocked_balance() == AMOUNT, p.role + " sees the sum");
    settle(lab, all, BUYER, SELLER, { { all[SELLER].paid_to(), AMOUNT } });
}

// Somebody else pays into the escrow. That must not block the payout.
void extra_deposit(Lab& lab) {
    Parties all = lab.parties(3);
    const std::string address = setup(lab, all);
    fund(lab, all, address);
    lab.mine(20); // far enough from the first deposit for the wallet to combine both
    const uint64_t extra = 10000000000ULL;
    lab.pay(address, extra);
    lab.mine(11);
    check(all[SELLER].escrow->unlocked_balance() == AMOUNT + extra, "the escrow holds more than agreed");
    settle(lab, all, BUYER, SELLER, { { all[SELLER].paid_to(), AMOUNT } }, false, extra);
}

// Many tiny deposits must not make the payout too large or too expensive
void dust(Lab& lab) {
    constexpr int count = 30;
    constexpr uint64_t speck = 1000000;
    Parties all = lab.parties(2);
    const std::string address = setup(lab, all);
    fund(lab, all, address);
    lab.mine(40); // the miner needs as many unlocked coins
    for(int i = 0; i < count; ++i) lab.pay(address, speck);
    lab.mine(11);
    check(all[SELLER].escrow->unlocked_balance() == AMOUNT + count * speck, "all the dust arrived");
    settle(lab, all, BUYER, SELLER, { { all[SELLER].paid_to(), AMOUNT } }, false, count * speck);
}

// More than 30 seconds after the last look at the target height of the daemon, monero-cpp
// takes a daemon with a new block for one that is not synced
void stale_height(Lab& lab) {
    Parties all = lab.parties(2);
    const std::string address = setup(lab, all);
    fund(lab, all, address);
    Party& p = all[SELLER];
    restart(p);
    const auto start = std::chrono::steady_clock::now();
    check(p.escrow->unlocked_balance() == AMOUNT, "the balance right after opening");
    std::this_thread::sleep_until(start + std::chrono::seconds(20));
    lab.mine(1);
    check(p.escrow->unlocked_balance() == AMOUNT, "20 seconds and one block later");
    lab.pay(address, AMOUNT / 4);
    lab.mine(11);
    std::this_thread::sleep_until(start + std::chrono::seconds(33));
    check(p.escrow->unlocked_balance() == AMOUNT + AMOUNT / 4, "the first call after 33 seconds sees the new deposit");
}

// The node loses a payout that was already sent. The wallet stays open all the time and has to notice.
// With seen set it looks at the pool for five minutes first: the node hides a new transaction for a
// while (Dandelion++), and a wallet that has seen it in the pool takes another way to notice the loss.
void dropped(Lab& lab, bool seen) {
    Parties all = lab.parties(2);
    fund(lab, all, setup(lab, all));
    exchange_info(all, BUYER, SELLER);
    const std::string half = all[BUYER].escrow->create_payout({ { all[SELLER].paid_to(), AMOUNT } }, true);
    const uint64_t fee = all[SELLER].escrow->describe(half).fee;
    const SignResult full = all[SELLER].escrow->sign(half);
    MoneroMultisigWallet& wallet = *all[SELLER].escrow;
    wallet.submit(full.hex);
    check(wallet.payout_state(full.txids) == PayoutState::Pending, "the payout is in the pool");
    for(int i = 0; seen && i < 20; ++i) {
        std::this_thread::sleep_for(std::chrono::seconds(15));
        check(wallet.payout_state(full.txids) == PayoutState::Pending, "still in the pool");
    }
    lab.daemon->flush_tx_pool();
    check(lab.daemon->get_tx_pool().empty(), "the node forgot it");
    const auto start = std::chrono::steady_clock::now();
    PayoutState state = PayoutState::Pending;
    while(state == PayoutState::Pending && std::chrono::steady_clock::now() - start < std::chrono::minutes(13)) {
        std::this_thread::sleep_for(std::chrono::seconds(15));
        state = wallet.payout_state(full.txids);
    }
    std::cout << "  note: noticed after " << std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - start).count() << " s" << std::endl;
    check(state == PayoutState::Missing, "the open wallet notices the loss");
    check(wallet.unlocked_balance() == AMOUNT, "and counts the funds again");
    check(wallet.submit(full.hex) == full.txids, "the same payout can be sent again");
    check(wallet.payout_state(full.txids) == PayoutState::Pending, "it is on its way");
    lab.mine(11);
    check(wallet.payout_state(full.txids) == PayoutState::Final, "and final");
    check(personal_balance(lab, all[SELLER]) == AMOUNT - fee, "the seller was paid once");
}

// The chain is reorganized under the deposit and under the payout
void reorg(Lab& lab) {
    Parties all = lab.parties(2);
    fund(lab, all, setup(lab, all));
    const auto replace = [&](uint64_t blocks) {
        lab.daemon->pop_blocks(blocks); // the node puts their transactions back into its pool
        lab.mine(blocks + 2);
    };
    replace(11);
    for(Party& p : all) check(p.escrow->unlocked_balance() == AMOUNT, p.role + " sees the deposit once after the reorganization");
    exchange_info(all, BUYER, SELLER);
    const std::string half = all[BUYER].escrow->create_payout({ { all[SELLER].paid_to(), AMOUNT } }, true);
    const uint64_t fee = all[SELLER].escrow->describe(half).fee;
    const SignResult full = all[SELLER].escrow->sign(half);
    MoneroMultisigWallet& wallet = *all[SELLER].escrow;
    wallet.submit(full.hex);
    lab.mine(3);
    check(wallet.payout_state(full.txids) == PayoutState::Pending, "the payout is mined but not final");
    replace(3);
    check(wallet.payout_state(full.txids) == PayoutState::Pending, "it is not final after the reorganization either");
    check(wallet.unlocked_balance() == 0, "and its funds do not come back");
    lab.mine(6);
    check(wallet.payout_state(full.txids) == PayoutState::Final, "it gets final on the new chain");
    check(personal_balance(lab, all[SELLER]) == AMOUNT - fee, "the seller was paid once");
}

// Useless data from the other side is refused, or ignored, and does no lasting harm
void bad_export(Lab& lab) {
    Parties all = lab.parties(3), strangers = lab.parties(2, "stranger-");
    fund(lab, all, setup(lab, all));
    setup(lab, strangers);
    MoneroMultisigWallet& buyer = *all[BUYER].escrow;
    const std::string own = buyer.export_info(), good = all[SELLER].escrow->export_info();
    refused("nothing at all", [&] { buyer.import_info({}); });
    refused("something that is not an export", [&] { buyer.import_info({ "hello" }); });
    refused("half an export", [&] { buyer.import_info({ good.substr(0, good.size() / 2) }); });
    refused("the export of another escrow", [&] { buyer.import_info({ strangers[SELLER].escrow->export_info() }); });
    refused("our own export", [&] { buyer.import_info({ own }); });
    refused("no payout after all that", [&] { buyer.create_payout({ { all[SELLER].paid_to(), AMOUNT } }, true); });
    settle(lab, all, BUYER, SELLER, { { all[SELLER].paid_to(), AMOUNT } });
}

// A payout with both signatures can be sent until its inputs are spent, whatever is agreed later
void old_payout(Lab& lab) {
    Parties all = lab.parties(3);
    fund(lab, all, setup(lab, all));
    const auto signed_by = [&](int proposer, int signer, const std::string& to) {
        exchange_info(all, proposer, signer);
        const std::string half = all[proposer].escrow->create_payout({ { to, AMOUNT } }, true);
        all[signer].escrow->describe(half);
        return all[signer].escrow->sign(half).hex;
    };
    const std::string release = signed_by(BUYER, SELLER, all[SELLER].paid_to());
    const std::string refund = signed_by(BUYER, ARBITER, all[BUYER].paid_to());
    check(all[SELLER].escrow->submit(release).size() == 1, "the older release still goes out");
    refused("the later refund comes too late", [&] { all[ARBITER].escrow->submit(refund); });
    lab.mine(11);
    check(personal_balance(lab, all[BUYER]) == 0 && personal_balance(lab, all[SELLER]) > 0, "only the seller was paid");
}

// Time and memory of one escrow wallet on a longer chain. Prints numbers, sets no limits for them.
void cost(Lab& lab) {
    lab.mine(1500);
    const auto timed = [](const std::string& what, const std::function<void()>& action) {
        const auto start = std::chrono::steady_clock::now();
        action();
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
        long kb = 0;
        std::ifstream status("/proc/self/status");
        for(std::string line; std::getline(status, line); ) if(line.compare(0, 6, "VmRSS:") == 0) kb = std::stol(line.substr(6));
        std::cout << "  note: " << what << ": " << ms << " ms, process uses " << kb / 1024 << " MiB" << std::endl;
    };
    const uint64_t height = lab.daemon->get_height();
    Parties all;
    timed("create 2 escrow and 2 ordinary wallets", [&] { all = lab.parties(2); });
    for(Party& p : all) check(p.escrow->restore_height() + 1 >= height, p.role + "'s new escrow wallet does not scan the old chain");
    std::string address;
    timed("key exchange, both sides", [&] { address = setup(lab, all); });
    fund(lab, all, address);
    Party& p = all[BUYER];
    timed("sync with nothing new", [&] { p.escrow->unlocked_balance(); });
    timed("save", [&] { p.escrow->save(); });
    std::cout << "  note: wallet file: " << fs::file_size(p.config.path) << " bytes" << std::endl;
    timed("close and open", [&] { restart(p); });
    timed("first sync after opening", [&] { check(p.escrow->unlocked_balance() == AMOUNT, "the balance is back"); });
    const std::string seed = p.escrow->backup_seed();
    for(const uint64_t from : { height, uint64_t(0) }) {
        p.escrow.reset();
        fs::remove(p.config.path);
        timed("restore from the backup seed and scan from " + std::to_string(from), [&] {
            p.escrow = MoneroMultisigWallet::restore(p.config, seed, from);
            check(p.escrow->unlocked_balance() == AMOUNT, "the restored wallet finds the funds");
        });
    }
}

void short_deposit(Lab& lab) {
    Parties all = lab.parties(2);
    fund(lab, all, setup(lab, all), AMOUNT - 1);
    exchange_info(all, BUYER, SELLER);
    fails("not_enough_money", "one piconero short: the agreed payout is impossible", [&] { all[BUYER].escrow->create_payout({ { all[SELLER].paid_to(), AMOUNT } }, true); });
    nobody_was_paid(lab, all);
    settle(lab, all, SELLER, BUYER, { { all[BUYER].paid_to(), AMOUNT - 1 } }); // the buyer gets back what is there
}

// The program dies between sending the payout and saving the wallet
void send_twice(Lab& lab) {
    Parties all = lab.parties(2);
    fund(lab, all, setup(lab, all));
    exchange_info(all, BUYER, SELLER);
    const std::string half = all[BUYER].escrow->create_payout({ { all[SELLER].paid_to(), AMOUNT } }, true);
    const uint64_t fee = all[SELLER].escrow->describe(half).fee;
    const SignResult full = all[SELLER].escrow->sign(half);
    const fs::path file = all[SELLER].config.path, copy = lab.dir / "before-submit";
    fs::copy_file(file, copy);
    const auto ids = all[SELLER].escrow->submit(full.hex);
    for(const std::string when : { "still in the pool", "already mined" }) {
        all[SELLER].escrow.reset();
        fs::copy_file(copy, file, fs::copy_options::overwrite_existing);
        all[SELLER].escrow = MoneroMultisigWallet::open(all[SELLER].config);
        check(all[SELLER].escrow->submit(full.hex) == ids, "sending it again, " + std::string(when) + ", gives the same id");
        check(all[BUYER].escrow->submit(full.hex) == ids, "the buyer can send it too");
        lab.mine(11);
    }
    check(personal_balance(lab, all[SELLER]) == AMOUNT - fee, "the seller was paid once");
}

void lost_file(Lab& lab) {
    Parties all = lab.parties(2);
    const std::string address = setup(lab, all);
    fund(lab, all, address);
    Party& p = all[BUYER];
    const std::string seed = p.escrow->backup_seed();
    const uint64_t height = p.escrow->restore_height();
    fails("file_in_use", "restoring over a wallet that is open", [&] { MoneroMultisigWallet::restore(p.config, seed, 0); });
    p.escrow.reset();
    fails("file_exists", "restoring over an existing file", [&] { MoneroMultisigWallet::restore(p.config, seed, 0); });
    fs::remove(p.config.path);
    p.escrow = MoneroMultisigWallet::restore(p.config, seed, height);
    check(p.escrow->address() == address, "the backup seed gives the same address");
    check(p.escrow->unlocked_balance() == AMOUNT, "and finds the funds");
    settle(lab, all, BUYER, SELLER, { { all[SELLER].paid_to(), AMOUNT } });
}

void bad_setup(Lab& lab) {
    Parties all = lab.parties(3);
    std::vector<std::string> first(3), second(3);
    for(int i = 0; i < 3; ++i) first[i] = all[i].escrow->prepare();
    MoneroMultisigWallet& buyer = *all[BUYER].escrow;
    fails("setup_not_finished", "no export before the setup", [&] { buyer.export_info(); });
    fails("setup_not_finished", "no balance before the setup", [&] { buyer.unlocked_balance(); });
    fails("wrong_setup_step", "exchange before make", [&] { buyer.exchange({ first[1], first[2] }); });
    refused("our own message among those of the others", [&] { buyer.make({ first[0], first[1] }, 2); });
    refused("the same message twice", [&] { buyer.make({ first[1], first[1] }, 2); });
    refused("something that is not a message", [&] { buyer.make({ "hello", first[1] }, 2); });
    fails("unsupported_group", "1-of-3", [&] { buyer.make({ first[1], first[2] }, 1); });
    for(int i = 0; i < 3; ++i) second[i] = all[i].escrow->make(others(first, i), 2);
    check(true, "after all these failures the right messages still work");
    refused("make twice", [&] { buyer.make({ first[1], first[2] }, 2); });
    fails("peer_missing", "the arbiter's message is missing", [&] { buyer.exchange({ second[1] }); });
    refused("messages of the previous round", [&] { buyer.exchange({ first[1], first[2] }); });
    std::vector<std::string> third(3);
    for(int i = 0; i < 3; ++i) third[i] = all[i].escrow->exchange(others(second, i));
    for(int i = 0; i < 3; ++i) check(all[i].escrow->exchange(others(third, i)).empty(), all[i].role + " finishes");
    check(buyer.address() == all[SELLER].escrow->address() && buyer.address() == all[ARBITER].escrow->address(), "all have the same address");
    for(Party& p : all) lab.secret(p.escrow->address());
}

void files(Lab& lab) {
    const std::string main_path = (lab.dir / "main").string(), directory = (lab.dir / "escrow").string();
    MainWallet main = lab.ordinary_wallet(main_path), other = lab.ordinary_wallet();
    const auto slurp = [](const std::string& path) { std::ifstream in(path, std::ios::binary); return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()); };
    const std::string main_keys = slurp(main_path + ".keys");
    check(!main_keys.empty(), "the user's own wallet is on disk");

    fails("experimental_multisig_not_accepted", "without the user's consent nothing is created", [&] { open_escrow_wallet(*main, directory, "order-1", false, true); });
    check(!fs::exists(directory), "not even the directory");
    for(const std::string name : { "", "../order", "a/b", "a.b", "a b" }) fails("bad_wallet_name", "a name that is not allowed", [&] { open_escrow_wallet(*main, directory, name, true, true); });

    std::string first;
    {
        Parties peer = lab.parties(1, "peer-");
        auto wallet = open_escrow_wallet(*main, directory, "order-1", true, true);
        first = wallet->prepare();
        fails("file_in_use", "the same order opened twice", [&] { open_escrow_wallet(*main, directory, "order-1", true, true); });
        std::string mine = wallet->make({ peer[0].escrow->prepare() }, 2), theirs = peer[0].escrow->make({ first }, 2);
        wallet->exchange({ theirs });
        peer[0].escrow->exchange({ mine });
        wallet->save();
        lab.secret(wallet->address());
        lab.secret(wallet->backup_seed());
        check(wallet->address() == peer[0].escrow->address() && wallet->address() != main->get_primary_address(), "the escrow wallet is not the user's own wallet");
        const std::string raw = slurp(directory + "/order-1.escrow");
        check(raw.find(wallet->address()) == std::string::npos && raw.find(wallet->backup_seed().substr(0, 64)) == std::string::npos
            && raw.find(main->get_private_spend_key()) == std::string::npos, "the file shows no address and no key");
    }
    const auto mode = [](const std::string& path) { return static_cast<unsigned>(fs::status(path).permissions()) & 0777; };
    check(mode(directory) == 0700 && mode(directory + "/order-1.escrow") == 0600, "only the owner can read it");
    check(open_escrow_wallet(*main, directory, "order-1", true, true)->ready(), "the same main wallet opens it again");
    fails("wrong_password", "another main wallet cannot", [&] { open_escrow_wallet(*other, directory, "order-1", true, true); });
    fs::copy_file(directory + "/order-1.escrow", directory + "/order-2.escrow");
    fails("wrong_password", "every order has its own password", [&] { open_escrow_wallet(*main, directory, "order-2", true, true); });
    fs::resize_file(directory + "/order-1.escrow", 1000);
    fails("file_damaged", "a damaged file is not replaced by a new wallet", [&] { open_escrow_wallet(*main, directory, "order-1", true, true); });
    check(slurp(main_path + ".keys") == main_keys && !main->get_multisig_info().m_is_multisig, "the user's own wallet was not touched");

    Parties offline = lab.parties(1, "offline-");
    offline[0].config.path += "-2";
    offline[0].config.daemon = std::make_shared<monero::monero_rpc_connection>("http://127.0.0.1:1");
    fails("no_daemon", "a new wallet needs a daemon", [&] { MoneroMultisigWallet::create(offline[0].config); });
    check(!MoneroMultisigWallet::exists(offline[0].config.path), "and leaves nothing behind");
}

// A wrong password, or another main wallet, must leave an escrow wallet as it was.
// monero itself can damage a wallet file when setup is given a wrong password. This layer
// keeps the wallet in memory and passes make and exchange the password it was opened with.
void wrong_password(Lab& lab) {
    MainWallet main = lab.ordinary_wallet(), other = lab.ordinary_wallet();
    const std::string directory = (lab.dir / "escrow").string(), path = directory + "/order-1.escrow";
    const auto slurp = [&] { std::ifstream in(path, std::ios::binary); return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()); };
    const auto reopen = [&] { return open_escrow_wallet(*main, directory, "order-1", true, true); };

    Parties all = lab.parties(2);
    Party& buyer = all[BUYER];
    buyer.escrow = reopen(); // the buyer's wallet is the one derived from the main wallet
    const auto refused_twice = [&](const std::string& when) {
        buyer.escrow->save();
        buyer.escrow.reset(); // the file is locked while the wallet is open
        const std::string before = slurp();
        check(!before.empty(), when + ": the wallet is on disk");
        MultisigWalletConfig typo = buyer.config;
        typo.path = path;
        typo.password = "a typo";
        fails("wrong_password", when + ": a typo is refused", [&] { MoneroMultisigWallet::open(typo); });
        fails("wrong_password", when + ": another main wallet is refused", [&] { open_escrow_wallet(*other, directory, "order-1", true, true); });
        check(slurp() == before, when + ": the file has not changed by a byte");
        buyer.escrow = reopen(); // and no lock is left behind
    };

    std::vector<std::string> first { buyer.escrow->prepare(), all[SELLER].escrow->prepare() };
    refused_twice("after prepare");
    std::vector<std::string> second { buyer.escrow->make({ first[SELLER] }, 2), all[SELLER].escrow->make({ first[BUYER] }, 2) };
    all[SELLER].escrow->save();
    refused_twice("after make");
    check(buyer.escrow->exchange({ second[SELLER] }).empty() && all[SELLER].escrow->exchange({ second[BUYER] }).empty(), "the setup finishes");
    const std::string address = buyer.escrow->address();
    check(!address.empty() && address == all[SELLER].escrow->address(), "both have the common address");
    lab.secret(address);
    for(Party& p : all) { lab.secret(p.escrow->backup_seed()); p.escrow->save(); }
    fund(lab, all, address);
    refused_twice("funded");
    check(buyer.escrow->address() == address && buyer.escrow->unlocked_balance() == AMOUNT, "address and balance are still there");
    settle(lab, all, BUYER, SELLER, { { all[SELLER].paid_to(), AMOUNT } });
}

}

int main(int argc, char** argv) {
    const std::map<std::string, std::function<void(Lab&)>> scenarios {
        { "two_of_two", two_of_two },
        { "replacement_inputs", replacement_inputs },
        { "two_of_three", two_of_three },
        { "restarts_2of2", [](Lab& lab) { restarts(lab, 2); } },
        { "restarts_2of3", [](Lab& lab) { restarts(lab, 3); } },
        { "one_signature_2of2", [](Lab& lab) { one_signature(lab, 2); } },
        { "one_signature_2of3", [](Lab& lab) { one_signature(lab, 3); } },
        { "changed_payout", changed_payout },
        { "two_deposits", two_deposits },
        { "extra_deposit", extra_deposit },
        { "short_deposit", short_deposit },
        { "old_payout", old_payout },
        { "subaddresses", subaddresses },
        { "dust", dust },
        { "stale_height", stale_height },
        { "dropped", [](Lab& lab) { dropped(lab, false); } },
        { "dropped_late", [](Lab& lab) { dropped(lab, true); } },
        { "reorg", reorg },
        { "bad_export", bad_export },
        { "send_twice", send_twice },
        { "lost_file", lost_file },
        { "bad_setup", bad_setup },
        { "files", files },
        { "wrong_password", wrong_password },
        { "cost", cost },
    };
    const auto chosen = argc == 4 ? scenarios.find(argv[1]) : scenarios.end();
    if(chosen == scenarios.end()) {
        std::cerr << "usage: escrow_wallet_test <scenario> <daemon rpc uri> <empty work directory>\nscenarios:";
        for(const auto& scenario : scenarios) std::cerr << " " << scenario.first;
        std::cerr << std::endl;
        return 2;
    }
    try {
        Lab lab;
        lab.uri = argv[2];
        lab.dir = argv[3];
        fs::create_directories(lab.dir);
        if(!fs::is_empty(lab.dir)) throw std::runtime_error("the work directory is not empty");
        std::cout << "SCENARIO " << chosen->first << std::endl;
        lab.start();
        chosen->second(lab);
        std::cout << "RESULT " << chosen->first << " PASS (" << checks << " checks)" << std::endl;
        return 0;
    } catch(const std::exception& error) {
        std::cout << "RESULT " << chosen->first << " FAIL after " << checks << " checks: " << error.what() << std::endl;
        return 1;
    }
}
