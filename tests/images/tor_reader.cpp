#include "core/network/socket_compat.hpp"
// Exercise run_tor's select/read loop without a listener, wallet or protobuf.
#include "core/protocol/p2p/node.hpp"
#include "core/tools/thread_pool.hpp"
#include <arpa/inet.h>
#include <sys/socket.h>
#include <unistd.h>
#include <cassert>
#include <cstring>
#include <csignal>
#include <thread>
using namespace std::chrono_literals;
namespace neroshop {
struct SamClient {};
struct KeyMapper {};
struct Socks5Client {
    int fd = -1;
    Socks5Client(const char*, int) {}
    ~Socks5Client() { if (fd >= 0) close(fd); }
    void adopt_socket(int socket) { fd = socket; }
    auto get_tor_manager() { return this; }
    int get_socks_port() { return 0; }
    int get_socket() { return fd; }
    void retire() { shutdown(fd, SHUT_RDWR); }
};
std::atomic<int> orders{0}, messages{0}, selects{0};
std::atomic<int> uploading{0}, uploaded{0};
std::atomic<bool> hold{true}, largeStarted{false}, holdLarge{true}, holdUploads{true};
int wake[2];
struct RoutingTable {
    static int add(Node& n, const std::string& key) {
        int fd[2];
        assert(socketpair(AF_UNIX, SOCK_STREAM, 0, fd) == 0);
        auto client = std::make_shared<Socks5Client>("", 0);
        client->adopt_socket(fd[0]);
        n.tor_peers[key] = client;
        return fd[1];
    }
    static void run(Node& n) { n.run_tor(); }
    static size_t charged(Node& n, const std::string& key) {
        std::scoped_lock lock(n.tor_peers_mutex);
        return n.tor_buffers.at(key).used->load();
    }
    static void stall(Node& n) {
        std::scoped_lock lock(n.tor_peers_mutex);
        auto& first = n.tor_buffers.at("0");
        assert(first.frame);
        first.last -= 31s;
    }
    static void stop(Node& n) { n.running = false; }
};
Node::Node(NetworkType, std::shared_ptr<TorManager>) : running(true) {}
Node::~Node() = default;
void Node::handle_tor_message(const std::shared_ptr<TorFrames::Frame>& frame, const std::string&, uint16_t,
                             const std::weak_ptr<Socks5Client>& connection, TorUploads& uploads) {
    const auto& data = frame->bytes;
    if (data.size() > 65536) {
        largeStarted = true;
        while (holdLarge) std::this_thread::sleep_for(1ms);
        return;
    }
    while (hold) std::this_thread::sleep_for(1ms);
    if (std::string(data.begin(), data.end()) == "photo") {
        ++messages;
        uploads.enqueue(connection, [frame] {
            ++uploading;
            while (holdUploads) std::this_thread::sleep_for(1ms);
            ++uploaded;
        });
    } else if (std::string(data.begin(), data.end()) == "order") ++orders;
    else ++messages;
}
#define log_warn(...)
#define log_error(...)
#define log_info(...)
#define select(n, ...) select((++selects, (n)), __VA_ARGS__)
#include "tor_reader.inc"
}
using namespace neroshop;
static void sendFrame(int fd, uint32_t length, std::string body) {
    uint32_t size = htonl(length);
    body = std::string(reinterpret_cast<char*>(&size), 4) + body;
    assert(send(fd, body.data(), body.size(), 0) == ssize_t(body.size()));
}
int main() {
    std::signal(SIGPIPE, SIG_IGN);
    Node n(NetworkType::Tor);
    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, wake) == 0);
    int burst = RoutingTable::add(n, "burst"), normal = RoutingTable::add(n, "normal");
    std::vector<int> slow;
    for (int i = 0; i < 6; ++i) slow.push_back(RoutingTable::add(n, std::to_string(i)));
    auto order = [&] { sendFrame(normal, 63, std::string(58, 'a') + "order"); };
    std::thread reader(RoutingTable::run, std::ref(n));
    sendFrame(slow[0], 4 << 20, "x");
    std::string batch;
    for (int i = 0; i < 600; ++i) batch += std::string("\0\0\0<", 4) + std::string(60, 'b');
    auto sender = std::async(std::launch::async, [&] { return send(burst, batch.data(), batch.size(), 0); });
    std::this_thread::sleep_for(200ms);
    auto before = selects.load();
    std::this_thread::sleep_for(200ms);
    assert(selects - before < 50); // A paused readable fd must be left out of select.
    assert(RoutingTable::charged(n, "burst") == 4 << 20);
    order();
    for (int i = 0; i < 100 && !RoutingTable::charged(n, "normal"); ++i) std::this_thread::sleep_for(10ms);
    assert(RoutingTable::charged(n, "normal")); // Admitted while the other connection is still paused.
    hold = false;
    for (int i = 0; i < 200 && (!orders || messages < 600); ++i) std::this_thread::sleep_for(10ms);
    std::cout << "burst delivered: " << messages << ", orders: " << orders << std::endl;
    assert(orders == 1 && messages == 600 && sender.get() == ssize_t(batch.size()));
    // Slow processing of a full image frame must leave a worker for orders.
    sendFrame(burst, 131200, std::string(131200, 'x'));
    for (int i = 0; i < 100 && !largeStarted; ++i) std::this_thread::sleep_for(10ms);
    assert(largeStarted);
    order();
    for (int i = 0; i < 100 && orders < 2; ++i) std::this_thread::sleep_for(10ms);
    assert(orders == 2);
    holdLarge = false;
    // Slow buyers fill the upload workers. Orders and our own large replies
    // still get through, and extra requests give their space back at once.
    messages = 0;
    largeStarted = false;
    std::vector<int> buyers;
    for (int i = 0; i < 4; ++i) buyers.push_back(RoutingTable::add(n, "buyer" + std::to_string(i)));
    for (int fd : buyers) for (int i = 0; i < 70; ++i) sendFrame(fd, 63, std::string(58, 'a') + "photo");
    for (int i = 0; i < 300 && (messages < 280 || !uploading); ++i) std::this_thread::sleep_for(10ms);
    assert(messages == 280 && uploading == 1);
    for (int i = 0; i < 4; ++i) assert(RoutingTable::charged(n, "buyer" + std::to_string(i)) <= 3 * 65536);
    sendFrame(burst, 131200, std::string(131200, 'x'));
    order();
    for (int i = 0; i < 100 && (orders < 3 || !largeStarted); ++i) std::this_thread::sleep_for(10ms);
    assert(orders == 3 && largeStarted);
    holdUploads = false;
    for (int i = 0; i < 100 && uploaded < 8; ++i) std::this_thread::sleep_for(10ms);
    std::this_thread::sleep_for(50ms);
    assert(uploaded == 8);
    for (int next = 9; next <= 80; ++next) { // Finished requests make room for new ones.
        sendFrame(buyers[next % 4], 63, std::string(58, 'a') + "photo");
        for (int i = 0; i < 100 && uploaded < next; ++i) std::this_thread::sleep_for(1ms);
        assert(uploaded == next);
    }
    for (size_t i = 1; i < slow.size(); ++i) sendFrame(slow[i], 4 << 20, "x");
    std::this_thread::sleep_for(100ms);
    order();
    for (int i = 0; i < 100 && orders < 4; ++i) std::this_thread::sleep_for(10ms);
    assert(orders == 4);
    RoutingTable::stall(n);
    std::this_thread::sleep_for(250ms);
    order();
    for (int i = 0; i < 100 && orders < 5; ++i) std::this_thread::sleep_for(10ms);
    assert(orders == 5);
    RoutingTable::stop(n);
    reader.join();
    for (int fd : buyers) close(fd);
    char byte;
    assert(recv(slow.front(), &byte, 1, MSG_DONTWAIT) == 0);
    for (size_t i = 1; i < slow.size(); ++i)
        assert(recv(slow[i], &byte, 1, MSG_DONTWAIT) < 0 && (errno == EAGAIN || errno == EWOULDBLOCK));
    for (int fd : slow) close(fd);
    close(normal);
    close(burst);
    close(wake[1]);
    std::cout << "Tor backpressure passed\n";
}
