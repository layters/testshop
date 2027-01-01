#include "core/market/image_validation.hpp"

#include <iostream>
#include <stdexcept>

using namespace neroshop::images;
using namespace std::string_literals;

static unsigned checks;
#define CHECK(expr) do { ++checks; if (!(expr)) throw std::runtime_error(#expr); } while (false)

static Manifest manifest(const std::string& data) {
    Manifest m{data.size(), 16384, {}};
    for (std::size_t offset = 0; offset < data.size(); offset += m.piece_size)
        m.pieces.push_back(neroshop::crypto::sha3_256(data.substr(offset, m.piece_size)));
    return m;
}

static void metadata() {
    const auto digest = std::string(64, 'a');
    const auto encoded = "67:16384:" + digest;
    Manifest m;
    CHECK(parse(encoded, m));
    CHECK(m.size == 67 && m.piece_size == 16384 && m.pieces.size() == 1);
    CHECK(encode(m) == encoded);
    CHECK(!valid_digest(digest + "a"));
    CHECK(!valid_digest(digest.substr(1)));
    CHECK(!valid_digest(std::string(64, 'A')));
    CHECK(!valid_digest(std::string(64, '/')));

    for (const auto& value : std::vector<std::string>{
        "", "0:16384:" + digest, "67:16383:" + digest, "67:1048577:" + digest,
        "67:0:" + digest, "67:16384", "00067:16384:" + digest, "67:016384:" + digest,
        "67:+16384:" + digest, "67:16384x:" + digest, " 67:16384:" + digest,
        "18446744073709551616:16384:" + digest, "-1:16384:" + digest,
        "2097153:1048576:" + digest + ":" + digest + ":" + digest,
        "16385:16384:" + digest, encoded + ":" + digest, encoded + ":",
        encoded + "\0"s, encoded + "/", encoded.substr(0, encoded.size() - 1) + "z",
        std::string(10000, ':')}) {
        CHECK(!parse(value, m));
        CHECK(m.size == 0 && m.pieces.empty());
        CHECK(encode(m).empty());
    }
    m = {2097152, 16384, std::vector<std::string>(128, digest)};
    const auto full = encode(m);
    CHECK(!full.empty() && parse(full, m) && m.pieces.size() == 128);
    CHECK(!parse(full + ":" + digest, m));
}

static void images() {
    // One grey pixel, first as a PNG and then a baseline JPEG.
    auto png = "\x89PNG\r\n\x1a\n\0\0\0\rIHDR\0\0\0\1\0\0\0\1\x08\0\0\0\0\x3a\x7e\x9b\x55"
               "\0\0\0\x0aIDAT\x78\x9c\x63\x68\0\0\0\x82\0\x81\x77\xcd\x72\xb6"
               "\0\0\0\0IEND\xae\x42\x60\x82"s;
    auto jpeg = "\xff\xd8\xff\xdb\0\x43\0"s + std::string(64, '\1') +
        "\xff\xc0\0\x0b\x08\0\1\0\1\1\1\x11\0\xff\xc4\0\x26\0\1"s +
        std::string(16, '\0') + "\x10\1"s + std::string(16, '\0') +
        "\xff\xda\0\x08\1\1\0\0\x3f\0\x3f\xff\xd9"s;
    CHECK(inspect(png) == Format::Png && verify(manifest(png), png));
    CHECK(inspect(jpeg) == Format::Jpeg && verify(manifest(jpeg), jpeg));
    CHECK(!verify(manifest("GIF89a"), "GIF89a"));
    for (const auto& data : {png, jpeg})
        for (std::size_t n = 0; n < data.size(); ++n)
            CHECK(inspect(std::string_view(data).substr(0, n)) == Format::Invalid);

    CHECK(valid_dimensions(1920, 1280) && valid_dimensions(1280, 1920));
    CHECK(valid_dimensions(1600, 1600));
    CHECK(!valid_dimensions(1600, 1601) && !valid_dimensions(1601, 1600));
    CHECK(!valid_dimensions(1920, 1281) && !valid_dimensions(1281, 1920));
    CHECK(!valid_dimensions(1921, 1) && !valid_dimensions(1, 1921));
    CHECK(!valid_dimensions(0, 1) && !valid_dimensions(1, -1));
    auto bad = png;
    bad[16] = 1;
    CHECK(inspect(bad) == Format::Invalid);
    bad = png;
    bad[23] = 0;
    CHECK(inspect(bad) == Format::Invalid);
    bad = png;
    bad[11] = 12;
    CHECK(inspect(bad) == Format::Invalid);
    bad = jpeg;
    bad[76] = 8; // 2049 rows
    CHECK(inspect(bad) == Format::Invalid);
    bad = jpeg;
    bad[4] = '\xff'; // invalid segment length
    CHECK(inspect(bad) == Format::Invalid);

    // Pad before a JPEG frame with legal comment segments to exercise piece boundaries.
    while (jpeg.size() + 65537 <= 2097152)
        jpeg.insert(2, "\xff\xfe\xff\xff"s + std::string(65533, 'x'));
    const auto remaining = 2097152 - jpeg.size();
    jpeg.insert(2, "\xff\xfe"s + char((remaining - 2) >> 8) + char(remaining - 2)
                   + std::string(remaining - 4, 'x'));
    const auto m = manifest(jpeg);
    CHECK(jpeg.size() == 2097152 && valid(m) && verify(m, jpeg));
    CHECK(!verify(m, jpeg.substr(0, jpeg.size() - 1)));
    jpeg[16500] ^= 1; // The header and dimensions still pass.
    CHECK(inspect(jpeg) == Format::Jpeg && !verify(m, jpeg));
    jpeg.insert(2, "\xff\xfe\0\2"s);
    CHECK(inspect(jpeg) == Format::Invalid);
}

static void private_data() {
    auto png = "\x89PNG\r\n\x1a\n\0\0\0\rIHDR\0\0\0\1\0\0\0\1\x08\0\0\0\0\x3a\x7e\x9b\x55"
               "\0\0\0\x0aIDAT\x78\x9c\x63\x68\0\0\0\x82\0\x81\x77\xcd\x72\xb6"
               "\0\0\0\0IEND\xae\x42\x60\x82"s;
    auto jpeg = "\xff\xd8\xff\xdb\0\x43\0"s + std::string(64, '\1') +
        "\xff\xc0\0\x0b\x08\0\1\0\1\1\1\x11\0\xff\xc4\0\x26\0\1"s +
        std::string(16, '\0') + "\x10\1"s + std::string(16, '\0') +
        "\xff\xda\0\x08\1\1\0\0\x3f\0\x3f\xff\xd9"s;
    CHECK(without_metadata(png) == png && without_metadata(jpeg) == jpeg);
    CHECK(without_metadata("GIF89a").empty() && without_metadata("").empty());
    for (const auto& data : {png, jpeg}) {
        for (std::size_t n = 0; n < data.size(); ++n)
            CHECK(without_metadata(std::string_view(data).substr(0, n)).empty());
        CHECK(without_metadata(data + "GPS" + data) == data);
    }
    for (const auto& type : {"eXIf"s, "tEXt"s, "iTXt"s, "zTXt"s, "tIME"s})
        CHECK(without_metadata(std::string(png).insert(33, "\0\0\0\3"s + type + "GPS\0\0\0\0"s)) == png);
    const auto profile = std::string(png).insert(33, "\0\0\0\3iCCPabc\0\0\0\0"s);
    CHECK(without_metadata(profile) == profile);
    for (const auto& segment : {"\xff\xe1\0\x0b" "Exif\0\0GPS"s, "\xff\xed\0\5GPS"s, "\xff\xfe\0\5GPS"s,
                                "\xff\xe2\0\x09MPF\0GPS"s}) {
        CHECK(without_metadata(std::string(jpeg).insert(2, segment)) == jpeg);
        CHECK(without_metadata(std::string(jpeg).insert(jpeg.size() - 2, segment)) == jpeg);
    }
    for (const auto& segment : {"\xff\xe0\0\x07JFIF\0"s, "\xff\xe2\0\x0eICC_PROFILE\0"s, "\xff\xee\0\7Adobe"s}) {
        const auto kept = std::string(jpeg).insert(2, segment);
        CHECK(without_metadata(kept) == kept);
    }
}

int main() {
    try {
        metadata();
        images();
        private_data();
        std::cout << checks << " image validation checks passed\n";
    } catch (const std::exception& e) {
        std::cerr << "check " << checks << " failed: " << e.what() << '\n';
        return 1;
    }
}
