"""Run the wallet's daemon selection and sync methods against a sticky offline RPC double.
Like order_confirm_test.py this compiles just the relevant definitions without the SDK.
"""
import os
from pathlib import Path
import subprocess
import tempfile

wallet = Path(__file__).resolve().parents[2] / "src/core/wallet/monero/multisig_wallet.cpp"
source = wallet.read_text()
methods = source[source.index("void MoneroMultisigWallet::set_daemon("):
                 source.index("void MoneroMultisigWallet::require_ready(")]
program = r"""
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
using MultisigError = std::runtime_error;
namespace monero {
struct monero_rpc_connection { std::string m_uri, m_username, m_password, m_proxy_uri; };
}
using Node = std::shared_ptr<monero::monero_rpc_connection>;
struct Rpc {
    int binds = 0, scans = 0;
    bool connected = false, synced = true, behind = false, fail_set = false, fail_sync = false;
    Node bound;
    void set_daemon_connection(Node node) {
        ++binds;
        if(fail_set) throw MultisigError("set failed");
        bound = node;
        connected = bool(node);
    }
    bool is_connected_to_daemon() { return connected; }
    bool is_daemon_synced() { return synced; }
    void sync() { ++scans; if(fail_sync) throw MultisigError("RPC failed"); }
    int get_height() { return behind ? 9 : 10; }
    int get_daemon_height() { return 10; }
};
struct MoneroMultisigWallet {
    struct { Node daemon; } config;
    Rpc *wallet;
    bool reconnect = false;
    template<class F> void guarded(const char *, F f) { f(); }
    void set_daemon(const Node&);
    void sync();
};
""" + methods + r"""
int main() {
    Rpc rpc;
    auto node = std::make_shared<monero::monero_rpc_connection>();
    node->m_uri = "A";
    MoneroMultisigWallet w{{node}, &rpc};
    int failures = 0;
    auto check = [&](bool ok, const char *name) {
        std::cout << (ok ? "PASS " : "FAIL ") << name << '\n';
        if(!ok) ++failures;
    };
    auto poll = [&] {
        try { w.set_daemon(node); w.sync(); return true; }
        catch(const MultisigError&) { return false; }
    };
    check(!poll() && !rpc.scans, "offline open cannot report a current balance");
    check(poll() && rpc.bound == node, "same node recovers after offline open");
    rpc.connected = true;
    int before = rpc.binds;
    node = std::make_shared<monero::monero_rpc_connection>(*node);
    check(poll() && rpc.binds == before, "healthy equivalent settings reuse the connection");
    rpc.connected = false;
    check(!poll() && poll() && rpc.binds == before + 1, "mid-session disconnect");
    rpc.connected = true;
    rpc.fail_sync = true;
    check(!poll(), "sync exception is propagated");
    rpc.fail_sync = false;
    before = rpc.binds;
    check(poll() && rpc.binds == before + 1, "rebind after exception even if still marked connected");
    for(auto field : {&monero::monero_rpc_connection::m_uri, &monero::monero_rpc_connection::m_username,
                      &monero::monero_rpc_connection::m_password, &monero::monero_rpc_connection::m_proxy_uri}) {
        node = std::make_shared<monero::monero_rpc_connection>(*node);
        (*node).*field = "B";
        check(poll() && rpc.bound == node, "changed node or credentials or proxy");
    }
    auto old = node;
    node = std::make_shared<monero::monero_rpc_connection>();
    rpc.fail_set = true;
    check(!poll() && w.config.daemon == old, "failed switch is not cached");
    rpc.fail_set = false;
    check(poll() && rpc.bound == node, "retry failed switch");
    old = node;
    node = std::make_shared<monero::monero_rpc_connection>();
    node->m_uri = "C";
    rpc.fail_set = true;
    check(!poll(), "switch fails before reverting");
    rpc.fail_set = false;
    before = rpc.binds;
    node = old;
    check(poll() && rpc.binds == before + 1, "rebind original node after failed switch");
    rpc.synced = false;
    before = rpc.scans;
    check(!poll() && rpc.scans == before, "unsynced node");
    rpc.synced = true;
    rpc.behind = true;
    check(!poll() && rpc.scans == before + 3, "wallet still behind after three scans");
    rpc.behind = false;
    check(poll(), "caught up");
    return failures != 0;
}
"""
with tempfile.TemporaryDirectory() as directory:
    binary = Path(directory) / "daemon_test"
    subprocess.run([os.environ.get("CXX", "c++"), "-std=c++17", "-x", "c++", "-", "-o", str(binary)],
                   input=program, text=True, check=True)
    raise SystemExit(subprocess.run([str(binary)]).returncode)
