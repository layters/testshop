// Exercise the real message, stock and signing paths up to the IPC boundary.
#define NEROSHOP_RSA_DEFAULT_BITS 2048
#define NEROSHOP_USE_PROTOBUF
namespace crypto {
std::string rsa_public_encrypt(std::string, std::string s) { return "encrypted " + s; }
std::string sha3_256(std::string) { return "hash"; }
}
namespace timestamp {
std::string get_current_utc_timestamp() { return "today"; }
}
std::string base64_encode(std::string s) { return s; }
struct Message { std::string sender_id, recipient_id, content, signature; };
struct Serializer {
    static std::pair<std::string, std::string> serialize(const Message& m) {
        return {m.recipient_id, m.signature};
    }
    static std::pair<std::string, std::string> sign(const std::string&, const Wallet&);
};
using Bytes = std::vector<uint8_t>;
struct Client {
    std::string listing, sent, updated;
    static Client* get_main_client() { static Client client; return &client; }
    void get(std::string, Bytes& out) { out.assign(listing.begin(), listing.end()); }
    void put(std::string key, std::string value, Bytes&) { assert(key == "recipient"); sent = value; }
    void set(std::string key, std::string value, Bytes&) { assert(key == "listing"); updated = value; }
    void remove(std::string, Bytes&) { assert(false); }
};
struct DhtMessage {
    std::map<std::string,std::string> fields;
    bool ParseFromArray(const uint8_t* data, int size) {
        if (size) fields["value"] = std::string(data, data + size);
        return true;
    }
    bool has_error() const { return false; }
    bool has_response() const { return true; }
    const DhtMessage& response() const { return *this; }
    const DhtMessage& error() const { return *this; }
    const auto& data() const { return fields; }
    std::string DebugString() const { return ""; }
};
void log_info(std::string, std::string) {}
void log_trace(std::string, std::string) {}
