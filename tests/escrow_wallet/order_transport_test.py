"""Interrupt the GUI transport's order and key reads over a local socket pair."""
import os
from pathlib import Path
import subprocess
import tempfile

if os.name != "posix":
    raise SystemExit("order_transport_test: needs POSIX socketpair")

root = Path(__file__).resolve().parents[2]
dht = (root / "src/gui/escrow_dht.cpp").read_text()
header = (root / "src/gui/escrow_dht.hpp").read_text()
client = (root / "src/core/protocol/transport/client.cpp").read_text()


def method(source, start):
    pos = source.index(start)
    return source[pos:source.index("\n}", pos) + 2] + "\n"


program = r'''
#include "core/market/direct_payment.hpp"
#include "core/market/order_inbox.hpp"
#include <cassert>
#include <future>
#include <map>
#include <optional>
#include <poll.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <unistd.h>
#include <sqlite3.h>
#include "core/protocol/transport/client.hpp"

namespace neroshop {
constexpr int NEROSHOP_IPC_DEFAULT_PORT = 0;
const char * NEROSHOP_USERDATA_FILENAME = "absent.db";
std::string get_default_database_path() { return "."; }
void log_error(const char *) {}
std::string crypto::sha3_256(const std::string&) { return {}; }
namespace order_seal {
// Report which mappings made it to the verifier.
std::string agreed_public_key(const std::vector<std::string>& records, std::string, int, bool) {
    std::string seen;
    for(const auto& value : records) seen += value;
    return seen;
}
}
int peer;
Client::Client() : socket_type(SocketType::Socket_TCP) {
    int sockets[2];
    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, sockets) == 0);
    sockfd = sockets[0];
    peer = sockets[1];
}
Client::~Client() { ::close(sockfd); ::close(peer); }
bool Client::connect(uint16_t, std::string) { return true; }
''' + method(client, "bool Client::is_connected(") + method(client, "void Client::shutdown(") + method(client, "ssize_t Client::receive(") + r'''
struct DhtEscrowTransport {
    int verify_order = 0;
    OrderInbox inbox;
    std::promise<void> waiting;
    int requests = 0;
    bool stall = true;
    std::vector<std::string> mappings{"b","c","d","e","f"};
    std::vector<std::string> mapped_keys(std::string, std::string) { return mappings; }
    std::string get(const std::string& key) { return ask(key); }
    std::string ask(const std::string& key) {
        ++requests;
        if(!stall) return key;
        Client * c = connected(reader);
        waiting.set_value();
        std::vector<uint8_t> data;
        assert(c && c->receive(data, 10000) == -1);
        return {};
    }
    void cancel() noexcept;
    std::vector<OrderValue> orders(const std::string&, const std::function<bool()>&);
    std::unique_ptr<Client> reader, writer;
    std::optional<std::string> lookup_direct_key(const std::string&, const std::function<bool()>&);
''' + header[header.index("    Client * connected("):header.index("    std::string ask(")] + r'''
};
''' + "".join(method(dht, name + "DhtEscrowTransport::" + fn + "(") for name, fn in (
    ("Client * ", "connected"), ("void ", "cancel"), ("std::optional<std::string> ", "lookup_direct_key"),
    ("std::vector<OrderValue> ", "orders"))) + r'''
}
int main() {
    using namespace neroshop;
    using namespace std::chrono;
    for(bool key : {false, true}) {
        DhtEscrowTransport d;
        auto read = std::async(std::launch::async, [&] {
            if(key) assert(!d.lookup_direct_key("buyer", {}));
            else d.orders("seller", {});
        });
        assert(d.waiting.get_future().wait_for(seconds(2)) == std::future_status::ready);
        std::this_thread::sleep_for(milliseconds(50)); // already in poll()
        const auto start = steady_clock::now();
        d.cancel();
        read.get();
        const auto elapsed = steady_clock::now() - start;
        std::cout << (key ? "key" : "orders") << " cancel: " << duration<double, std::milli>(elapsed).count() << " ms\n";
        assert(elapsed < seconds(1) && d.requests == 1);
    }
    DhtEscrowTransport d;
    d.stall = false;
    const auto look = [&] { return d.lookup_direct_key("buyer", {}); };
    assert(!look() && d.requests == 4); // more to look up, not a failure
    d.mappings.insert(d.mappings.begin(), "a"); // a new record. The others aren't read again
    assert(look() == "abcdef" && d.requests == 6);
    assert(!d.lookup_direct_key("buyer", [&] { return d.requests >= 7; }) && d.requests == 7);
    assert(!look() && look() == "abcdef" && d.requests == 12);
    d.mappings.clear();
    assert(look() == "" && d.requests == 12);
}
'''
with tempfile.TemporaryDirectory() as folder:
    exe = Path(folder) / "orders"
    subprocess.run([os.environ.get("CXX", "c++"), "-std=c++17", "-pthread", "-I", root / "src",
                    "-x", "c++", "-", "-lsqlite3", "-o", exe], input=program, text=True, check=True)
    subprocess.run([exe], cwd=folder, check=True)
