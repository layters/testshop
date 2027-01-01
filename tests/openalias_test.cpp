// From the repository root, build and run offline with C++17.
// c++ -std=c++17 -fsanitize=address,undefined -fno-sanitize-recover=all -Isrc tests/openalias_test.cpp src/core/network/openalias.cpp -o openalias_test
// ./openalias_test
#include "core/network/openalias.hpp"

#include <iostream>
#include <stdexcept>

using namespace std::string_literals;
namespace oa = neroshop::openalias;

namespace {

void check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

const auto alias = "donate.getmonero.org"s;
const auto name = "\x06" "donate" "\x09" "getmonero" "\x03" "org" "\0"s;
const auto question = name + "\0\x10\0\x01"s;
const auto standard = "4AbcD"s + std::string(90, 'z');
const auto integrated = "4AbcD"s + std::string(101, 'X');
const auto prefix = "oa1:xmr recipient_address="s;
const auto record = prefix + standard + ";";

std::string bytes16(unsigned n) {
    return {static_cast<char>(n >> 8), static_cast<char>(n & 255)};
}

std::string chunk(const std::string& value) {
    check(value.size() <= 255, "oversized fixture");
    return static_cast<char>(value.size()) + value;
}

std::string rr(const std::string& data, const std::string& owner = "\xc0\x0c"s,
               unsigned type = 16, unsigned dns_class = 1) {
    return owner + bytes16(type) + bytes16(dns_class) + "\0\0\0\x3c"s
           + bytes16(data.size()) + data;
}

std::string reply(const std::string& answers, unsigned count = 1) {
    return "\0\0\x81\xa0\0\x01"s + bytes16(count) + "\0\0\0\0"s + question + answers;
}

void queries() {
    check(oa::normalize("Donate@GetMonero.ORG") == alias, "email alias");
    check(oa::normalize("DONATE.getmonero.org") == alias, "DNS alias");
    check(oa::normalize("a.b-2@example.com") == "a.b-2.example.com", "dotted user");
    const std::string label(63, 'z');
    const auto longest = label + "." + label + "." + label + "." + std::string(61, 'x');
    check(oa::normalize(longest) == longest, "253 byte alias");
    const auto max_query = oa::make_query(longest);
    check(max_query && max_query->size() == 12 + 255 + 4, "255 byte wire name");
    const std::string invalid[] = {
        "", "@example.com", "nobody@localhost", "a@@host.example", "a@b@c.org",
        "localhost", "a.b@", ".foo.org", "foo..org", "foo.org.", "a.-b.org",
        "x-.org", "127.0.0.1", "a.123", "http://foo.org", "foo.org/path",
        "a b.org", "foo.org\n", "a\0.b.org"s, "名字.example", "a_b.org",
        label + "z.org", longest + "x"
    };
    for (const auto& input : invalid) {
        check(!oa::normalize(input), "bad alias accepted");
        check(!oa::make_query(input), "bad alias generated a query");
    }
    const auto wire = "\0\0\x01\x20\0\x01\0\0\0\0\0\0"s + question;
    check(oa::make_query("Donate@GetMonero.ORG") == wire, "expected an IN TXT query with RD and AD");
}

void answers() {
    const auto answer = rr(chunk(record));
    const auto packet = reply(answer);
    check(oa::parse_response(alias, packet).address == standard, "direct address");
    check(oa::parse_response("Donate@GetMonero.ORG", packet).address == standard, "original alias");
    check(!oa::parse_response("", packet), "empty alias");
    check(!oa::parse_response("other.getmonero.org", packet), "different question");
    auto mixed_case = packet;
    mixed_case[13] = 'D';
    check(oa::parse_response(alias, mixed_case).address == standard, "DNS case");
    const auto partial = "\x06" "Donate" "\xc0\x13"s;
    check(oa::parse_response(alias, reply(rr(chunk(record), partial))).address == standard,
          "compressed suffix");
    const auto text = "oa1:xmr recipient_name=Alice; recipient_address="s + integrated
                      + "; tx_description=An example;";
    const auto parts = chunk(text.substr(0, 4)) + chunk(text.substr(4, 50)) + chunk(text.substr(54));
    check(oa::parse_response(alias, reply(rr(parts, name))).address == integrated, "split TXT strings");
    check(oa::parse_response(alias, reply(rr(parts))).name == "Alice", "split recipient name");
    const auto mixed = "OA1:Xmr RECIPIENT_NAME=Zoë; Recipient_Address=" + standard + ";";
    const auto parsed = oa::parse_response(alias, reply(rr(chunk(mixed))));
    check(parsed && parsed.name == "Zoë" && parsed.address == standard, "case and UTF-8 metadata");
    check(oa::parse_response(alias, packet).name.empty(), "optional recipient name");
    auto negative = reply("", 0);
    check(oa::parse_response(alias, negative).error == oa::Error::NoAddress, "NODATA");
    negative[3] = char(0x83);
    check(oa::parse_response(alias, negative).error == oa::Error::NameNotFound, "NXDOMAIN");
    negative[3] = char(0x82);
    check(oa::parse_response(alias, negative).error == oa::Error::ResolverFailure, "SERVFAIL");
    auto unsigned_packet = packet;
    unsigned_packet[3] = char(0x80);
    const auto untrusted = oa::parse_response(alias, unsigned_packet);
    check(untrusted.error == oa::Error::Dnssec && untrusted.address.empty(), "unsigned TXT");
    const auto other = rr(chunk("oa1:btc recipient_address=example;")) + rr(chunk("v=spf1 -all"));
    // Unsigned zones without an XMR record have no address; do not blame DNSSEC.
    auto unsigned_empty = reply("", 0);
    unsigned_empty[3] = char(0x80);
    check(oa::parse_response(alias, unsigned_empty).error == oa::Error::NoAddress, "unsigned NODATA");
    auto unsigned_other = reply(other, 2);
    unsigned_other[3] = char(0x80);
    check(oa::parse_response(alias, unsigned_other).error == oa::Error::NoAddress, "unsigned, no XMR");
    check(oa::parse_response(alias, reply(other + answer, 3)).address == standard, "unrelated TXT records");
    check(!oa::parse_response(alias, reply(other, 2)), "no XMR");
    check(!oa::parse_response(alias, reply(answer + answer, 2)), "multiple XMR records");
    check(!oa::parse_response(alias, reply(answer + rr(chunk(
        "OA1:XMR recipient_address=" + integrated + ";")), 2)), "case variant second XMR record");

    const std::string bad_texts[] = {
        "oa1:xmr", "oa1:xmr not_recipient_address=" + standard + ";",
        "oa1:xmr recipient_name=recipient_address=" + standard + ";",
        "oa1:xmrxxx recipient_address=" + standard + ";", prefix + standard,
        prefix + standard.substr(1) + ";", prefix + standard + "a;",
        prefix + "0" + standard.substr(1) + ";", prefix + standard + "\0;"s,
        record + "recipient_address=" + integrated + ";", record + "payment_id=1234;",
        record + "recipient_payment_id=xyz;", record + "tx_payment_id=abcd;",
        record + "recipient_name=A;recipient_NAME=B;",
        record + "recipient_name=A\\;B;", record + "recipient_name=\\065;",
        record + "recipient_name=A\\\\;", record + "recipient_name=a\tb;",
        prefix + standard.substr(2) + "é;",
        record + "\r\n", record + "garbage",
        "oa1:xmr recipient_name=test\\;recipient_address=" + standard + ";"
    };
    check(!oa::parse_response(alias, reply(rr(chunk(record) + chunk(
        "recipient_name=" + std::string(129, 'A') + ";")))), "oversized name");
    for (const auto& bad : bad_texts) {
        check(!oa::parse_response(alias, reply(rr(chunk(bad)))), "invalid XMR record");
    }
    check(!oa::parse_response(alias, reply(answer + rr(chunk(prefix + "abc;")), 2)),
          "invalid second XMR record");

    for (size_t n = 0; n < packet.size(); ++n) {
        check(!oa::parse_response(alias, std::string_view(packet).substr(0, n)), "truncated packet");
    }
    check(!oa::parse_response(alias, packet + "x"), "unparsed bytes");
    check(!oa::parse_response(alias, packet + std::string(65536, 'x')), "oversized packet");
    for (auto flags : {0x01a0, 0x8180, 0x83a0, 0x81b0, 0x81a3, 0x89a0, 0x81e0}) {
        auto malformed = packet;
        malformed.replace(2, 2, bytes16(flags));
        check(!oa::parse_response(alias, malformed), "invalid DNS flags");
    }
    for (auto offset : {1u, 5u, 7u, 9u, 11u, 12u, 35u, 37u}) {
        auto malformed = packet;
        malformed[offset] ^= 1;
        check(!oa::parse_response(alias, malformed), "incorrect header or question");
    }
    const std::string bad_owners[] = {
        "\xc0\x26"s, "\xc0\xff"s, "\xc0\x13"s, "\xc0\x01"s, "\x80\x0c"s,
        "\x06" "foobar" "\xc0\x13"s, "\x14" "donate.getmonero.org" "\0"s
    };
    for (const auto& owner : bad_owners) {
        check(!oa::parse_response(alias, reply(rr(chunk(record), owner))), "wrong owner");
    }
    check(!oa::parse_response(alias, reply(rr(chunk(record), name, 16, 3))), "wrong class");
    check(!oa::parse_response(alias, reply(rr(chunk(record), name, 5))), "wrong type");
    check(!oa::parse_response(alias, reply(rr(name, name, 5) + answer, 2)), "CNAME conflict");
    check(!oa::parse_response(alias, reply(rr(chunk(record) + "\xff"s))), "broken TXT chunk");
    auto extra = packet + rr(chunk(record));
    extra[11] = 1;
    check(oa::parse_response(alias, extra).address == standard, "additional records ignored");
    extra[7] = 0;
    check(!oa::parse_response(alias, extra.substr(0, packet.size())), "address in additional section");
    auto opt = packet + rr("", "\0"s, 41, 4096);
    opt[11] = 1;
    check(oa::parse_response(alias, opt).address == standard, "EDNS OPT");
    opt[packet.size() + 5] = 1;
    check(!oa::parse_response(alias, opt), "extended RCODE");
}

} // namespace

int main() {
    try {
        queries();
        answers();
        std::cout << "OpenAlias tests passed\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
