#pragma once

#include "../../neroshop_config.hpp"
#include "../crypto/sha3.hpp"

#include <algorithm>
#include <charconv>
#include <string_view>
#include <utility>
#include <vector>

namespace neroshop::images {

// Already present in listing.product.images. Never use the advertised filename as a path.
struct Manifest {
    std::size_t size = 0;
    std::size_t piece_size = 0;
    std::vector<std::string> pieces;
};

inline bool valid_digest(std::string_view digest) {
    return digest.size() == 64 && digest.find_first_not_of("0123456789abcdef") == digest.npos;
}

inline bool valid(const Manifest& m) {
    return m.size > 0 && m.size <= NEROSHOP_MAX_IMAGE_SIZE &&
           m.piece_size >= 16384 && m.piece_size <= 1048576 &&
           m.pieces.size() == 1 + (m.size - 1) / m.piece_size &&
           std::all_of(m.pieces.begin(), m.pieces.end(), valid_digest);
}

inline std::string encode(const Manifest& m) {
    if (!valid(m)) return {};
    auto key = std::to_string(m.size) + ":" + std::to_string(m.piece_size);
    for (const auto& digest : m.pieces) key += ":" + digest;
    return key;
}

// A single canonical key for a given manifest, with at most 128 pieces.
inline bool parse(std::string_view key, Manifest& out) {
    out = {};
    if (key.size() > 7 + 1 + 7 + 128 * 65) return false;
    const auto number = [&](std::size_t& value) {
        auto end = key.find(':');
        if (end == key.npos || !end || key.front() == '0') return false;
        const auto r = std::from_chars(key.data(), key.data() + end, value);
        if (r.ec != std::errc{} || r.ptr != key.data() + end) return false;
        key.remove_prefix(end + 1);
        return true;
    };
    Manifest m;
    if (!number(m.size) || !number(m.piece_size)) return false;
    while (key.size() > 64) {
        if (key[64] != ':') return false;
        m.pieces.emplace_back(key.substr(0, 64));
        key.remove_prefix(65);
    }
    m.pieces.emplace_back(key);
    if (!valid(m)) return false;
    out = std::move(m);
    return true;
}

inline bool valid_dimensions(int width, int height) {
    return width > 0 && height > 0 &&
        ((width <= 1600 && height <= 1600) ||
         (width <= 1920 && height <= 1280) ||
         (width <= 1280 && height <= 1920));
}

enum class Format { Invalid, Png, Jpeg };

// Preflight only. The GUI must still decode with the indicated codec and check success.
inline Format inspect(std::string_view bytes) {
    using namespace std::string_view_literals;
    if (bytes.size() > NEROSHOP_MAX_IMAGE_SIZE) return Format::Invalid;
    const auto* p = reinterpret_cast<const unsigned char*>(bytes.data());
    const auto u16 = [&](std::size_t i) { return (p[i] << 8) | p[i + 1]; };

    if (bytes.size() >= 57 && bytes.substr(0, 16) == "\x89PNG\r\n\x1a\n\0\0\0\rIHDR"sv) {
        if (u16(16) || u16(20) || !valid_dimensions(u16(18), u16(22))) return Format::Invalid;
        bool data = false;
        for (std::size_t i = 33; i + 12 <= bytes.size();) {
            const auto length = (std::size_t(u16(i)) << 16) | u16(i + 2);
            if (length > bytes.size() - i - 12) return Format::Invalid;
            auto type = bytes.substr(i + 4, 4);
            if (type == "IHDR") return Format::Invalid;
            if (type == "IDAT" && length) data = true;
            if (type == "IEND")
                return data && !length && i + 12 == bytes.size() ? Format::Png : Format::Invalid;
            i += length + 12;
        }
        return Format::Invalid;
    }

    // Skip length-delimited JPEG segments, including EXIF, up to the first scan.
    if (bytes.size() < 4 || u16(0) != 0xffd8 || u16(bytes.size() - 2) != 0xffd9)
        return Format::Invalid;
    bool frame = false;
    for (std::size_t i = 2; i + 4 <= bytes.size();) {
        if (p[i++] != 0xff) return Format::Invalid;
        while (i < bytes.size() && p[i] == 0xff) ++i;
        if (i + 3 > bytes.size()) return Format::Invalid;
        const auto marker = p[i++];
        const auto length = std::size_t(u16(i));
        if (length < 2 || length > bytes.size() - i) return Format::Invalid;
        if (marker >= 0xc0 && marker <= 0xc2) {
            if (frame || length < 11 || length != 8u + 3u * p[i + 7] ||
                !valid_dimensions(u16(i + 5), u16(i + 3))) return Format::Invalid;
            frame = true;
        } else if (marker == 0xda) {
            return frame && length >= 8 && length == 6u + 2u * p[i + 2] &&
                   i + length + 2 < bytes.size() ? Format::Jpeg : Format::Invalid;
        } else if (marker != 0xc4 && marker != 0xdb && marker != 0xdd &&
                   marker != 0xfe && !(marker >= 0xe0 && marker <= 0xef)) {
            return Format::Invalid;
        }
        i += length;
    }
    return Format::Invalid;
}

// Phones write the place and time of a photo into the file. Returns the same picture without
// that, and without anything behind its end. Empty if the file cannot be followed to its end.
inline std::string without_metadata(std::string_view bytes) {
    using namespace std::string_view_literals;
    const auto at = [&](std::size_t i) { return static_cast<unsigned char>(bytes[i]); };
    const auto u16 = [&](std::size_t i) { return std::size_t(at(i)) << 8 | at(i + 1); };
    std::string out;

    if (bytes.substr(0, 8) == "\x89PNG\r\n\x1a\n"sv) {
        out = bytes.substr(0, 8);
        for (std::size_t i = 8; i + 12 <= bytes.size();) {
            const auto length = u16(i) << 16 | u16(i + 2);
            if (length > bytes.size() - i - 12) return {};
            const auto type = bytes.substr(i + 4, 4);
            // An upper case first letter marks the parts that are needed to decode it
            if ((type[0] >= 'A' && type[0] <= 'Z') || type == "tRNS" || type == "gAMA" ||
                type == "cHRM" || type == "sRGB" || type == "iCCP" || type == "sBIT")
                out += bytes.substr(i, length + 12);
            if (type == "IEND") return out;
            i += length + 12;
        }
        return {};
    }

    if (bytes.substr(0, 2) != "\xff\xd8"sv) return {};
    out = bytes.substr(0, 2);
    for (std::size_t i = 2; i + 2 <= bytes.size();) {
        if (at(i) != 0xff) return {};
        while (i + 2 < bytes.size() && at(i + 1) == 0xff) ++i;
        const auto marker = at(i + 1);
        if (marker == 0xd9) return out += "\xff\xd9"sv;
        if (i + 4 > bytes.size()) return {};
        const auto length = u16(i + 2);
        if (length < 2 || length > bytes.size() - i - 2) return {};
        const auto segment = bytes.substr(i, length + 2);
        // Keep the JFIF header, the colour profile and the Adobe colour transform
        const bool app = marker >= 0xe0 && marker <= 0xef;
        if (marker != 0xfe && (!app || segment.substr(4, 5) == "JFIF\0"sv ||
            segment.substr(4, 12) == "ICC_PROFILE\0"sv || segment.substr(4, 5) == "Adobe"sv))
            out += segment;
        i += length + 2;
        if (marker != 0xda) continue;
        const auto scan = i; // up to the next marker, except for escaped bytes and restarts
        while (i + 2 <= bytes.size() &&
               (at(i) != 0xff || !at(i + 1) || (at(i + 1) >= 0xd0 && at(i + 1) <= 0xd7))) ++i;
        out += bytes.substr(scan, i - scan);
    }
    return {};
}

inline bool verify(const Manifest& m, std::string_view bytes) {
    if (!valid(m) || bytes.size() != m.size) return false;
    for (std::size_t i = 0; i < m.pieces.size(); ++i) {
        const auto piece = bytes.substr(i * m.piece_size, m.piece_size);
        if (crypto::sha3_256(std::string(piece)) != m.pieces[i]) return false;
    }
    return inspect(bytes) != Format::Invalid;
}

} // namespace neroshop::images
