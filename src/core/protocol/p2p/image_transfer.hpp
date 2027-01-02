// image_transfer.hpp
//
// Chunked, reliable image delivery over an unreliable datagram transport
// (UDP / I2P SAM datagrams). Fixes issue #144: images larger than a single
// UDP payload (65,535 bytes hard limit, far less in practice over I2P/Tor)
// are split into small chunks, reassembled on the receiving side, verified
// with SHA-256, and missing chunks are recovered with NACK-based
// retransmission instead of resending the whole image.
//
// Design notes:
//   * Transport agnostic: the caller supplies a send callback. Wire it to
//     SamClient::datagram_send() for I2P, or to the Tor stream writer
//     (length-prefix each packet) for Tor.
//   * Every packet fits in one datagram. Default chunk payload is 1024
//     bytes, which stays below I2P SAM datagram fragmentation thresholds
//     and the 65,507-byte UDP payload limit with a wide margin.
//   * Integrity: per-chunk CRC32 catches corruption early; a whole-image
//     SHA-256 in the ANNOUNCE packet is verified before the image is
//     handed to the caller. Corrupt or mismatched images are rejected.
//   * Reliability: receiver tracks a received-chunk bitmap and answers
//     with NACK packets listing missing ranges; sender retransmits only
//     those. Receiver sends ACK_DONE once the image verifies.
//   * Abuse limits: max image size, max concurrent transfers per peer,
//     and transfer expiry are enforced so a peer cannot exhaust memory
//     by announcing huge or endless transfers.
//
// Follows the neroshop coding guidelines: snake_case, 4-space indent,
// no Qt dependency in core, header/cpp pair.

#ifndef NEROSHOP_IMAGE_TRANSFER_HPP
#define NEROSHOP_IMAGE_TRANSFER_HPP

#include <array>
#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace neroshop {

// ---- tunables (mirror these in src/neroshop_config.hpp) -------------------

// Payload bytes per DATA packet. 1024 keeps packets small enough for
// I2P datagrams without router-side fragmentation.
inline constexpr std::size_t IMAGE_CHUNK_PAYLOAD_SIZE = 1024;

// Hard cap on a single image. Listing photos should never approach this.
inline constexpr std::size_t IMAGE_MAX_SIZE = 16 * 1024 * 1024; // 16 MiB

// Max simultaneous inbound transfers kept per peer.
inline constexpr std::size_t IMAGE_MAX_CONCURRENT_TRANSFERS = 4;

// Inbound transfers that make no progress for this long are dropped.
inline constexpr std::chrono::seconds IMAGE_TRANSFER_TIMEOUT{120};

// ---- wire format ------------------------------------------------------------
//
// All integers are big-endian. Common header (24 bytes):
//   u32 magic         'NSIT' (0x4E534954)
//   u8  version       1
//   u8  type          packet_type
//   u16 header_len    bytes of header including this common part
//   u64 transfer_id   random per transfer, chosen by the sender
//   u32 chunk_index   DATA: chunk number; NACK/ACK: unused (0)
//   u32 chunk_count   total chunks in the transfer
// ANNOUNCE payload (after common header):
//   u64 total_size
//   u32 chunk_payload_size
//   u8  sha256[32]    SHA-256 of the complete image
//   u16 mime_len, mime bytes (e.g. "image/png"), then u16 name_len + name
// DATA payload:
//   u32 crc32         CRC32 (IEEE) of the chunk bytes that follow
//   u8  bytes[]
// NACK payload:
//   u16 range_count, then range_count * (u32 first_missing, u32 last_missing)
// ACK_DONE / ABORT payload: empty (ABORT carries u8 reason).

enum class image_packet_type : std::uint8_t {
    announce = 1,
    data = 2,
    nack = 3,
    ack_done = 4,
    abort = 5
};

inline constexpr std::uint32_t IMAGE_PACKET_MAGIC = 0x4E534954; // "NSIT"
inline constexpr std::uint8_t IMAGE_PACKET_VERSION = 1;
inline constexpr std::size_t IMAGE_PACKET_HEADER_SIZE = 24;

struct image_metadata {
    std::uint64_t total_size = 0;
    std::uint32_t chunk_payload_size = 0;
    std::uint32_t chunk_count = 0;
    std::array<std::uint8_t, 32> sha256{};
    std::string mime_type;
    std::string file_name;
};

// Returns false if the packet is malformed. On success fills `type`,
// `transfer_id`, `chunk_index`, `chunk_count` and points `payload` /
// `payload_len` at the bytes after the common header.
bool parse_image_packet_header(const std::uint8_t* packet, std::size_t packet_len,
                               image_packet_type& type, std::uint64_t& transfer_id,
                               std::uint32_t& chunk_index, std::uint32_t& chunk_count,
                               const std::uint8_t*& payload, std::size_t& payload_len);

std::uint32_t image_crc32(const std::uint8_t* data, std::size_t len);
std::array<std::uint8_t, 32> image_sha256(const std::uint8_t* data, std::size_t len);

// ---- sender -----------------------------------------------------------------

class image_sender {
public:
    // Sends one raw packet to `peer`. Return false on transport failure.
    using send_fn = std::function<bool(const std::string& peer,
                                       const std::uint8_t* packet, std::size_t len)>;

    explicit image_sender(send_fn send);

    // Starts a transfer of `image` to `peer`. Sends ANNOUNCE followed by
    // every DATA chunk. Returns the transfer_id, or 0 on error (image too
    // large / empty / transport failure).
    std::uint64_t start_transfer(const std::string& peer,
                                 const std::vector<std::uint8_t>& image,
                                 const std::string& mime_type,
                                 const std::string& file_name);

    // Feed inbound packets for this sender's transfers (NACK / ACK_DONE /
    // ABORT). Returns true if the packet belonged to a known transfer.
    bool handle_packet(const std::string& peer, const std::uint8_t* packet,
                       std::size_t packet_len);

    bool is_complete(std::uint64_t transfer_id) const;
    bool is_aborted(std::uint64_t transfer_id) const;
    std::size_t active_transfers() const;

private:
    struct transfer_state {
        std::string peer;
        std::vector<std::uint8_t> image;
        std::uint32_t chunk_count = 0;
        bool complete = false;
        bool aborted = false;
    };

    bool send_announce(const transfer_state& state, std::uint64_t transfer_id,
                       const image_metadata& meta);
    bool send_chunk(const transfer_state& state, std::uint64_t transfer_id,
                    std::uint32_t chunk_index);

    send_fn send_;
    std::map<std::uint64_t, transfer_state> transfers_;
    std::uint64_t next_transfer_id_ = 1;
};

// ---- receiver ---------------------------------------------------------------

class image_receiver {
public:
    using send_fn = image_sender::send_fn;
    // Called once per completed, SHA-256-verified image.
    using complete_fn = std::function<void(const std::string& peer,
                                           const image_metadata& meta,
                                           const std::vector<std::uint8_t>& image)>;

    image_receiver(send_fn send, complete_fn on_complete);

    // Feed one inbound packet from `peer`. Returns true if it was a valid
    // image-transfer packet (whether or not it changed state).
    bool handle_packet(const std::string& peer, const std::uint8_t* packet,
                       std::size_t packet_len);

    // Sends a NACK for every incomplete transfer that has received at
    // least one chunk. Call periodically (e.g. every few seconds) and
    // after a burst of DATA packets. Returns the number of NACKs sent.
    std::size_t send_nacks();

    // Drops transfers idle longer than IMAGE_TRANSFER_TIMEOUT.
    // Returns the number of transfers dropped.
    std::size_t expire_stale_transfers(
        std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now());

    std::size_t active_transfers() const;

private:
    struct inbound_transfer {
        std::string peer;
        image_metadata meta;
        std::vector<std::uint8_t> buffer;   // reassembled image bytes
        std::vector<bool> received;         // per-chunk bitmap
        std::uint32_t received_count = 0;
        bool announced = false;
        std::chrono::steady_clock::time_point last_progress;
    };

    bool send_nack(inbound_transfer& transfer, std::uint64_t transfer_id);
    bool send_ack_done(const inbound_transfer& transfer, std::uint64_t transfer_id);
    bool send_abort(const std::string& peer, std::uint64_t transfer_id,
                    std::uint32_t chunk_count, std::uint8_t reason);
    bool try_finish(std::uint64_t transfer_id, inbound_transfer& transfer);

    send_fn send_;
    complete_fn on_complete_;
    std::map<std::uint64_t, inbound_transfer> transfers_;
};

} // namespace neroshop

#endif // NEROSHOP_IMAGE_TRANSFER_HPP
