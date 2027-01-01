"""Compile the GUI's direct payment checks against a wallet double. No daemon or Qt."""
import os
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
source = (root / "src/gui/escrow_dht.cpp").read_text()
ready = source[source.index("std::unique_lock<std::mutex> UserEscrowIdentity::lock_backend("):source.index("std::string UserEscrowIdentity::network")]
manager = (root / "src/gui/user_manager.cpp").read_text()
manager = manager[manager.index("void neroshop::UserManager::pauseEscrow("):]
manager = manager[:manager.index("\n}", manager.index("::resumeEscrow(")) + 2].replace("neroshop::UserManager", "Manager")
valid = source[source.index("bool UserEscrowIdentity::valid("):source.index("std::vector<DirectAddress>")]
incoming = source[source.index("std::vector<DirectTransfer>"):source.index("DhtEscrowTransport::DhtEscrowTransport()")]

program = r'''
#include "core/market/direct_payment.hpp"
#include <cassert>
#include <memory>
#include <mutex>
#include <optional>
#include <set>

using namespace neroshop;
enum class WalletNetworkType { Mainnet, Testnet, Stagenet };
namespace monero {
using monero_network_type = WalletNetworkType;
struct monero_tx {};
struct monero_tx_wallet : monero_tx {
    std::optional<bool> m_is_failed, m_is_confirmed, m_is_locked, m_in_tx_pool;
};
struct monero_transfer_query { bool m_is_incoming = false; unsigned m_account_index = 1; };
struct Transfer {
    virtual ~Transfer() = default;
    std::shared_ptr<monero_tx_wallet> m_tx = std::make_shared<monero_tx_wallet>();
};
struct Destination {
    std::optional<std::string> m_address;
    std::optional<uint64_t> m_amount;
};
struct monero_outgoing_transfer : Transfer {
    std::optional<unsigned> m_account_index = 0;
    std::vector<std::shared_ptr<Destination>> m_destinations;
};
struct monero_incoming_transfer : Transfer {
    std::optional<unsigned> m_account_index = 0;
    std::optional<std::string> m_address = "sub";
    std::optional<uint64_t> m_amount = 9007199254740993ULL;
};
}
struct Wallet {
    std::mutex backend_mutex;
    bool connected = false, caught_up = false, open = true, synced = true;
    bool is_opened() { return open; }
    bool is_connected_to_daemon() { return connected; }
    bool is_daemon_synced() { assert(connected); return caught_up; }
    bool is_synced() { assert(connected && caught_up); return synced; }
    std::string get_primary_address() { return "seller"; }
    WalletNetworkType net = WalletNetworkType::Mainnet;
    WalletNetworkType get_wallet_network_type() { return net; }
    std::vector<std::shared_ptr<monero::Transfer>> history;
    Wallet * get_wallet() { return this; }
    Wallet * get_monero_wallet() { return this; }
    bool incoming = true;
    auto get_transfers(monero::monero_transfer_query q) {
        assert(q.m_is_incoming == incoming && q.m_account_index == 0);
        return history;
    }
};
namespace monero_utils {
void free(std::shared_ptr<monero::monero_tx>) {}
bool is_valid_address(const std::string& text, WalletNetworkType net) {
    return text.back() == 'x' && net == WalletNetworkType::Testnet;
}
}
struct UserEscrowIdentity {
    Wallet user;
    std::string user_id = "seller";
    bool behind = false;
    std::unique_lock<std::mutex> lock_backend();
    bool ready();
    bool valid(const std::string&);
    std::vector<DirectTransfer> incoming();
    std::vector<DirectTransfer> outgoing();
};
// main.cpp calls pauseEscrow before another wallet is opened and resumeEscrow after,
// for a file, a seed or a new wallet alike.
struct User {
    Wallet wallet;
    std::string id = "seller";
    Wallet * get_wallet() { return &wallet; }
    std::string get_id() { return id; }
};
struct Cards { int orders = 0, records = 0; };
struct Worker {
    Cards cards;
    Cards snapshot() { return cards; }
};
struct Manager {
    User * _user;
    std::unique_ptr<Worker> escrow_worker;
    Cards paused_escrow;
    void stopEscrow() { escrow_worker.reset(); }
    void startEscrow(Cards previous) {
        escrow_worker = std::make_unique<Worker>();
        escrow_worker->cards = previous;
    }
    void pauseEscrow();
    void resumeEscrow();
};
''' + manager + r'''
''' + ready + valid + incoming + r'''
int main() {
    User user;
    Manager manager{&user};
    manager.startEscrow({2, 1});
    manager.pauseEscrow();
    manager.pauseEscrow(); // wrong again before the first one was handled
    assert(!manager.escrow_worker);
    manager.resumeEscrow();
    assert(manager.escrow_worker && manager.escrow_worker->cards.orders == 2 && manager.escrow_worker->cards.records == 1);
    const auto running = manager.escrow_worker.get();
    manager.resumeEscrow(); // a login that worked has started its own
    assert(manager.escrow_worker.get() == running);
    manager.pauseEscrow();
    user.id = "other"; // another wallet is open now
    manager.resumeEscrow();
    assert(!manager.escrow_worker);
    user.id = "seller";
    user.wallet.open = false;
    manager.resumeEscrow();
    assert(!manager.escrow_worker);
    manager._user = nullptr;
    manager.resumeEscrow();
    assert(!manager.escrow_worker);
    UserEscrowIdentity who;
    assert(!who.ready());
    who.user.connected = true;
    assert(!who.ready() && who.behind);
    who.user.caught_up = true;
    assert(who.ready());
    who.user_id = "other";
    assert(!who.ready());
    std::string address(95, 'x');
    address.front() = 'B';
    assert(!who.valid(address));
    who.user.net = WalletNetworkType::Testnet;
    assert(who.valid(address));
    assert(!who.valid(address + "x") && !who.valid("9" + address.substr(1)));
    address.back() = 'y';
    assert(!who.valid(address));
    auto in = std::make_shared<monero::monero_incoming_transfer>();
    who.user.history = {std::make_shared<monero::Transfer>(), in};
    auto tx = in->m_tx;
    tx->m_is_confirmed = false;
    tx->m_is_locked = false;
    assert(!who.incoming().at(0).unlocked && !who.incoming().at(0).confirmed);
    tx->m_is_confirmed = true;
    tx->m_in_tx_pool = true;
    assert(!who.incoming().at(0).confirmed);
    tx->m_in_tx_pool = false;
    tx->m_is_locked = true;
    assert(!who.incoming().at(0).unlocked && who.incoming().at(0).confirmed);
    tx->m_is_locked = false;
    const auto got = who.incoming();
    assert(got.size() == 1 && got[0].unlocked && got[0].address == "sub" && got[0].amount == 9007199254740993ULL);
    tx->m_is_failed = true;
    assert(who.incoming().empty());
    tx->m_is_failed = false;
    in->m_account_index = 1;
    assert(who.incoming().empty());

    who.user.incoming = false;
    auto out = std::make_shared<monero::monero_outgoing_transfer>();
    who.user.history.push_back(out);
    out->m_tx->m_in_tx_pool = true;
    auto destination = [](const std::string& address, uint64_t amount) {
        return std::make_shared<monero::Destination>(monero::Destination{address, amount});
    };
    out->m_destinations = {nullptr, destination("", 12), destination("other", 17), destination("sub", 9007199254740993ULL)};
    assert(who.outgoing().empty()); // different wallet
    who.user_id = "seller";
    who.user.connected = false;
    assert(who.outgoing().size() == 2); // offline, the saved history still counts
    who.user.connected = true;
    who.user.synced = false; // asking now would wait for the whole sync
    try { who.outgoing(); assert(false); } catch(const std::runtime_error&) {}
    who.user.synced = true;
    auto sent = who.outgoing();
    assert(sent.size() == 2 && sent[0].address == "other" && sent[0].amount == 17);
    assert(sent[1].address == "sub" && sent[1].amount == 9007199254740993ULL && !sent[1].confirmed);
    out->m_tx->m_in_tx_pool = false;
    assert(who.outgoing().empty()); // no evidence of broadcast
    out->m_tx->m_is_confirmed = true;
    assert(who.outgoing().at(1).confirmed && !who.outgoing().at(1).unlocked);
    out->m_tx->m_is_locked = false;
    assert(who.outgoing().at(1).unlocked);
    out->m_tx->m_is_failed = true;
    assert(who.outgoing().empty());
    out->m_tx->m_is_failed = false;
    out->m_destinations.clear(); // seed restore
    assert(who.outgoing().empty());
}
'''
with tempfile.TemporaryDirectory() as folder:
    exe = Path(folder) / "direct_wallet"
    subprocess.run([os.environ.get("CXX", "c++"), "-std=c++17", "-I", root / "src", "-x", "c++", "-", "-o", exe],
                   input=program, text=True, check=True)
    subprocess.run([exe], check=True)
print("direct_wallet_test: ok")
