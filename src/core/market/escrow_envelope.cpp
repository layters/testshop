#include "escrow_envelope.hpp"

#include "../crypto/rsa.hpp"
#include "../tools/base64.hpp"

#include <openssl/evp.h>
#include <openssl/rand.h>

#include <memory>
#include <stdexcept>

namespace neroshop {

namespace {

std::string sha256_hex(const std::string& text) {
    unsigned char digest[EVP_MAX_MD_SIZE];
    unsigned int length = 0;
    if(EVP_Digest(text.data(), text.size(), digest, &length, EVP_sha256(), nullptr) != 1) throw std::runtime_error("sha256 failed");
    static const char * hex = "0123456789abcdef";
    std::string out;
    for(unsigned int i = 0; i < length; i++) { out += hex[digest[i] >> 4]; out += hex[digest[i] & 15]; }
    return out;
}

std::string short_hash(const std::string& text) { return sha256_hex(text).substr(0, 32); }

// Merkle tree over the chunks: every chunk carries the hashes that lead to the root, so
// someone else writing to the mailbox cannot spoil a message with a fake chunk
std::string node_hash(const std::string& left, const std::string& right) { return short_hash("N" + left + right); }
std::string message_id(size_t count, const std::string& root) { return short_hash("R" + std::to_string(count) + ":" + root); }

using CipherContext = std::unique_ptr<EVP_CIPHER_CTX, decltype(&EVP_CIPHER_CTX_free)>;

const unsigned char * bytes(const std::string& s) { return reinterpret_cast<const unsigned char *>(s.data()); }
unsigned char * bytes(std::string& s) { return reinterpret_cast<unsigned char *>(&s[0]); }

}

nlohmann::json escrow_terms_to_json(const EscrowTerms& t) {
    return { {"order_id", t.order_id}, {"mode", t.mode == EscrowMode::TwoOfTwo ? "2of2" : "2of3"},
        {"amount", t.amount}, {"buyer_id", t.buyer_id}, {"seller_id", t.seller_id}, {"arbiter_id", t.arbiter_id},
        {"seller_payout", t.seller_payout}, {"buyer_refund", t.buyer_refund},
        {"arbiter_fee_address", t.arbiter_fee_address}, {"arbiter_fee", t.arbiter_fee}, {"created_at", t.created_at} };
}

EscrowTerms escrow_terms_from_json(const nlohmann::json& j) {
    EscrowTerms t;
    t.order_id = j.at("order_id").get<std::string>();
    const std::string mode = j.at("mode").get<std::string>();
    if(mode != "2of2" && mode != "2of3") throw std::invalid_argument("unknown escrow mode");
    t.mode = (mode == "2of2") ? EscrowMode::TwoOfTwo : EscrowMode::TwoOfThree;
    if(!j.at("amount").is_number_unsigned() || !j.at("arbiter_fee").is_number_unsigned()) throw std::invalid_argument("amounts must be unsigned integers");
    t.amount = j.at("amount").get<uint64_t>();
    t.buyer_id = j.at("buyer_id").get<std::string>();
    t.seller_id = j.at("seller_id").get<std::string>();
    t.arbiter_id = j.at("arbiter_id").get<std::string>();
    t.seller_payout = j.at("seller_payout").get<std::string>();
    t.buyer_refund = j.at("buyer_refund").get<std::string>();
    t.arbiter_fee_address = j.at("arbiter_fee_address").get<std::string>();
    t.arbiter_fee = j.at("arbiter_fee").get<uint64_t>();
    t.created_at = j.at("created_at").get<int64_t>();
    return t;
}

// nlohmann::json keeps object keys sorted, so dump() is canonical
std::string escrow_negotiation_hash(const EscrowTerms& terms) { return sha256_hex(escrow_terms_to_json(terms).dump()); }

nlohmann::json escrow_envelope_to_json(const EscrowEnvelope& e) {
    return { {"version", e.message.version}, {"order_id", e.message.order_id}, {"terms_hash", e.message.terms_hash},
        {"type", e.message.type}, {"sender_id", e.message.sender_id}, {"round", e.message.round},
        {"payload", e.message.payload}, {"recipient_id", e.recipient_id}, {"sender_key", e.sender_key},
        {"signature", e.signature} };
}

EscrowEnvelope escrow_envelope_from_json(const nlohmann::json& j) {
    EscrowEnvelope e;
    e.message.version = j.at("version").get<int>();
    e.message.order_id = j.at("order_id").get<std::string>();
    e.message.terms_hash = j.at("terms_hash").get<std::string>();
    e.message.type = j.at("type").get<std::string>();
    e.message.sender_id = j.at("sender_id").get<std::string>();
    e.message.round = j.at("round").get<uint32_t>();
    e.message.payload = j.at("payload").get<std::string>();
    e.recipient_id = j.at("recipient_id").get<std::string>();
    e.sender_key = j.at("sender_key").get<std::string>();
    e.signature = j.at("signature").get<std::string>();
    return e;
}

std::string escrow_hash(const std::string& text) { return sha256_hex(text); }

std::string escrow_signing_text(const EscrowEnvelope& envelope) {
    nlohmann::json j = escrow_envelope_to_json(envelope);
    j.erase("signature");
    return "neroshop-escrow-v1\n" + j.dump();
}

std::string escrow_seal(const std::string& public_key, const std::string& recipient_id, const std::string& text) {
    std::string key(32, '\0'), iv(12, '\0'), tag(16, '\0'), cipher(text.size(), '\0');
    if(RAND_bytes(bytes(key), 32) != 1 || RAND_bytes(bytes(iv), 12) != 1) throw std::runtime_error("no randomness");
    CipherContext ctx(EVP_CIPHER_CTX_new(), &EVP_CIPHER_CTX_free);
    int length = 0, tail = 0;
    if(!ctx || EVP_EncryptInit_ex(ctx.get(), EVP_aes_256_gcm(), nullptr, bytes(key), bytes(iv)) != 1
        || EVP_EncryptUpdate(ctx.get(), nullptr, &length, bytes(recipient_id), recipient_id.size()) != 1
        || EVP_EncryptUpdate(ctx.get(), bytes(cipher), &length, bytes(text), text.size()) != 1
        || EVP_EncryptFinal_ex(ctx.get(), bytes(cipher) + length, &tail) != 1
        || EVP_CIPHER_CTX_ctrl(ctx.get(), EVP_CTRL_GCM_GET_TAG, 16, &tag[0]) != 1) {
        throw std::runtime_error("encryption failed");
    }
    const std::string wrapped = neroshop::crypto::rsa_public_encrypt(public_key, key);
    if(wrapped.empty()) throw std::runtime_error("cannot encrypt to the recipient's public key");
    return nlohmann::json{ {"k", base64_encode(wrapped)}, {"i", base64_encode(iv)},
        {"t", base64_encode(tag)}, {"c", base64_encode(cipher)} }.dump();
}

std::optional<std::string> escrow_open(const std::string& private_key, const std::string& recipient_id, const std::string& blob) {
    try {
        const auto j = nlohmann::json::parse(blob);
        const std::string key = neroshop::crypto::rsa_private_decrypt(private_key, base64_decode(j.at("k").get<std::string>()));
        const std::string iv = base64_decode(j.at("i").get<std::string>());
        std::string tag = base64_decode(j.at("t").get<std::string>());
        const std::string cipher = base64_decode(j.at("c").get<std::string>());
        if(key.size() != 32 || iv.size() != 12 || tag.size() != 16) return std::nullopt;
        std::string text(cipher.size(), '\0');
        CipherContext ctx(EVP_CIPHER_CTX_new(), &EVP_CIPHER_CTX_free);
        int length = 0, tail = 0;
        if(!ctx || EVP_DecryptInit_ex(ctx.get(), EVP_aes_256_gcm(), nullptr, bytes(key), bytes(iv)) != 1
            || EVP_DecryptUpdate(ctx.get(), nullptr, &length, bytes(recipient_id), recipient_id.size()) != 1
            || EVP_DecryptUpdate(ctx.get(), bytes(text), &length, bytes(cipher), cipher.size()) != 1
            || EVP_CIPHER_CTX_ctrl(ctx.get(), EVP_CTRL_GCM_SET_TAG, 16, &tag[0]) != 1
            || EVP_DecryptFinal_ex(ctx.get(), bytes(text) + length, &tail) != 1) {
            return std::nullopt;
        }
        return text;
    } catch(const std::exception&) {
        return std::nullopt;
    }
}

std::string escrow_mailbox(const std::string& user_id) { return "escrow:" + user_id; }

std::string escrow_secret(const EscrowTerms& terms) {
    EscrowTerms offered = terms;
    offered.seller_payout.clear(); // not known from the start
    return short_hash("S" + escrow_negotiation_hash(offered));
}

std::string escrow_tag(const std::string& secret, const std::string& message_id) { return short_hash("T" + secret + message_id); }

std::vector<std::string> escrow_split(const std::string& blob, const std::string& mailbox,
    const std::string& timestamp, const std::string& expiration_date, const std::string& secret) {
    std::vector<std::string> chunks;
    for(size_t pos = 0; pos < blob.size(); pos += ESCROW_CHUNK_SIZE) chunks.push_back(blob.substr(pos, ESCROW_CHUNK_SIZE));
    if(chunks.empty() || chunks.size() > ESCROW_MAX_CHUNKS) throw std::runtime_error("escrow message is too large");
    std::vector<std::vector<std::string>> levels(1);
    for(const auto& chunk : chunks) levels[0].push_back(short_hash("L" + chunk));
    while(levels.back().size() > 1) {
        const auto& below = levels.back();
        std::vector<std::string> above;
        for(size_t i = 0; i < below.size(); i += 2) above.push_back(i + 1 < below.size() ? node_hash(below[i], below[i + 1]) : below[i]);
        levels.push_back(std::move(above));
    }
    const std::string id = message_id(chunks.size(), levels.back()[0]);
    std::vector<std::string> values;
    for(size_t i = 0; i < chunks.size(); i++) {
        std::string proof;
        for(size_t level = 0, at = i; level + 1 < levels.size(); level++, at /= 2) {
            if((at ^ 1) < levels[level].size()) proof += levels[level][at ^ 1];
        }
        nlohmann::json value = { {"metadata", "message"}, {"sender_id", ""}, {"signature", ""},
            {"recipient_id", mailbox}, {"content", chunks[i]},
            {"escrow", { {"id", id}, {"part", i}, {"of", chunks.size()}, {"proof", proof} }},
            {"timestamp", timestamp}, {"expiration_date", expiration_date} };
        if(!secret.empty()) value["escrow"]["tag"] = escrow_tag(secret, id);
        values.push_back(value.dump());
    }
    return values;
}

std::optional<EscrowChunk> escrow_chunk(const std::string& value) {
    try {
        const auto j = nlohmann::json::parse(value);
        const auto& header = j.at("escrow");
        EscrowChunk chunk { header.at("id").get<std::string>(), header.value("tag", ""), j.at("content").get<std::string>(),
            header.at("part").get<size_t>(), header.at("of").get<size_t>() };
        const std::string& content = chunk.content;
        const size_t part = chunk.part, count = chunk.count;
        const std::string proof = header.at("proof").get<std::string>();
        if(count == 0 || count > ESCROW_MAX_CHUNKS || part >= count) return std::nullopt;
        if(content.empty() || content.size() > ESCROW_CHUNK_SIZE || proof.size() % 32 != 0) return std::nullopt;
        std::string hash = short_hash("L" + content);
        size_t used = 0;
        for(size_t at = part, width = count; width > 1; at /= 2, width = (width + 1) / 2) {
            if((at ^ 1) >= width) continue;
            if(used + 32 > proof.size()) return std::nullopt;
            const std::string sibling = proof.substr(used, 32);
            used += 32;
            hash = (at & 1) ? node_hash(sibling, hash) : node_hash(hash, sibling);
        }
        if(used != proof.size() || message_id(count, hash) != chunk.id) return std::nullopt;
        return chunk;
    } catch(const std::exception&) {
        return std::nullopt;
    }
}

void EscrowReassembler::add(const std::string& dht_key, const std::string& value) {
    const auto chunk = escrow_chunk(value);
    if(!chunk) return;
    Partial& partial = partials[chunk->id];
    partial.count = chunk->count;
    partial.data[chunk->part] = chunk->content;
    partial.keys.push_back(dht_key);
}

std::vector<std::pair<std::string, std::vector<std::string>>> EscrowReassembler::complete() const {
    std::vector<std::pair<std::string, std::vector<std::string>>> result;
    for(const auto& [id, partial] : partials) {
        if(partial.data.size() != partial.count) continue;
        std::string blob;
        for(const auto& [part, data] : partial.data) blob += data;
        result.emplace_back(blob, partial.keys);
    }
    return result;
}

}
