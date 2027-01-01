#include "core/protocol/p2p/tor_frames.hpp"
#include "core/protocol/rpc/image_rpc.hpp"
#include "core/tools/base64.hpp"
#include "core/crypto/sha3.hpp"
#include <atomic>
#include <fstream>
#include <iostream>
#include <map>
#include <optional>
#include <stdexcept>
#include <thread>

#define CHECK(expr) do { if (!(expr)) throw std::runtime_error(#expr); } while (false)

using namespace neroshop;
using Args = std::map<std::string, std::string>;
namespace fs = std::filesystem;
using namespace std::chrono;
using Time = steady_clock::time_point;
using Cancelled = const std::function<bool()>&;

static std::string onion(char c) { return std::string(56, c) + ".onion"; }

// Run the same routing code as protobuf_process with provider discovery and transport substituted.
struct Endpoint {
    NetworkType network = NetworkType::Tor;
    std::string listing, cached;
    fs::path root;
    std::deque<Peer> known, discovered;
    int lookups = 0, attempts = 0;
    Endpoint* seller = nullptr;
    Time now{};
    images::DownloadPool pool{[this] { return now; }};
    NetworkType get_network_type() const { return network; }
    std::string get_address() const { return onion('a'); }
    std::string get_cached(const std::string& key) const {
        CHECK(key == listing);
        return cached;
    }
    const auto& get_providers(const std::string& key) const {
        CHECK(key == listing);
        return known;
    }
    const auto& send_get_providers(const std::string& key, Time deadline, Cancelled cancelled) {
        CHECK(key == listing && deadline > now && !cancelled());
        CHECK(deadline <= now + seconds(15));
        ++lookups;
        return discovered;
    }
    bool is_running() const { return true; }
    std::optional<std::string> send_get_image(const Peer& peer, const std::string& key, std::size_t offset,
                                               Time deadline, Cancelled cancelled) {
        CHECK(deadline > now && deadline <= now + seconds(20) && !cancelled());
        ++attempts;
        CHECK(peer.address == onion('b') || peer.address == onion('c'));
        if (peer.address == onion('b') || !seller) return {};
        return seller->run("get_image", false, {{"key", key}, {"offset", std::to_string(offset)}});
    }
    std::string run(const std::string& method, bool ipc, const Args& args) {
        return images::dispatch(*this, method, args, ipc, root, {}, pool);
    }
};

int main(int argc, char** argv) try {
    CHECK(argc == 2);
    CHECK(!TorFrames::valid(57) && TorFrames::valid(58));
    CHECK(TorFrames::valid(131188) && TorFrames::valid(4 << 20));
    CHECK(!TorFrames::valid((4 << 20) + 1) && !TorFrames::valid(UINT32_MAX));
    TorFrames frames;
    TorFrames::Stream streams[5];
    const auto now = TorFrames::Clock::now();
    for (auto& s : streams) {
        s.received = 4;
        s.length = 4 << 20;
        s.last = now;
    }
    for (int i = 0; i < 3; ++i) CHECK(frames.start(streams[i]));
    CHECK(!frames.start(streams[3]));
    streams[4].length = 58;
    CHECK(frames.start(streams[4]));
    CHECK(streams[0].expired(now + seconds(31)));
    CHECK(!frames.readable(streams[3], now + seconds(29)));
    CHECK(!streams[3].expired(now + seconds(31)));
    streams[0].frame.reset();
    streams[4].frame.reset();
    CHECK(frames.start(streams[3]));
    CHECK(!images::provider_address(onion('b'), 0));
    CHECK(images::provider_address(onion('b'), 65535));
    CHECK(!images::provider_address(onion('b'), 65537));
    const fs::path root = argv[1];
    CHECK(fs::create_directory(root));
    Endpoint client, seller;
    client.root = seller.root = root;
    const std::string listing(64, 'a');
    client.listing = seller.listing = listing;
    const std::string encoded = "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAAAAAA6fptV"
                                "AAAACklEQVR4nGNoAAAAggCBd81ytgAAAABJRU5ErkJggg==";
    const auto bytes = base64_decode(encoded);
    const auto digest = crypto::sha3_256(bytes);
    const auto key = "image:" + listing + ":67:16384:" + digest;
    const auto name = std::string(64, 'b') + ".png";
    CHECK(fs::create_directory(root / listing));
    CHECK(std::ofstream(root / listing / name, std::ios::binary).write(bytes.data(), bytes.size()));
    seller.cached = R"({"metadata":"listing","product":{"images":[{"size":67,"piece_size":16384,"pieces":[")"
                  + digest + R"("],"name":")" + name + R"("}]}})";
    const Args request = {{"key", key}};
    const Args local = {{"key", key}, {"local", "1"}};
    const Args chunk = {{"key", key}, {"offset", "0"}};
    CHECK(seller.run("get", true, local) == encoded);
    CHECK(seller.run("get_image", false, chunk) == encoded);
    CHECK(seller.run("get_image", false, request).empty());
    CHECK(seller.run("get_image", true, chunk).empty());
    CHECK(seller.run("get", false, request).empty());
    CHECK(seller.run("get_image", false, {}).empty());
    CHECK(seller.lookups == 0 && seller.attempts == 0);

    client.known = {{"localhost", 50881}, {onion('0'), 50881}, {onion('a'), 50881},
                    {onion('b'), 0}, {onion('b'), 50881}};
    client.discovered = {{onion('b'), 50881}, {onion('c'), 50881}};
    CHECK(client.run("get", true, local).empty());
    CHECK(client.run("get", true, {{"key", key + ":"}}).empty());
    CHECK(client.run("get_image", false, chunk).empty()); // never relay a peer request
    client.network = seller.network = NetworkType::I2P;
    CHECK(client.run("get", true, request).empty());
    CHECK(seller.run("get_image", false, chunk).empty());
    CHECK(client.lookups == 0 && client.attempts == 0);
    client.network = seller.network = NetworkType::Tor;

    CHECK(client.run("get", true, request).empty()); // seller offline
    CHECK(client.lookups == 1 && client.attempts == 2);
    client.seller = &seller;
    client.now += seconds(9);
    CHECK(client.run("get", true, request).empty());
    CHECK(client.attempts == 2); // offline providers in backoff
    client.now += seconds(1);
    CHECK(client.run("get", true, request) == encoded);
    CHECK(client.attempts == 4);
    client.known.push_front({onion('c'), 50881});
    CHECK(client.run("get", true, request) == encoded);
    CHECK(client.attempts == 5); // known provider wins
    {
        auto busy = std::make_unique<images::DownloadPool::Slot>(client.pool, onion('c'), "other");
        client.known = {{onion('c'), 1234}}; // same onion on a different port
        std::atomic<bool> released{false};
        std::thread waiter([&] {
            CHECK(client.run("get", true, request) == encoded);
            CHECK(released.load()); // it waited for its turn
        });
        std::this_thread::sleep_for(milliseconds(200));
        released = true;
        busy.reset();
        waiter.join();
        CHECK(client.attempts == 6);
    }
    {
        std::deque<images::DownloadPool::Download> held; // eight photos at once, no more
        for (int i = 0; i < 7; ++i) held.emplace_back(client.pool);
        CHECK(client.run("get", true, request) == encoded);
        CHECK(client.attempts == 7);
        held.emplace_back(client.pool);
        CHECK(held.back());
        CHECK(client.run("get", true, request).empty());
        CHECK(client.attempts == 7);
    }
    // Four simultaneous reads and 48 starts per rolling second, across keys.
    seller.now += seconds(1);
    {
        std::deque<images::DownloadPool::Upload> held;
        for (int i = 0; i < 4; ++i) held.emplace_back(seller.pool);
        CHECK(seller.run("get_image", false, chunk) == "!busy");
    }
    for (int i = 0; i < 44; ++i) CHECK(seller.run("get_image", false, chunk) == encoded);
    seller.now += milliseconds(999);
    CHECK(seller.run("get_image", false, chunk) == "!busy");
    CHECK(seller.run("get", true, local) == encoded);
    seller.now += milliseconds(1);
    CHECK(seller.run("get_image", false, chunk) == encoded);
    seller.cached.clear();
    CHECK(client.run("get", true, request).empty());
    CHECK(client.attempts == 8); // peer b is still cooling down
    fs::remove_all(root);
    std::cout << "Image RPC routing passed\n";
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
