#include "core/protocol/p2p/node.hpp"
#include "core/market/image_transfer.hpp"
#include "core/version.hpp"
#include <cassert>

namespace neroshop {
// No socket, wallet or generated protobuf code needed.
int attempts = 0;
bool refuse = true;
std::function<void()> beforeWrite; // While this send waits for its turn
struct Socks5Client {
    Socks5Client(const char*, int) {}
    Socks5Client* get_tor_manager() { return nullptr; }
    int get_socks_port() { return 9050; }
    void connect(const char*, int, const std::function<bool()>&) {
        ++attempts;
        if (refuse) throw std::runtime_error("refused");
    }
    bool retired = false;
    void retire() { retired = true; }
    int send(const void*, size_t size, int, const std::function<bool()>& stop) {
        if (auto run = std::move(beforeWrite)) { beforeWrite = {}; run(); }
        if (retired || (stop && stop())) throw std::runtime_error("closed or cancelled");
        return int(size);
    }
};
constexpr int SAM_DEFAULT_LOOKUP_TIMEOUT = 0;
struct SamClient {
    int get_socket() { return -1; }
    bool is_session_alive() { return false; }
    template<class... T> void datagram_send(const T&...) {}
};
struct DhtMessage {
    std::unordered_map<std::string, std::string> fields;
    DhtMessage* mutable_query() { return this; }
    auto* mutable_args() { return &fields; }
    void set_version(const char*) {}
    void set_query(const char*) {}
    void set_tid(const std::string&) {}
    size_t ByteSizeLong() { return 1; }
    bool SerializeToArray(void*, size_t) { return true; }
    bool ParseFromArray(const void*, size_t) { std::abort(); }
    bool has_response() { return false; }
    DhtMessage& response() { return *this; }
    const auto& data() { return fields; }
};
class RoutingTable {
public:
    static void partial(Node& node, const Peer& peer, std::chrono::seconds quiet = {}) {
        // As in run_tor(), a short read clears silence without delivering a reply.
        node.tor_unanswered.erase(peer.address);
        auto& stream = node.tor_buffers[peer.address];
        stream.received = 2;
        stream.last = std::chrono::steady_clock::now() - quiet;
    }
    static void replace(Node& node, const Peer& peer) {
        node.tor_peers.erase(peer.address);
        node.tor_buffers.erase(peer.address);
        node.send_query(peer.address, peer.port, {});
    }
    static void answered(Node& node, const Peer& peer) { node.tor_unanswered.erase(peer.address); }
    static void drop(Node& node, const Peer& peer) { node.drop_tor_peer(peer.address); }
    static bool hasDeadline(Node& node) { return !node.tor_unanswered.empty(); }
    static bool clean(Node& node, bool partial) {
        return node.tor_buffers.size() == (partial ? 1 : 0) && node.pending_requests.empty();
    }
};
class KeyMapper {};
Node::Node(NetworkType, std::shared_ptr<TorManager>) {}
Node::~Node() { assert(pending_requests.empty()); }
NetworkType Node::get_network_type() { return NetworkType::Tor; }
std::string Node::get_id() const { return {}; }
std::vector<uint8_t> Node::frame_tor_message(const std::vector<uint8_t>& data) const { return data; }
std::string generate_transaction_id() { return "test"; }
#define log_info(...)
#define log_warn(...)
#define log_error(...)
#include "image_query.inc"
}

int main() {
    using namespace neroshop;
    Node node(NetworkType::Tor);
    Peer peer{std::string(56, 'a') + ".onion", 50881};
    node.send_query(peer.address, peer.port, {}); // Other callers still see no exception.
    bool polled = false;
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    auto reply = node.send_get_image(peer, "key", 0, deadline, [&] { return polled = true; });
    if (attempts != 2 || reply || polled || RoutingTable::hasDeadline(node)) {
        std::cerr << "FAIL expected immediate failure without polling after connection refusal\n";
        return 1;
    }

    using namespace std::chrono;
    refuse = false;
    node.send_query(peer.address, peer.port, {});
    auto miss = [&](auto poll, int expected, bool partial = false) {
        auto until = steady_clock::now() + milliseconds(10);
        auto result = node.send_get_image(peer, "key", 2 * images::chunk_size, until, poll);
        node.send_query(peer.address, peer.port, {});
        if (result || !RoutingTable::clean(node, partial) || attempts != expected)
            throw std::runtime_error("Unexpected stream reuse or leftover request after a missing block");
    };
    miss([] { return true; }, 3); // Cancelling a viewer must not close the shared stream.
    miss([] { return false; }, 4); // Nothing at all arrived, reconnect.
    // An image timeout must not discard another message on the same stream.
    miss([&] { RoutingTable::partial(node, peer); return false; }, 4, true);
    miss([&] { RoutingTable::partial(node, peer, seconds(11)); return false; }, 5); // Stuck halfway, reconnect.
    bool replaced = false;
    miss([&] {
        if (!replaced) RoutingTable::replace(node, peer);
        replaced = true;
        return false;
    }, 6); // Timing out on the original must spare its replacement.

    auto check = [](bool ok, const char* what) { if (!ok) throw std::runtime_error(what); };
    // An older reply arrives while this query waits to write. It isn't the answer to this one.
    beforeWrite = [&] { RoutingTable::answered(node, peer); };
    node.send_query(peer.address, peer.port, {});
    check(RoutingTable::hasDeadline(node) && attempts == 6, "A query that went out has no reply deadline");
    // Cancelled before anything was written, so there's no reply to wait for.
    RoutingTable::answered(node, peer);
    bool stop = false;
    beforeWrite = [&] { stop = true; };
    auto until = steady_clock::now() + seconds(20);
    check(!node.send_get_image(peer, "key", 0, until, [&] { return stop; }), "Unexpected image");
    check(!RoutingTable::hasDeadline(node), "A cancelled request left a reply deadline");
    // Dropped by another thread. The message goes out on a new connection.
    beforeWrite = [&] { RoutingTable::drop(node, peer); };
    node.send_query(peer.address, peer.port, {});
    check(attempts == 7 && RoutingTable::hasDeadline(node), "A message was written to a dropped connection");
}
