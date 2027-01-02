#pragma once

#include "image_validation.hpp"
#include "../tools/base64.hpp"
#include "../tools/timestamp.hpp"

#include <nlohmann/json.hpp>
#include <openssl/evp.h>
#include <algorithm>
#include <charconv>
#include <cctype>
#include <list>
#include <filesystem>
#include <fstream>
#include <functional>
#include <mutex>
#include <optional>

#ifndef _WIN32
#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace neroshop::images {

inline constexpr std::size_t chunk_size = 96 * 1024; // 128 KiB after base64, on Tor streams only

struct Request {
    std::string listing;
    Manifest manifest;
};

// The GUI already has the listing. Carry its expected hashes through local IPC
// so a fetch never has to look up the listing a second time.
inline bool parse_key(std::string_view key, Request& request) {
    constexpr std::string_view prefix = "image:";
    request = {};
    if (key.substr(0, prefix.size()) != prefix) return false;
    key.remove_prefix(prefix.size());
    if (key.size() <= 65 || key[64] != ':' || !valid_digest(key.substr(0, 64)) ||
        !parse(key.substr(65), request.manifest)) return false;
    request.listing = key.substr(0, 64);
    return true;
}

namespace detail {

// Never use a filename from a request. Match against our own cached publication,
// then restrict the local name to the uploader's basename hash and extension.
inline std::string published_name(const Manifest& m, const std::string& cached) {
    const auto listing = nlohmann::json::parse(cached, nullptr, false);
    if (!listing.contains("metadata") || listing["metadata"] != "listing" ||
        !listing.contains("product") || !listing["product"].contains("images")) return {};
    // The periodic expiry sweep may not have removed this record yet.
    if (listing.contains("expiration_date")) {
        const auto& expiry = listing["expiration_date"];
        if (!expiry.is_string() || timestamp::is_expired(expiry.get_ref<const std::string&>())) return {};
    }
    const auto& images = listing["product"]["images"];
    if (!images.is_array()) return {};
    for (const auto& item : images) {
        if (!item.contains("size") || !item["size"].is_number_unsigned() || item["size"] != m.size ||
            !item.contains("piece_size") || !item["piece_size"].is_number_unsigned() || item["piece_size"] != m.piece_size ||
            !item.contains("pieces") || item["pieces"] != m.pieces ||
            !item.contains("name") || !item["name"].is_string()) continue;
        const auto& name = item["name"].get_ref<const std::string&>();
        if ((name.size() != 68 && name.size() != 69) || !valid_digest(name.substr(0, 64))) continue;
        auto ext = name.substr(64);
        for (auto& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (ext == ".png" || ext == ".jpg" || ext == ".jpeg") return name;
    }
    return {};
}

#ifndef _WIN32
struct PhotoFile {
    const int fd;
    explicit PhotoFile(int fd) : fd(fd) {}
    PhotoFile(const PhotoFile&) = delete;
    ~PhotoFile() { if (fd >= 0) ::close(fd); }
};

inline bool same_file(const struct stat& a, const struct stat& b) {
    if (a.st_dev != b.st_dev || a.st_ino != b.st_ino || a.st_size != b.st_size) return false;
#ifdef __APPLE__
    return a.st_ctimespec.tv_sec == b.st_ctimespec.tv_sec && a.st_ctimespec.tv_nsec == b.st_ctimespec.tv_nsec;
#else
    return a.st_ctim.tv_sec == b.st_ctim.tv_sec && a.st_ctim.tv_nsec == b.st_ctim.tv_nsec;
#endif
}
#endif

inline std::string published(const Request& r, const std::string& cached, const std::filesystem::path& root,
                             std::optional<std::size_t> offset) {
    if (!valid_digest(r.listing) || !valid(r.manifest)) return {};
    const auto name = published_name(r.manifest, cached);
    if (name.empty()) return {};
#ifndef _WIN32
    // Pin each directory while opening its child. No component supplied by a listing
    // can redirect a later open, and a non-regular file cannot block the worker.
    constexpr int flags = O_RDONLY | O_NOFOLLOW | O_CLOEXEC;
    const PhotoFile catalog(::open(root.c_str(), flags | O_DIRECTORY));
    if (catalog.fd < 0) return {};
    const PhotoFile folder(::openat(catalog.fd, r.listing.c_str(), flags | O_DIRECTORY));
    if (folder.fd < 0) return {};
    const PhotoFile file(::openat(folder.fd, name.c_str(), flags | O_NONBLOCK));
    struct stat info{};
    if (file.fd < 0 || ::fstat(file.fd, &info) || !S_ISREG(info.st_mode) || info.st_nlink != 1 ||
        info.st_size != static_cast<off_t>(r.manifest.size)) return {};

    // Recheck the publication and opened file on every request. Only cache verified
    // public snapshots, so the next chunk needs neither a full read nor a rehash.
    struct Snapshot {
        std::string key;
        struct stat info;
        std::string bytes;
    };
    static std::mutex mutex;
    static std::list<Snapshot> snapshots;
    static std::size_t cached_bytes = 0;
    std::string key;
    if (offset && r.manifest.size > chunk_size) {
        key = r.listing + name + encode(r.manifest);
        std::lock_guard lock(mutex);
        for (auto it = snapshots.begin(); it != snapshots.end(); ++it) {
            if (it->key != key || !same_file(it->info, info)) continue;
            snapshots.splice(snapshots.begin(), snapshots, it);
            return it->bytes.substr(*offset, chunk_size);
        }
    }
    std::string bytes(r.manifest.size, '\0');
    for (std::size_t pos = 0; pos < bytes.size();) {
        const auto n = ::read(file.fd, bytes.data() + pos, bytes.size() - pos);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return {};
        pos += n;
    }
    struct stat after{};
    if (::fstat(file.fd, &after) || !same_file(info, after)) return {};
#else
    // A path check alone cannot pin Windows directories against junction changes.
    // Keep local viewing, but do not serve files over the network here.
    if (offset) return {};
    namespace fs = std::filesystem;
    const auto folder = root / r.listing;
    const auto path = folder / name;
    std::error_code error;
    if (!fs::is_directory(fs::symlink_status(root, error)) ||
        !fs::is_directory(fs::symlink_status(folder, error)) ||
        !fs::is_regular_file(fs::symlink_status(path, error))) return {};
    std::ifstream input(path, std::ios::binary);
    std::string bytes(r.manifest.size, '\0');
    if (!input.read(bytes.data(), bytes.size()) || input.peek() != std::ifstream::traits_type::eof()) return {};
#endif
    if (!verify(r.manifest, bytes)) return {};
    if (!offset) return bytes; // Only the local viewer may read an unedited old photo.
    if (without_metadata(bytes) != bytes) return {};
    if (bytes.size() <= chunk_size) return bytes;
    auto chunk = bytes.substr(*offset, chunk_size);
#ifndef _WIN32
    std::lock_guard lock(mutex);
    // Concurrent reads may have verified the same file outside the lock.
    for (auto it = snapshots.begin(); it != snapshots.end(); ++it) {
        if (it->key != key) continue;
        cached_bytes -= it->bytes.size();
        snapshots.erase(it);
        break;
    }
    snapshots.push_front({std::move(key), info, std::move(bytes)});
    cached_bytes += snapshots.front().bytes.size();
    while (cached_bytes > 16 * 1024 * 1024) {
        cached_bytes -= snapshots.back().bytes.size();
        snapshots.pop_back();
    }
#endif
    return chunk;
}

} // namespace detail

inline std::string local(const Request& r, const std::string& cached, const std::filesystem::path& root) {
    const auto bytes = detail::published(r, cached, root, std::nullopt);
    return bytes.empty() ? std::string{} : base64_encode(bytes);
}

inline std::string serve(const Request& r, std::string_view offset, const std::string& cached,
                         const std::filesystem::path& root) {
    if (offset.empty() || (offset.size() > 1 && offset.front() == '0')) return {};
    std::size_t pos = 0;
    const auto end = offset.data() + offset.size();
    const auto parsed = std::from_chars(offset.data(), end, pos);
    if (parsed.ec != std::errc{} || parsed.ptr != end || pos % chunk_size || pos >= r.manifest.size) return {};
    const auto bytes = detail::published(r, cached, root, pos);
    return bytes.empty() ? std::string{} : base64_encode(bytes);
}

// One provider per attempt. A miss, disconnect or malformed reply discards
// all partial data. Only complete, verified images cross back to the GUI.
inline std::string receive(const Request& r, const std::function<std::string(std::size_t)>& get) {
    if (!valid_digest(r.listing) || !valid(r.manifest)) return {};
    std::string bytes;
    bytes.reserve(r.manifest.size);
    std::size_t checked = 0;
    while (bytes.size() < r.manifest.size) {
        const auto n = std::min(chunk_size, r.manifest.size - bytes.size());
        const auto reply = get(bytes.size());
        if (reply.size() != (n + 2) / 3 * 4) return {};
        std::string chunk(reply.size() / 4 * 3, '\0');
        if (EVP_DecodeBlock(reinterpret_cast<unsigned char*>(chunk.data()),
                            reinterpret_cast<const unsigned char*>(reply.data()), reply.size()) !=
            static_cast<int>(chunk.size())) return {};
        chunk.resize(n);
        if (base64_encode(chunk) != reply) return {}; // Includes padding and unused bits
        bytes += chunk;

        // Wire blocks need not align with the listing's pieces. Check each piece
        // in position as soon as it is complete, including a short final piece.
        while (checked < bytes.size()) {
            const auto length = std::min(r.manifest.piece_size, r.manifest.size - checked);
            if (bytes.size() - checked < length) break;
            const auto index = checked / r.manifest.piece_size;
            if (crypto::sha3_256(bytes.substr(checked, length)) != r.manifest.pieces[index]) return {};
            checked += length;
        }
    }
    if (checked != r.manifest.size || inspect(bytes) == Format::Invalid) return {};
    return base64_encode(bytes);
}

} // namespace neroshop::images
