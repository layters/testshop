// A daemon that answers late, as over Tor, must not make values or the result of a put disappear, and one slow
// connection must not hold up another. Uses the real Client; the daemon is a stand-in on a free port.
#include "core/protocol/transport/client.hpp"
#include "core/protocol/transport/put_result.hpp"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <map>
#include <thread>
#include <vector>

using namespace neroshop;
using Bytes = std::vector<uint8_t>;

static int failures = 0;
#define CHECK(ok) do { if(!(ok)) { ++failures; std::printf("FAIL line %d: %s\n", __LINE__, #ok); } } while(0)

struct Daemon {
    int listener = -1;
    uint16_t port = 0;
    std::map<std::string, int> delays; // key -> milliseconds until the answer
    std::atomic<int> puts{0}, gets{0};
    std::vector<std::thread> threads;

    explicit Daemon(std::map<std::string, int> delays) : delays(std::move(delays)) {
        listener = ::socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        socklen_t size = sizeof(address);
        if(::bind(listener, reinterpret_cast<sockaddr *>(&address), size) || ::listen(listener, 5)
            || ::getsockname(listener, reinterpret_cast<sockaddr *>(&address), &size)) throw std::runtime_error("cannot listen");
        port = ntohs(address.sin_port);
        threads.emplace_back([this] {
            for(int fd; (fd = ::accept(listener, nullptr, nullptr)) >= 0;) sessions.emplace_back([this, fd] { serve(fd); });
        });
    }
    ~Daemon() { // the clients have to be gone
        ::shutdown(listener, SHUT_RDWR);
        threads[0].join();
        for(auto& session : sessions) session.join();
        ::close(listener);
    }
    void serve(int fd) {
        Bytes inbox(65536);
        for(ssize_t n; (n = ::recv(fd, inbox.data(), inbox.size(), 0)) > 0;) { // the requests here are small and come one at a time
            DhtMessage in, out;
            if(!in.ParseFromArray(inbox.data(), static_cast<int>(n))) break;
            const auto& query = in.query();
            const std::string key = query.args().at("key");
            ++(query.query() == "put" ? puts : gets);
            const auto delay = delays.find(key);
            if(delay != delays.end()) std::this_thread::sleep_for(std::chrono::milliseconds(delay->second));
            if(key == "hang up") break;
            auto * response = out.mutable_response();
            response->set_tid(query.tid());
            (*response->mutable_response()->mutable_data())["value"] = "value of " + key;
            const std::string bytes = out.SerializeAsString();
            if(::send(fd, bytes.data(), bytes.size(), MSG_NOSIGNAL) < 0) break;
        }
        ::close(fd);
    }
private:
    std::vector<std::thread> sessions;
};

static std::string value(const Bytes& reply) {
    DhtMessage message;
    if(reply.empty() || !message.ParseFromArray(reply.data(), static_cast<int>(reply.size()))) return "";
    const auto& data = message.response().response().data();
    return data.count("value") ? data.at("value") : "";
}

static long ms_since(std::chrono::steady_clock::time_point start) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
}

int main() {
    Bytes reply;
    { // the late value of one key arrives while another is asked for
        Daemon daemon({ { "slow", 900 } });
        Client client;
        CHECK(client.connect(daemon.port, "127.0.0.1"));
        client.get("slow", reply, 300);
        CHECK(reply.empty() && client.take_late_value("slow").empty());
        client.get("fast", reply, 2000);
        CHECK(value(reply) == "value of fast"); // not the one of "slow"
        CHECK(client.take_late_value("fast").empty());
        CHECK(client.take_late_value("slow") == "value of slow");
        CHECK(client.take_late_value("slow").empty()); // once
        CHECK(daemon.gets == 2);
    }
    { // the same again waits for the first answer and does not ask twice
        Daemon daemon({ { "slow", 900 } });
        Client client;
        CHECK(client.connect(daemon.port, "127.0.0.1"));
        int attempts = 0;
        const auto result = put_with_retry([&] { ++attempts; client.put("slow", "text", reply, 400); return put_result(reply); });
        CHECK(result == PutResult::Sent && attempts == 3 && daemon.puts == 1);
        client.put("slow", "text", reply, 2000); // after an answer it is a new request
        CHECK(put_result(reply) == PutResult::Sent && daemon.puts == 2);
        client.put("slow", "text", reply, 300);
        CHECK(put_result(reply) == PutResult::Unknown);
        client.put("slow", "other text", reply, 2000); // not the same
        CHECK(put_result(reply) == PutResult::Sent && daemon.puts == 4);
        CHECK(client.take_late_value("slow").empty()); // only of get()
    }
    { // a slow put on one connection does not hold up a get on another
        Daemon daemon({ { "slow", 1500 } });
        Client writer, reader;
        CHECK(writer.connect(daemon.port, "127.0.0.1") && reader.connect(daemon.port, "127.0.0.1"));
        std::thread put([&] { Bytes answer; writer.put("slow", "text", answer, 3000); CHECK(put_result(answer) == PutResult::Sent); });
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        const auto start = std::chrono::steady_clock::now();
        reader.get("fast", reply, 3000);
        CHECK(value(reply) == "value of fast" && ms_since(start) < 700);
        put.join();
    }
    { // the daemon goes away: noticed at once, and an empty reply is not taken for success
        Daemon daemon({});
        Client client;
        CHECK(client.connect(daemon.port, "127.0.0.1"));
        const auto start = std::chrono::steady_clock::now();
        client.put("hang up", "text", reply, 5000);
        CHECK(put_result(reply) == PutResult::Unknown && !client.is_connected());
        client.put("hang up", "text", reply, 5000);
        CHECK(put_result(reply) == PutResult::Unknown && ms_since(start) < 2000);
        Client again;
        CHECK(again.connect(daemon.port, "127.0.0.1"));
        again.get("fast", reply, 2000);
        CHECK(value(reply) == "value of fast");
    }
    std::printf(failures ? "%d failed\n" : "late_answer: passed\n", failures);
    return failures != 0;
}
