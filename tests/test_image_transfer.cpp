// test_image_transfer.cpp — standalone tests for image_transfer.
// Build: g++ -std=c++17 -Wall -Wextra test_image_transfer.cpp image_transfer.cpp -lcrypto -o test_image_transfer
// Run:   ./test_image_transfer

#include "image_transfer.hpp"

#include <cassert>
#include <cstdio>
#include <random>
#include <vector>

namespace {

using packet = std::vector<std::uint8_t>;

struct channel {
    // Packets queued sender -> receiver and receiver -> sender.
    std::vector<packet> to_receiver;
    std::vector<packet> to_sender;
    // Loss/corruption simulation knobs.
    int drop_every_nth_data = 0;   // 0 = lossless
    int data_seen = 0;
    bool corrupt_one_data = false;
    bool corrupted = false;

    bool send_to_receiver(const std::string&, const std::uint8_t* data, std::size_t len) {
        packet p(data, data + len);
        neroshop::image_packet_type type;
        std::uint64_t tid = 0;
        std::uint32_t ci = 0, cc = 0;
        const std::uint8_t* payload = nullptr;
        std::size_t payload_len = 0;
        if (neroshop::parse_image_packet_header(p.data(), p.size(), type, tid, ci, cc,
                                                payload, payload_len) &&
            type == neroshop::image_packet_type::data) {
            ++data_seen;
            if (drop_every_nth_data > 0 && data_seen % drop_every_nth_data == 0) {
                return true; // lost on the wire
            }
            if (corrupt_one_data && !corrupted && p.size() > 40) {
                p[40] ^= 0xFF;
                corrupted = true;
            }
        }
        to_receiver.push_back(std::move(p));
        return true;
    }

    bool send_to_sender(const std::string&, const std::uint8_t* data, std::size_t len) {
        to_sender.emplace_back(data, data + len);
        return true;
    }
};

std::vector<std::uint8_t> make_image(std::size_t size, std::uint32_t seed) {
    std::mt19937 rng(seed);
    std::vector<std::uint8_t> image(size);
    for (auto& b : image) {
        b = static_cast<std::uint8_t>(rng() & 0xFF);
    }
    return image;
}

// Pumps packets between sender and receiver until the transfer settles.
bool run_transfer(channel& ch, neroshop::image_sender& sender,
                  neroshop::image_receiver& receiver, std::uint64_t transfer_id) {
    for (int round = 0; round < 50; ++round) {
        while (!ch.to_receiver.empty()) {
            packet p = ch.to_receiver.front();
            ch.to_receiver.erase(ch.to_receiver.begin());
            receiver.handle_packet("peer-a", p.data(), p.size());
        }
        receiver.send_nacks();
        while (!ch.to_sender.empty()) {
            packet p = ch.to_sender.front();
            ch.to_sender.erase(ch.to_sender.begin());
            sender.handle_packet("peer-b", p.data(), p.size());
        }
        if (sender.is_complete(transfer_id)) {
            return true;
        }
        if (sender.is_aborted(transfer_id)) {
            return false;
        }
    }
    return false;
}

struct harness {
    channel ch;
    neroshop::image_sender sender;
    neroshop::image_receiver receiver;
    std::vector<std::uint8_t> received_image;
    neroshop::image_metadata received_meta;
    bool completed = false;

    harness()
        : sender([this](const std::string& peer, const std::uint8_t* d, std::size_t n) {
              return ch.send_to_receiver(peer, d, n);
          }),
          receiver(
              [this](const std::string& peer, const std::uint8_t* d, std::size_t n) {
                  return ch.send_to_sender(peer, d, n);
              },
              [this](const std::string&, const neroshop::image_metadata& meta,
                     const std::vector<std::uint8_t>& image) {
                  received_meta = meta;
                  received_image = image;
                  completed = true;
              }) {}
};

} // namespace

int main() {
    // 1. Small image, lossless.
    {
        harness h;
        auto image = make_image(500, 1);
        std::uint64_t id = h.sender.start_transfer("peer-b", image, "image/png", "a.png");
        assert(id != 0);
        assert(run_transfer(h.ch, h.sender, h.receiver, id));
        assert(h.completed && h.received_image == image);
        std::printf("PASS 1: small image lossless\n");
    }

    // 2. Image far above the 65,535-byte UDP limit (the #144 case).
    {
        harness h;
        auto image = make_image(300 * 1024, 2); // 300 KiB
        std::uint64_t id = h.sender.start_transfer("peer-b", image, "image/jpeg", "big.jpg");
        assert(id != 0);
        assert(run_transfer(h.ch, h.sender, h.receiver, id));
        assert(h.completed && h.received_image == image);
        std::printf("PASS 2: 300 KiB image over datagrams\n");
    }

    // 3. Packet loss: every 5th DATA packet is dropped; NACK recovery.
    {
        harness h;
        h.ch.drop_every_nth_data = 5;
        auto image = make_image(64 * 1024, 3);
        std::uint64_t id = h.sender.start_transfer("peer-b", image, "image/png", "lossy.png");
        assert(id != 0);
        assert(run_transfer(h.ch, h.sender, h.receiver, id));
        assert(h.completed && h.received_image == image);
        std::printf("PASS 3: 20%% packet loss recovered via NACK\n");
    }

    // 4. One corrupted DATA packet: CRC rejects it, NACK recovers it.
    {
        harness h;
        h.ch.corrupt_one_data = true;
        auto image = make_image(10 * 1024, 4);
        std::uint64_t id = h.sender.start_transfer("peer-b", image, "image/png", "c.png");
        assert(id != 0);
        assert(run_transfer(h.ch, h.sender, h.receiver, id));
        assert(h.completed && h.received_image == image);
        std::printf("PASS 4: corrupted chunk rejected and retransmitted\n");
    }

    // 5. Out-of-order delivery still reassembles.
    {
        harness h;
        auto image = make_image(20 * 1024, 5);
        std::uint64_t id = h.sender.start_transfer("peer-b", image, "image/webp", "o.webp");
        assert(id != 0);
        // Reverse the queued packets (ANNOUNCE ends up last among DATA,
        // so deliver ANNOUNCE first, then DATA in reverse order).
        auto& q = h.ch.to_receiver;
        packet announce = q.front();
        q.erase(q.begin());
        std::reverse(q.begin(), q.end());
        q.insert(q.begin(), announce);
        assert(run_transfer(h.ch, h.sender, h.receiver, id));
        assert(h.completed && h.received_image == image);
        std::printf("PASS 5: out-of-order chunks reassembled\n");
    }

    // 6. Oversize image is refused by the sender.
    {
        harness h;
        auto image = make_image(neroshop::IMAGE_MAX_SIZE + 1, 6);
        std::uint64_t id = h.sender.start_transfer("peer-b", image, "image/png", "huge.png");
        assert(id == 0);
        std::printf("PASS 6: oversize image refused\n");
    }

    // 7. Stale transfers expire.
    {
        harness h;
        auto image = make_image(8 * 1024, 7);
        std::uint64_t id = h.sender.start_transfer("peer-b", image, "image/png", "s.png");
        assert(id != 0);
        // Deliver only the ANNOUNCE, then jump past the timeout.
        packet announce = h.ch.to_receiver.front();
        h.receiver.handle_packet("peer-a", announce.data(), announce.size());
        assert(h.receiver.active_transfers() == 1);
        auto later = std::chrono::steady_clock::now() +
                     neroshop::IMAGE_TRANSFER_TIMEOUT + std::chrono::seconds(1);
        assert(h.receiver.expire_stale_transfers(later) == 1);
        assert(h.receiver.active_transfers() == 0);
        std::printf("PASS 7: stale transfer expires\n");
    }

    std::printf("ALL TESTS PASSED\n");
    return 0;
}
