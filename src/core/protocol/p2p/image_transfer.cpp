// image_transfer.cpp — see image_transfer.hpp for the protocol description.

#include "image_transfer.hpp"

#include <algorithm>
#include <cstring>
#include <random>

#include <openssl/sha.h>

namespace neroshop {
namespace {

// ---- big-endian helpers ------------------------------------------------------

void put_u16(std::vector<std::uint8_t>& out, std::uint16_t v) {
    out.push_back(static_cast<std::uint8_t>(v >> 8));
    out.push_back(static_cast<std::uint8_t>(v));
}

void put_u32(std::vector<std::uint8_t>& out, std::uint32_t v) {
    out.push_back(static_cast<std::uint8_t>(v >> 24));
    out.push_back(static_cast<std::uint8_t>(v >> 16));
    out.push_back(static_cast<std::uint8_t>(v >> 8));
    out.push_back(static_cast<std::uint8_t>(v));
}

void put_u64(std::vector<std::uint8_t>& out, std::uint64_t v) {
    for (int shift = 56; shift >= 0; shift -= 8) {
        out.push_back(static_cast<std::uint8_t>(v >> shift));
    }
}

bool get_u16(const std::uint8_t*& p, const std::uint8_t* end, std::uint16_t& v) {
    if (end - p < 2) return false;
    v = static_cast<std::uint16_t>((p[0] << 8) | p[1]);
    p += 2;
    return true;
}

bool get_u32(const std::uint8_t*& p, const std::uint8_t* end, std::uint32_t& v) {
    if (end - p < 4) return false;
    v = (static_cast<std::uint32_t>(p[0]) << 24) | (static_cast<std::uint32_t>(p[1]) << 16) |
        (static_cast<std::uint32_t>(p[2]) << 8) | static_cast<std::uint32_t>(p[3]);
    p += 4;
    return true;
}

bool get_u64(const std::uint8_t*& p, const std::uint8_t* end, std::uint64_t& v) {
    if (end - p < 8) return false;
    v = 0;
    for (int i = 0; i < 8; ++i) {
        v = (v << 8) | p[i];
    }
    p += 8;
    return true;
}

std::vector<std::uint8_t> build_header(image_packet_type type, std::uint64_t transfer_id,
                                       std::uint32_t chunk_index, std::uint32_t chunk_count) {
    std::vector<std::uint8_t> packet;
    packet.reserve(IMAGE_PACKET_HEADER_SIZE + IMAGE_CHUNK_PAYLOAD_SIZE + 4);
    put_u32(packet, IMAGE_PACKET_MAGIC);
    packet.push_back(IMAGE_PACKET_VERSION);
    packet.push_back(static_cast<std::uint8_t>(type));
    put_u16(packet, static_cast<std::uint16_t>(IMAGE_PACKET_HEADER_SIZE));
    put_u64(packet, transfer_id);
    put_u32(packet, chunk_index);
    put_u32(packet, chunk_count);
    return packet;
}

std::uint64_t random_transfer_id() {
    static std::mt19937_64 rng{std::random_device{}()};
    std::uint64_t id = 0;
    while (id == 0) {
        id = rng();
    }
    return id;
}

constexpr std::uint8_t ABORT_TOO_LARGE = 1;
constexpr std::uint8_t ABORT_TOO_MANY_TRANSFERS = 2;
constexpr std::uint8_t ABORT_BAD_METADATA = 3;
constexpr std::uint8_t ABORT_HASH_MISMATCH = 4;

} // namespace

// ---- shared helpers -----------------------------------------------------------

bool parse_image_packet_header(const std::uint8_t* packet, std::size_t packet_len,
                               image_packet_type& type, std::uint64_t& transfer_id,
                               std::uint32_t& chunk_index, std::uint32_t& chunk_count,
                               const std::uint8_t*& payload, std::size_t& payload_len) {
    if (packet == nullptr || packet_len < IMAGE_PACKET_HEADER_SIZE) {
        return false;
    }
    const std::uint8_t* p = packet;
    const std::uint8_t* end = packet + packet_len;
    std::uint32_t magic = 0;
    std::uint16_t header_len = 0;
    if (!get_u32(p, end, magic) || magic != IMAGE_PACKET_MAGIC) {
        return false;
    }
    if (p[0] != IMAGE_PACKET_VERSION) {
        return false;
    }
    type = static_cast<image_packet_type>(p[1]);
    p += 2;
    if (!get_u16(p, end, header_len) || header_len < IMAGE_PACKET_HEADER_SIZE ||
        header_len > packet_len) {
        return false;
    }
    if (!get_u64(p, end, transfer_id) || !get_u32(p, end, chunk_index) ||
        !get_u32(p, end, chunk_count)) {
        return false;
    }
    payload = packet + header_len;
    payload_len = packet_len - header_len;
    return true;
}

std::uint32_t image_crc32(const std::uint8_t* data, std::size_t len) {
    static std::uint32_t table[256];
    static bool table_ready = false;
    if (!table_ready) {
        for (std::uint32_t i = 0; i < 256; ++i) {
            std::uint32_t c = i;
            for (int k = 0; k < 8; ++k) {
                c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            }
            table[i] = c;
        }
        table_ready = true;
    }
    std::uint32_t crc = 0xFFFFFFFFu;
    for (std::size_t i = 0; i < len; ++i) {
        crc = table[(crc ^ data[i]) & 0xFF] ^ (crc >> 8);
    }
    return crc ^ 0xFFFFFFFFu;
}

std::array<std::uint8_t, 32> image_sha256(const std::uint8_t* data, std::size_t len) {
    std::array<std::uint8_t, 32> digest{};
    SHA256(data, len, digest.data());
    return digest;
}

// ---- sender -------------------------------------------------------------------

image_sender::image_sender(send_fn send) : send_(std::move(send)) {}

bool image_sender::send_announce(const transfer_state& state, std::uint64_t transfer_id,
                                 const image_metadata& meta) {
    std::vector<std::uint8_t> packet =
        build_header(image_packet_type::announce, transfer_id, 0, meta.chunk_count);
    put_u64(packet, meta.total_size);
    put_u32(packet, meta.chunk_payload_size);
    packet.insert(packet.end(), meta.sha256.begin(), meta.sha256.end());
    put_u16(packet, static_cast<std::uint16_t>(meta.mime_type.size()));
    packet.insert(packet.end(), meta.mime_type.begin(), meta.mime_type.end());
    put_u16(packet, static_cast<std::uint16_t>(meta.file_name.size()));
    packet.insert(packet.end(), meta.file_name.begin(), meta.file_name.end());
    return send_(state.peer, packet.data(), packet.size());
}

bool image_sender::send_chunk(const transfer_state& state, std::uint64_t transfer_id,
                              std::uint32_t chunk_index) {
    const std::size_t offset = static_cast<std::size_t>(chunk_index) * IMAGE_CHUNK_PAYLOAD_SIZE;
    if (offset >= state.image.size()) {
        return false;
    }
    const std::size_t chunk_len =
        std::min(IMAGE_CHUNK_PAYLOAD_SIZE, state.image.size() - offset);
    std::vector<std::uint8_t> packet =
        build_header(image_packet_type::data, transfer_id, chunk_index, state.chunk_count);
    put_u32(packet, image_crc32(state.image.data() + offset, chunk_len));
    packet.insert(packet.end(), state.image.begin() + offset,
                  state.image.begin() + offset + chunk_len);
    return send_(state.peer, packet.data(), packet.size());
}

std::uint64_t image_sender::start_transfer(const std::string& peer,
                                           const std::vector<std::uint8_t>& image,
                                           const std::string& mime_type,
                                           const std::string& file_name) {
    if (image.empty() || image.size() > IMAGE_MAX_SIZE) {
        return 0;
    }
    image_metadata meta;
    meta.total_size = image.size();
    meta.chunk_payload_size = static_cast<std::uint32_t>(IMAGE_CHUNK_PAYLOAD_SIZE);
    meta.chunk_count = static_cast<std::uint32_t>(
        (image.size() + IMAGE_CHUNK_PAYLOAD_SIZE - 1) / IMAGE_CHUNK_PAYLOAD_SIZE);
    meta.sha256 = image_sha256(image.data(), image.size());
    meta.mime_type = mime_type;
    meta.file_name = file_name;

    transfer_state state;
    state.peer = peer;
    state.image = image;
    state.chunk_count = meta.chunk_count;

    const std::uint64_t transfer_id = random_transfer_id();
    if (!send_announce(state, transfer_id, meta)) {
        return 0;
    }
    for (std::uint32_t i = 0; i < state.chunk_count; ++i) {
        if (!send_chunk(state, transfer_id, i)) {
            return 0;
        }
    }
    transfers_[transfer_id] = std::move(state);
    return transfer_id;
}

bool image_sender::handle_packet(const std::string& peer, const std::uint8_t* packet,
                                 std::size_t packet_len) {
    image_packet_type type;
    std::uint64_t transfer_id = 0;
    std::uint32_t chunk_index = 0;
    std::uint32_t chunk_count = 0;
    const std::uint8_t* payload = nullptr;
    std::size_t payload_len = 0;
    if (!parse_image_packet_header(packet, packet_len, type, transfer_id, chunk_index,
                                   chunk_count, payload, payload_len)) {
        return false;
    }
    auto it = transfers_.find(transfer_id);
    if (it == transfers_.end() || it->second.peer != peer) {
        return false;
    }
    transfer_state& state = it->second;
    switch (type) {
        case image_packet_type::nack: {
            const std::uint8_t* p = payload;
            const std::uint8_t* end = payload + payload_len;
            std::uint16_t range_count = 0;
            if (!get_u16(p, end, range_count)) {
                return true;
            }
            for (std::uint16_t r = 0; r < range_count; ++r) {
                std::uint32_t first = 0;
                std::uint32_t last = 0;
                if (!get_u32(p, end, first) || !get_u32(p, end, last)) {
                    return true;
                }
                if (last >= state.chunk_count) {
                    last = state.chunk_count - 1;
                }
                for (std::uint32_t i = first; i <= last; ++i) {
                    send_chunk(state, transfer_id, i);
                }
            }
            return true;
        }
        case image_packet_type::ack_done:
            state.complete = true;
            return true;
        case image_packet_type::abort:
            state.aborted = true;
            return true;
        default:
            return true;
    }
}

bool image_sender::is_complete(std::uint64_t transfer_id) const {
    auto it = transfers_.find(transfer_id);
    return it != transfers_.end() && it->second.complete;
}

bool image_sender::is_aborted(std::uint64_t transfer_id) const {
    auto it = transfers_.find(transfer_id);
    return it != transfers_.end() && it->second.aborted;
}

std::size_t image_sender::active_transfers() const {
    std::size_t count = 0;
    for (const auto& entry : transfers_) {
        if (!entry.second.complete && !entry.second.aborted) {
            ++count;
        }
    }
    return count;
}

// ---- receiver -----------------------------------------------------------------

image_receiver::image_receiver(send_fn send, complete_fn on_complete)
    : send_(std::move(send)), on_complete_(std::move(on_complete)) {}

bool image_receiver::send_nack(inbound_transfer& transfer, std::uint64_t transfer_id) {
    std::vector<std::uint8_t> packet =
        build_header(image_packet_type::nack, transfer_id, 0, transfer.meta.chunk_count);
    std::vector<std::uint8_t> ranges;
    std::uint16_t range_count = 0;
    std::uint32_t i = 0;
    while (i < transfer.meta.chunk_count) {
        if (transfer.received[i]) {
            ++i;
            continue;
        }
        const std::uint32_t first = i;
        while (i < transfer.meta.chunk_count && !transfer.received[i]) {
            ++i;
        }
        put_u32(ranges, first);
        put_u32(ranges, i - 1);
        ++range_count;
    }
    if (range_count == 0) {
        return true; // nothing missing
    }
    put_u16(packet, range_count);
    packet.insert(packet.end(), ranges.begin(), ranges.end());
    return send_(transfer.peer, packet.data(), packet.size());
}

bool image_receiver::send_ack_done(const inbound_transfer& transfer,
                                   std::uint64_t transfer_id) {
    std::vector<std::uint8_t> packet =
        build_header(image_packet_type::ack_done, transfer_id, 0, transfer.meta.chunk_count);
    return send_(transfer.peer, packet.data(), packet.size());
}

bool image_receiver::send_abort(const std::string& peer, std::uint64_t transfer_id,
                                std::uint32_t chunk_count, std::uint8_t reason) {
    std::vector<std::uint8_t> packet =
        build_header(image_packet_type::abort, transfer_id, 0, chunk_count);
    packet.push_back(reason);
    return send_(peer, packet.data(), packet.size());
}

bool image_receiver::try_finish(std::uint64_t transfer_id, inbound_transfer& transfer) {
    if (transfer.received_count != transfer.meta.chunk_count) {
        return false;
    }
    const auto digest = image_sha256(transfer.buffer.data(), transfer.buffer.size());
    if (digest != transfer.meta.sha256) {
        send_abort(transfer.peer, transfer_id, transfer.meta.chunk_count,
                   ABORT_HASH_MISMATCH);
        transfers_.erase(transfer_id);
        return true;
    }
    send_ack_done(transfer, transfer_id);
    if (on_complete_) {
        on_complete_(transfer.peer, transfer.meta, transfer.buffer);
    }
    transfers_.erase(transfer_id);
    return true;
}

bool image_receiver::handle_packet(const std::string& peer, const std::uint8_t* packet,
                                   std::size_t packet_len) {
    image_packet_type type;
    std::uint64_t transfer_id = 0;
    std::uint32_t chunk_index = 0;
    std::uint32_t chunk_count = 0;
    const std::uint8_t* payload = nullptr;
    std::size_t payload_len = 0;
    if (!parse_image_packet_header(packet, packet_len, type, transfer_id, chunk_index,
                                   chunk_count, payload, payload_len)) {
        return false;
    }

    if (type == image_packet_type::announce) {
        const std::uint8_t* p = payload;
        const std::uint8_t* end = payload + payload_len;
        image_metadata meta;
        meta.chunk_count = chunk_count;
        if (!get_u64(p, end, meta.total_size) ||
            !get_u32(p, end, meta.chunk_payload_size) || end - p < 32) {
            send_abort(peer, transfer_id, chunk_count, ABORT_BAD_METADATA);
            return true;
        }
        std::memcpy(meta.sha256.data(), p, 32);
        p += 32;
        std::uint16_t mime_len = 0;
        std::uint16_t name_len = 0;
        if (!get_u16(p, end, mime_len) || end - p < mime_len) {
            send_abort(peer, transfer_id, chunk_count, ABORT_BAD_METADATA);
            return true;
        }
        meta.mime_type.assign(reinterpret_cast<const char*>(p), mime_len);
        p += mime_len;
        if (!get_u16(p, end, name_len) || end - p < name_len) {
            send_abort(peer, transfer_id, chunk_count, ABORT_BAD_METADATA);
            return true;
        }
        meta.file_name.assign(reinterpret_cast<const char*>(p), name_len);

        if (meta.total_size == 0 || meta.total_size > IMAGE_MAX_SIZE ||
            meta.chunk_payload_size == 0 ||
            meta.chunk_payload_size > 65507 - IMAGE_PACKET_HEADER_SIZE - 4) {
            send_abort(peer, transfer_id, chunk_count, ABORT_TOO_LARGE);
            return true;
        }
        const std::uint32_t expected_chunks = static_cast<std::uint32_t>(
            (meta.total_size + meta.chunk_payload_size - 1) / meta.chunk_payload_size);
        if (expected_chunks != meta.chunk_count) {
            send_abort(peer, transfer_id, chunk_count, ABORT_BAD_METADATA);
            return true;
        }
        std::size_t peer_transfers = 0;
        for (const auto& entry : transfers_) {
            if (entry.second.peer == peer) {
                ++peer_transfers;
            }
        }
        if (peer_transfers >= IMAGE_MAX_CONCURRENT_TRANSFERS &&
            transfers_.find(transfer_id) == transfers_.end()) {
            send_abort(peer, transfer_id, chunk_count, ABORT_TOO_MANY_TRANSFERS);
            return true;
        }

        inbound_transfer transfer;
        transfer.peer = peer;
        transfer.meta = meta;
        transfer.buffer.resize(static_cast<std::size_t>(meta.total_size));
        transfer.received.assign(meta.chunk_count, false);
        transfer.announced = true;
        transfer.last_progress = std::chrono::steady_clock::now();
        transfers_[transfer_id] = std::move(transfer);
        return true;
    }

    if (type == image_packet_type::data) {
        auto it = transfers_.find(transfer_id);
        if (it == transfers_.end() || it->second.peer != peer || !it->second.announced) {
            return true; // DATA before ANNOUNCE: drop, sender will NACK-recover
        }
        inbound_transfer& transfer = it->second;
        if (chunk_index >= transfer.meta.chunk_count || payload_len < 4) {
            return true;
        }
        const std::uint8_t* p = payload;
        const std::uint8_t* end = payload + payload_len;
        std::uint32_t expected_crc = 0;
        if (!get_u32(p, end, expected_crc)) {
            return true;
        }
        const std::size_t chunk_len = static_cast<std::size_t>(end - p);
        const std::size_t offset =
            static_cast<std::size_t>(chunk_index) * transfer.meta.chunk_payload_size;
        const std::size_t expected_len = std::min<std::size_t>(
            transfer.meta.chunk_payload_size,
            static_cast<std::size_t>(transfer.meta.total_size) - offset);
        if (chunk_len != expected_len) {
            return true;
        }
        if (image_crc32(p, chunk_len) != expected_crc) {
            return true; // corrupt chunk: leave unmarked, NACK will recover it
        }
        if (!transfer.received[chunk_index]) {
            std::memcpy(transfer.buffer.data() + offset, p, chunk_len);
            transfer.received[chunk_index] = true;
            ++transfer.received_count;
            transfer.last_progress = std::chrono::steady_clock::now();
        }
        try_finish(transfer_id, transfer);
        return true;
    }

    return true; // NACK/ACK/ABORT are sender-side packets; ignore here
}

std::size_t image_receiver::send_nacks() {
    std::size_t sent = 0;
    for (auto& entry : transfers_) {
        if (entry.second.announced && entry.second.received_count > 0 &&
            entry.second.received_count < entry.second.meta.chunk_count) {
            if (send_nack(entry.second, entry.first)) {
                ++sent;
            }
        }
    }
    return sent;
}

std::size_t image_receiver::expire_stale_transfers(
    std::chrono::steady_clock::time_point now) {
    std::size_t dropped = 0;
    for (auto it = transfers_.begin(); it != transfers_.end();) {
        if (now - it->second.last_progress > IMAGE_TRANSFER_TIMEOUT) {
            it = transfers_.erase(it);
            ++dropped;
        } else {
            ++it;
        }
    }
    return dropped;
}

std::size_t image_receiver::active_transfers() const {
    return transfers_.size();
}

} // namespace neroshop
