// Run the seller and buyer image handlers on separate ends of a Unix stream.
// Length-prefixed strings stand in for RPC. The cloud test covers daemon framing.
#include "core/protocol/rpc/image_rpc.hpp"
#include "core/crypto/sha3.hpp"
#include "core/tools/base64.hpp"
#include <nlohmann/json.hpp>

#include <arpa/inet.h>
#include <sys/socket.h>
#include <unistd.h>
#include <zlib.h>

#include <atomic>
#include <cerrno>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {
#define CHECK(expr) do { if (!(expr)) throw std::runtime_error(#expr); } while (false)
using std::string;
using namespace neroshop;
namespace fs = std::filesystem;
constexpr size_t limit = 2 * 1024 * 1024;
constexpr size_t block = 96 * 1024;
constexpr size_t count = (limit + block - 1) / block;

string word(uint32_t value) {
    value = htonl(value);
    return string(reinterpret_cast<char*>(&value), sizeof(value));
}

string chunk(const string& type, const string& data) {
    const auto body = type + data;
    return word(data.size()) + body + word(crc32(0, reinterpret_cast<const Bytef*>(body.data()), body.size()));
}

// Splitting a compressed stream into more IDAT chunks adds twelve bytes per
// chunk. Adjust the row count so we can hit 2 MiB exactly without metadata.
string png(int seed = 0) {
    constexpr size_t width = 1250, stride = width * 3 + 1;
    string pixels(stride * 559, '\0');
    for (size_t i = 0; i < pixels.size(); ++i)
        if (i % stride) pixels[i] = static_cast<char>(seed + i + i / stride);
    for (int height = 559; height >= 548; --height) {
        const auto header = word(width) + word(height) + string("\x08\x02\0\0\0", 5);
        pixels.resize(stride * height);
        uLongf size = compressBound(pixels.size());
        string data(size, '\0');
        CHECK(compress2(reinterpret_cast<Bytef*>(data.data()), &size,
                        reinterpret_cast<const Bytef*>(pixels.data()), pixels.size(), Z_NO_COMPRESSION) == Z_OK);
        auto image = "\211PNG\r\n\032\n" + chunk("IHDR", header);
        const auto end = chunk("IEND", "");
        const size_t used = image.size() + size + end.size();
        if (used + 12 > limit || (limit - used) % 12) continue;
        const size_t chunks = (limit - used) / 12;
        for (size_t i = 0; i < chunks; ++i) {
            const auto start = i * size / chunks;
            image += chunk("IDAT", data.substr(start, (i + 1) * size / chunks - start));
        }
        return image + end;
    }
    throw std::runtime_error("could not construct a 2 MiB PNG");
}

bool send_all(int fd, const string& bytes) {
    size_t offset = 0;
    while (offset < bytes.size()) {
        const auto n = ::send(fd, bytes.data() + offset, bytes.size() - offset, 0);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return false;
        offset += n;
    }
    return true;
}

bool read_all(int fd, char* buffer, size_t length) {
    while (length) {
        const auto n = ::recv(fd, buffer, length, 0);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return false;
        length -= n;
        buffer += n;
    }
    return true;
}

string read_frame(int fd) {
    uint32_t length;
    if (!read_all(fd, reinterpret_cast<char*>(&length), sizeof(length))) return {};
    length = ntohl(length);
    if (!length || length > 4 * 1024 * 1024) return {};
    string bytes(length, '\0');
    return read_all(fd, bytes.data(), length) ? bytes : string{};
}

struct Listing {
    const string id = crypto::sha3_256("listing");
    const string name = crypto::sha3_256("photo") + ".png";
    const string bytes;
    string key, record;
    fs::path root;

    explicit Listing(int seed = 0) : bytes(png(seed)) {
        const size_t piece = 1024 * 1024;
        key = "image:" + id + ":" + std::to_string(bytes.size()) + ":" + std::to_string(piece);
        std::vector<string> hashes;
        for (size_t offset = 0; offset < bytes.size(); offset += piece) {
            hashes.push_back(crypto::sha3_256(bytes.substr(offset, piece)));
            key += ":" + hashes.back();
        }
        const nlohmann::json image{{"name", name}, {"size", bytes.size()},
                                   {"piece_size", piece}, {"pieces", hashes}};
        record = nlohmann::json{{"metadata", "listing"},
                                {"product", {{"images", nlohmann::json::array({image})}}}}.dump();
        char path[] = "./image-pair-XXXXXX";
        CHECK(::mkdtemp(path));
        root = path;
        CHECK(fs::create_directory(root / id));
        std::ofstream output(root / id / name, std::ios::binary);
        CHECK((output << bytes).flush());
    }
    ~Listing() {
        std::error_code error;
        fs::remove_all(root, error);
    }
};

enum class Fault { none, corrupt, disconnect, offline, legacy };

using Args = std::map<string, string>;
using namespace std::chrono;
using Time = steady_clock::time_point;
using Cancelled = const std::function<bool()>&;
struct Endpoint {
    string listing, record;
    NetworkType get_network_type() const { return NetworkType::Tor; }
    string get_address() const { return string(56, record.empty() ? 'a' : 'b') + ".onion"; }
    bool is_running() const { return true; }
    string get_cached(const string& key) const { return key == listing ? record : ""; }
    char provider = 'b';
    std::function<void()> on_lookup;
    std::deque<Peer> get_providers(const string& key) const {
        if (on_lookup) on_lookup();
        if (key != listing) return {};
        return {{string(56, provider) + ".onion", 50881}};
    }
    std::deque<Peer> send_get_providers(const string& key, Time, Cancelled) const {
        return get_providers(key); // A failed provider should not be tried again this round.
    }
    std::function<std::optional<string>(const Peer&, const string&, size_t, Time, Cancelled)> send_get_image;
};

class Pair {
    int fd[2];
    std::thread seller;
    Endpoint buyer;

public:
    std::atomic<size_t> requests{0};
    size_t attempts = 0;
    explicit Pair(const Listing& listing, Fault fault = Fault::none) : buyer{listing.id, ""} {
        CHECK(::socketpair(AF_UNIX, SOCK_STREAM, 0, fd) == 0);
        if (fault == Fault::offline) {
            ::shutdown(fd[1], SHUT_RDWR);
            return;
        }
        seller = std::thread([this, &listing, fault] {
            images::DownloadPool server;
            Endpoint publisher{listing.id, listing.record};
            for (;;) {
                const string query = read_frame(fd[1]);
                const auto sep = query.find('\n');
                if (sep == string::npos) break;
                Args args{{"key", query.substr(0, sep)}, {"offset", query.substr(sep + 1)}};
                ++requests;
                // An old peer cannot supply a value for get_image.
                string answer = fault == Fault::legacy ? "" :
                    images::dispatch(publisher, "get_image", args, false, listing.root, {}, server);
                const auto length = word(answer.size());
                if (requests == 2 && !answer.empty()) {
                    if (fault == Fault::corrupt) answer[0] = answer[0] == 'A' ? 'B' : 'A';
                    if (fault == Fault::disconnect) {
                        send_all(fd[1], length + answer.substr(0, answer.size()/2));
                        break;
                    }
                }
                if (!send_all(fd[1], length + answer)) break;
            }
            ::shutdown(fd[1], SHUT_RDWR);
        });
    }
    ~Pair() {
        ::shutdown(fd[0], SHUT_RDWR);
        if (seller.joinable()) seller.join();
        for (int socket : fd) ::close(socket);
    }
    string fetch(const string& key) {
        const auto start = attempts;
        buyer.send_get_image = [this, start](const Peer&, const string& requested, size_t offset, Time, Cancelled) -> string {
            ++attempts;
            CHECK(attempts - start <= count); // Bail out even if a regression keeps retrying.
            const string payload = requested + '\n' + std::to_string(offset);
            if (!send_all(fd[0], word(payload.size()) + payload)) return {};
            return read_frame(fd[0]);
        };
        return images::dispatch(buyer, "get", Args{{"key", key}}, true, {});
    }
};
} // namespace

int main(int argc, char** argv) try {
    std::signal(SIGPIPE, SIG_IGN);
    const Listing photo;
    const string expected = neroshop::base64_encode(photo.bytes);
    CHECK(neroshop::base64_decode(expected) == photo.bytes);
    CHECK(photo.bytes.size() == limit);
    CHECK(images::without_metadata(photo.bytes) == photo.bytes);
    int runs = 0;
    auto run = [&](const char* name, auto test) {
        if (argc == 1 || argv[1] == string(name)) {
            std::cout << "Running " << name << std::endl;
            test();
            ++runs;
        }
    };
    run("large", [&] {
        Pair peers(photo);
        CHECK(peers.fetch(photo.key) == expected);
        CHECK(peers.requests == count);
    });
    run("corrupt", [&] {
        Pair peers(photo, Fault::corrupt);
        CHECK(peers.fetch(photo.key).empty());
        CHECK(peers.requests >= 2);
    });
    run("disconnect", [&] {
        Pair peers(photo, Fault::disconnect);
        CHECK(peers.fetch(photo.key).empty());
        CHECK(peers.attempts == 2 && peers.requests == 2);
        CHECK(Pair(photo).fetch(photo.key) == expected);
    });
    auto recover = [&](int readers) {
        // Keep the same daemon, seller and clock across requests. A lost
        // transport is nullopt, not a peer's empty but successful reply.
        const Time now{};
        images::DownloadPool pool{[&] { return now; }};
        const Args query{{"key", photo.key}};
        Endpoint buyer{photo.id, ""};
        auto fetch = [&] { return images::dispatch(buyer, "get", query, true, {}, {}, pool); };
        size_t calls = 0;
        buyer.send_get_image = [&](const Peer&, const string&, size_t offset, Time, Cancelled)
                -> std::optional<string> {
            CHECK(offset == calls++ * block);
            if (offset == 2 * block) return std::nullopt;
            return base64_encode(photo.bytes.substr(offset, block));
        };
        CHECK(fetch().empty() && calls == 3);

        std::promise<void> start;
        auto ready = start.get_future().share();
        std::atomic<int> arrived{0};
        buyer.on_lookup = [&] {
            if (++arrived == readers) start.set_value();
            CHECK(ready.wait_for(seconds(3)) == std::future_status::ready);
        };
        buyer.send_get_image = [&](const Peer&, const string&, size_t offset, Time, Cancelled) {
            return base64_encode(photo.bytes.substr(offset, block));
        };
        std::vector<std::future<string>> results;
        for (int i = 0; i < readers; ++i) results.push_back(std::async(std::launch::async, fetch));
        int passed = 0;
        for (auto& result : results) passed += result.get() == expected;
        std::cout << passed << "/" << readers << " immediately after disconnect\n";
        CHECK(passed == readers);
    };
    run("recover", [&] { recover(1); });
    run("recover-six", [&] { recover(6); });
    run("stalled-block", [&] {
        Time now{};
        images::DownloadPool pool{[&] { return now; }};
        Endpoint buyer{photo.id, ""};
        size_t calls = 0;
        bool stallAgain = false;
        buyer.send_get_image = [&](const Peer&, const string&, size_t offset, Time until, Cancelled)
                -> std::optional<string> {
            ++calls;
            if (calls == 3 || calls == 4) CHECK(offset == 2 * block);
            if (calls == 3 || (stallAgain && calls == 5)) {
                now = until;
                return std::nullopt;
            }
            return base64_encode(photo.bytes.substr(offset, block));
        };
        CHECK(images::dispatch(buyer, "get", Args{{"key", photo.key}}, true, {}, {}, pool) == expected);
        CHECK(calls == count + 1);

        // A second stall cannot spend another retry, even at a different offset.
        calls = 0;
        stallAgain = true;
        CHECK(images::dispatch(buyer, "get", Args{{"key", photo.key}}, true, {}, {}, pool).empty());
        CHECK(calls == 5);
    });
    run("offline", [&] {
        Pair away(photo, Fault::offline);
        CHECK(away.fetch(photo.key).empty());
        CHECK(away.attempts == 1);
        CHECK(Pair(photo).fetch(photo.key) == expected);
    });
    run("repeat", [&] {
        Pair peers(photo);
        CHECK(peers.fetch(photo.key) == expected);
        CHECK(peers.fetch(photo.key) == expected);
        CHECK(peers.requests == 2 * count);
    });
    run("legacy", [&] {
        Pair peers(photo, Fault::legacy);
        CHECK(peers.fetch(photo.key).empty());
        CHECK(peers.requests == 1 && peers.attempts == 1);
    });
    // Fake the wire clock without a two-minute sleep. No loopback framing,
    // request latency or Tor overhead is charged here, only base64 data.
    run("slow", [&] {
        Time now{};
        images::DownloadPool pool{[&] { return now; }};
        Endpoint buyer{photo.id, ""};
        size_t transferred = 0, calls = 0;
        buyer.send_get_image = [&](const Peer&, const string&, size_t offset, Time deadline, Cancelled) {
            CHECK(offset == block * calls++);
            CHECK(deadline == now + seconds(20));
            auto answer = base64_encode(photo.bytes.substr(offset, block));
            transferred += answer.size();
            now = Time{} + microseconds((transferred * 1000000LL + 20479) / 20480);
            return answer;
        };
        CHECK(images::dispatch(buyer, "get", Args{{"key", photo.key}}, true, {}, {}, pool) == expected);
        CHECK(calls == 22 && transferred == 2796204);
        CHECK(now == Time{} + microseconds(136533399));
    });
    run("queue", [&] {
        // Four workers reach provider selection before the first byte arrives.
        const Listing second(1), third(2), fourth(3), fifth(4), sixth(5);
        std::atomic<long long> elapsed{0};
        images::DownloadPool pool{[&] { return Time{} + microseconds(elapsed.load()); }};
        std::promise<void> start;
        auto ready = start.get_future().share();
        std::atomic<int> arrived{0};
        auto fetch = [&](const Listing& item) {
            Endpoint buyer{item.id, ""};
            buyer.on_lookup = [&] {
                if (++arrived == 4) start.set_value();
                CHECK(ready.wait_for(seconds(3)) == std::future_status::ready);
            };
            buyer.send_get_image = [&](const Peer&, const string&, size_t offset, Time, Cancelled) {
                auto answer = base64_encode(item.bytes.substr(offset, block));
                elapsed += (answer.size() * 1000000LL + 20479) / 20480;
                return answer;
            };
            return images::dispatch(buyer, "get", Args{{"key", item.key}}, true, {}, {}, pool)
                == base64_encode(item.bytes);
        };
        auto a = std::async(std::launch::async, [&] { return fetch(photo) && fetch(fifth); });
        auto b = std::async(std::launch::async, [&] { return fetch(second) && fetch(sixth); });
        auto c = std::async(std::launch::async, fetch, std::cref(third));
        auto d = std::async(std::launch::async, fetch, std::cref(fourth));
        const int passed = int(a.get()) + int(b.get()) + int(c.get()) + int(d.get());
        std::cout << passed << "/4 workers at 20 KiB/s, " << elapsed << " us simulated for six photos\n";
        CHECK(passed == 4);
        CHECK(elapsed == 6 * 136533399LL);
        CHECK(microseconds(elapsed) < images::viewer_timeout);
    });
    run("busy", [&] {
        Endpoint buyer{photo.id, ""};
        size_t next = 0;
        bool busy = true;
        buyer.send_get_image = [&](const Peer&, const string&, size_t offset, Time, Cancelled) {
            CHECK(offset == next);
            if (offset == 12 * block && busy) {
                busy = false;
                return string("!busy");
            }
            next += block;
            return base64_encode(photo.bytes.substr(offset, block));
        };
        CHECK(images::dispatch(buyer, "get", Args{{"key", photo.key}}, true, {}) == expected);
        CHECK(!busy && next == count * block);
    });
    run("same-hash", [&] {
        images::DownloadPool pool;
        const Args query{{"key", photo.key}};
        Endpoint first{photo.id, ""}, second{photo.id, ""};
        std::promise<void> started, waiting;
        auto queued = waiting.get_future();
        first.send_get_image = [&](const Peer&, const string&, size_t offset, Time, Cancelled) {
            if (!offset) {
                started.set_value();
                CHECK(queued.wait_for(seconds(3)) == std::future_status::ready);
            }
            return base64_encode(photo.bytes.substr(offset, block));
        };
        auto leader = std::async(std::launch::async, [&] {
            return images::dispatch(first, "get", query, true, {}, {}, pool);
        });
        CHECK(started.get_future().wait_for(seconds(3)) == std::future_status::ready);
        int polls = 0;
        second.on_lookup = [&] { polls = 0; };
        // Wait for a second poll in the queue before releasing the sender.
        auto stop = [&] {
            if (++polls == 3) waiting.set_value();
            return false;
        };
        size_t duplicate = 0;
        second.send_get_image = [&](const Peer&, const string&, size_t, Time, Cancelled) {
            ++duplicate;
            return string{};
        };
        CHECK(images::dispatch(second, "get", query, true, {}, stop, pool) == expected);
        CHECK(leader.get() == expected && duplicate == 0);
    });
    run("other-seller", [&] {
        images::DownloadPool pool;
        Endpoint first{photo.id, ""}, second{photo.id, ""};
        second.provider = 'c';
        const Args query{{"key", photo.key}};
        second.send_get_image = [&](const Peer&, const string&, size_t offset, Time, Cancelled) {
            return base64_encode(photo.bytes.substr(offset, block));
        };
        first.send_get_image = [&](const Peer&, const string&, size_t, Time, Cancelled) {
            // The first seller still holds its slot when the second finishes.
            const auto limit = steady_clock::now() + seconds(3);
            auto stop = [&] { return steady_clock::now() >= limit; };
            CHECK(images::dispatch(second, "get", query, true, {}, stop, pool) == expected);
            return string{};
        };
        CHECK(images::dispatch(first, "get", query, true, {}, {}, pool).empty());
    });
    run("release", [&] {
        // Keep seven global slots occupied. Both the last slot and the
        // seller's slot must be reusable after every exit path.
        Time now{};
        images::DownloadPool pool{[&] { return now; }};
        std::deque<images::DownloadPool::Download> held;
        for (int i = 0; i < 7; ++i) held.emplace_back(pool);
        Endpoint buyer{photo.id, ""};
        const Args query{{"key", photo.key}};
        for (const string mode : {"success", "miss", "cancel", "disconnect", "throw"}) {
            bool cancelled = false;
            const auto limit = steady_clock::now() + seconds(3);
            auto fetch = [&] {
                auto stop = [&] { return cancelled || steady_clock::now() >= limit; };
                return images::dispatch(buyer, "get", query, true, {}, stop, pool);
            };
            size_t calls = 0;
            buyer.send_get_image = [&](const Peer&, const string&, size_t offset, Time, Cancelled)
                    -> std::optional<string> {
                ++calls;
                if (mode == "throw") throw std::range_error("transport");
                if (mode == "disconnect") return std::nullopt;
                if (mode == "miss") return string{};
                if (mode == "cancel") cancelled = true;
                return base64_encode(photo.bytes.substr(offset, block));
            };
            try {
                CHECK(fetch() == (mode == "success" ? expected : string{}));
                CHECK(mode != "throw");
            } catch (const std::range_error&) {
                CHECK(mode == "throw");
            }
            CHECK(calls == (mode == "success" ? count : 1));
            if (mode == "disconnect") {
                CHECK(fetch().empty() && calls == 1);
                now += seconds(10);
            }
            cancelled = false;
            buyer.send_get_image = [&](const Peer&, const string&, size_t offset, Time, Cancelled) {
                return base64_encode(photo.bytes.substr(offset, block));
            };
            CHECK(fetch() == expected);
        }
    });
    run("queue-limit", [&] {
        Time now{};
        images::DownloadPool pool{[&] { return now; }};
        Endpoint buyer{photo.id, ""};
        const Args query{{"key", photo.key}};
        images::DownloadPool::Slot busy(pool, string(56, 'b') + ".onion", "other");
        for (bool cancel : {false, true}) {
            int polls = 0;
            buyer.on_lookup = [&] { polls = 0; };
            auto stop = [&] {
                if (++polls < 3) return false;
                CHECK(polls < 10);
                if (!cancel && polls == 3) now += images::queue_timeout;
                return cancel;
            };
            CHECK(images::dispatch(buyer, "get", query, true, {}, stop, pool).empty());
            CHECK(polls >= 3);
        }
        CHECK(images::ipc_timeout > images::queue_timeout + images::transfer_timeout);
        CHECK(images::viewer_timeout > images::ipc_timeout);
    });
    run("provider-lookup", [&] {
        Time now{};
        images::DownloadPool pool{[&] { return now; }};
        Endpoint buyer{photo.id, ""};
        buyer.on_lookup = [&] { now += seconds(12); };
        buyer.send_get_image = [&](const Peer&, const string&, size_t offset, Time, Cancelled) {
            now += seconds(8); // 176 seconds of transfer after finding the seller.
            return base64_encode(photo.bytes.substr(offset, block));
        };
        CHECK(images::dispatch(buyer, "get", Args{{"key", photo.key}}, true, {}, {}, pool) == expected);
        CHECK(now == Time{} + seconds(188));
    });
    run("deadline", [&] {
        Time now{};
        images::DownloadPool pool{[&] { return now; }};
        Endpoint buyer{photo.id, ""};
        const Args query{{"key", photo.key}};
        size_t calls = 0;
        buyer.send_get_image = [&](const Peer&, const string&, size_t offset, Time deadline, Cancelled) {
            CHECK(deadline == now + seconds(20));
            ++calls;
            if (calls == count) now = Time{} + seconds(180); // even a complete final block can arrive too late
            return base64_encode(photo.bytes.substr(offset, block));
        };
        CHECK(images::dispatch(buyer, "get", query, true, {}, {}, pool).empty());
        CHECK(calls == count);

        now += seconds(10);
        const Time limit = now + seconds(180);
        calls = 0;
        buyer.send_get_image = [&](const Peer&, const string&, size_t offset, Time deadline, Cancelled) {
            CHECK(deadline == std::min(now + seconds(20), limit));
            ++calls;
            now += seconds(11); // every block on time, whole image too slow
            return base64_encode(photo.bytes.substr(offset, block));
        };
        CHECK(images::dispatch(buyer, "get", query, true, {}, {}, pool).empty());
        CHECK(calls == 17);
    });
    run("cancel", [&] {
        Endpoint buyer{photo.id, ""};
        size_t calls = 0;
        bool cancelled = false;
        buyer.send_get_image = [&](const Peer&, const string&, size_t offset, Time, Cancelled check) {
            CHECK(!check());
            if (++calls == 2) cancelled = true;
            return base64_encode(photo.bytes.substr(offset, block));
        };
        const Args query{{"key", photo.key}};
        const auto stop = [&] { return cancelled; };
        CHECK(images::dispatch(buyer, "get", query, true, {}, stop).empty());
        CHECK(calls == 2);
        CHECK(images::dispatch(buyer, "get", query, true, {}, stop).empty());
        CHECK(calls == 2);
        cancelled = false;
        CHECK(images::dispatch(buyer, "get", query, true, {}, stop) == expected);
    });
    CHECK(runs);
    std::cout << runs << " socketpair cases passed\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << "FAIL " << error.what() << '\n';
    return 1;
}
