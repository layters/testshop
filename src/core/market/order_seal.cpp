#include "order_seal.hpp"
#include "../protocol/p2p/signed_text.hpp"

#include "../../neroshop_config.hpp" // NEROSHOP_RSA_DEFAULT_BITS
#include "../crypto/rsa.hpp"
#include "../tools/base64.hpp"

#include <cmath>

namespace neroshop {

namespace order_seal {

// RSA-OAEP (SHA-1) takes at most key size - 42 bytes at a time
static constexpr size_t NOTES_BLOCK = NEROSHOP_RSA_DEFAULT_BITS / 8 - 42;
static constexpr size_t NOTES_MAX_BLOCKS = 2; // the order has to stay well below the DHT packet size
static constexpr size_t MAX_ORDER = 3800; // the daemon reads requests of at most 4096 bytes, with the key and the names
static const char * const AMOUNTS[] = { "subtotal", "discount", "shipping_cost", "total" };

std::string format_piconero(uint64_t amount) {
    const std::string decimals = std::to_string(amount % PICONERO_PER_XMR);
    return std::to_string(amount / PICONERO_PER_XMR) + "." + std::string(12 - decimals.size(), '0') + decimals;
}

std::optional<uint64_t> to_piconero(double xmr) {
    if(!std::isfinite(xmr) || xmr < 0.0 || xmr > MAX_XMR) return std::nullopt;
    return static_cast<uint64_t>(std::round(xmr * static_cast<double>(PICONERO_PER_XMR)));
}

static double to_xmr(uint64_t piconero) {
    return static_cast<double>(piconero) / static_cast<double>(PICONERO_PER_XMR);
}

std::string signed_text(const nlohmann::json& order) {
    nlohmann::json copy = order;
    copy.erase("signature");
    return "neroshop:order:1\n" + copy.dump(); // object keys are sorted, so this is stable
}

std::string seal(nlohmann::json& order, const std::string& seller_public_key, const Signer& signer, uint64_t minimum) {
    if(!signer) return "no wallet to sign the order with";
    nlohmann::json sealed = order;

    uint64_t amounts[4] = {};
    for(int i = 0; i < 3; i++) { // the total is derived from the other three
        const auto value = to_piconero(sealed.value(AMOUNTS[i], -1.0));
        if(!value) return std::string("invalid amount: ") + AMOUNTS[i];
        amounts[i] = *value;
    }
    // Each part is at most 1.8e19, so compare before adding
    if(amounts[2] > UINT64_MAX - amounts[0]) return "the order total is too large";
    if(amounts[1] > amounts[0] + amounts[2]) return "the discount is larger than the order";
    amounts[3] = amounts[0] - amounts[1] + amounts[2];
    if(amounts[3] < minimum) return "each seller's order must total at least " + format_piconero(minimum) + " XMR";
    if(amounts[3] > to_piconero(MAX_XMR).value()) return "the order total is too large";
    for(int i = 0; i < 4; i++) {
        sealed[std::string(AMOUNTS[i]) + "_piconero"] = amounts[i];
        sealed[AMOUNTS[i]] = to_xmr(amounts[i]); // old nodes only read these
    }

    const std::string notes = sealed.value("notes", "");
    if(notes.size() > NOTES_BLOCK * NOTES_MAX_BLOCKS) return "the shipping note is too long";
    sealed["notes"] = ""; // old nodes require the field
    sealed["notes_encrypted"] = nlohmann::json::array();
    if(!notes.empty() && seller_public_key.empty()) return "the public key of the seller could not be read just now, or there are several. Try again in a minute";
    for(size_t offset = 0; offset < notes.size(); offset += NOTES_BLOCK) {
        const std::string encrypted = neroshop::crypto::rsa_public_encrypt(seller_public_key, notes.substr(offset, NOTES_BLOCK));
        if(encrypted.empty()) return "could not encrypt the shipping note";
        sealed["notes_encrypted"].push_back(neroshop::base64_encode(encrypted));
    }

    if(sealed.contains("payment_option") && sealed["payment_option"] == "Finalize") sealed["direct_payment"] = "subaddress-v1";
    const std::string signature = signer(signed_text(sealed));
    if(signature.empty()) return "could not sign the order";
    sealed["signature"] = signature;
    if(sealed.dump().size() > MAX_ORDER) return "the order has too many items";
    order = std::move(sealed);
    return "";
}

static bool has_sealed_fields(const nlohmann::json& order) {
    if(order.contains("notes_encrypted")) return true;
    for(const char * name : AMOUNTS) {
        if(order.contains(std::string(name) + "_piconero")) return true;
    }
    return false;
}

bool is_shallow(const nlohmann::json& value, int levels) {
    if(!value.is_structured()) return true;
    if(levels == 0) return false;
    for(const auto& child : value) if(!is_shallow(child, levels - 1)) return false;
    return true;
}

// Old nodes and the UI read the doubles, so they must say the same as the integers
static bool amounts_are_consistent(const nlohmann::json& order) {
    uint64_t amounts[4] = {};
    for(int i = 0; i < 4; i++) {
        const std::string key = std::string(AMOUNTS[i]) + "_piconero";
        if(!order.contains(key) || !order[key].is_number_unsigned()) return false;
        if(!order.contains(AMOUNTS[i]) || !order[AMOUNTS[i]].is_number()) return false;
        amounts[i] = order[key].get<uint64_t>();
        if(amounts[i] > to_piconero(MAX_XMR).value()) return false;
        const auto from_double = to_piconero(order[AMOUNTS[i]].get<double>());
        if(!from_double) return false;
        const uint64_t difference = (*from_double > amounts[i]) ? *from_double - amounts[i] : amounts[i] - *from_double;
        if(difference > 1 + amounts[i] / 1000000000000000ULL) return false; // precision of a double
    }
    return amounts[1] <= amounts[0] + amounts[2] && amounts[3] == amounts[0] - amounts[1] + amounts[2];
}

Status check(const nlohmann::json& order, const Verifier& verifier) {
    if(!order.is_object() || !is_shallow(order, 8)) return Status::Invalid;
    if(!order.contains("signature")) return has_sealed_fields(order) ? Status::Invalid : Status::Unsigned;
    if(!order["signature"].is_string() || !order.contains("customer_id") || !order["customer_id"].is_string()) return Status::Invalid;
    if(!amounts_are_consistent(order)) return Status::Invalid;
    if(!order.contains("notes") || order["notes"] != "") return Status::Invalid; // nothing in plain text
    if(!order.contains("notes_encrypted") || !order["notes_encrypted"].is_array()) return Status::Invalid;
    if(order["notes_encrypted"].size() > NOTES_MAX_BLOCKS) return Status::Invalid;
    for(const auto& block : order["notes_encrypted"]) {
        if(!block.is_string()) return Status::Invalid;
    }
    try {
        const bool good = verifier && verifier(signed_text(order),
            order["customer_id"].get<std::string>(), order["signature"].get<std::string>());
        return good ? Status::Signed : Status::Invalid;
    } catch(const std::exception&) { // bad address or UTF-8
        return Status::Invalid;
    }
}

std::optional<Parties> read_signed(const std::string& value, const std::string& order_id, const Verifier& verifier) {
    const auto order = nlohmann::json::parse(value, nullptr, false);
    try {
        if(!order.is_object() || order.at("id") != order_id || check(order, verifier) != Status::Signed) return std::nullopt;
        Parties parties { order.at("customer_id").get<std::string>(), order.at("items").at(0).at("seller_id").get<std::string>(),
            order.at("total_piconero").get<uint64_t>() };
        for(const auto& item : order.at("items")) if(item.at("seller_id") != parties.seller_id) return std::nullopt;
        return parties;
    } catch(const nlohmann::json::exception&) { // malformed order from the network
        return std::nullopt;
    }
}

static std::string public_key_text(const nlohmann::json& user) {
    return "neroshop:public_key:1\n" + nlohmann::json{ user.at("monero_address").get<std::string>(), user.at("created_at").get<std::string>(),
        user.at("public_key").get<std::string>() }.dump();
}

bool sign_public_key(nlohmann::json& user, const Signer& signer) {
    const std::string signature = signer ? signer(public_key_text(user)) : "";
    if(!signature.empty()) user["public_key_signature"] = signature;
    return !signature.empty();
}

bool sign_user_record(nlohmann::json& user, const Signer& signer) {
    if(!sign_public_key(user, signer)) return false;
    const std::string signature = signer(get_signed_text(user.dump()));
    if(!signature.empty()) user["signature"] = signature;
    return !signature.empty();
}

std::string agreed_public_key(const std::vector<std::string>& records, const std::string& user_id, const Verifier& verifier, bool require_signed) {
    std::string agreed, proven, newest;
    bool several = false;
    for(const auto& record : records) {
        const auto user = nlohmann::json::parse(record, nullptr, false);
        if(!user.is_object() || !user.contains("monero_address") || user["monero_address"] != user_id) continue;
        if(!user.contains("public_key") || !user["public_key"].is_string()) continue;
        const std::string key = user["public_key"].get<std::string>();
        try {
            bool signed_key = verifier && user.contains("public_key_signature") && user["public_key_signature"].is_string()
                && verifier(public_key_text(user), user_id, user["public_key_signature"].get<std::string>());
            // Mainline registration and login renewal sign the entire user record.
            // An old signature over just the account ID cannot authenticate its key.
            if(require_signed && !signed_key && verifier && user.contains("metadata") && user["metadata"] == "user"
                && user.contains("signature") && user["signature"].is_string()) {
                const auto text = get_signed_text(record);
                signed_key = !text.empty() && verifier(text, user_id, user["signature"].get<std::string>());
            }
            if(signed_key) {
                const std::string created_at = user["created_at"].get<std::string>();
                if(proven.empty() || created_at > newest) { proven = key; newest = created_at; }
                continue;
            }
        } catch(const std::exception&) {} // malformed, counts like one without
        if(!agreed.empty() && key != agreed) several = true;
        agreed = key;
    }
    if(require_signed || !proven.empty()) return proven;
    return several ? "" : agreed;
}

bool has_usual_labels(const nlohmann::json& order) {
    const auto text = [&](const char * field, size_t length, const std::string& allowed) {
        if(!order.contains(field) || !order[field].is_string()) return false;
        const std::string& value = order[field].get_ref<const std::string&>();
        return !value.empty() && value.size() <= length && value.find_first_not_of(allowed) == std::string::npos;
    };
    const std::string digits = "0123456789", letters = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ";
    if(!order.is_object() || !text("id", 64, digits + letters + "-") || !text("created_at", 40, digits + "-:. TZ")) return false;
    return order.contains("payment_option") && (order["payment_option"] == "Escrow" || order["payment_option"] == "Multisig" || order["payment_option"] == "Finalize");
}

std::optional<std::string> open_notes(const nlohmann::json& order, const std::string& private_key) {
    if(!order.is_object()) return std::nullopt;
    if(!order.contains("notes_encrypted")) { // old order
        if(!order.contains("notes") || !order["notes"].is_string()) return std::nullopt;
        return order["notes"].get<std::string>();
    }
    const auto& blocks = order["notes_encrypted"];
    if(!blocks.is_array() || blocks.size() > NOTES_MAX_BLOCKS) return std::nullopt;
    std::string notes;
    for(const auto& block : blocks) {
        if(!block.is_string()) return std::nullopt;
        const std::string part = neroshop::crypto::rsa_private_decrypt(private_key, neroshop::base64_decode(block.get<std::string>()));
        if(part.empty()) return std::nullopt;
        notes += part;
    }
    return notes;
}

}

}
