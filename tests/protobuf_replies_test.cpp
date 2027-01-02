#include "message.pb.h"
#include "p2p/node.hpp"
#include "p2p/dht_rescode.hpp"
#include "../version.hpp"
#include <algorithm>
#include <cassert>
#include <filesystem>
#include <random>
#include <set>
#include <stdexcept>
#include <unordered_set>

namespace neroshop {
constexpr int NEROSHOP_DHT_REPLICATION_FACTOR = 3, NEROSHOP_DHT_MAX_CLOSEST_NODES = 5;
constexpr int NEROSHOP_DHT_RECV_TIMEOUT = 20, NEROSHOP_DHT_PING_TIMEOUT = 20;
constexpr auto color_reset = "";
int timeouts = 0;
template<class... T> void log_warn(const std::string& message, T&&...) {
    if (message.find("Timeout occurred") != std::string::npos) ++timeouts;
}
template<class... T> void log_error(T&&...) {}
template<class... T> void log_info(T&&...) {}
template<class... T> void log_debug(T&&...) {}

// The transport loops back to a single peer. No database or daemon is needed.
class SamClient {};
class Socks5Client {};
class KeyMapper {};
class RoutingTable {
public:
    int get_node_count() { return 1; }
    bool has_node(const std::string&) { return false; }
};
class TorManager { public: int get_bootstrap_progress() { return 0; } };
namespace db {
struct Sqlite3 {
    int get_integer_params(const char*, std::vector<std::string>) { return 0; }
    int execute_params(const char*, std::vector<std::string>) { return 0; }
};
}
db::Sqlite3* get_database() { return nullptr; }
constexpr int SQLITE_OK = 0;

enum class Mode { Refuse, Store, Legacy, LegacyError, WrongVersion };
Mode mode;
bool reticulum = false;
bool matched;
std::string request_tid;
std::vector<uint8_t> last_reply;
std::string generate_transaction_id() {
    static int next = 0;
    return std::to_string(++next);
}

// Reflection lets the same test run with the old schema, where Error has no tid.
std::string error_tid(const Error& error) {
    const auto* field = error.GetDescriptor()->FindFieldByName("tid");
    return field ? error.GetReflection()->GetString(error, field) : "";
}
Node::Node(const std::string& address, uint16_t port) : id(address), port_(port) {}
Node::~Node() = default;
std::string Node::get_id() const { return id; }
std::string Node::get_address() const { return id; }
uint16_t Node::get_port() const { return port_; }
NodeStatus Node::get_status() const { return NodeStatus::Active; }
bool Node::is_value_publishable(const std::string&) { return true; }
bool Node::store(const std::string&, const std::string&) { return mode == Mode::Store; }
bool Node::has_key(const std::string&) const { return false; }
bool Node::has_key_cached(const std::string&) const { return false; }
std::string Node::get(const std::string&) const { return {}; }
std::string Node::get_cached(const std::string&) { return {}; }
int Node::cache(const std::string&, const std::string&) { return 0; }
bool Node::validate(const std::string&, const std::string&) { return false; }
bool Node::remove(const std::string&) { return false; }
bool Node::remove_all() { return false; }
void Node::map(const std::string&, const std::string&) {}
int Node::get_peer_count() const { return 0; }
int Node::get_active_peer_count() const { return 0; }
int Node::get_idle_peer_count() const { return 0; }
int Node::get_data_count() const { return 0; }
int Node::get_data_ram_usage() const { return 0; }
std::string Node::get_network_type_as_string() { return {}; }
std::shared_ptr<TorManager> Node::get_tor_manager() const { return {}; }
std::vector<Peer> Node::get_peers() const { return {}; }
void Node::on_ping(const std::vector<uint8_t>&, const std::string&) {}
void Node::on_map(const std::vector<uint8_t>&, const std::string&) {}
bool Node::send_tor_reply(const std::weak_ptr<Socks5Client>&, const std::vector<uint8_t>&) { return false; }
std::vector<std::shared_ptr<Node>> Node::find_node(const std::string&, int) const {
    return {std::make_shared<Node>("peer", 1)};
}

// send_get checks local hits before asking peers. This fixture has no local records.
static bool is_misplaced(const std::string&, const std::string&) {
    throw std::logic_error("unexpected local record");
}

// No photo providers or files in this fixture.
bool Node::is_running() const { return true; }
constexpr auto NEROSHOP_CATALOG_FOLDER_NAME = "listings";
std::string get_default_database_path() { return {}; }
namespace images {
bool provider_address(const std::string&, uint16_t) { return false; }
template<class... T> std::string dispatch(T&&...) { return {}; }
}
namespace rpc {
std::vector<uint8_t> protobuf_process(const std::vector<uint8_t>&, Node&, bool,
                                      const std::function<bool()>& = {});
}
#include "methods.inc"

std::vector<uint8_t> encode(const DhtMessage& msg) {
    std::vector<uint8_t> bytes(msg.ByteSizeLong());
    assert(msg.SerializeToArray(bytes.data(), bytes.size()));
    return bytes;
}

std::weak_ptr<Socks5Client> Node::send_query(const std::string&, uint16_t, const std::vector<uint8_t>& bytes,
        std::optional<std::chrono::steady_clock::time_point>, const std::function<bool()>&) {
    DhtMessage request;
    assert(request.ParseFromArray(bytes.data(), bytes.size()));
    request_tid = request.query().tid();
    assert(!request_tid.empty() && pending_requests.count(request_tid));
    Node peer("peer", 1);
    std::vector<uint8_t> response;
    if (mode == Mode::Legacy || mode == Mode::LegacyError) {
        DhtMessage old;
        if (mode == Mode::Legacy) old.mutable_response()->set_version(NEROSHOP_DHT_VERSION);
        else old.mutable_error()->set_code(static_cast<int>(DhtResultCode::StoreFailed));
        response = encode(old);
    } else {
        if (mode == Mode::WrongVersion) request.mutable_query()->set_version("old");
        response = rpc::protobuf_process(encode(request), peer, false);
    }
    last_reply = response;
    if (reticulum) handle_reticulum_message(response);
    else {
        TorUploads uploads(1);
        auto frame = std::make_shared<TorFrames::Frame>(response.size(),
            std::make_shared<std::atomic_size_t>(0), std::make_shared<std::atomic_size_t>(0));
        frame->bytes = response;
        handle_tor_message(frame, "peer", 1, {}, uploads);
    }
    matched = pending_requests.count(request_tid) == 0;
    return {};
}
} // namespace neroshop

int main() {
    using namespace neroshop;
    int failures = 0;
    auto check = [&](bool ok, const char* name) {
        std::cout << (ok ? "PASS " : "FAIL ") << name << " (timeouts " << timeouts << ")\n";
        failures += !ok;
        timeouts = 0;
    };
    Node sender("sender", 2);
    for (bool use_reticulum : {false, true}) {
        reticulum = use_reticulum;
        std::cout << (reticulum ? "Reticulum" : "Tor") << '\n';
        mode = Mode::Refuse;
        int stored = sender.send_put("refused", "value");
        DhtMessage reply;
        check(reply.ParseFromArray(last_reply.data(), last_reply.size()) && reply.has_error()
              && reply.error().code() == static_cast<int>(DhtResultCode::StoreFailed)
              && reply.error().message() == "Store failed" && error_tid(reply.error()) == request_tid
              && matched && !timeouts && stored == 0 && sender.get_providers("refused").empty(),
              "refusal returns the same tid and stores nothing without timing out");
        mode = Mode::Store;
        check(sender.send_put("accepted", "value") == 1 && matched
              && reply.ParseFromArray(last_reply.data(), last_reply.size()) && reply.has_response()
              && sender.get_providers("accepted").size() == 1 && !timeouts, "accepted put");
        mode = Mode::Legacy;
        check(sender.send_put("legacy", "value") == 0 && !matched && timeouts == 1
              && sender.get_providers("legacy").empty(), "old empty response stays unmatched");
    }
    mode = Mode::LegacyError;
    check(sender.send_put("legacy", "value") == 0 && !matched && timeouts == 1,
          "old error without a tid stays unmatched");
    mode = Mode::WrongVersion;
    check(!sender.send_ping("peer", 1) && matched && !timeouts, "ping error is not a pong");
    check(sender.send_find_node("key", "peer", 1).empty() && matched && !timeouts, "find_node error");
    check(sender.send_get("accepted").empty() && !sender.get_providers("accepted").empty()
          && matched && !timeouts, "version errors leave the provider in place");
    mode = Mode::Store;
    check(sender.send_ping("peer", 1) && matched && !timeouts, "normal pong");
    check(sender.send_get("accepted").empty() && sender.get_providers("accepted").empty()
          && !timeouts, "key missing from provider");

    auto expect_error = [&](const std::vector<uint8_t>& bytes, const std::string& tid,
                            const std::string& message, bool ipc = false) {
        const auto result = rpc::protobuf_process(bytes, sender, ipc);
        DhtMessage parsed;
        check(parsed.ParseFromArray(result.data(), result.size()) && parsed.has_error()
              && parsed.error().message() == message && error_tid(parsed.error()) == tid, message.c_str());
    };
    expect_error({0xff}, "", "Parse error");
    expect_error({}, "", "No query message");
    DhtMessage msg;
    auto* query = msg.mutable_query();
    query->set_tid("abc");
    query->set_query("unknown");
    query->set_version(NEROSHOP_DHT_VERSION);
    expect_error(encode(msg), "abc", "Missing id in args");
    (*query->mutable_args())["id"] = "sender";
    expect_error(encode(msg), "abc", "Unknown method");
    query->set_query("put");
    expect_error(encode(msg), "abc", "Parse error");
    query->set_query("get");
    (*query->mutable_args())["key"] = "missing";
    expect_error(encode(msg), "abc", "Key not found");
    query->set_query("get_image");
    expect_error(encode(msg), "abc", get_dht_result_code_as_string(DhtResultCode::RetrieveFailed), true);
    query->set_query("clear");
    expect_error(encode(msg), "abc", "Remove failed", true);
    return failures != 0;
}
