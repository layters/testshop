#include "core/protocol/p2p/node.hpp"
#include "core/market/image_transfer.hpp"
#include "core/version.hpp"
#include <cassert>

namespace neroshop {
// No socket, wallet or generated protobuf code needed.
int attempts = 0;
bool refuse = true;
struct Socks5Client {
    Socks5Client(const char*, int) {}
    Socks5Client* get_tor_manager() { return nullptr; }
    int get_socks_port() { return 9050; }
    void connect(const char*, int, const std::function<bool()>&) {
        ++attempts;
        if (refuse) throw std::runtime_error("refused");
    }
    int send(const void*, size_t size, int, const std::function<bool()>&) { return int(size); }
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
    static void partial(Node& node, const Peer& peer) {
        // As in run_tor(), a short read clears silence without delivering a reply.
        node.tor_unanswered.erase(peer.address);
        node.tor_buffers[peer.address] = {0, 2};
    }
    static void replace(Node& node, const Peer& peer) {
        node.tor_peers.erase(peer.address);
        node.tor_buffers.erase(peer.address);
        node.send_query(peer.address, peer.port, {});
    }
    static bool hasDeadline(Node& node) { return !node.tor_unanswered.empty(); }
    static bool clean(Node& node) {
        return node.tor_buffers.empty() && node.pending_requests.empty();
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
    auto miss = [&](auto poll, int expected) {
        auto until = steady_clock::now() + milliseconds(10);
        auto result = node.send_get_image(peer, "key", 2 * images::chunk_size, until, poll);
        node.send_query(peer.address, peer.port, {});
        if (result || !RoutingTable::clean(node) || attempts != expected)
            throw std::runtime_error("Unexpected stream reuse or leftover request after a missing block");
    };
    miss([] { return true; }, 3); // Cancelling a viewer must not close the shared stream.
    miss([&] { RoutingTable::partial(node, peer); return false; }, 4);
    bool replaced = false;
    miss([&] {
        if (!replaced) RoutingTable::replace(node, peer);
        replaced = true;
        return false;
    }, 5); // Timing out on the original must spare its replacement.
}
