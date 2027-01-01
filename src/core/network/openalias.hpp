#pragma once

#include <optional>
#include <string>
#include <string_view>

namespace neroshop::openalias {

// Map an ASCII domain or user@domain to a lower-case DNS name without doing I/O.
std::optional<std::string> normalize(std::string_view alias);

// Binary DNS message for a DoH POST (RFC 8484). Both functions accept the
// original alias or its normalized form. No system resolver is involved.
std::optional<std::string> make_query(std::string_view alias);

enum class Error { None, InvalidResponse, NameNotFound, NoAddress, Dnssec, ResolverFailure };

struct Result {
    Error error = Error::InvalidResponse;
    std::string address;
    std::string name;
    explicit operator bool() const { return error == Error::None; }
};

// Require a trusted resolver's AD assertion and one direct XMR TXT record.
// This does not verify DNSSEC locally. The wallet must still validate the
// address on the active network and ask for confirmation before using it.
Result parse_response(std::string_view alias, std::string_view response);

} // namespace neroshop::openalias
