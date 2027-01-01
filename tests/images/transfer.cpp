#include "core/market/image_transfer.hpp"
#include "core/crypto/sha3.hpp"
#include "core/tools/base64.hpp"
#include <nlohmann/json.hpp>

#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

using namespace neroshop::images;
using nlohmann::json;
namespace fs = std::filesystem;

#define CHECK(expr) do { if (!(expr)) throw std::runtime_error(#expr); } while (false)

int main(int argc, char** argv) try {
    CHECK(argc == 2); // A fresh directory under the test runner's working tree
    const fs::path root = argv[1];
    CHECK(fs::create_directory(root));
    const std::string listing(64, 'a');
    // Old listings used the original file's stem, not its contents, to name the photo.
    const std::string name = neroshop::crypto::sha3_256("IMG_0427") + ".PNG";
    const std::string encoded = "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAAAAAA6fptV"
                                "AAAACklEQVR4nGNoAAAAggCBd81ytgAAAABJRU5ErkJggg==";
    const auto bytes = neroshop::base64_decode(encoded);
    const auto digest = neroshop::crypto::sha3_256(bytes);
    const std::string suffix = ":67:16384:" + digest;
    const std::string key = "image:" + listing + suffix;
    Request req;
    for (const auto& bad : {std::string(), listing + suffix, "images:" + listing + suffix,
                            "image:" + listing.substr(1) + suffix, "image:" + listing + "/" + suffix,
                            "image:" + listing.substr(3) + "../" + suffix, key + ":", key + "\n"}) {
        CHECK(!parse_key(bad, req));
    }
    CHECK(parse_key(key, req));
    CHECK(req.listing == listing && req.manifest.size == 67 && req.manifest.pieces.front() == digest);

    const json image = {{"name", name}, {"size", 67}, {"piece_size", 16384}, {"pieces", {digest}}};
    auto record = [](const json& item) {
        return json{{"metadata", "listing"}, {"product", {{"images", json::array({item})}}}}.dump();
    };
    const auto cached = record(image);
    const auto folder = root / listing;
    const auto file = folder / name;
    CHECK(fs::create_directory(folder));
    CHECK(local(req, cached, root).empty());
    auto write = [&](const std::string& data) {
        CHECK(std::ofstream(file, std::ios::binary).write(data.data(), data.size()));
    };
    write(bytes);
    CHECK(local(req, cached, root) == encoded);
    CHECK(serve(req, "0", cached, root) == encoded);
    CHECK(serve(req, "0", "", root).empty()); // Listing withdrawn, file still on disk.
    CHECK(serve({std::string(64, 'c'), req.manifest}, "0", cached, root).empty());
    {
        using namespace std::string_literals;
        // A valid PNG with location and time chunks, including their CRCs. Its published
        // pieces describe the original bytes, so stripping them on the fly would be wrong.
        const auto tagged = std::string(bytes).insert(bytes.size() - 12,
            "\0\0\0\x1c" "tEXtLocation\0GPS 37.786,-122.401\x05\xc7\xc4\x08"
            "\0\0\0\x07" "tIME\x07\xe8\x09\x17\x0d\x2d\x12\x2d\x56\x86\xec"s);
        CHECK(without_metadata(tagged) == bytes);
        // Empty IDAT chunks are legal. Put the metadata in the second block so even
        // requests for the first block must consult the complete image.
        std::string padding;
        while (padding.size() < chunk_size) padding += "\0\0\0\0IDAT\x35\xaf\x06\x1e"s;
        auto check = [&](const std::string& data, bool shareable) {
            const std::size_t piece = 32768;
            Request old{listing, {data.size(), piece, {}}};
            for (std::size_t i = 0; i < data.size(); i += piece)
                old.manifest.pieces.push_back(neroshop::crypto::sha3_256(data.substr(i, piece)));
            const auto entry = record({{"name", name}, {"size", data.size()}, {"piece_size", piece},
                                       {"pieces", old.manifest.pieces}});
            CHECK(verify(old.manifest, data));
            write(data);
            CHECK(local(old, entry, root) == neroshop::base64_encode(data));
            for (std::size_t i = 0; i < data.size(); i += chunk_size) {
                const auto reply = serve(old, std::to_string(i), entry, root);
                CHECK(reply == (shareable ? neroshop::base64_encode(data.substr(i, chunk_size)) : ""));
            }
            if (shareable) {
                CHECK(serve(old, "0", "", root).empty());
                auto changed = data;
                changed.back() ^= 1;
                const auto replacement = folder / "replacement";
                CHECK(std::ofstream(replacement, std::ios::binary).write(changed.data(), changed.size()));
                fs::rename(replacement, file);
                CHECK(serve(old, "0", entry, root).empty());
            }
            CHECK(serve(req, "0", cached, root).empty());
        };
        check(std::string(bytes).insert(33, padding), true);
        check(std::string(tagged).insert(33, padding), false);
        const auto dpi = std::string(bytes).insert(33,
            "\0\0\0\x09" "pHYs\0\0\x0e\xc4\0\0\x0e\xc4\x01\x95\x2b\x0e\x1b"s);
        CHECK(without_metadata(dpi) == bytes);
        check(dpi, false);
        write(bytes);
        CHECK(serve(req, "0", cached, root) == encoded);
    }
    for (const auto* offset : {"", "00", "-1", "+0", "1", "98304", "0 ", "0x0", "18446744073709551616"}) {
        CHECK(serve(req, offset, cached, root).empty());
    }
    for (const auto& invalid : {std::string(), std::string("["), std::string("null"), record(nullptr),
                                record(json::array()), json{{"product", image}}.dump()}) {
        CHECK(local(req, invalid, root).empty());
    }
    auto expired = json::parse(cached);
    expired["expiration_date"] = "2001-01-01T00:00:00Z";
    CHECK(serve(req, "0", expired.dump(), root).empty());
    expired["expiration_date"] = "2099-01-01T00:00:00Z";
    CHECK(serve(req, "0", expired.dump(), root) == encoded);
    auto wrong_type = json::parse(cached);
    wrong_type["metadata"] = "user";
    CHECK(local(req, wrong_type.dump(), root).empty());
    fs::copy_file(file, root / name);
    for (const auto& basename : {std::string(64, 'a') + ".bmp", std::string(64, 'g') + ".png"}) {
        fs::copy_file(file, folder / basename);
        auto wrong_name = image;
        wrong_name["name"] = basename;
        CHECK(local(req, record(wrong_name), root).empty());
    }
    for (const json& patch : std::vector<json>{
            {{"name", "../" + name}}, {{"name", (root / name).string()}}, {{"name", true}},
            {{"name", name + std::string(1, '\0')}}, {{"name", nullptr}},
            {{"size", 66}}, {{"size", 67.0}}, {{"piece_size", 16384.0}}, {{"piece_size", 32768}},
            {{"pieces", {listing}}}, {{"pieces", nullptr}}, {{"pieces", {true}}}}) {
        auto invalid = image;
        invalid.merge_patch(patch);
        CHECK(local(req, record(invalid), root).empty());
        CHECK(serve(req, "0", record(invalid), root).empty());
    }

    // Each check is independent of the buyer's own hash verification.
    write(bytes + "x");
    CHECK(local(req, cached, root).empty());
    write(bytes.substr(0, bytes.size() - 1));
    CHECK(local(req, cached, root).empty());
    auto corrupted = bytes;
    corrupted[42] ^= 1;
    write(corrupted);
    CHECK(serve(req, "0", cached, root).empty());
    write(bytes);
    CHECK(serve(req, "0", cached, root) == encoded);
#ifndef _WIN32
    const auto alias = root / "linked-catalog";
    fs::create_directory_symlink(fs::absolute(root), alias);
    CHECK(serve(req, "0", cached, alias).empty());
    fs::remove(alias);
#endif
    fs::remove(file);
    CHECK(serve(req, "0", cached, root).empty());
#ifndef _WIN32
    fs::create_hard_link(root / name, file);
    CHECK(serve(req, "0", cached, root).empty());
    fs::remove(file);
    fs::create_symlink(fs::absolute(root / name), file);
    CHECK(local(req, cached, root).empty());
    CHECK(serve(req, "0", cached, root).empty());
    fs::remove(file);
    fs::remove_all(folder);
    fs::create_directory_symlink(fs::absolute(root), folder);
    CHECK(local(req, cached, root).empty());
    CHECK(serve(req, "0", cached, root).empty());
#endif

    const auto fetch = [&](const std::string& reply) {
        return receive(req, [&](std::size_t offset) {
            CHECK(offset == 0);
            return reply;
        });
    };
    CHECK(fetch(encoded) == encoded);
    CHECK(fetch(neroshop::base64_encode(corrupted)).empty());
    CHECK(fetch("").empty());
    CHECK(fetch(encoded + "AAAA").empty());
    CHECK(fetch(std::string(encoded.size(), '?')).empty());
    CHECK(fetch(encoded.substr(0, encoded.size() - 3) + "h==").empty()); // Noncanonical pad bits
    CHECK(fetch(neroshop::base64_encode(bytes + "x")).empty());
    CHECK(fetch(neroshop::base64_encode(bytes.substr(0, 66))).empty());
    fs::remove_all(root);
    std::cout << "Image transfer boundaries passed\n";
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
