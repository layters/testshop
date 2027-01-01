#include "protobuf.hpp"

#if defined(NEROSHOP_USE_PROTOBUF)
#include "image_rpc.hpp"
#include "../../version.hpp"
#include "../p2p/dht_rescode.hpp"
#include "../p2p/node.hpp"
#include "../p2p/routing_table.hpp" // neroshop_config.hpp included here
#include "../../database/database.hpp"
#include "../../network/tor_manager.hpp"

#if defined(_WIN32)
#include <winsock2.h>
#endif

#if defined(__gnu_linux__)
#include <sys/socket.h> // ::send, ::recv
#endif

namespace neroshop {

namespace rpc {

//-----------------------------------------------------------------------------

std::vector<uint8_t> protobuf_process(const std::vector<uint8_t>& request, Node& node, bool ipc_mode,
                                      const std::function<bool()>& cancelled) {
    neroshop::DhtMessage request_msg;
    neroshop::DhtMessage response_msg;
    std::string tid;
    auto serialize = [&]() {
        std::vector<uint8_t> bytes(response_msg.ByteSizeLong());
        response_msg.SerializeToArray(bytes.data(), bytes.size());
        return bytes;
    };
    auto error_reply = [&](DhtResultCode code, const std::string& message) {
        auto* error = response_msg.mutable_error();
        error->set_code(static_cast<int>(code));
        error->set_message(message);
        error->set_tid(tid);
        return serialize();
    };

    if (!request_msg.ParseFromArray(request.data(), static_cast<int>(request.size()))) {
        return error_reply(DhtResultCode::ParseError, "Parse error");
    }
    if (!request_msg.has_query()) {
        return error_reply(DhtResultCode::ParseError, "No query message");
    }

    const auto& query = request_msg.query();
    tid = query.tid();
    std::string version = NEROSHOP_DHT_VERSION;
    if (query.version() != version) {
        return error_reply(DhtResultCode::ParseError, "Version mismatch");
    }

    std::string method = query.query();
    const auto& args_map = query.args();
    const auto key_arg = args_map.find("key");
    const bool image_request = method == "get_image" || (method == "get" && key_arg != args_map.end() &&
        key_arg->second.compare(0, 6, "image:") == 0);
    std::string requester_node_id;
    if (!ipc_mode) {
        auto it = args_map.find("id");
        if (it == args_map.end()) {
            return error_reply(DhtResultCode::ParseError, "Missing id in args");
        }
        requester_node_id = it->second;
    }
    else {
        requester_node_id = node.get_id();
    }

    auto code = DhtResultCode::Success;

    // Display request message for debug purposes
    #ifdef NEROSHOP_DEBUG
    if (!image_request) std::cout << "\033[33m" << request_msg.query().DebugString() << "\033[0m\n";
    #endif
    //---------------------------------------------------------------
    // [START response]
    // Prepare response message payload
    auto* resp = response_msg.mutable_response(); // DhtMessage.msg (Response)
    // Now resp is guaranteed to exist. Use resp to set fields:
    resp->set_tid(tid);
    resp->set_version(version);
    // Set response's ResponsePayload fields
    auto* data_map = resp->mutable_response()->mutable_data(); // Response.response (ResponsePayload) -> ResponsePayload.data (map<string, string>)
    (*data_map)["id"] = node.get_id();
    
    //---------------------------------------------------------------
    // Handle methods
    if (method == "ping") {
        // Reply "version" and "id", and "tid" set above...
    }
    else if (method == "find_node") {
        auto it = args_map.find("target");
        if (it == args_map.end()) {
            code = DhtResultCode::ParseError;
        } else {
            std::string target = it->second;
            auto nodes = node.find_node(target, NEROSHOP_DHT_MAX_CLOSEST_NODES);
            
            // Get mutable ResponsePayload pointer
            auto* response_payload = resp->mutable_response(); // Response.response (ResponsePayload)
            
            // Populate repeated NodeInfo protobuf field
            for (const auto& n : nodes) {
                neroshop::NodeInfo* node_info = response_payload->add_nodes(); // Add new NodeInfo, get mutable pointer to it
                node_info->set_address(n->get_address()); // Set address field on the actual new NodeInfo inside the repeated field
                node_info->set_port(n->get_port()); // Set port field on the actual new NodeInfo inside the repeated field
            }
        }
    }
    else if (method == "get_providers") {
        auto it = args_map.find("key");
        if (it == args_map.end()) {
            code = DhtResultCode::ParseError;
        } else {
            std::string key = it->second;
            auto peers = node.get_providers(key);
            if (node.has_key(key) || node.has_key_cached(key)) {
                peers.push_front(Peer{node.get_address(), node.get_port()});
            }
            auto* response_payload = resp->mutable_response(); // Response.response (ResponsePayload)
            for (const auto& p : peers) {
                neroshop::NodeInfo* node_info = response_payload->add_nodes();
                node_info->set_address(p.address);
                node_info->set_port(p.port);
            }
        }
    }
    else if (image_request) {
        try {
            const auto listings = std::filesystem::path(get_default_database_path()) / NEROSHOP_CATALOG_FOLDER_NAME;
            auto image = images::dispatch(node, method, args_map, ipc_mode, listings, cancelled);
            if (!image.empty()) (*data_map)["value"] = std::move(image);
        } catch (const std::exception&) {
            // An unavailable file or a closed database is also a miss.
        }
        // Keep empty responses for photo misses on the peer protocol.
        if (ipc_mode && !data_map->count("value")) code = DhtResultCode::RetrieveFailed;
    }
    else if (method == "get") {
        auto it = args_map.find("key");
        if (it == args_map.end()) {
            code = DhtResultCode::ParseError;
        } else {
            std::string key = it->second;
            if (!ipc_mode || args_map.count("local") > 0) { // Only what this node has, without asking other nodes
                std::string value;
                if (!node.has_key(key)) {
                    if (node.has_key_cached(key)) {
                        value = node.get_cached(key);
                    }
                } else {
                    value = node.get(key);
                }
                if (value.empty()) {
                    return error_reply(DhtResultCode::RetrieveFailed, "Key not found");
                } else {
                    (*data_map)["value"] = value;
                }
            } else {
                if (key == "status") {
                    // Reply "id" already set above...
                    (*data_map)["connected_peers"] = std::to_string(node.get_peer_count());
                    (*data_map)["active_peers"] = std::to_string(node.get_active_peer_count());
                    (*data_map)["idle_peers"] = std::to_string(node.get_idle_peer_count());
                    (*data_map)["data_count"] = std::to_string(node.get_data_count());
                    (*data_map)["data_ram_usage"] = std::to_string(node.get_data_ram_usage());
                    (*data_map)["host"] = node.get_address();
                    (*data_map)["port"] = std::to_string(node.get_port());
                    (*data_map)["network_type"] = node.get_network_type_as_string();
                    auto tor_manager = node.get_tor_manager();
                    if(tor_manager != nullptr) {
                        (*data_map)["tor_bootstrap_percent"] = std::to_string(tor_manager->get_bootstrap_progress());
                    }

                    // Populate repeated NodeInfo protobuf field for peers
                    auto* response_payload = resp->mutable_response(); // Response.response (ResponsePayload)
                    auto peers_list = node.get_peers();
                    for (const auto& peer : peers_list) {
                        neroshop::NodeInfo* node_info = response_payload->add_nodes();
                        node_info->set_address(peer.address);
                        node_info->set_port(peer.port);
                        node_info->set_id(peer.id);
                        node_info->set_status(static_cast<int>(peer.status));
                        node_info->set_distance(peer.distance);
                    }
                    // The peer list is now in response_payload->nodes()
                } else {
                    std::string value = node.send_get(key);
                    if (value.empty()) {
                        return error_reply(DhtResultCode::RetrieveFailed, "Key not found");
                    } else {
                        (*data_map)["value"] = value;
                    }
                }
            }
        }
    }
    else if (method == "put" || (method == "set" && ipc_mode)) {
        auto it_key = args_map.find("key");
        auto it_val = args_map.find("value");
        if (it_key == args_map.end() || it_val == args_map.end()) {
            code = DhtResultCode::ParseError;
        } else {
            std::string key = it_key->second;
            std::string value = it_val->second;
            if (!ipc_mode) {
                if (!node.store(key, value)) code = DhtResultCode::StoreFailed;
            } else {
                // Save here first. A peer must not get a record that this node failed to keep.
                if (!node.store(key, value) || !node.cache(key, value)) {
                    code = DhtResultCode::StoreFailed;
                } else {
                    node.map(key, value);
                    int peers_sent = node.send_put(key, value);
                    if (peers_sent <= 0) {
                        code = DhtResultCode::StoreToSelf;
                    } else if (peers_sent < NEROSHOP_DHT_REPLICATION_FACTOR) {
                        code = DhtResultCode::StorePartial;
                    }
                    if (!Node::is_value_publishable(value)) {
                        code = DhtResultCode::Success;
                    }
                }
            }
        }
    }
    else if (method == "map") {
        auto it_key = args_map.find("key");
        auto it_val = args_map.find("value");
        if (it_key != args_map.end() && it_val != args_map.end()) {
            std::string key = it_key->second;
            std::string value = it_val->second;
            if (node.validate(key, value)) {
                node.map(key, value);
            }
        } else {
            code = DhtResultCode::ParseError;
        }
    }
    else if (method == "remove" && ipc_mode) {
        auto it_key = args_map.find("key");
        if (it_key == args_map.end()) {
            code = DhtResultCode::ParseError;
        } else {
            std::string key = it_key->second;
            if (node.has_key(key)) {
                code = (node.remove(key)) ? DhtResultCode::Success : DhtResultCode::RemoveFailed;
            }

            db::Sqlite3* database = neroshop::get_database();
            if (!database) throw std::runtime_error("database is not opened");
            if (database->get_integer_params("SELECT EXISTS(SELECT key FROM hash_table WHERE key = ?1)", {key}) == 1) {
                code = (database->execute_params("DELETE FROM hash_table WHERE key = ?1", {key}) == SQLITE_OK)
                       ? DhtResultCode::Success
                       : DhtResultCode::RemoveFailed;
            }
            if (database->get_integer_params("SELECT EXISTS(SELECT key FROM mappings WHERE key = ?1)", {key}) == 1) {
                code = (database->execute_params("DELETE FROM mappings WHERE key = ?1", {key}) == SQLITE_OK)
                       ? DhtResultCode::Success
                       : DhtResultCode::RemoveFailed;
            }
        }
    }
    else if (method == "clear" && ipc_mode) {
        code = (node.remove_all()) ? DhtResultCode::Success : DhtResultCode::RemoveFailed;
    }
    else {
        return error_reply(DhtResultCode::ParseError, "Unknown method");
    }

    if (code != DhtResultCode::Success) {
        return error_reply(code, get_dht_result_code_as_string(code));
    }
    return serialize();
    // [END response]
}

//-----------------------------------------------------------------------------

} // namespace rpc

} // namespace neroshop

#endif // NEROSHOP_USE_PROTOBUF
