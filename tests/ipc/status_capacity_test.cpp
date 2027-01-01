// Linux. Run with --backlog separately to also wait for a kernel connect timeout.
#include "core/protocol/transport/server.hpp"
#include "core/tools/logger.hpp"
#include "gui/value_loader.hpp"
#include "message.pb.h"

#include <csignal>
#include <functional>
#include <future>
#include <netinet/tcp.h>

using namespace neroshop;
using namespace std::chrono_literals;
using Bytes = std::vector<uint8_t>;
#define CHECK(expr) do { if (!(expr)) { std::cerr << "Failed: " #expr << std::endl; std::exit(1); } } while (0)

namespace neroshop {
struct Node {
    std::atomic<bool> running{true};
    std::promise<uint16_t> port;
    std::promise<void> entered, resume;
    bool is_hardcoded() const { return false; }
    bool is_running() const { return running; }
    void republish_once() { CHECK(false); }
    void listening(Server& server) {
        sockaddr_in addr{};
        socklen_t size = sizeof(addr);
        CHECK(getsockname(server.get_socket(), reinterpret_cast<sockaddr*>(&addr), &size) == 0);
        CHECK(addr.sin_addr.s_addr == htonl(INADDR_LOOPBACK));
        CHECK(addr.sin_port && ntohs(addr.sin_port) != NEROSHOP_IPC_DEFAULT_PORT);
        port.set_value(ntohs(addr.sin_port));
    }
};

// Only the busy-session control waits. All other requests get an immediate reply.
namespace rpc {
Bytes protobuf_process(const Bytes& bytes, Node& node, bool ipc, const std::function<bool()>& = {}) {
    DhtMessage request, reply;
    CHECK(ipc && request.ParseFromArray(bytes.data(), bytes.size()));
    const auto& query = request.query();
    if (query.args().at("key") == "slow") {
        node.entered.set_value();
        node.resume.get_future().wait();
    }
    auto* response = reply.mutable_response();
    response->set_tid(query.tid());
    auto& data = *response->mutable_response()->mutable_data();
    if (query.args().at("key") == "status") data["host"] = "test";
    else data["value"] = "ok";
    const auto packed = reply.SerializeAsString();
    return {packed.begin(), packed.end()};
}
}
}

#include "ipc.inc"

static bool status(Client& client) {
    Bytes reply;
    client.get("status", reply, 2000);
    if (reply.empty()) return false;
    DhtMessage message;
    CHECK(message.ParseFromArray(reply.data(), reply.size()));
    CHECK(message.response().response().data().at("host") == "test");
    return true;
}

static void open_client(Client& client, uint16_t port) {
    CHECK(client.connect(port, "127.0.0.1"));
    CHECK(status(client)); // connect alone doesn't mean accept ran
}

static bool gui(uint16_t port) {
    Client main, reader;
    open_client(main, port);
    open_client(reader, port);

    // Warm up the first worker, then make each worker take one local hit.
    // The callbacks hold no loader lock. No RPC is outstanding at the barrier.
    std::atomic<int> done{0};
    std::promise<void> release;
    auto go = release.get_future().share();
    ValueLoader loader([&](const auto& key, const auto&, auto result) {
        CHECK(result == ValueLoader::Result::Found);
        loader.acknowledge();
        if (key != "warmup") {
            ++done;
            go.wait();
        }
    }, port);
    loader.load("warmup");
    for (int i = 0; i < 13; ++i) loader.load(std::to_string(i));
    const auto deadline = std::chrono::steady_clock::now() + 5s;
    while (done != 13 && std::chrono::steady_clock::now() < deadline) std::this_thread::sleep_for(5ms);
    CHECK(done == 13);
    release.set_value();

    Client writer;
    open_client(writer, port);
    Client poll;
    CHECK(poll.connect(port, "127.0.0.1"));
    const bool ok = status(poll);
    CHECK(status(reader));
    std::cout << "13 loader + main + reader + writer: status=" << (ok ? "ok" : "timeout")
              << ", existing reader=ok" << std::endl;
    writer.shutdown();
    CHECK(status(poll)); // on the old limit this receives the queued reply
    std::cout << "after writer shutdown: status=ok" << std::endl;
    return ok;
}

static void pressure(Node& node, uint16_t port, bool backlog) {
    Client held[NEROSHOP_IPC_MAX_CONNECTIONS];
    for (auto& c : held) open_client(c, port);
    if (!backlog) {
        Bytes reply;
        held[1].get("slow", reply, 100);
        CHECK(reply.empty() && node.entered.get_future().wait_for(1s) == std::future_status::ready);
        held[1].shutdown();
    }
    Client poll;
    CHECK(poll.connect(port, "127.0.0.1"));
    CHECK(!status(poll) && status(held[0]));
    std::cout << "held=" << NEROSHOP_IPC_MAX_CONNECTIONS << ", status=timeout, existing=ok" << std::endl;
    if (!backlog) {
        node.resume.set_value();
        CHECK(status(poll));
        std::cout << "after abandoned handler returns: status=ok" << std::endl;
        return;
    }
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    std::vector<std::unique_ptr<Client>> queued;
    for (int i = 0; i < DEFAULT_BACKLOG + 8; ++i) {
        auto c = std::make_unique<Client>();
        int retries = 1; // shorten SYN retries only on this test socket
        CHECK(setsockopt(c->get_socket(), IPPROTO_TCP, TCP_SYNCNT, &retries, sizeof(retries)) == 0);
        // Read errno before perror/freeaddrinfo in Client::connect can change it.
        if (sockets::connect(c->get_socket(), reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0) {
            CHECK(errno == ETIMEDOUT);
            Client next;
            CHECK(setsockopt(next.get_socket(), IPPROTO_TCP, TCP_SYNCNT, &retries, sizeof(retries)) == 0);
            CHECK(!next.connect(port, "127.0.0.1"));
            CHECK(status(held[0]));
            std::cout << "queued=" << queued.size() + 1 << ", connect=ETIMEDOUT, existing=ok" << std::endl;
            return;
        }
        queued.push_back(std::move(c));
    }
    CHECK(false);
}

int main(int argc, char** argv) {
    Logger::instance().set_level(LogLevel::Critical);
    Node node;
    std::thread server([&] { ipc_server(node); });
    const auto port = node.port.get_future().get();
    std::cout << "limit=" << NEROSHOP_IPC_MAX_CONNECTIONS << std::endl;
    bool ok = true;
    if (argc == 1) ok = gui(port);
    else pressure(node, port, std::string(argv[1]) == "--backlog");
    node.running = false;
    server.join();
    return ok ? 0 : 1;
}
