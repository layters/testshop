"""Compile both manager requests and the two production probes. No network or Qt."""
import subprocess
import os
from pathlib import Path
from tempfile import TemporaryDirectory

root = Path(__file__).resolve().parents[1]
source = (root / 'src/core/wallet/wallet.cpp').read_text()
manager = (root / 'src/gui/wallet_manager.cpp').read_text()
probes = source[source.index('bool Wallet::daemon_connect_local('):source.index('void Wallet::daemon_close(')]
requests = manager[manager.index('void neroshop::WalletManager::nodeConnect('):
                   manager.index('void neroshop::WalletManager::requestConnection(')]
code = r'''
#include <algorithm>
#include <cassert>
#include <cctype>
#include <functional>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>
namespace monero {
struct monero_rpc_connection {
    std::string uri, user, password;
    bool anonymous = false;
    explicit monero_rpc_connection(std::string a) : uri(a), anonymous(true) {}
    monero_rpc_connection(std::string a, std::string u, std::string p) : uri(a), user(u), password(p) {}
};
}
struct RPC {
    std::shared_ptr<monero::monero_rpc_connection> last;
    bool online = false, throws = false;
    int probes = 0;
    void set_daemon_connection(decltype(last) c) { last = c; }
    bool is_connected_to_daemon() {
        if (++probes > 12) throw 1;
        if (throws) throw 42;
        return online;
    }
};
std::map<int,std::vector<std::string>> WalletNetworkPortMap{{0,{"38081"}}};
struct Wallet {
    std::unique_ptr<RPC> monero_wallet_obj = std::make_unique<RPC>();
    int get_wallet_network_type() { return 0; }
    bool daemon_connect_local(const std::string&,const std::string&);
    bool daemon_connect_remote(const std::string&,const std::string&,const std::string&,const std::string&);
};
struct QString : std::string {
    using std::string::string;
    QString(std::string s) : std::string(std::move(s)) {}
    std::string toStdString() const { return *this; }
};
namespace neroshop {
struct WalletManager {
    Wallet wallet;
    bool local = false, connected = false;
    void requestConnection(bool isLocal, QString, std::function<bool(Wallet&)> job) {
        local = isLocal;
        connected = job(wallet);
    }
    void nodeConnect(const QString&, const QString&, const QString&, const QString&);
    void daemonConnect(const QString&, const QString&);
};
}
''' + probes + requests + r'''
int main() {
    neroshop::WalletManager m;
    auto& rpc = *m.wallet.monero_wallet_obj;
    for (bool online : {false, true}) {
        rpc.online = online;
        int n = rpc.probes;
        m.daemonConnect("test","example");
        assert(m.local && m.connected == online && rpc.probes == n + 1);
        assert(rpc.last->uri == "http://127.0.0.1:38081");
        assert(rpc.last->user == "test" && rpc.last->password == "example");
        for (auto host : {"https://127.0.0.1","HTTPS://127.0.0.1","hTtPs://127.0.0.1"}) {
            m.nodeConnect(host,"443","remote","pass");
            assert(!m.local && m.connected == online);
            assert(rpc.last->uri == "https://127.0.0.1:443");
            assert(rpc.last->user == "remote" && rpc.last->password == "pass");
        }
        for (auto host : {"127.0.0.1","http://127.0.0.1"}) {
            m.nodeConnect(host,"38089","","");
            assert(rpc.last->uri == "http://127.0.0.1:38089");
            assert(rpc.last->anonymous && rpc.last->password.empty());
        }
        assert(rpc.probes == n + 6);
    }
    for (auto host : {"","ftp://127.0.0.1","https://u:p@127.0.0.1","http://127.0.0.1:80"}) {
        try {
            m.nodeConnect(host,"443","","");
            assert(false);
        } catch (const std::invalid_argument&) {}
    }
    assert(rpc.probes == 12);
}
'''
with TemporaryDirectory() as tmp:
    exe = Path(tmp) / 'connect'
    subprocess.run(['perl', '-e', 'alarm 90; exec @ARGV', '--', 'c++', '-std=c++17',
                    *os.getenv('CXXFLAGS', '').split(), '-x', 'c++', '-', '-o', exe],
                   input=code, text=True, check=True)
    subprocess.run(['perl', '-e', 'alarm 5; exec @ARGV', '--', exe], cwd=tmp, check=True, timeout=5)
print('Local and remote probes, mixed-case HTTPS, credentials and anonymous reset passed')
