#pragma once

// Wire format of escrow messages: signed by the sender's Monero address,
// encrypted to the recipient, split into DHT "message" values that are small
// enough for the 4096 byte IPC buffers.

#include "escrow_types.hpp"

#include <nlohmann/json.hpp>

#include <map>
#include <optional>

namespace neroshop {

struct EscrowEnvelope {
    EscrowMessage message;
    std::string recipient_id;
    std::string sender_key; // sender's RSA public key in offer, accept, join and direct payments, covered by the signature
    std::string signature;
};

nlohmann::json escrow_terms_to_json(const EscrowTerms& terms);
// Throws nlohmann::json::exception or std::invalid_argument
EscrowTerms escrow_terms_from_json(const nlohmann::json& json);
// Binds offer, accept and join. Session messages carry the session's own terms hash
std::string escrow_negotiation_hash(const EscrowTerms& terms);

std::string escrow_hash(const std::string& text); // SHA-256, hex
std::string escrow_signing_text(const EscrowEnvelope& envelope);
nlohmann::json escrow_envelope_to_json(const EscrowEnvelope& envelope);
EscrowEnvelope escrow_envelope_from_json(const nlohmann::json& json);

// Hybrid encryption: AES-256-GCM for the text, RSA-OAEP for the AES key
std::string escrow_seal(const std::string& public_key, const std::string& recipient_id, const std::string& text);
std::optional<std::string> escrow_open(const std::string& private_key, const std::string& recipient_id, const std::string& blob);

// Mailbox tag; differs from the plain user id so chat inboxes do not show escrow data
std::string escrow_mailbox(const std::string& user_id);

constexpr size_t ESCROW_CHUNK_SIZE = 2200;
constexpr size_t ESCROW_MAX_CHUNKS = 512; // about 800 KB of message text

// Known to the participants only: it covers the buyer's refund address
std::string escrow_secret(const EscrowTerms& terms);
// Marks a message as belonging to an escrow, for those who know its secret
std::string escrow_tag(const std::string& secret, const std::string& message_id);

// Returns DHT values (JSON strings, without expiration)
std::vector<std::string> escrow_split(const std::string& blob, const std::string& mailbox,
    const std::string& timestamp, const std::string& expiration_date, const std::string& secret = "");

struct EscrowChunk { std::string id, tag, content; size_t part = 0, count = 0; };
// Nothing for anything that is not a well formed, self consistent chunk
std::optional<EscrowChunk> escrow_chunk(const std::string& value);

class EscrowReassembler {
public:
    void add(const std::string& dht_key, const std::string& value);
    // Complete blobs with the DHT keys they came from
    std::vector<std::pair<std::string, std::vector<std::string>>> complete() const;
private:
    struct Partial { std::map<size_t, std::string> data; std::vector<std::string> keys; size_t count = 0; };
    std::map<std::string, Partial> partials;
};

}
