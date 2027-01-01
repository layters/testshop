#include "core/market/image_transfer.hpp"

#include <iostream>
#include <stdexcept>
#include <zlib.h>

namespace {
using namespace neroshop;
using namespace neroshop::images;
using std::string;

#define CHECK(expr) do { if (!(expr)) throw std::runtime_error(#expr); } while (false)

string word(uint32_t value) {
    return {char(value >> 24), char(value >> 16), char(value >> 8), char(value)};
}

// Keep a real 1x1 PNG, with enough padding to give us two identical middle blocks.
string photo(bool same) {
    auto png = base64_decode("iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAAAAAA6fptV"
                             "AAAACklEQVR4nGNoAAAAggCBd81ytgAAAABJRU5ErkJggg==");
    string body = "npAd" + string(3 * chunk_size, 'x');
    if (!same) body[chunk_size] = 'y';
    const auto crc = crc32(0, reinterpret_cast<const Bytef*>(body.data()), body.size());
    return png.insert(33, word(body.size() - 4) + body + word(crc));
}

Request request(const string& bytes, size_t piece = 16384) {
    Request result{string(64, 'a'), {bytes.size(), piece, {}}};
    for (size_t i = 0; i < bytes.size(); i += piece)
        result.manifest.pieces.push_back(crypto::sha3_256(bytes.substr(i, piece)));
    return result;
}

void check(const Request& req, const string& sent, size_t expectedCalls, bool success = false) {
    size_t calls = 0;
    const auto reply = receive(req, [&](size_t offset) {
        CHECK(offset == calls++ * chunk_size);
        return base64_encode(sent.substr(offset, chunk_size));
    });
    CHECK(reply == (success ? base64_encode(sent) : string{}));
    if (calls != expectedCalls)
        throw std::runtime_error("expected " + std::to_string(expectedCalls) +
                                 " requests, got " + std::to_string(calls));
}
} // namespace

int main() try {
    auto bytes = photo(true);
    CHECK(bytes.substr(chunk_size, chunk_size) == bytes.substr(2 * chunk_size, chunk_size));
    check(request(bytes), bytes, 4, true);
    check(request(bytes, 128 * 1024), bytes, 4, true); // A piece crosses the block boundary.

    bytes = photo(false);
    auto req = request(bytes);
    const auto first = bytes.substr(0, chunk_size);
    const auto second = bytes.substr(chunk_size, chunk_size);
    const auto third = bytes.substr(2 * chunk_size, chunk_size);
    const auto last = bytes.substr(3 * chunk_size);
    check(req, first + third + second + last, 2);  // Out of order
    check(req, first + second + second + last, 3); // Duplicate
    check(req, first + second.substr(1), 2);       // Truncated block
    check(req, bytes.substr(0, bytes.size() - 1), 4);
    check(req, bytes + "x", 4); // Same base64 length, different padding

    auto changed = bytes;
    changed[42] ^= 1;
    check(req, changed, 1); // Do not fetch another block after a bad piece.
    check(request(bytes, 128 * 1024), changed, 2);
    changed = bytes;
    changed.back() ^= 1;
    check(req, changed, 4); // The last piece is short.

    // A matching manifest alone must not admit dimensions outside the decoder budget.
    bytes.replace(16, 8, word(65535) + word(65535));
    check(request(bytes), bytes, 4);
    req.manifest.size = NEROSHOP_MAX_IMAGE_SIZE + 1;
    check(req, bytes, 0);
    std::cout << "Image block order, lengths, piece hashes and dimensions passed\n";
} catch (const std::exception& error) {
    std::cerr << "FAIL " << error.what() << '\n';
    return 1;
}
