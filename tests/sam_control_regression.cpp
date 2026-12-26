#include "sam_client.hpp"

#include <atomic>
#include <chrono>
#include <fstream>
#include <stdexcept>
#include <thread>

// Client side of sam_control_regression.py. Each mode is one test case; the
// mock router is scripted in Python and synchronizes through SAM messages.

using neroshop::SamClient;
using std::chrono::milliseconds;

static const std::string PEER = "peer.b32.i2p";

static void require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

template <typename F> static bool throws(F f) {
    try { f(); } catch (const std::exception&) { return true; }
    return false;
}

template <typename F> static bool eventually(F f, int ms = 5000) {
    for (int waited = 0; waited < ms; waited += 10) {
        if (f()) return true;
        std::this_thread::sleep_for(milliseconds(10));
    }
    return f();
}

static std::vector<uint8_t> bytes(const std::string& s) { return {s.begin(), s.end()}; }

static void test_parse() {
    const std::string binary("a\nb\0\xff\n", 6);

    // SAM 3.1 and i2pd: nothing but the destination
    auto old = SamClient::datagram_parse("AAAA~-=\n" + binary);
    require(old.destination == "AAAA~-=" && old.payload == bytes(binary), "SAM 3.1 header");
    require(old.from_port == 0 && old.to_port == 0, "SAM 3.1 ports");

    auto current = SamClient::datagram_parse(bytes("AAAA FROM_PORT=12 TO_PORT=65535\n" + binary));
    require(current.destination == "AAAA" && current.payload == bytes(binary), "SAM 3.2 header");
    require(current.from_port == 12 && current.to_port == 65535, "SAM 3.2 ports");
    require(current.header == "AAAA FROM_PORT=12 TO_PORT=65535", "raw header");

    require(SamClient::datagram_parse("AAAA\n").payload.empty(), "empty payload");
    require(throws([] { SamClient::datagram_parse("no newline"); }), "missing newline");
    require(throws([] { SamClient::datagram_parse("\npayload"); }), "missing destination");
}

int main(int argc, char** argv) {
    try {
        require(argc == 2, "expected test mode");
        const std::string mode = argv[1];
        if (mode == "parse") { test_parse(); return 0; }

        SamClient client(neroshop::SamSessionStyle::Datagram, "control");
        client.hello(client.get_session_socket());
        client.session_prepare();
        require(!client.is_session_alive(), "alive before SESSION CREATE");
        client.session_create();

        if (mode == "ping" || mode == "ping-during-create") {
            // The mock closes the connection once it has seen every PONG
            require(eventually([&] { return !client.is_session_alive(); }), "mock did not finish");
        } else if (mode == "lookup") {
            client.datagram_send(PEER, "first");
            client.datagram_send(PEER, std::vector<uint8_t>{0, '\n', 255});
            client.datagram_send("QUFB", "base64 is sent as is");
            client.cache_destination("sender.b32.i2p", "QkJC");
            client.datagram_send("sender.b32.i2p", "known sender");
            require(client.is_session_alive(), "session was closed");
        } else if (mode == "lookup-failure") {
            const milliseconds once(SAM_DEFAULT_LOOKUP_TIMEOUT); // what neroshopd uses
            require(throws([&] { client.datagram_send(PEER, "lost", once); }), "unresolved name must throw");
            require(throws([&] { client.datagram_send(PEER, "lost", once); }), "unanswered lookup must throw");
            client.datagram_send(PEER, "retry"); // a failure is not cached
        } else if (mode == "late-peer") {
            client.datagram_send(PEER, "hello"); // same call as main.cpp in #330, which does not catch anything
        } else if (mode == "late-peer-close") {
            std::atomic<bool> threw{false};
            std::thread sender([&] { threw = throws([&] { client.datagram_send(PEER, "lost"); }); });
            std::this_thread::sleep_for(milliseconds(1000));
            const auto start = std::chrono::steady_clock::now();
            client.session_close();
            sender.join();
            require(threw, "send must fail");
            require(std::chrono::steady_clock::now() - start < milliseconds(2000), "session_close() hangs");
        } else if (mode == "lookup-timeout") {
            require(throws([&] { client.naming_lookup(PEER, milliseconds(1000)); }), "must time out");
            require(client.naming_lookup(PEER, milliseconds(5000)) == "QUFB", "retry must start over");
        } else if (mode == "lookup-concurrent") {
            std::atomic<int> resolved{0};
            std::vector<std::thread> threads;
            for (int i = 0; i < 16; ++i) {
                threads.emplace_back([&, i] {
                    const auto id = std::to_string(i);
                    if (client.naming_lookup("peer" + id + ".b32.i2p") == "D" + id) ++resolved;
                });
            }
            for (auto& thread : threads) thread.join();
            require(resolved == 16, "concurrent lookups");
        } else if (mode == "session-in-use") {
            require(client.is_session_alive(), "no session after the retry");
        } else if (mode == "router-exit") {
            require(throws([&] { client.naming_lookup(PEER); }), "pending lookup must fail");
            require(!client.is_session_alive(), "session is gone");
            require(throws([&] { client.naming_lookup(PEER); }), "lookup without session");
        } else if (mode == "close-while-pending") {
            std::atomic<bool> threw{false};
            std::thread waiter([&] { threw = throws([&] { client.naming_lookup(PEER); }); });
            std::this_thread::sleep_for(milliseconds(1000));
            const auto start = std::chrono::steady_clock::now();
            client.session_close();
            waiter.join();
            require(threw, "pending lookup must fail");
            require(std::chrono::steady_clock::now() - start < milliseconds(2000), "session_close() hangs");
            client.session_close(); // must stay idempotent
        } else if (mode == "large") {
            require(throws([&] { client.naming_lookup("bad name.i2p"); }), "names must not contain spaces");
            client.datagram_send("QUFB", "ready");
            std::vector<uint8_t> received;
            require(eventually([&] { return !(received = client.datagram_receive()).empty(); }), "no datagram");
            const auto payload = SamClient::datagram_parse(received).payload;
            require(payload.size() == 31744, "truncated to " + std::to_string(payload.size()));
            for (size_t i = 0; i < payload.size(); ++i) {
                require(payload[i] == static_cast<uint8_t>(i * 7), "payload changed");
            }
        } else {
            throw std::runtime_error("unknown mode");
        }
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
