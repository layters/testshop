#include "openalias.hpp"

#include <algorithm>
#include <vector>

namespace neroshop::openalias {
namespace {

using namespace std::string_view_literals;

char ascii_lower(char ch) {
    return ch >= 'A' && ch <= 'Z' ? static_cast<char>(ch - 'A' + 'a') : ch;
}

bool letter(char ch) {
    return ch >= 'a' && ch <= 'z';
}

bool label_char(char ch) {
    return letter(ch) || (ch >= '0' && ch <= '9') || ch == '-';
}

std::string_view trim(std::string_view s) {
    const auto begin = s.find_first_not_of(" \t");
    if (begin == s.npos) return {};
    return s.substr(begin, s.find_last_not_of(" \t") - begin + 1);
}

constexpr auto marker = "oa1:xmr"sv;

Result recipient(std::string_view text) {
    text.remove_prefix(marker.size());
    if (text.empty() || (text.front() != ' ' && text.front() != '\t')) return {};
    if (std::any_of(text.begin(), text.end(), [](unsigned char ch) {
            return (ch < 32 && ch != '\t') || ch == 127;
        })) return {};

    std::optional<std::string> address;
    std::optional<std::string> name;
    text = trim(text);
    while (!text.empty()) {
        const auto end = text.find(';');
        if (end == text.npos || !end || text.substr(0, end).find('\\') != text.npos) return {};
        const auto field = text.substr(0, end);
        const auto equal = field.find('=');
        if (equal == field.npos) return {};
        std::string key(trim(field.substr(0, equal)));
        std::transform(key.begin(), key.end(), key.begin(), ascii_lower);
        if (key.empty() || !std::all_of(key.begin(), key.end(), [](char ch) {
                return label_char(ch) || ch == '_';
            })) return {};
        const auto value = trim(field.substr(equal + 1));
        if (key == "recipient_address") {
            constexpr auto base58 = "123456789ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnopqrstuvwxyz"sv;
            if (address || (value.size() != 95 && value.size() != 106) ||
                value.find_first_not_of(base58) != value.npos) return {};
            address = std::string(value);
        } else if (key == "recipient_name") {
            // Keep untrusted display text on one line. Reject ambiguous escapes.
            if (name || value.size() > 128 || value.find('\t') != value.npos)
                return {};
            name = std::string(value);
        } else if ((key == "payment_id" || key == "recipient_payment_id" || key == "tx_payment_id")
                   && !value.empty()) {
            // Filling in only the address would silently drop payment instructions.
            return {};
        }
        text = trim(text.substr(end + 1));
    }
    if (!address) return {Error::NoAddress, {}, {}};
    return {Error::None, *address, name.value_or("")};
}

unsigned word(std::string_view packet, std::size_t offset) {
    return (static_cast<unsigned char>(packet[offset]) << 8)
           | static_cast<unsigned char>(packet[offset + 1]);
}

// Keep label lengths when comparing names: one label containing a literal '.'
// must never match two ordinary labels. Only follow compression pointers to
// label boundaries seen in earlier names. Bound expansion and pointer chains.
std::optional<std::string> read_name(std::string_view packet, std::size_t& offset,
                                     std::vector<bool>& labels) {
    std::string name;
    auto pos = offset;
    auto limit = offset;
    unsigned jumps = 0;
    while (pos < packet.size()) {
        const auto length = static_cast<unsigned char>(packet[pos]);
        if ((length & 0xc0) == 0xc0) {
            if (pos + 2 > packet.size() || ++jumps > 32) return {};
            const auto target = word(packet, pos) & 0x3fff;
            if (target >= limit || !labels[target]) return {};
            if (jumps == 1) offset = pos + 2;
            labels[pos] = true;
            limit = pos = target;
            continue;
        }
        if (length > 63 || pos + 1 + length > packet.size() || name.size() + 1 + length > 255)
            return {};
        labels[pos++] = true;
        name.push_back(static_cast<char>(length));
        if (!length) {
            if (!jumps) offset = pos;
            return name;
        }
        for (unsigned n = 0; n < length; ++n) name.push_back(ascii_lower(packet[pos++]));
    }
    return {};
}

constexpr auto txt_in = "\0\x10\0\x01"sv;
constexpr auto header = "\0\0\x01\x20\0\x01\0\0\0\0\0\0"sv; // ID 0, RD + AD, QDCOUNT 1

} // namespace

std::optional<std::string> normalize(std::string_view alias) {
    if (alias.empty() || alias.size() > 253) return {};
    std::string name(alias);
    const auto at = name.find('@');
    if (at != name.npos) {
        if (name.find('.', at + 1) == name.npos) return {};
        name[at] = '.';
    }
    if (name.find('.') == name.npos) return {};
    std::transform(name.begin(), name.end(), name.begin(), ascii_lower);
    std::string_view rest(name);
    for (;;) {
        const auto dot = rest.find('.');
        const auto label = rest.substr(0, dot);
        if (label.empty() || label.size() > 63 || label.front() == '-' || label.back() == '-' ||
            !std::all_of(label.begin(), label.end(), label_char)) return {};
        if (dot == rest.npos) {
            if (!std::any_of(label.begin(), label.end(), letter)) return {};
            return name;
        }
        rest.remove_prefix(dot + 1);
    }
}

std::optional<std::string> make_query(std::string_view alias) {
    const auto domain = normalize(alias);
    if (!domain) return {};
    std::string query(header);
    std::string_view rest(*domain);
    for (;;) {
        const auto dot = rest.find('.');
        const auto label = rest.substr(0, dot);
        query.push_back(static_cast<char>(label.size()));
        query.append(label);
        if (dot == rest.npos) break;
        rest.remove_prefix(dot + 1);
    }
    query.push_back('\0');
    query.append(txt_in);
    return query;
}

Result parse_response(std::string_view alias, std::string_view response) {
    if (response.size() < header.size() || response.size() > 65535) return {};
    const auto query = make_query(alias);
    if (!query) return {};
    // Require a standard reply. Check AD and RCODE separately. Reject TC, CD and reserved bits.
    constexpr unsigned optional_flags = 0x0400 | 0x0100 | 0x0080; // AA, RD, RA
    const auto flags = word(response, 2);
    const auto rcode = flags & 0x000f;
    if (word(response, 0) != 0 || (flags & ~(optional_flags | 0x002f)) != 0x8000 ||
        word(response, 4) != 1) return {};
    const auto answers = word(response, 6);
    const auto authority = word(response, 8);
    const auto additional = word(response, 10);

    std::size_t offset = header.size();
    std::vector<bool> labels(response.size());
    const auto question = read_name(response, offset, labels);
    if (!question || *question + std::string(txt_in) != query->substr(header.size()) ||
        response.substr(offset, txt_in.size()) != txt_in) return {};
    offset += txt_in.size();

    if (rcode && answers) return {};
    Result result{Error::NoAddress, {}, {}};
    bool seen_opt = false;
    for (unsigned i = 0; i < answers + authority + additional; ++i) {
        const auto owner = read_name(response, offset, labels);
        if (!owner || offset + 10 > response.size()) return {};
        const auto type = word(response, offset);
        const auto dns_class = word(response, offset + 2);
        const auto size = word(response, offset + 8);
        if (type == 41) { // EDNS OPT: require extended RCODE and version zero.
            if (i < answers + authority || seen_opt || owner->size() != 1 ||
                word(response, offset + 4) != 0) return {};
            seen_opt = true;
        }
        offset += 10;
        if (offset + size > response.size()) return {};
        auto data = response.substr(offset, size);
        offset += size;
        if (i >= answers) continue;
        if (*owner != *question || dns_class != 1 || type != 16 || data.empty()) return {};

        // RFC 1035 TXT RDATA can split a single record across character strings.
        std::string text;
        while (!data.empty()) {
            const auto length = static_cast<unsigned char>(data.front());
            data.remove_prefix(1);
            if (length > data.size()) return {};
            text.append(data.substr(0, length));
            data.remove_prefix(length);
        }
        const auto record = trim(text);
        const auto prefix = record.substr(0, marker.size());
        if (!std::equal(prefix.begin(), prefix.end(), marker.begin(), marker.end(),
                        [](char a, char b) { return ascii_lower(a) == b; })) continue;
        if (result) return {}; // Even a case variant is a second XMR record.
        result = recipient(record);
        if (!result) return result;
    }
    if (offset != response.size()) return {};
    if (rcode == 3) return {Error::NameNotFound, {}, {}};
    if (rcode) return {Error::ResolverFailure, {}, {}};
    // AD only matters when there is an address to trust.
    if (result && !(flags & 0x0020)) return {Error::Dnssec, {}, {}};
    return result;
}

} // namespace neroshop::openalias
