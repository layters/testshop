// Manual test against real routers, see tests/SAM_INTEROP.md.
//
//   sam_router_peer                  prints its address and echoes datagrams
//   sam_router_peer ADDRESS [IDLE [MAX]]
//                                    exchanges datagrams with ADDRESS, stays
//                                    idle for IDLE seconds and repeats. MAX is
//                                    the largest payload, 20000 bytes by default
//
// macOS sends at most 9216 bytes per UDP datagram by default. Routers running
// there cannot forward the largest payload, use MAX=9000 for them.
//
// Uses i2p.key in the current directory, so give every peer its own directory.
// SAM ports are constants in sam_client.hpp. To use a router on other ports,
// compile against a copy of the header with those constants changed.
#include "sam_client.hpp"

#include <chrono>
#include <thread>

using neroshop::SamClient;
using Clock = std::chrono::steady_clock;

// Waits for one datagram without busy looping
static bool receive(SamClient& client, neroshop::SamDatagram& datagram, std::chrono::seconds timeout) {
    const auto deadline = Clock::now() + timeout;
    while (Clock::now() < deadline) {
        const auto raw = client.datagram_receive();
        if (!raw.empty()) {
            datagram = SamClient::datagram_parse(raw);
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    return false;
}

// Datagrams may be lost, so every size gets a few attempts
static bool exchange(SamClient& client, const std::string& peer, int round, size_t max_size) {
    bool success = true;
    for (size_t size : {size_t(1), size_t(1000), size_t(8500), size_t(20000)}) {
        if (size > max_size) continue;
        std::vector<uint8_t> payload(size + 2);
        for (size_t i = 0; i < size; ++i) payload[i] = static_cast<uint8_t>(i * 31 + round); // contains \0 and \n
        payload[size] = static_cast<uint8_t>(round);
        bool echoed = false;
        int attempt = 0;
        for (; attempt < 6 && !echoed; ++attempt) {
            payload[size + 1] = static_cast<uint8_t>(attempt);
            try {
                client.datagram_send(peer, payload);
                neroshop::SamDatagram reply;
                while (!echoed && receive(client, reply, std::chrono::seconds(10))) {
                    echoed = reply.payload == payload && SamClient::to_i2p_address(reply.destination) == peer;
                }
            } catch (const std::exception& e) {
                std::cerr << "RESULT error: " << e.what() << std::endl;
                std::this_thread::sleep_for(std::chrono::seconds(3));
            }
        }
        std::cerr << "RESULT round " << round << ", " << payload.size() << " bytes: "
                  << (echoed ? "echoed" : "LOST") << " after " << attempt << " attempt(s)" << std::endl;
        success = success && echoed;
    }
    return success;
}

int main(int argc, char** argv) {
    SamClient client(neroshop::SamSessionStyle::Datagram);
    client.hello(client.get_session_socket());
    client.session_prepare();
    client.session_create();
    // macOS: allow this process to send the largest payload
    const int send_buffer = 1 << 16;
    ::setsockopt(client.get_client_socket(), SOL_SOCKET, SO_SNDBUF, &send_buffer, sizeof(send_buffer));
    std::cerr << "RESULT ready " << client.get_i2p_address() << " SAM " << client.get_sam_version() << std::endl;

    if (argc < 2) {
        while (true) {
            neroshop::SamDatagram datagram;
            try {
                if (!receive(client, datagram, std::chrono::seconds(3600))) continue;
                client.datagram_send(datagram.destination, datagram.payload);
                std::cerr << "RESULT echo " << datagram.payload.size() << " bytes to "
                          << SamClient::to_i2p_address(datagram.destination) << std::endl;
            } catch (const std::exception& e) {
                std::cerr << "RESULT error: " << e.what() << std::endl;
            }
        }
    }

    const size_t max_size = argc > 3 ? std::stoul(argv[3]) : 20000;
    const bool first = exchange(client, argv[1], 1, max_size);
    if (argc < 3) return first ? 0 : 1;
    std::this_thread::sleep_for(std::chrono::seconds(std::stoi(argv[2])));
    return exchange(client, argv[1], 2, max_size) && first ? 0 : 1;
}
