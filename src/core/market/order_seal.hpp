#pragma once

#ifndef ORDER_SEAL_HPP_NEROSHOP
#define ORDER_SEAL_HPP_NEROSHOP

// Protects the JSON value of an order before it is put in the DHT:
// integer piconero amounts, a shipping note encrypted for the seller and
// a signature made by the buyer.

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

namespace neroshop {

namespace order_seal {

inline constexpr uint64_t PICONERO_PER_XMR = 1000000000000ULL;
inline constexpr double MAX_XMR = 18000000.0; // still fits in uint64_t piconero

// Rounds to the nearest piconero; nothing for negative, non-finite or too large values
std::optional<uint64_t> to_piconero(double xmr);
// Exact, with 12 decimals. A double would be off by some piconero for large amounts
std::string format_piconero(uint64_t amount);

// Signs a text with the buyer's spend key
using Signer = std::function<std::string(const std::string& message)>;
// Checks such a signature against a Monero primary address
using Verifier = std::function<bool(const std::string& message, const std::string& address, const std::string& signature)>;

enum class Status {
    Signed,   // made by customer_id and unchanged since
    Unsigned, // order in the old format, nothing in it can be trusted
    Invalid,
};

// Rewrites a serialized order in place. Returns an empty string on success, otherwise the reason.
// The optional minimum applies to the final total in piconero before signing.
std::string seal(nlohmann::json& order, const std::string& seller_public_key, const Signer& signer, uint64_t minimum = 0);

Status check(const nlohmann::json& order, const Verifier& verifier);
// Copying and printing json is recursive, so values from the network must not be nested too deeply
bool is_shallow(const nlohmann::json& value, int levels);

struct Parties { std::string customer_id, seller_id; uint64_t total = 0; }; // piconero
// Who buys what from whom, but only if the customer signed the order `order_id` and all items have one seller
std::optional<Parties> read_signed(const std::string& value, const std::string& order_id, const Verifier& verifier);

// The note of an order: decrypted with the seller's private key, or as is for an old order.
// Nothing if it cannot be decrypted
std::optional<std::string> open_notes(const nlohmann::json& order, const std::string& private_key);

// The RSA key of a user, from the "user" values found in the DHT. The newest one with a public_key_signature
// counts, also for somebody who registered again with new keys. Accounts made by older versions do not have the
// signature and work as before: such values count if there is none with it and all of them have the same key.
// For direct payments a spend signature on the entire user record also proves the key.
// Never fall back to agreement on an unsigned key for these replies.
std::string agreed_public_key(const std::vector<std::string>& records, const std::string& user_id, const Verifier& verifier, bool require_signed = false);
// Adds the public_key_signature, made with the user's spend key. False if it could not be made
bool sign_public_key(nlohmann::json& user, const Signer& signer);

// The same, and then signs the whole record again: that signature has to cover the public_key_signature
// too, or the nodes reject the account
bool sign_user_record(nlohmann::json& user, const Signer& signer);

// Whether the texts that a list of orders shows look like what neroshop writes. Anybody can send an order, and a
// date or a payment option that reads "paid, please ship" would be shown as if neroshop said so
bool has_usual_labels(const nlohmann::json& order);

// The text that is signed: every field but the signature
std::string signed_text(const nlohmann::json& order);

}

}
#endif
