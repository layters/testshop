#include "lxmf.hpp"

#include <microReticulum/Log.h>
#include <microReticulum/Utilities/OS.h>

#include <ArduinoJson.h>  // Already used by microReticulum, use this instead of MsgPack.h

//#include <MsgPack.h>  // hideakitai/MsgPack (not msgpack-c or msgpack-cxx)

#include <stdexcept>
#include <cstring>
#include <vector>

namespace neroshop {

static constexpr const char* LXMF_APP_NAME = "lxmf";
static constexpr const char* LXMF_ASPECT = "delivery";

LXMFRouter* LXMFRouter::instance_ = nullptr;

LXMFRouter::LXMFRouter() {}
LXMFRouter::~LXMFRouter() { stop(); }

bool LXMFRouter::start(const RNS::Identity& identity, const std::string& display_name) {
    try {
        instance_ = this;
        identity_ = identity;
        display_name_ = display_name;

        delivery_destination_ = RNS::Destination(
            identity_,
            RNS::Type::Destination::IN,
            RNS::Type::Destination::SINGLE,
            LXMF_APP_NAME,
            LXMF_ASPECT
        );
        delivery_destination_.set_packet_callback(&LXMFRouter::on_packet_static);
        delivery_destination_.set_proof_strategy(RNS::Type::Destination::PROVE_ALL);

        INFOF("LXMFRouter: started, delivery destination %s",
              delivery_destination_.hash().toHex().c_str());
        return true;
    }
    catch (const std::exception& e) {
        ERRORF("LXMFRouter: exception in start: %s", e.what());
        return false;
    }
}

void LXMFRouter::stop() {
    if (instance_ == this) instance_ = nullptr;
}

void LXMFRouter::announce() {
    if (!delivery_destination_) {
        throw std::runtime_error("LXMFRouter: not started");
    }

    // app_data = msgpack([display_name_utf8_or_nil, stamp_cost_or_nil])
    JsonDocument doc;
    JsonArray arr = doc.to<JsonArray>();

    if (display_name_.empty()) {
        arr.add(nullptr);
    } else {
        arr.add(display_name_);
    }
    arr.add(nullptr); // stamp_cost

    size_t size = measureMsgPack(doc);
    std::vector<uint8_t> buffer(size);
    serializeMsgPack(doc, buffer.data(), buffer.size());

    RNS::Bytes app_data(buffer.data(), buffer.size());
    delivery_destination_.announce(app_data);
}

RNS::Bytes LXMFRouter::pack_payload(double timestamp, const std::string& title, const std::string& content) {
    JsonDocument doc;
    JsonArray arr = doc.to<JsonArray>();

    arr.add(timestamp);
    arr.add(title);
    arr.add(content);
    arr.add(JsonObject());  // Empty fields map

    size_t size = measureMsgPack(doc);
    std::vector<uint8_t> buffer(size);
    serializeMsgPack(doc, buffer.data(), buffer.size());

    return RNS::Bytes(buffer.data(), buffer.size());
}

bool LXMFRouter::unpack_payload(const RNS::Bytes& payload, double& timestamp, std::string& title, std::string& content) {
    JsonDocument doc;

    DeserializationError err = deserializeMsgPack(doc, payload.data(), payload.size());
    if (err) return false;

    JsonArray arr = doc.as<JsonArray>();
    if (arr.size() < 3) return false;

    timestamp = arr[0].as<double>();
    title = arr[1].as<std::string>();
    content = arr[2].as<std::string>();

    return true;
}

std::string LXMFRouter::send(const std::string& destination_hash_hex,
                              const std::string& content,
                              const std::string& title) {
    if (!delivery_destination_) {
        throw std::runtime_error("LXMFRouter: not started");
    }

    RNS::Bytes dest_hash;
    dest_hash.assignHex(destination_hash_hex.c_str());

    RNS::Bytes source_hash = delivery_destination_.hash();

    double timestamp = RNS::Utilities::OS::time();
    RNS::Bytes payload = pack_payload(timestamp, title, content);

    // hashed_part = dest_hash(16) || source_hash(16) || payload
    RNS::Bytes hashed_part;
    hashed_part << dest_hash << source_hash << payload;

    // message_id = SHA256(hashed_part)
    RNS::Bytes message_id = RNS::Identity::full_hash(hashed_part);

    // signed_part = hashed_part || message_id
    RNS::Bytes signed_part;
    signed_part << hashed_part << message_id;

    // signature = Ed25519Sign(signed_part)
    RNS::Bytes signature = identity_.sign(signed_part);

    // packed = dest_hash || source_hash || signature || payload
    RNS::Bytes packed;
    packed << dest_hash << source_hash << signature << payload;

    RNS::Identity dest_identity = RNS::Identity::recall(dest_hash);
    if (!dest_identity) {
        throw std::runtime_error("LXMFRouter: no known identity for destination (no announce received yet?)");
    }

    RNS::Destination out_destination(
        dest_identity,   // recipient's identity, recalled from a received announce
        RNS::Type::Destination::OUT,
        RNS::Type::Destination::SINGLE,
        dest_hash
    );

    RNS::Packet packet(out_destination, packed);
    packet.pack();
    if (!packet.send()) {
        throw std::runtime_error("LXMFRouter: send failed (no path to destination?)");
    }

    return message_id.toHex();
}

void LXMFRouter::on_packet_static(const RNS::Bytes& data, const RNS::Packet& packet) {
    if (instance_) instance_->on_packet(data, packet);
}

void LXMFRouter::on_packet(const RNS::Bytes& data, const RNS::Packet& /*packet*/) {
    // packed = dest_hash(16) || source_hash(16) || signature(64) || payload(remainder)
    if (data.size() < 16 + 16 + 64) {
        WARNING("LXMFRouter: received packet too short to be valid LXMF");
        return;
    }

    RNS::Bytes dest_hash = data.mid(0, 16);
    RNS::Bytes source_hash = data.mid(16, 16);
    RNS::Bytes signature = data.mid(32, 64);
    RNS::Bytes payload = data.mid(96);

    // Recompute and verify signature
    RNS::Bytes hashed_part;
    hashed_part << dest_hash << source_hash << payload;
    RNS::Bytes message_id = RNS::Identity::full_hash(hashed_part);
    RNS::Bytes signed_part;
    signed_part << hashed_part << message_id;

    RNS::Identity source_identity = RNS::Identity::recall(source_hash);
    if (!source_identity) {
        WARNING("LXMFRouter: unknown source identity, cannot verify signature — dropping message");
        return;
    }

    bool valid = source_identity.validate(signature, signed_part);
    if (!valid) {
        WARNING("LXMFRouter: signature validation failed — dropping message");
        return;
    }

    double timestamp;
    std::string title, content;
    if (!unpack_payload(payload, timestamp, title, content)) {
        WARNING("LXMFRouter: failed to unpack LXMF payload");
        return;
    }

    if (message_callback_) {
        message_callback_(source_hash.toHex(), title, content);
    }
}

void LXMFRouter::set_message_handler(
    std::function<void(const std::string&, const std::string&, const std::string&)> cb) {
    message_callback_ = std::move(cb);
}

std::string LXMFRouter::delivery_address() const {
    return delivery_destination_ ? delivery_destination_.hash().toHex() : "";
}

}
