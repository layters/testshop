#pragma once

#include <microReticulum/Identity.h>
#include <microReticulum/Destination.h>
#include <microReticulum/Packet.h>
#include <microReticulum/Bytes.h>
#include <microReticulum/Transport.h>

#include <string>
#include <functional>
#include <cstdint>

namespace neroshop {

    class LXMFRouter {
    public:
        LXMFRouter();
        ~LXMFRouter();

        // identity: the SAME RNS::Identity your Reticulum wrapper already owns —
        // LXMF gets its own destination on this identity, distinct from your
        // "neroshop"/"node" destination.
        bool start(const RNS::Identity& identity, const std::string& display_name = "neroshop");
        void stop();

        // Announces the LXMF delivery destination so Sideband/other LXMF clients
        // can discover this node as a valid message target.
        void announce();

        // OPPORTUNISTIC send: single encrypted packet, no Link established.
        // Returns the message hash hex on successful packing/send, throws on
        // failure (unknown destination identity, etc.).
        std::string send(const std::string& destination_hash_hex,
                         const std::string& content,
                         const std::string& title = "");

        void set_message_handler(
            std::function<void(const std::string& source_hash_hex,
                               const std::string& title,
                               const std::string& content)> cb);

        std::string delivery_address() const;

        // Public for the static packet-callback trampoline — not for direct use.
        void on_packet(const RNS::Bytes& data, const RNS::Packet& packet);

    private:
        static void on_packet_static(const RNS::Bytes& data, const RNS::Packet& packet);

        static RNS::Bytes pack_payload(double timestamp, const std::string& title, const std::string& content);
        static bool unpack_payload(const RNS::Bytes& payload, double& timestamp, std::string& title, std::string& content);

        RNS::Identity identity_{RNS::Type::NONE};
        RNS::Destination delivery_destination_{RNS::Type::NONE};
        std::string display_name_;

        std::function<void(const std::string&, const std::string&, const std::string&)> message_callback_;

        static LXMFRouter* instance_; // single-instance trampoline, mirrors neroshop::Reticulum's pattern
    };

}
