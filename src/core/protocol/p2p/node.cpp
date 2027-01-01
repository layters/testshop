#include "node.hpp"

//#include "../../network/reticulum.hpp"
#include "../../network/socket_compat.hpp"
#include "../../network/sam_client.hpp"
#include "../../network/socks5_client.hpp"
#include "../../network/tor_manager.hpp"
#include "../../version.hpp"
#include "routing_table.hpp"
#include "dht_rescode.hpp"
#include "key_mapper.hpp"
#include "signed_text.hpp"
#include "../../crypto/sha3.hpp"
#include "../../market/order_seal.hpp"
#include "../../wallet/monero/signature.hpp"
#include "../rpc/msgpack.hpp"
#include "../rpc/protobuf.hpp"
#include "../rpc/image_rpc.hpp"
//#include "../rpc/lxmf.hpp"
#include "../../database/database.hpp"
#include "../../tools/logger.hpp"
#include "../../tools/timestamp.hpp"
#include "../../tools/thread_pool.hpp"

#include <utils/monero_utils.h>
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
#include <wallet/monero_wallet_full.h>
#pragma GCC diagnostic pop

#include <algorithm> // std::min
#include <cerrno>
#include <csignal> // std::signal, SIGPIPE
#include <cstring> // memset
#include <future>
#include <random>
#include <iomanip> // std::set*
#include <cassert>
#include <thread>
#include <unordered_set>
#include <set>

namespace neroshop {

//-----------------------------------------------------------------------------

static std::string generate_transaction_id() {
    std::random_device rd;
    std::mt19937 gen(rd());
    std::uniform_int_distribution<std::uint32_t> dis(0, std::numeric_limits<std::uint32_t>::max());
    std::uint32_t tid = dis(gen);
    std::array<std::uint8_t, 4> tid_bytes;
    tid_bytes[0] = static_cast<std::uint8_t>((tid >> 24) & 0xFF);
    tid_bytes[1] = static_cast<std::uint8_t>((tid >> 16) & 0xFF);
    tid_bytes[2] = static_cast<std::uint8_t>((tid >> 8) & 0xFF);
    tid_bytes[3] = static_cast<std::uint8_t>(tid & 0xFF);

    std::stringstream ss;
    for (const auto& b : tid_bytes) {
        ss << std::hex << std::setw(2) << std::setfill('0') << static_cast<int>(b);
    }
    return ss.str(); // 4 characters are too few when there are many requests at once
}

//-----------------------------------------------------------------------------


Node::Node(NetworkType network_type, std::shared_ptr<neroshop::TorManager> tor_manager) : check_counter(0), start_time(std::chrono::steady_clock::now()), running(true) {
    // Set the overlay network for all nodes
    Node::network_type_ = network_type;

    switch (Node::network_type_) {
        case NetworkType::I2P: {
            // Initialiize SAM client, connecting to the SAM Bridge via TCP port (7656)
            sam_client = std::make_unique<SamClient>(SamSessionStyle::Datagram);

            // Operate a handshake with the SAM Bridge
            sam_client->hello(sam_client->get_session_socket());

            // Restore or generate public and private keys then convert base64 pubkey to b32.i2p
            sam_client->session_prepare();

            auto start = std::chrono::high_resolution_clock::now();
            sam_client->session_create(); // takes a while...
            auto end = std::chrono::high_resolution_clock::now();
            auto duration = std::chrono::duration_cast<std::chrono::milliseconds>(end - start);

            // Save i2p address
            this->i2p_address = sam_client->get_i2p_address();
            // Generate node ID from b32.i2p
            this->id = generate_node_id(this->get_i2p_address());
            // Set UDP port
            this->port_ = sam_client->get_port();

            break;
        }
        case NetworkType::Tor: {
            // Initialize Tor Socks5 client here
            socks5_client = std::make_unique<Socks5Client>("127.0.0.1", tor_manager ? tor_manager->get_socks_port() : 9050, tor_manager);
            // Save onion address
            this->tor_address = socks5_client->get_tor_address();
            // Set TCP port
            this->port_ = socks5_client->get_port();
            // Generate node ID from .onion
            this->id = generate_node_id(this->get_tor_address(), this->get_port());

            break;
        }
        /*case NetworkType::Reticulum: {
            reticulum_client = std::make_unique<Reticulum>();
            if (!reticulum_client->start()) {
                throw std::runtime_error("Failed to start Reticulum");
            }

            // Optional: reach beyond the local broadcast domain via a known seed.
            // Leave empty to rely on UDP LAN discovery only.
            const std::string seed_host = "rmap.world";
            const uint16_t seed_port = 4242;
            if (!seed_host.empty()) {
                reticulum_client->add_tcp_client(seed_host, seed_port); // test only
            }
            // crude but effective: give the async connect a moment before announcing
            std::this_thread::sleep_for(std::chrono::milliseconds(500));

            // Route inbound packets into whatever your node-level packet handler is.
            reticulum_client->set_packet_handler([this](const std::vector<uint8_t>& data) {
                this->handle_reticulum_message(data);
            });

            // Set peer discovered handler
            reticulum_client->set_peer_discovered_handler([this](const std::string& peer_hash) {
                this->handle_reticulum_peer_discovered(peer_hash);
            });

            std::string dest_hash = reticulum_client->announce("neroshop");

            lxmf_router = std::make_unique<neroshop::LXMFRouter>();
            if (!lxmf_router->start(reticulum_client->identity, "neroshop")) {
                log_warn("Failed to start LXMF router — continuing without LXMF interop");
                lxmf_router.reset();
            }
            else {
                lxmf_router->set_message_handler([this](const std::string& source_hash,
                                                        const std::string& title,
                                                        const std::string& content) {
                    this->handle_lxmf_message(source_hash, title, content);
                                                        });
                lxmf_router->announce();
                log_info("LXMF delivery address: {}", lxmf_router->delivery_address());


                // TEMPORARY test call — remove after interop test
                try {
                    std::this_thread::sleep_for(std::chrono::seconds(3)); // let announces propagate first
                    std::string msg_id = lxmf_router->send("3421c6abbafe17464b138659105d10c3", "hello from neroshop", "test");
                    log_info("LXMF test message sent, id: {}", msg_id);
                }
                catch (const std::exception& e) {
                    log_error("LXMF test send failed: {}", e.what());
                }
            }

            this->reticulum_address = dest_hash;   // new member, mirrors i2p_address/tor_address
            this->id = generate_node_id(this->reticulum_address);
            break;
        }*/

        default:
            throw std::runtime_error("Unsupported network type");
    }

    // Initialize the routing table using node ID
    if(!routing_table.get()) {
        routing_table = std::make_unique<RoutingTable>(this->get_id());
    }

    // Initialize key mapper
    if(!key_mapper.get()) {
        key_mapper = std::make_unique<KeyMapper>();
    }

    log_debug("Node: {} with ID {} created", get_address(), get_id());
}

//-----------------------------------------------------------------------------

Node::Node(const std::string& address, uint16_t port) : check_counter(0), start_time(std::chrono::steady_clock::now()), running(true) {
    // External node: just set address, port, and ID
    switch (Node::network_type_) {
        case NetworkType::I2P: {
            this->i2p_address = address;
            this->id = generate_node_id(address);
            this->port_ = port;
            break;
        }
        case NetworkType::Tor: {
            this->tor_address = address;
            this->id = generate_node_id(address);
            this->port_ = port;
            break;
        }
        /*case NetworkType::Reticulum: {
            this->reticulum_address = address;
            this->id = generate_node_id(address);
            this->port_ = port; // unused for Reticulum, kept for signature consistency
            break;
        }*/
    }

    log_debug("Node (remote): {} with ID {} created", get_address(), get_id());
}

//-----------------------------------------------------------------------------

Node::~Node() {
    log_debug("~Node: {} destroyed", get_address());
}

//-----------------------------------------------------------------------------

NetworkType Node::network_type_ (NetworkType::I2P);

//-----------------------------------------------------------------------------

std::string Node::generate_node_id(const std::string& address, int port) {
    // We won't use port for generating a node ID since i2p and onion addresses have sufficient uniqueness
    return neroshop::crypto::sha3_256(address);
}

//-----------------------------------------------------------------------------

bool Node::join() {
    bool all_answered = true;
    log_info("{}Joining neroshop network ...{}", color_magenta, color_reset);

    std::vector<BootstrapNode> bootstrap_nodes = get_bootstrap_nodes(get_network_type());

    for (const auto& bootstrap_node : bootstrap_nodes) {
        if (!running) return true; // Do not delay the exit
        // Ping each known node to confirm that it is online - the main bootstrapping primitive. If a node replies, and if there is space in the routing table, it will be inserted.
        if (!ping(bootstrap_node.address, bootstrap_node.port)) {
            log_error("join: failed to ping bootstrap node {}", bootstrap_node.address);
            all_answered = false;
            continue;
        }

        // Send a "find_node" message to the bootstrap node and wait for a response message
        auto nodes = send_find_node(this->get_id(), bootstrap_node.address, bootstrap_node.port);
        if(nodes.empty()) {
            log_error("join: No nodes found from bootstrap node {}", bootstrap_node.address);
            all_answered = false;
            continue;
        }

        // Then add nodes to the routing table
        for (auto& node : nodes) {
            // Ping the received nodes first
            std::string node_dest = node->get_address();
            uint16_t node_port = node->get_port();
            if(!ping(node_dest, node_port)) {
                all_answered = false;
                continue; // Skip the node and continue with the next iteration
            }
            // Process the response and update the routing table if necessary
            routing_table->add_node(std::move(node));
        }
    }

    // Print the contents of the routing table
    ////routing_table->print_table();
    return all_answered;
}

//-----------------------------------------------------------------------------

void Node::join_until_connected() {
    // The first attempt can fail because Tor or I2P is still starting up, the bootstrap node is offline,
    // or the peers it knows are not reachable yet
    auto delay = std::chrono::seconds(5);
    int incomplete = 0;
    while (running) {
        const bool all_answered = join();
        // A peer that started at the same time is often not reachable yet. Without another attempt the two may
        // never get to know each other. But some peers are gone for good, so be content after about 5 minutes
        const bool joined = get_peer_count() > 0 && (all_answered || ++incomplete >= 7);
        if (!joined) {
            log_warn("join: {}, trying again in {} seconds", get_peer_count() > 0 ? "Not all peers answered" : "No peers yet", delay.count());
        }
        const auto retry_at = std::chrono::steady_clock::now() + delay;
        // Once joined, only join again if all peers were lost, which happens after 15 minutes without a network
        while (running && (joined ? get_peer_count() > 0 : std::chrono::steady_clock::now() < retry_at)) {
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
        }
        delay = joined ? std::chrono::seconds(5) : std::min(delay * 2, std::chrono::seconds(60));
        if (joined) incomplete = 0;
    }
}

// TODO: create a version of the ping-based join() called join_insert() function for storing pre-existing nodes from local database

//-----------------------------------------------------------------------------

bool Node::ping(const std::string& destination, uint16_t port) {
    return send_ping(destination, port);
}

//-----------------------------------------------------------------------------

std::vector<std::shared_ptr<Node>> Node::find_node(const std::string& target, int count) const {
    if(!routing_table.get()) {
        return {};
    }
    // Get the nodes from the routing table that are closest to the target (node id or key)
    std::vector<std::weak_ptr<Node>> closest_weak_nodes;
    try {
        closest_weak_nodes = routing_table->find_closest_nodes(target, count);
    } catch (const std::invalid_argument& e) { // target can come from the network
        log_warn("find_node: invalid target: {}", e.what());
        return {};
    }
    std::vector<std::shared_ptr<Node>> nodes;

    for (const auto& weak_node : closest_weak_nodes) {
        if (auto node = weak_node.lock()) { // Safe: avoids dangling pointers :D
            nodes.push_back(std::move(node)); // caller shares ownership
        }
    }

    return nodes;
}

//-----------------------------------------------------------------------------

// These never change, and their key is the hash of the value
static bool is_order_or_message(const std::string& value) {
    const auto json = nlohmann::json::parse(value, nullptr, false);
    return json.is_object() && json.contains("metadata") && (json["metadata"] == "order" || json["metadata"] == "message");
}

// Listings and users keep their key when they change, so theirs need not be the hash. The key of a known order
// or message holds nothing else
static bool is_misplaced(const std::string& key, const std::string& value) {
    return key != neroshop::crypto::sha3_256(value) && (is_order_or_message(value) || neroshop::get_database()->get_integer_params(
        "SELECT EXISTS(SELECT key FROM mappings WHERE key = ?1 AND content IN ('order', 'message'))", { key }) == 1);
}

//-----------------------------------------------------------------------------

bool Node::put(const std::string& key, const std::string& value) {
    // If data is a duplicate, skip it and return success (true)
    {
        std::shared_lock<std::shared_mutex> read_lock(data_mutex); // read only (shared)
        if ((data.count(key) > 0) && data[key] == value) {
            log_info("Data already exists. Skipping ...");
            return true;
        }
    }

    if(!validate(key, value)) {
        return false;
    }

    // If node has the key but the value has been altered, compare both old and new values before updating the value
    {
        std::unique_lock<std::shared_mutex> write_lock(data_mutex); // exclusive lock for both read & write
        if ((data.count(key) > 0) && data[key] != value) {
            // The key of an order or a message is its hash, so what is there now does not belong there
            if(is_order_or_message(value)) {
                data[key] = value;
                return true;
            }
            log_info("Updating value for key {} ...", key);
            return set(key, value);
        }

        data[key] = value;
        return (data.count(key) > 0);
    }
}

//-----------------------------------------------------------------------------

bool Node::store(const std::string& key, const std::string& value) {
    return put(key, value);
}

//-----------------------------------------------------------------------------

std::string Node::get(const std::string& key) const {
    std::shared_lock<std::shared_mutex> lock(data_mutex); // read only (shared)

    auto it = data.find(key);
    return (it != data.end()) ? it->second : "";
}

//-----------------------------------------------------------------------------

std::string Node::find_value(const std::string& key) const {
    return get(key);
}

//-----------------------------------------------------------------------------

bool Node::remove(const std::string& key) {
    std::unique_lock<std::shared_mutex> lock(data_mutex);

    data.erase(key);
    return (data.count(key) == 0);
}

//-----------------------------------------------------------------------------

bool Node::remove_all() {
    std::unique_lock<std::shared_mutex> lock(data_mutex);

    data.clear();
    return data.empty();
}

//-----------------------------------------------------------------------------

void Node::map(const std::string& key, const std::string& value) {
    key_mapper->add(key, value);
}

//-----------------------------------------------------------------------------

bool Node::set(const std::string& key, const std::string& value) {
    // set() is only called/used in put() and put() already has unique_lock
    // so no need to add another unique_lock !!!
    nlohmann::json json = nlohmann::json::parse(value); // Already validated in put() so we just need to parse it without checking for errors

    std::string current_value = data[key];
    nlohmann::json current_json = nlohmann::json::parse(current_value);

    // Verify that no immutable fields have been altered
    std::string metadata = json["metadata"].get<std::string>();
    if(metadata != current_json["metadata"].get<std::string>()) { log_error("set: Metadata mismatch"); return false; } // metadata is immutable
    if(metadata == "user") {
        if(!json["monero_address"].is_string()) { return false; }
        std::string user_id = json["monero_address"].get<std::string>();
        if(user_id != current_json["monero_address"].get<std::string>()) { log_error("set: User ID (Monero Primary Address) mismatch"); return false; } // monero_address is immutable
    }
    if(metadata == "listing") {
        if(!json["id"].is_string()) { return false; }
        if(!json["seller_id"].is_string()) { return false; }
        std::string listing_uuid = json["id"].get<std::string>();
        std::string seller_id = json["seller_id"].get<std::string>(); // seller_id (monero primary address)
        if(listing_uuid != current_json["id"].get<std::string>()) { log_error("set: Listing UUID mismatch"); return false; } // id is immutable
        if(seller_id != current_json["seller_id"].get<std::string>()) { log_error("set: Seller ID mismatch"); return false; } // seller_id is immutable
    }
    if(metadata == "product_rating" || metadata == "seller_rating") {
        if(!json["rater_id"].is_string()) { return false; }
        std::string rater_id = json["rater_id"].get<std::string>(); // rater_id (monero primary address)
        if(rater_id != current_json["rater_id"].get<std::string>()) { log_error("set: Rater ID mismatch"); return false; } // rater_id is immutable
    }

    // Make sure the signature has been updated
    if (json.contains("signature") && json["signature"].is_string()) {
        std::string signature = json["signature"].get<std::string>();
        if(signature == current_json["signature"].get<std::string>()) { log_error("set: Signature is outdated"); return false; }
    }

    // Note: All messages are unique and cannot be modified once created, so they should not ever be able to pass through this function
    // No "last_updated" field found in the modified value, only the current value, discard the new value (its likely outdated) - untested
    if(!json.contains("last_updated") && current_json.contains("last_updated")) {
        log_info("Value for key {} is already up to date", key);
        return true;
    }
    // Compare "last_updated" field of modified value and current value - untested
    if(json.contains("last_updated") && json["last_updated"].is_string()) {
        std::string last_updated = json["last_updated"].get<std::string>();

        // Check if current value has a last_updated field too
        if(current_json.contains("last_updated") && current_json["last_updated"].is_string()) {
            std::string current_last_updated = current_json["last_updated"].get<std::string>();
            // Compare the new json's last_updated timestamp with the current json's own
            // And choose whichever has the most recent timestamp then exit the function
            std::string most_recent_timestamp = neroshop::timestamp::get_most_recent_timestamp(last_updated, current_last_updated);
            // If this node has the up-to-date value, return true as there is no need to update
            if(most_recent_timestamp == current_last_updated) {
                log_info("Value for key {} is already up to date", key);
                return true;
            }
        }
        // If current value does not have a last_updated field
        // then it means it's probably outdated, so do nothing.
        // It will be replaced with the new value at the end of the scope
    }

    data[key] = value;
    return (data.count(key) > 0); // boolean
}

//-----------------------------------------------------------------------------

void Node::add_provider(const std::string& data_hash, const Peer& peer) {
    std::unique_lock<std::shared_mutex> lock(providers_mutex);

    // Check if the data_hash is already in the providers map
    auto it = providers.find(data_hash);
    if (it != providers.end()) {
        // If the data_hash is already in the map, check for duplicates
        for (const auto& existing_peer : it->second) {
            if (existing_peer.address == peer.address) {
                // Peer with the same address and port already exists, so don't add it again
                log_info("Provider ({}{}{}) for hash ({}) already exists", "\033[36m", peer.address, color_reset, data_hash);
                return;
            }
        }
        // If the data_hash is already in the map, add the peer to the vector of peers
        it->second.push_back(peer);
        //std::cout << "Provider (\033[36m" << peer.address + ":" + std::to_string(peer.port) << "\033[0m) for hash (" << data_hash << ") has been added" << std::endl;
    } else {
        // If the data_hash is not in the map, create a new vector of peers and add the peer
        providers.emplace(data_hash, std::deque<Peer>{peer});
        //std::cout << "Provider (\033[36m" << peer.address + ":" + std::to_string(peer.port) << "\033[0m) for hash (" << data_hash << ") has been added (0)" << std::endl;
    }
}

//-----------------------------------------------------------------------------

void Node::remove_providers(const std::string& data_hash) {
    std::unique_lock<std::shared_mutex> lock(providers_mutex);

    // Find the data_hash entry in the providers map
    auto it = providers.find(data_hash);
    if (it != providers.end()) {
        // If the data_hash exists, remove the entry from the map
        providers.erase(it);
    }
}

//-----------------------------------------------------------------------------

void Node::remove_provider(const std::string& data_hash, const std::string& address, uint16_t port) {
    std::unique_lock<std::shared_mutex> lock(providers_mutex);

    // Find the data_hash entry in the providers map
    auto it = providers.find(data_hash);
    if (it != providers.end()) {
        // Iterate through the vector of providers for the data_hash
        auto& peers = it->second;
        for (auto peer_it = peers.begin(); peer_it != peers.end(); ) {
            if (peer_it->address == address && peer_it->port == port) {
                // If the address match, remove the provider from the vector
                peer_it = peers.erase(peer_it);
            } else {
                ++peer_it;
            }
        }

        // If the vector becomes empty after removing the provider, remove the entry from the map
        if (peers.empty()) {
            providers.erase(it);
        }
    }
}

//-----------------------------------------------------------------------------

std::deque<Peer> Node::get_providers(const std::string& data_hash) const {
    std::shared_lock<std::shared_mutex> lock(providers_mutex); // read only (shared)

    std::deque<Peer> peers = {};
    // Check if data_hash is in providers
    auto data_hash_it = providers.find(data_hash);
    if (data_hash_it != providers.end()) {
        // If data_hash is in providers, get the vector of peers
        peers = data_hash_it->second;
    }

    return peers;
}

//-----------------------------------------------------------------------------

void Node::persist_routing_table(const std::string& address, uint16_t port) {
    if(!is_hardcoded()) return; // Regular nodes cannot run this function (for now)

    db::Sqlite3 * database = neroshop::get_database();
    if(!database) throw std::runtime_error("database is not opened");

    database->execute("CREATE TABLE IF NOT EXISTS routing_table("
        "address TEXT, port INTEGER, UNIQUE(address, port));");

    database->execute_params("INSERT INTO routing_table (address, port) VALUES (?1, ?2);", { address, std::to_string(port) });
}

//-----------------------------------------------------------------------------

void Node::rebuild_routing_table() {
    if(!is_hardcoded()) return; // Regular nodes cannot run this function (for now)

    db::Sqlite3 * database = neroshop::get_database();
    if(!database) throw std::runtime_error("database is not opened");
    if(!database->table_exists("routing_table")) return; // Table does not exist, exit function

    // Lock only for raw handle usage
    std::vector<std::pair<std::string, uint16_t>> addresses_and_ports;

    {
        if (database->is_mutex_enabled()) std::lock_guard<std::mutex> db_lock(database->get_mutex());
        // Prepare statement
        std::string command = "SELECT address, port FROM routing_table;";
        sqlite3_stmt * stmt = nullptr;
        if(sqlite3_prepare_v2(database->get_handle(), command.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
            log_error("sqlite3_prepare_v2: {}", std::string(sqlite3_errmsg(database->get_handle())));
            return;
        }
        // Check if there is any data returned by the statement
        assert(sqlite3_column_count(stmt) > 0);
        if(sqlite3_column_count(stmt) > 0) {
            log_info("{}Rebuilding routing table from backup ...{}", "\033[35;1m", color_reset);
        }
        // Get all table values row by row
        while(sqlite3_step(stmt) == SQLITE_ROW) {
            const char* address_cstr = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 0));
            int port_int = sqlite3_column_int(stmt, 1);

            if (address_cstr == nullptr) continue;

            std::string address(address_cstr);
            uint16_t port = static_cast<uint16_t>(port_int);
            log_trace("SQLite rows: {}:{}", address, port); // temporary

            addresses_and_ports.emplace_back(std::make_pair(address, port));
        }
        // Finalize statement
        sqlite3_finalize(stmt);
    } // Mutex released here

    // Now safe to call public API methods like execute_params()
    for (const auto& [address, port] : addresses_and_ports) {
        auto result = ping_peer(address, port);
        if (result == PingResult::Error) continue;
        if (result == PingResult::NoReply) {
            log_error("rebuild_routing_table: failed to ping node {}:{}", address, port);
            database->execute_params("DELETE FROM routing_table WHERE address = ?1 AND port = ?2;", { address, std::to_string(port) });
            continue;
        }

        auto node = std::make_unique<Node>(address, port);
        if(!node->is_hardcoded()) {
            routing_table->add_node(std::move(node));
        }
    }
}

//-----------------------------------------------------------------------------

// Three times the wait for one reply (NEROSHOP_DHT_RECV_TIMEOUT)
static constexpr std::chrono::seconds TOR_SILENCE_LIMIT{15};

std::weak_ptr<Socks5Client> Node::send_query(const std::string& destination, uint16_t port,
        const std::vector<uint8_t>& payload, std::optional<std::chrono::steady_clock::time_point> image_deadline,
        const std::function<bool()>& stopped) {
    auto network_type = get_network_type();
    switch (network_type) {
        case NetworkType::I2P: {
            if(!sam_client) throw std::runtime_error("SAM client is not connected");
            if(sam_client->get_socket() < 0) throw std::runtime_error("SAM client socket is closed");
            if(!sam_client->is_session_alive()) throw std::runtime_error("SAM session is closed");

            // Resolves b32.i2p addresses, then sends the datagram to the SAM UDP bridge (port 7655)
            // Only one lookup: queries go to several peers in turn, and any of them may be offline
            sam_client->datagram_send(destination, payload, std::chrono::milliseconds(SAM_DEFAULT_LOOKUP_TIMEOUT));

            log_info("SENT datagram to {}", destination);
            return {};
        }
        case NetworkType::Tor: {
            // Unlike UDP where we ::sendto() right away without any connections, in TCP we have to connect to a client before we can send payloads to them
            std::vector<uint8_t> framed_payload = frame_tor_message(payload);

            // Record a deadline only for a live stream. Failed connections to
            // previously unknown providers must not grow the silence map.
            std::function<bool()> cancel;
            if (image_deadline) cancel = [&] {
                return (stopped && stopped()) || std::chrono::steady_clock::now() >= *image_deadline;
            };
            std::shared_ptr<Socks5Client> client;
            // Start waiting once the frame is out. An earlier reply could
            // arrive while we're still in line to write.
            const auto sent = [&] {
                const auto silent = std::chrono::steady_clock::now() + TOR_SILENCE_LIMIT;
                auto& reconnect = tor_unanswered.try_emplace(destination, silent).first->second;
                if (image_deadline) reconnect = std::max(reconnect, *image_deadline);
            };
            {
                std::scoped_lock lock(tor_peers_mutex);
                const auto now = std::chrono::steady_clock::now();
                auto it = tor_peers.find(destination);
                // Tor accepts what we write even if the circuit behind the connection is gone, and may take
                // many minutes to close it. So a peer that stays silent gets a new connection
                const auto waiting = tor_unanswered.find(destination);
                if (it != tor_peers.end() && waiting != tor_unanswered.end() && now > waiting->second && !tor_busy(destination)) {
                    log_warn("No answer from {}, connecting again", destination);
                    drop_tor_peer(destination);
                    it = tor_peers.end();
                }
                if (it != tor_peers.end()) client = it->second;
                else tor_unanswered.erase(destination);
            }
            if (client) {
                try {
                    client->send(framed_payload.data(), framed_payload.size(), 0, cancel);
                    std::scoped_lock lock(tor_peers_mutex);
                    auto it = tor_peers.find(destination);
                    if (it != tor_peers.end() && it->second == client) sent();
                    return client;
                } catch (const std::exception& e) {
                    if (cancel && cancel()) throw;
                    log_warn("Dead Tor peer {}: {}", destination, e.what());
                    std::scoped_lock lock(tor_peers_mutex);
                    auto it = tor_peers.find(destination);
                    if (it != tor_peers.end() && it->second == client) drop_tor_peer(destination);
                }
            }

            // Step 1: Create and connect
            // If not already connected to this .onion, connect now
            auto tm = socks5_client ? socks5_client->get_tor_manager() : nullptr;
            client = std::make_shared<Socks5Client>("127.0.0.1", tm ? tm->get_socks_port() : 9050);
            try {
                client->connect(destination.c_str(), port, cancel);
            } catch (const std::exception& e) {
                log_error("send_query: Failed to connect to Tor peer {}:{}: {}", destination, port, e.what());
                if (image_deadline) throw;
                return {};
            }

            // Step 2: Send message while client is still valid
            // Send out the framed payload data
            ssize_t bytes_sent = client->send(framed_payload.data(), framed_payload.size(), 0, cancel);
            if (bytes_sent < 0) {
                throw std::runtime_error("Failed to send framed payload to Tor peer");
            }

            // Step 3: Publish the connection only after sending the first frame.
            {
                std::scoped_lock lock(tor_peers_mutex);
                // If another thread connected to the same peer in the meantime, keep both: a reply may still arrive on either one
                if (!tor_peers.try_emplace(destination, client).second) {
                    tor_peers["outgoing_" + std::to_string(++tor_connection_count)] = client;
                } else sent();
            } // Mutex released here

            log_info("SENT framed payload to {}:{}", destination, port);
            return client;
        }
        /*case NetworkType::Reticulum: {
            if (!reticulum_client) throw std::runtime_error("Reticulum client is not initialized");
            reticulum_client->send(destination, payload);
            log_info("SENT packet to {} via Reticulum", destination);
            return;
        }*/
        default:
            log_warn("send_query: Unsupported network type: {}", static_cast<int>(network_type));
            return {};
    }
}

//-----------------------------------------------------------------------------

std::vector<uint8_t> Node::frame_tor_message(const std::vector<uint8_t>& payload) const {
    std::string sender_onion = get_address();
    if (neroshop::string_tools::ends_with(sender_onion, ".onion")) {
        sender_onion = sender_onion.substr(0, 56); // Strip the ".onion" suffix
    }
    assert(sender_onion.length() == 56);//if (sender_onion.length() != 56) throw std::runtime_error("Invalid onion address length");

    // Frame the message: [4-byte length prefix][56-byte .onion address][2-byte port][payload]
    uint32_t total_len = static_cast<uint32_t>(56 + 2 + payload.size()); // onion + port + payload
    uint32_t msg_len = htonl(total_len);
    std::vector<uint8_t> framed_payload;
    framed_payload.reserve(4 + total_len);
    framed_payload.insert(framed_payload.end(), reinterpret_cast<uint8_t*>(&msg_len), reinterpret_cast<uint8_t*>(&msg_len) + 4);
    framed_payload.insert(framed_payload.end(), sender_onion.begin(), sender_onion.end());
    uint16_t sender_port = htons(get_port());
    framed_payload.insert(framed_payload.end(), reinterpret_cast<uint8_t*>(&sender_port), reinterpret_cast<uint8_t*>(&sender_port) + 2);
    framed_payload.insert(framed_payload.end(), payload.begin(), payload.end());
    return framed_payload;
}

//-----------------------------------------------------------------------------

void Node::drop_tor_peer(std::string peer) {
    auto it = tor_peers.find(peer);
    if (it == tor_peers.end()) return;
    // Another thread may be about to write to it. Nobody would read the answer.
    it->second->retire();
    tor_peers.erase(it);
    tor_buffers.erase(peer);
    tor_unanswered.erase(peer);
}

//-----------------------------------------------------------------------------

bool Node::send_tor_reply(const std::weak_ptr<Socks5Client>& connection, const std::vector<uint8_t>& payload) {
    // The reader captured this exact stream. A replacement can have the
    // same address or fd. Keep the original alive through the entire write.
    auto client = connection.lock();
    if (!client) return false;
    auto frame = frame_tor_message(payload);
    try {
        return client->send(frame.data(), frame.size(), 0) == static_cast<ssize_t>(frame.size());
    } catch (const std::exception& e) {
        log_warn("send_tor_reply: {}", e.what());
        return false;
    }
}

//-----------------------------------------------------------------------------

bool Node::send_ping(const std::string& destination, uint16_t port) {
    return ping_peer(destination, port) == PingResult::Pong;
}

Node::PingResult Node::ping_peer(const std::string& destination, uint16_t port) {
    // Generate transaction ID
    std::string transaction_id = generate_transaction_id();

    // Create the ping message
    //-----------------------------------------------------------
    // Old nlohmann-json version
    //-----------------------------------------------------------
    /*nlohmann::json query_object;
    query_object["tid"] = transaction_id;
    query_object["query"] = "ping";
    query_object["args"]["id"] = this->get_id();
    query_object["args"]["port"] = get_port();
    query_object["version"] = std::string(NEROSHOP_DHT_VERSION);
    auto ping_message = nlohmann::json::to_msgpack(query_object);*/

    //-----------------------------------------------------------
    // Transition from nlohmann-json to msgpack-cxx
    //-----------------------------------------------------------
    /*// Build the args map (using std::map with std::string key and msgpack::object as value)
    std::map<std::string, msgpack::object> args_map;
    args_map["id"] = msgpack::object(this->get_id());
    args_map["port"] = msgpack::object(get_port());

    // Build the query map
    std::map<std::string, msgpack::object> query_object;
    query_object["tid"] = msgpack::object(transaction_id);
    query_object["query"] = msgpack::object("ping");
    query_object["args"] = msgpack::object(args_map);
    query_object["version"] = msgpack::object(std::string(NEROSHOP_DHT_VERSION));

    // Serialize with msgpack-c
    msgpack::sbuffer sbuf;
    msgpack::pack(sbuf, query_object);

    // Create message byte vector
    std::vector<uint8_t> ping_message(sbuf.data(), sbuf.data() + sbuf.size());*/

    //-----------------------------------------------------------
    // msgpack-c packing replacement for msgpack-cxx portion
    //-----------------------------------------------------------
    #if defined(NEROSHOP_USE_MSGPACK)
    msgpack_sbuffer sbuf;
    msgpack_sbuffer_init(&sbuf);

    msgpack_packer pk;
    msgpack_packer_init(&pk, &sbuf, msgpack_sbuffer_write);

    // Pack a map with 4 key-value pairs: tid, query, args, version
    msgpack_pack_map(&pk, 4);

    // "tid": transaction_id
    msgpack_pack_str(&pk, 3);
    msgpack_pack_str_body(&pk, "tid", 3);
    msgpack_pack_str(&pk, transaction_id.size());
    msgpack_pack_str_body(&pk, transaction_id.data(), transaction_id.size());

    // "query": "ping"
    msgpack_pack_str(&pk, 5);
    msgpack_pack_str_body(&pk, "query", 5);
    msgpack_pack_str(&pk, 4);
    msgpack_pack_str_body(&pk, "ping", 4);

    // "args": map { "id": this->get_id(), "port": get_port() }
    msgpack_pack_str(&pk, 4);
    msgpack_pack_str_body(&pk, "args", 4);
    msgpack_pack_map(&pk, 2);

    // "id": this->get_id()
    std::string node_id = this->get_id();
    msgpack_pack_str(&pk, 2);
    msgpack_pack_str_body(&pk, "id", 2);
    msgpack_pack_str(&pk, node_id.size());
    msgpack_pack_str_body(&pk, node_id.data(), node_id.size());

    // "port": get_port()
    msgpack_pack_str(&pk, 4);
    msgpack_pack_str_body(&pk, "port", 4);
    msgpack_pack_uint16(&pk, get_port());

    // "version": NEROSHOP_DHT_VERSION
    std::string version = std::string(NEROSHOP_DHT_VERSION);
    msgpack_pack_str(&pk, 7);
    msgpack_pack_str_body(&pk, "version", 7);
    msgpack_pack_str(&pk, version.size());
    msgpack_pack_str_body(&pk, version.data(), version.size());

    // Create std::vector<uint8_t> from sbuf data for sending
    std::vector<uint8_t> ping_message(sbuf.data, sbuf.data + sbuf.size);

    // Clean up msgpack buffer
    msgpack_sbuffer_destroy(&sbuf);
    #endif

    //-----------------------------------------------------------
    #if defined(NEROSHOP_USE_PROTOBUF)
    // Build Query sub-message
    neroshop::Query query;
    query.set_tid(transaction_id);
    query.set_query("ping");
    query.set_version(NEROSHOP_DHT_VERSION);
    auto* args_map = query.mutable_args();
    (*args_map)["id"] = get_id();
    (*args_map)["port"] = std::to_string(get_port());

    // Wrap into main message
    neroshop::DhtMessage msg;
    *msg.mutable_query() = query;

    // Serialize to bytes
    std::vector<uint8_t> ping_message(msg.ByteSizeLong());
    msg.SerializeToArray(ping_message.data(), ping_message.size());
    #endif

    //-----------------------------------------------------------

    // ALL send_query functions should ONLY send and NEVER read - that job is for the run() function
    // which runs the main loop for listening and replying to query requests

    // Setup promise/future
    std::promise<std::vector<uint8_t>> promise;
    std::future<std::vector<uint8_t>> future = promise.get_future();

    {
        std::scoped_lock lock(pending_mutex); // equivalent to std::lock_guard<std::mutex> lock(pending_mutex); but is the more modern and recommended approach in C++17
        pending_requests[transaction_id] = std::move(promise);
    }


    // Send the query
    try {
        send_query(destination, port, ping_message);
    } catch(const std::exception& e) {
        log_error("send_query: {}", e.what());
        std::scoped_lock lock(pending_mutex);
        pending_requests.erase(transaction_id);
        return PingResult::NoReply;
    }

    // Wait for a response
    auto start = std::chrono::steady_clock::now();
    if (future.wait_for(std::chrono::milliseconds(NEROSHOP_DHT_PING_TIMEOUT)) != std::future_status::ready) {
        log_warn("send_ping: Timeout occurred. No response received for transaction ID: {}", transaction_id);
        std::scoped_lock lock(pending_mutex);
        pending_requests.erase(transaction_id);
        return PingResult::NoReply;
    }
    auto end = std::chrono::steady_clock::now();
    auto rtt = std::chrono::duration_cast<std::chrono::milliseconds>(end - start).count();
    log_debug("Ping RTT to {}: {} ms", destination, rtt);

    // Get the result
    std::vector<uint8_t> pong_message = future.get();

    #if defined(NEROSHOP_USE_PROTOBUF)
    DhtMessage pong;
    if (!pong.ParseFromArray(pong_message.data(), pong_message.size()) || !pong.has_response()) {
        return PingResult::Error;
    }
    #endif
    return PingResult::Pong;
}

//-----------------------------------------------------------------------------

std::vector<std::unique_ptr<Node>> Node::send_find_node(const std::string& target, const std::string& destination, uint16_t port) {
    // Generate transaction ID
    std::string transaction_id = generate_transaction_id();

    //-----------------------------------------------------------
    // Old nlohmann-json version
    //-----------------------------------------------------------
    /*nlohmann::json query_object;
    query_object["tid"] = transaction_id;
    query_object["query"] = "find_node";
    query_object["args"]["id"] = this->get_id();
    query_object["args"]["target"] = target;
    query_object["version"] = std::string(NEROSHOP_DHT_VERSION);
    auto find_node_message = nlohmann::json::to_msgpack(query_object);*/

    //-----------------------------------------------------------
    // Transition from nlohmann-json to msgpack-c
    //-----------------------------------------------------------
    #if defined(NEROSHOP_USE_MSGPACK)
    msgpack_sbuffer sbuf;
    msgpack_sbuffer_init(&sbuf);

    msgpack_packer pk;
    msgpack_packer_init(&pk, &sbuf, msgpack_sbuffer_write);

    // Pack map with 4 key-value pairs: tid, query, args, version
    msgpack_pack_map(&pk, 4);

    // "tid": transaction_id
    msgpack_pack_str(&pk, 3);
    msgpack_pack_str_body(&pk, "tid", 3);
    msgpack_pack_str(&pk, transaction_id.size());
    msgpack_pack_str_body(&pk, transaction_id.data(), transaction_id.size());

    // "query": "find_node"
    msgpack_pack_str(&pk, 5);
    msgpack_pack_str_body(&pk, "query", 5);
    msgpack_pack_str(&pk, 9);
    msgpack_pack_str_body(&pk, "find_node", 9);

    // "args": map{ "id": this->get_id(), "target": target }
    msgpack_pack_str(&pk, 4);
    msgpack_pack_str_body(&pk, "args", 4);
    msgpack_pack_map(&pk, 2);

    // "id": this->get_id()
    std::string node_id = this->get_id();
    msgpack_pack_str(&pk, 2);
    msgpack_pack_str_body(&pk, "id", 2);
    msgpack_pack_str(&pk, node_id.size());
    msgpack_pack_str_body(&pk, node_id.data(), node_id.size());

    // "target": target
    msgpack_pack_str(&pk, 6);
    msgpack_pack_str_body(&pk, "target", 6);
    msgpack_pack_str(&pk, target.size());
    msgpack_pack_str_body(&pk, target.data(), target.size());

    // "version": NEROSHOP_DHT_VERSION string
    std::string version = std::string(NEROSHOP_DHT_VERSION);
    msgpack_pack_str(&pk, 7);
    msgpack_pack_str_body(&pk, "version", 7);
    msgpack_pack_str(&pk, version.size());
    msgpack_pack_str_body(&pk, version.data(), version.size());

    // Create vector from sbuf data
    std::vector<uint8_t> find_node_message(sbuf.data, sbuf.data + sbuf.size);

    // Clean up msgpack buffer
    msgpack_sbuffer_destroy(&sbuf);
    #endif

    //-----------------------------------------------------------
    #if defined(NEROSHOP_USE_PROTOBUF)
    // Build Query protobuf message
    neroshop::Query query;
    query.set_tid(transaction_id);
    query.set_query("find_node");
    query.set_version(NEROSHOP_DHT_VERSION);
    auto* args_map = query.mutable_args();
    (*args_map)["id"] = this->get_id();
    (*args_map)["target"] = target;

    // Wrap Query in top-level DhtMessage
    neroshop::DhtMessage msg;
    *msg.mutable_query() = query;

    // Serialize to vector<uint8_t>
    std::vector<uint8_t> find_node_message(msg.ByteSizeLong());
    msg.SerializeToArray(find_node_message.data(), find_node_message.size());
    #endif

    //-----------------------------------------------------------

    // Create a promise/future to handle the result of the query
    std::promise<std::vector<uint8_t>> promise;
    std::future<std::vector<uint8_t>> future = promise.get_future();

    // Store the promise in the pending requests map
    {
        std::scoped_lock lock(pending_mutex);
        pending_requests[transaction_id] = std::move(promise);
    }

    // Send the query
    try {
        send_query(destination, port, find_node_message);
    } catch (const std::exception& e) {
        log_error("send_query: {}", e.what());
        std::scoped_lock lock(pending_mutex);
        pending_requests.erase(transaction_id);
        return {}; // Return an empty vector on failure
    }

    // Wait for the response
    if (future.wait_for(std::chrono::milliseconds(NEROSHOP_DHT_RECV_TIMEOUT)) != std::future_status::ready) {
        log_warn("send_find_node: Timeout occurred. No response received for transaction ID: {}", transaction_id);
        std::scoped_lock lock(pending_mutex);
        pending_requests.erase(transaction_id);
        return {}; // Return an empty vector if there was a timeout
    }

    // Get the result (the response message)
    std::vector<uint8_t> nodes_message = future.get();

    const char* buffer = reinterpret_cast<const char*>(nodes_message.data());
    size_t buffer_size = nodes_message.size();

    std::vector<std::unique_ptr<Node>> nodes;

    //-----------------------------------------------------------
    // Old nlohmann-json version
    //-----------------------------------------------------------
    // Process the nodes from the response
    /*if (nodes_message.contains("response") && nodes_message["response"].contains("nodes")) {
        for (auto& node_json : nodes_message["response"]["nodes"]) {
            if (node_json.contains("address")) {
                std::string node_addr = node_json["address"];
                uint16_t node_port = node_json["port"];
                auto node = std::make_unique<Node>(node_addr, node_port);
                if (!routing_table->has_node(node->get_id())) { // add node to vector only if it's not in our routing table yet
                    nodes.push_back(std::move(node));
                }
            }
        }
    }*/

    //-----------------------------------------------------------
    // Transition from nlohmann-json to msgpack-c
    //-----------------------------------------------------------
    #if defined(NEROSHOP_USE_MSGPACK)
    // Unpack response MessagePack bytes
    msgpack_unpacked msg;
    msgpack_unpacked_init(&msg);

    bool unpack_success = msgpack_unpack_next(&msg, buffer, buffer_size, NULL);
    if (!unpack_success) {
        printf("Failed to unpack data\n");
        msgpack_unpacked_destroy(&msg);
        return {};
    }

    const msgpack_object* root = &msg.data;
    if (root->type != MSGPACK_OBJECT_MAP) {
        printf("Root object is not a map\n");
        msgpack_unpacked_destroy(&msg);
        return {};
    }

    // Extract "response" map
    const msgpack_object* resp_obj = rpc::msgpack_find(root, "response");
    if (!resp_obj || resp_obj->type != MSGPACK_OBJECT_MAP)
        return {};

    // Extract "nodes" array inside response
    const msgpack_object* nodes_obj = rpc::msgpack_find(resp_obj, "nodes");
    if (!nodes_obj || nodes_obj->type != MSGPACK_OBJECT_ARRAY) {
        msgpack_unpacked_destroy(&msg);
        return {};
    }

    for (uint32_t i = 0; i < nodes_obj->via.array.size; i++) {
        const msgpack_object& node_obj = nodes_obj->via.array.ptr[i];
        if (node_obj.type != MSGPACK_OBJECT_MAP) continue;

        const msgpack_object* addr_obj = rpc::msgpack_find(&node_obj, "address");
        const msgpack_object* port_obj = rpc::msgpack_find(&node_obj, "port");

        if (!addr_obj || addr_obj->type != MSGPACK_OBJECT_STR) continue;
        if (!port_obj || (port_obj->type != MSGPACK_OBJECT_POSITIVE_INTEGER && port_obj->type != MSGPACK_OBJECT_NEGATIVE_INTEGER))
            continue;

        std::string node_addr(addr_obj->via.str.ptr, addr_obj->via.str.size);
        uint16_t node_port = static_cast<uint16_t>(port_obj->via.i64);

        auto node = std::make_unique<Node>(node_addr, node_port);
        if (!routing_table->has_node(node->get_id())) {
            nodes.push_back(std::move(node));
        }
    }

    msgpack_unpacked_destroy(&msg);
    #endif

    //-----------------------------------------------------------
    // Transition from nlohmann-json to Protobuf
    //-----------------------------------------------------------
    #if defined(NEROSHOP_USE_PROTOBUF)
    neroshop::DhtMessage nodes_msg;
    if (!nodes_msg.ParseFromArray(nodes_message.data(), static_cast<int>(nodes_message.size()))) {
        log_error("Failed to parse DhtMessage in find_node response");
        return {};
    }

    if (!nodes_msg.has_response()) {
        log_error("No response in find_node message");
        return {};
    }

    const neroshop::Response& response = nodes_msg.response();
    const neroshop::ResponsePayload& payload = response.response();

    // Extract nodes from repeated NodeInfo
    for (const auto& node_info : payload.nodes()) {
        std::string node_addr = node_info.address();
        uint16_t node_port = static_cast<uint16_t>(node_info.port());

        auto node = std::make_unique<Node>(node_addr, node_port);

        if (!routing_table->has_node(node->get_id())) {
            nodes.push_back(std::move(node));
        }
    }
    #endif

    //-----------------------------------------------------------
    return nodes; // Return the vector of nodes
}

//-----------------------------------------------------------------------------

int Node::send_put(const std::string& key, const std::string& value) {
    if(!is_value_publishable(value)) { return 0; } // Prevent listings from being published

    //-----------------------------------------------------------
    // Transition from nlohmann-json to msgpack-c
    //-----------------------------------------------------------

    //-----------------------------------------------------------
    // Transition from nlohmann-json to Protobuf
    //-----------------------------------------------------------
    #if defined(NEROSHOP_USE_PROTOBUF)
    neroshop::Query query;
    query.set_query("put");
    query.set_version(NEROSHOP_DHT_VERSION);
    auto* args_map = query.mutable_args();
    (*args_map)["id"] = this->get_id();
    (*args_map)["key"] = key;
    (*args_map)["value"] = value;
    #endif


    // Determine which nodes get to put the key-value data in their hash table
    std::vector<std::shared_ptr<Node>> closest_nodes = find_node(key, NEROSHOP_DHT_REPLICATION_FACTOR); // 5=replication factor

    std::random_device rd;
    std::mt19937 rng(rd());
    std::shuffle(closest_nodes.begin(), closest_nodes.end(), rng);
    //-----------------------------------------------
    // Keep track of the number of nodes to which put messages have been sent
    size_t nodes_sent_count = 0; // Nodes that answered
    int nodes_stored_count = 0; // Nodes that accepted the record
    std::unordered_set<std::shared_ptr<Node>> sent_nodes;
    std::unordered_set<std::shared_ptr<Node>> failed_nodes;
    // Send put message to the closest nodes
    for(auto const& node : closest_nodes) {
        if (node == nullptr) continue;

        std::string transaction_id = generate_transaction_id();
        query.set_tid(transaction_id); // Unique tid for each "put" request
        // Wrap Query in top-level DhtMessage
        neroshop::DhtMessage req_msg;
        *req_msg.mutable_query() = query;
        // Serialize to std::vector<uint8_t>
        std::vector<uint8_t> put_request(req_msg.ByteSizeLong());
        req_msg.SerializeToArray(put_request.data(), put_request.size());

        // Promise/Future Setup
        std::promise<std::vector<uint8_t>> promise;
        std::future<std::vector<uint8_t>> future = promise.get_future();
        {
            std::scoped_lock lock(pending_mutex);
            pending_requests[transaction_id] = std::move(promise);
        }

        std::string node_dest = node->get_address();
        uint16_t node_port = node->get_port();
        log_debug("send_put: Sending PUT request to {}{}{}", "\033[36m", node_dest, color_reset);

        try {
            send_query(node_dest, node_port, put_request);
        } catch (const std::exception& e) {
            log_error("send_query: {}", e.what());
            std::scoped_lock lock(pending_mutex);
            pending_requests.erase(transaction_id);
            failed_nodes.insert(node);
            continue;
        }

        if (future.wait_for(std::chrono::milliseconds(NEROSHOP_DHT_RECV_TIMEOUT)) != std::future_status::ready) {
            log_warn("send_put: Timeout occurred. No response received for transaction ID: {}", transaction_id);
            std::scoped_lock lock(pending_mutex);
            pending_requests.erase(transaction_id);
            failed_nodes.insert(node);
            continue; // Continue with the next closest node if this one fails
        }

        // Process the result
        std::vector<uint8_t> put_response = future.get();

        // Deserialize and check if valid response
        neroshop::DhtMessage res_msg;
        if (!res_msg.ParseFromArray(put_response.data(), put_response.size())) {
            log_error("Failed to parse protobuf message");
            continue;
        }
        if (res_msg.has_response()) {
            ////const auto& resp = res_msg.response();
            ////const auto& payload = resp.response();
            // TODO: upload file to new provider's hardware then only add them as provider once they receive the file
            //send_upload();
            add_provider(key, { node->get_address(), node_port });
            ++nodes_stored_count;
        }

        node->announce_retry.store(true); // It is online, so what it missed need not wait for the heartbeat
        sent_nodes.insert(node);
        nodes_sent_count++;
    }
    //-----------------------------------------------
    // Handle the case when there are fewer closest nodes than NEROSHOP_DHT_REPLICATION_FACTOR - this most likely means that there are not enough nodes in the network
    if (closest_nodes.size() < NEROSHOP_DHT_REPLICATION_FACTOR) return nodes_stored_count;
    //-----------------------------------------------
    // If the desired number of nodes is not reached due to non-responses, replace failed nodes with new nodes and continue sending put messages
    if (nodes_sent_count < NEROSHOP_DHT_REPLICATION_FACTOR) {
        size_t remaining_nodes = NEROSHOP_DHT_REPLICATION_FACTOR - nodes_sent_count;
        std::cout << "Nodes remaining: " << remaining_nodes << " out of " << NEROSHOP_DHT_REPLICATION_FACTOR << "\n";
        std::cout << "Routing table total node count: " << routing_table->get_node_count() << "\n";

        std::vector<std::shared_ptr<Node>> all_nodes = find_node(key, routing_table->get_node_count());
        std::vector<std::shared_ptr<Node>> replacement_nodes;

        // Iterate over all the nodes in the routing table
        for (const auto& node : all_nodes) {
            if (std::find(closest_nodes.begin(), closest_nodes.end(), node) == closest_nodes.end() &&
                std::find(failed_nodes.begin(), failed_nodes.end(), node) == failed_nodes.end() &&
                sent_nodes.find(node) == sent_nodes.end()) {
                    replacement_nodes.push_back(node);
            }
        }

        if (replacement_nodes.size() < remaining_nodes) {
            // Handle the case where there are not enough replacement nodes available
            std::cerr << "Not enough replacement nodes available.\n";
        } else {
            // Select the required number of replacement nodes
            replacement_nodes.resize(remaining_nodes);

            // Send put messages to the replacement nodes
            for (const auto& replacement_node : replacement_nodes) {
                std::string transaction_id = generate_transaction_id();
                query.set_tid(transaction_id); // Unique tid for each "put" request
                // Wrap Query in top-level DhtMessage
                neroshop::DhtMessage req_msg;
                *req_msg.mutable_query() = query;
                // Serialize to std::vector<uint8_t>
                std::vector<uint8_t> put_request(req_msg.ByteSizeLong());
                req_msg.SerializeToArray(put_request.data(), put_request.size());

                // Promise/Future Setup
                std::promise<std::vector<uint8_t>> promise;
                std::future<std::vector<uint8_t>> future = promise.get_future();
                {
                    std::scoped_lock lock(pending_mutex);
                    pending_requests[transaction_id] = std::move(promise);
                }

                std::string node_dest = replacement_node->get_address();
                uint16_t node_port = replacement_node->get_port();
                log_debug("send_put: Sending PUT request to {}{}{}", "\033[36m", node_dest, color_reset);

                try {
                    send_query(node_dest, node_port, put_request);
                } catch (const std::exception& e) {
                    log_error("send_query: {}", e.what());
                    std::scoped_lock lock(pending_mutex);
                    pending_requests.erase(transaction_id);
                    replacement_node->check_counter.fetch_add(1); // Equivalent to ++check_counter or check_counter += 1
                    continue;
                }

                if (future.wait_for(std::chrono::milliseconds(NEROSHOP_DHT_RECV_TIMEOUT)) != std::future_status::ready) {
                    log_warn("send_put: Timeout occurred. No response received for transaction ID: {}", transaction_id);
                    std::scoped_lock lock(pending_mutex);
                    pending_requests.erase(transaction_id);
                    replacement_node->check_counter.fetch_add(1);
                    continue; // Continue with the next replacement node if this one fails
                }

                // Process the response and update the nodes_sent_count and sent_nodes accordingly
                std::vector<uint8_t> put_response = future.get();

                // Deserialize and check if valid response
                neroshop::DhtMessage res_msg;
                if (!res_msg.ParseFromArray(put_response.data(), put_response.size())) {
                    log_error("Failed to parse protobuf message");
                    continue;
                }
                if (res_msg.has_response()) {
                    // TODO: upload file to new provider's hardware then only add them as provider once they receive the file
                    //send_upload();
                    add_provider(key, { replacement_node->get_address(), node_port });
                    ++nodes_stored_count;
                }

                nodes_sent_count++;
            }
        }
    }
    //-----------------------------------------------
    return nodes_stored_count;
}

//-----------------------------------------------------------------------------

int Node::send_store(const std::string& key, const std::string& value) {
    return send_put(key, value);
}

//-----------------------------------------------------------------------------

std::string Node::send_get(const std::string& key) {
    //-----------------------------------------------------------
    // Transition from nlohmann-json to msgpack-c
    //-----------------------------------------------------------

    //-----------------------------------------------------------
    // Transition from nlohmann-json to Protobuf
    //-----------------------------------------------------------
    #if defined(NEROSHOP_USE_PROTOBUF)
    neroshop::Query query;
    query.set_query("get");
    query.set_version(NEROSHOP_DHT_VERSION);
    auto* args_map = query.mutable_args();
    (*args_map)["id"] = this->get_id();
    (*args_map)["key"] = key;
    #endif

    // First, check to see if we have the key before performing any other operations
    if(const std::string value = get(key); !value.empty() && !is_misplaced(key, value)) { return value; }

    if(const std::string value = has_key_cached(key) ? get_cached(key) : ""; !value.empty() && !is_misplaced(key, value)) {
        return value; // Validate is slow so don't validate our cached hash table (for now)
    }
    //-----------------------------------------------
    // Second option is to check our providers to see if any holds the key we are looking for
    auto our_providers = get_providers(key);
    if(!our_providers.empty()) {
        log_info("Found {} providers for key ({})", our_providers.size(), key);
        // Now contact each provider for the value to the key
        for(auto const& peer : our_providers) {
            // Construct the get query (request)
            std::string transaction_id = generate_transaction_id();
            query.set_tid(transaction_id);
            // Wrap Query in top-level DhtMessage
            neroshop::DhtMessage req_msg;
            *req_msg.mutable_query() = query;
            // Serialize to std::vector<uint8_t>
            std::vector<uint8_t> get_request(req_msg.ByteSizeLong());
            req_msg.SerializeToArray(get_request.data(), get_request.size());

            // Promise/Future Setup
            std::promise<std::vector<uint8_t>> promise;
            std::future<std::vector<uint8_t>> future = promise.get_future();
            {
                std::scoped_lock lock(pending_mutex);
                pending_requests[transaction_id] = std::move(promise);
            }

            // Send a get request to provider
            log_debug("send_get: Sending GET request to {}{}{}", "\033[36m", peer.address, color_reset);
            try {
                send_query(peer.address, peer.port, get_request);
            } catch (const std::exception& e) {
                log_error("send_query: {}", e.what());
                std::scoped_lock lock(pending_mutex);
                pending_requests.erase(transaction_id);
                continue;
            }

            if (future.wait_for(std::chrono::milliseconds(NEROSHOP_DHT_RECV_TIMEOUT)) != std::future_status::ready) {
                log_warn("send_get: Timeout occurred. No response received for transaction ID: {}", transaction_id);
                std::scoped_lock lock(pending_mutex);
                pending_requests.erase(transaction_id);
                std::cerr << "Provider \033[91m" << peer.address << "\033[0m did not respond" << std::endl;
                remove_provider(key, peer.address, peer.port); // Remove this peer from providers
                continue; // Skip to next provider if this one is unresponsive
            }

            // Process the response
            std::vector<uint8_t> get_response;
            try {
                get_response = future.get();
            } catch (const std::exception& e) {
                std::cerr << "[ERROR] Failed to parse future result for node: " << peer.address << "\n";
                continue;
            }

            // Deserialize and check if valid response
            neroshop::DhtMessage res_msg;
            if (!res_msg.ParseFromArray(get_response.data(), get_response.size())) {
                log_error("Failed to parse protobuf message");
                continue;
            }
            // Handle error or response
            if (res_msg.has_error()) {
                if (res_msg.error().code() == static_cast<int>(DhtResultCode::RetrieveFailed)) {
                    remove_provider(key, peer.address, peer.port);
                }
                continue;
            }
            else if (res_msg.has_response()) {
                const auto& payload = res_msg.response().response();
                const auto& data_map = payload.data();
                auto it = data_map.find("value");
                if (it != data_map.end()) {
                    const std::string& value = it->second;
                    if (validate(key, value)) {
                        // TODO: download file from provider's hardware then only return the value afterwards
                        return value;
                    }
                } else {
                    // key "value" not found
                }
            }
        }
    }
    //-----------------------------------------------
    // Third option is to send a get_providers request to the nodes in our routing table that are closest to the key
    // Then get the value for the given key from the received providers
    auto providers = send_get_providers(key);
    if(!providers.empty()) {
        log_info("Found {} providers for key ({})", providers.size(), key);
        for(auto const& peer : providers) {
            // Construct the get query (request)
            std::string transaction_id = generate_transaction_id();
            query.set_tid(transaction_id);
            // Wrap Query in top-level DhtMessage
            neroshop::DhtMessage req_msg;
            *req_msg.mutable_query() = query;
            // Serialize to std::vector<uint8_t>
            std::vector<uint8_t> get_request(req_msg.ByteSizeLong());
            req_msg.SerializeToArray(get_request.data(), get_request.size());

            // Promise/Future Setup
            std::promise<std::vector<uint8_t>> promise;
            std::future<std::vector<uint8_t>> future = promise.get_future();
            {
                std::scoped_lock lock(pending_mutex);
                pending_requests[transaction_id] = std::move(promise);
            }

            // Send a get request to provider
            log_debug("send_get: Sending GET request to {}{}{}", "\033[36m", peer.address, color_reset);
            try {
                send_query(peer.address, peer.port, get_request);
            } catch (const std::exception& e) {
                log_error("send_query: {}", e.what());
                std::scoped_lock lock(pending_mutex);
                pending_requests.erase(transaction_id);
                continue;
            }

            if (future.wait_for(std::chrono::milliseconds(NEROSHOP_DHT_RECV_TIMEOUT)) != std::future_status::ready) {
                log_warn("send_get: Timeout occurred. No response received for transaction ID: {}", transaction_id);
                std::scoped_lock lock(pending_mutex);
                pending_requests.erase(transaction_id);
                std::cerr << "Provider \033[91m" << peer.address << "\033[0m did not respond" << std::endl;
                remove_provider(key, peer.address, peer.port); // Remove this peer from providers
                continue; // Skip to next provider if this one is unresponsive
            }

            // Process the response
            std::vector<uint8_t> get_response;
            try {
                get_response = future.get();
            } catch (const std::exception& e) {
                std::cerr << "[ERROR] Failed to parse future result for node: " << peer.address << "\n";
                continue;
            }

            // Deserialize and check if valid response
            neroshop::DhtMessage res_msg;
            if (!res_msg.ParseFromArray(get_response.data(), get_response.size())) {
                log_error("Failed to parse protobuf message");
                continue;
            }
            // Handle error or response
            if (res_msg.has_error()) {
                if (res_msg.error().code() == static_cast<int>(DhtResultCode::RetrieveFailed)) {
                    remove_provider(key, peer.address, peer.port);
                }
                continue;
            }
            else if (res_msg.has_response()) {
                const auto& payload = res_msg.response().response();
                if (auto it = payload.data().find("value"); it != payload.data().end()) {
                    const std::string& value = it->second;
                    if (validate(key, value)) {
                        // TODO: download file from provider's hardware then only return the value afterwards
                        return value;
                    }
                } else {
                    // key "value" not found
                }
            }
        }
    }
    //-----------------------------------------------
    return "";
}

//-----------------------------------------------------------------------------

std::string Node::send_find_value(const std::string& key) {
    return send_get(key);
}

//-----------------------------------------------------------------------------

void Node::send_remove(const std::string& key) {
    //-----------------------------------------------------------
    // Transition from nlohmann-json to msgpack-c
    //-----------------------------------------------------------

    //-----------------------------------------------------------
    // Transition from nlohmann-json to Protobuf
    //-----------------------------------------------------------
    #if defined(NEROSHOP_USE_PROTOBUF)
    neroshop::Query query;
    query.set_query("remove");
    query.set_version(NEROSHOP_DHT_VERSION);
    auto* args_map = query.mutable_args();
    (*args_map)["key"] = key;
    #endif


    std::vector<std::shared_ptr<Node>> closest_nodes = find_node(key, NEROSHOP_DHT_MAX_CLOSEST_NODES);

    std::random_device rd;
    std::mt19937 rng(rd());
    std::shuffle(closest_nodes.begin(), closest_nodes.end(), rng);
    //-----------------------------------------------
    // Send remove query message to the closest nodes
    for(auto const& node : closest_nodes) {
        if (node == nullptr) continue;

        std::string transaction_id = generate_transaction_id();
        query.set_tid(transaction_id); // Unique tid for each "remove" query
        // Wrap Query in top-level DhtMessage
        neroshop::DhtMessage msg;
        *msg.mutable_query() = query;
        // Serialize to std::vector<uint8_t>
        std::vector<uint8_t> remove_request(msg.ByteSizeLong());
        msg.SerializeToArray(remove_request.data(), remove_request.size());

        // Setup promise/future
        std::promise<std::vector<uint8_t>> promise;
        std::future<std::vector<uint8_t>> future = promise.get_future();

        {
            std::scoped_lock lock(pending_mutex);
            pending_requests[transaction_id] = std::move(promise);
        }

        // Send remove query message
        std::string node_dest = node->get_address();
        int node_port = node->get_port();
        log_debug("send_remove: Sending REMOVE request to {}{}{}", "\033[36m", node_dest, color_reset);
        try {
            send_query(node_dest, node_port, remove_request);
        } catch (const std::exception& e) {
            log_error("send_query: {}", e.what());
            std::scoped_lock lock(pending_mutex);
            pending_requests.erase(transaction_id);
            continue;
        }

        if (future.wait_for(std::chrono::milliseconds(NEROSHOP_DHT_RECV_TIMEOUT)) != std::future_status::ready) {
            log_warn("send_remove: Timeout occurred. No response received for transaction ID: {}", transaction_id);
            std::scoped_lock lock(pending_mutex);
            pending_requests.erase(transaction_id);
            std::cerr << "Node \033[91m" << node_dest << "\033[0m did not respond" << std::endl;
            node->check_counter.fetch_add(1);
            continue; // Continue with the next closest node if this one fails
        }

        // Process the response here
        std::vector<uint8_t> remove_response;
        try {
            remove_response = future.get();
        } catch (const std::exception& e) {
            std::cerr << "[ERROR] Failed to parse future result for node: " << node_dest << "\n";
        }
    }
    //-----------------------------------------------
}

//-----------------------------------------------------------------------------

void Node::send_map(const std::string& destination, uint16_t port) {
    //-----------------------------------------------------------
    // Old nlohmann-json version
    //-----------------------------------------------------------
    nlohmann::json query_object;
    query_object["query"] = "map";
    query_object["args"]["id"] = this->get_id();
    query_object["args"]["port"] = get_port(); // the port of the peer that is announcing itself (map will also be used to "announce" the peer or provider)
    query_object["version"] = std::string(NEROSHOP_DHT_VERSION);

    //-----------------------------------------------------------
    // Transition from nlohmann-json to msgpack-c
    //-----------------------------------------------------------

    //-----------------------------------------------------------
    // Transition from nlohmann-json to Protobuf
    //-----------------------------------------------------------


    bool map_sent = false;
    for (const auto& pair : data) {
        const std::string& key = pair.first;
        const std::string& value = pair.second;

        query_object["args"]["key"] = key;
        query_object["args"]["value"] = value;
        std::string transaction_id = generate_transaction_id();
        query_object["tid"] = transaction_id; // tid should be unique for each map message
        std::vector<uint8_t> map_message = nlohmann::json::to_msgpack(query_object);

        // Setup promise/future
        std::promise<std::vector<uint8_t>> promise;
        std::future<std::vector<uint8_t>> future = promise.get_future();

        {
            std::scoped_lock lock(pending_mutex);
            pending_requests[transaction_id] = std::move(promise);
        }

        try {
            send_query(destination, port, map_message);
        } catch (const std::exception& e) {
            log_error("send_query: {}", e.what());
            std::scoped_lock lock(pending_mutex);
            pending_requests.erase(transaction_id);
            continue;
        }

        if (future.wait_for(std::chrono::milliseconds(NEROSHOP_DHT_RECV_TIMEOUT)) != std::future_status::ready) {
            log_warn("send_map: Timeout occurred. No response received for transaction ID: {}", transaction_id);
            std::scoped_lock lock(pending_mutex);
            pending_requests.erase(transaction_id);
            continue;
        }

        // Process the response here
        std::vector<uint8_t> map_response_message;
        try {
            map_response_message = future.get();
            #if defined(NEROSHOP_USE_PROTOBUF)
            DhtMessage reply;
            if (!reply.ParseFromArray(map_response_message.data(), map_response_message.size()) || !reply.has_response()) continue;
            #endif
            map_sent = true;
        } catch (const std::exception& e) {
            std::cerr << "[ERROR] Failed to parse future result for node: " << destination << "\n";
        }
    }

    if(map_sent && !data.empty()) { std::cout << "Sent map request to \033[36m" << destination << "\033[0m\n"; }
}

//-----------------------------------------------------------------------------

// Tells our peers about our data. Has its own thread, because the workers must stay free to handle the replies
void Node::announce() {
    if(is_hardcoded()) return; // Hardcoded nodes cannot run this function

    db::Sqlite3 * database = neroshop::get_database();
    if(!database) throw std::runtime_error("database is not opened");
    if(database->table_exists("hash_table")) {
        std::scoped_lock lock(announce_mutex);
        announce_log = database->get_rows("SELECT key FROM hash_table ORDER BY rowid;");
    }

    while (running) {
        std::vector<std::shared_ptr<Node>> peers;
        for (const auto& weak_node : routing_table->get_nodes()) {
            if (auto node = weak_node.lock()) peers.push_back(node);
        }
        {
            std::scoped_lock lock(announce_mutex);
            for (const auto& node : announce_extra) {
                if (!routing_table->has_node(node->get_id())) peers.push_back(node);
            }
        }

        // One key at a time per node, so that we do not flood it
        struct Sent { std::shared_ptr<Node> node; std::string key, tid; std::future<std::vector<uint8_t>> reply; };
        std::vector<Sent> sent;
        for (auto& node : peers) {
            if (!running) break;
            if (node->announce_retry.exchange(false)) { // It answered a ping
                node->announce_misses = 0;
                node->announce_retries = node->unconfirmed.size();
            }
            if (node->announce_misses >= NEROSHOP_DHT_MAX_HEALTH_CHECKS) continue; // Seems offline, wait for the heartbeat

            std::string key;
            {
                std::scoped_lock lock(announce_mutex);
                if (node->announced < announce_log.size()) key = announce_log[node->announced++];
            }
            if (key.empty() && node->announce_retries > 0) {
                node->announce_retries--;
                key = node->unconfirmed.front();
                node->unconfirmed.pop_front();
            }
            if (key.empty()) continue; // This node is up to date

            std::string tid;
            auto reply = send_map_v2(node->get_address(), node->get_port(), key, tid);
            if (reply.valid()) sent.push_back({ node, key, tid, std::move(reply) });
        }

        // Wait for the replies
        auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(NEROSHOP_DHT_RECV_TIMEOUT);
        for (auto& [node, key, tid, reply] : sent) {
            if (reply.wait_until(deadline) == std::future_status::ready) {
                try {
                    auto bytes = reply.get();
                    node->announce_misses = 0;
                    #if defined(NEROSHOP_USE_PROTOBUF)
                    DhtMessage msg;
                    if (!msg.ParseFromArray(bytes.data(), bytes.size()) || !msg.has_response()) {
                        node->unconfirmed.push_back(key);
                    }
                    #endif
                    continue;
                } catch (const std::future_error& e) {} // Another query took over the tid, so it is not ours to erase
            } else {
                std::scoped_lock lock(pending_mutex);
                pending_requests.erase(tid);
            }
            log_warn("announce: No reply from {}", node->get_address());
            node->announce_misses++;
            node->unconfirmed.push_back(key);
        }

        if (sent.empty()) std::this_thread::sleep_for(std::chrono::milliseconds(500));
    }

    log_info("[announce] Exiting thread");
}

//-----------------------------------------------------------------------------

// Sets transaction_id. Returns an invalid future if the key has been removed since
std::future<std::vector<uint8_t>> Node::send_map_v2(const std::string& destination, uint16_t port, const std::string& key, std::string& transaction_id) {
    std::string value = get_cached(key);
    if(value.empty()) return {};

    std::future<std::vector<uint8_t>> future;
    {
        std::scoped_lock lock(pending_mutex);
        do {
            transaction_id = generate_transaction_id();
        } while (pending_requests.count(transaction_id) > 0); // Only 2 bytes long, so it may be in use
        future = pending_requests[transaction_id].get_future();
    }

    #if defined(NEROSHOP_USE_PROTOBUF)
    neroshop::DhtMessage msg;
    auto* query = msg.mutable_query();
    query->set_query("map");
    query->set_version(NEROSHOP_DHT_VERSION);
    query->set_tid(transaction_id); // Unique tid for each "map" request
    auto* args_map = query->mutable_args();
    (*args_map)["id"] = get_id();
    (*args_map)["port"] = std::to_string(get_port());
    (*args_map)["key"] = key;
    (*args_map)["value"] = value;
    std::vector<uint8_t> map_request(msg.ByteSizeLong());
    msg.SerializeToArray(map_request.data(), map_request.size());

    try {
        send_query(destination, port, map_request);
    } catch (const std::exception& e) {
        log_error("send_query: {}", e.what()); // No reply will arrive, the caller counts it as a miss
    }
    #endif
    return future;
}

//-----------------------------------------------------------------------------

#if defined(NEROSHOP_USE_PROTOBUF)
std::optional<std::string> Node::send_get_image(const Peer& peer, const std::string& key, std::size_t offset,
        std::chrono::steady_clock::time_point deadline, const std::function<bool()>& stopped) {
    DhtMessage message;
    auto* query = message.mutable_query();
    query->set_version(NEROSHOP_DHT_VERSION);
    query->set_query("get_image");
    auto* args = query->mutable_args();
    (*args)["id"] = get_id();
    (*args)["key"] = key;
    (*args)["offset"] = std::to_string(offset);

    std::string tid;
    std::future<std::vector<uint8_t>> reply;
    {
        std::scoped_lock lock(pending_mutex);
        do {
            tid = "image-" + generate_transaction_id();
        } while (pending_requests.count(tid));
        reply = pending_requests[tid].get_future();
    }
    bool ready = false;
    try {
        query->set_tid(tid);
        std::vector<uint8_t> bytes(message.ByteSizeLong());
        if (message.SerializeToArray(bytes.data(), bytes.size())) {
            auto stream = send_query(peer.address, peer.port, bytes, deadline, stopped);
            // Older peers return an error without a tid, so time out like a lost reply.
            while (!ready && !(stopped && stopped()) && std::chrono::steady_clock::now() < deadline)
                ready = reply.wait_for(std::chrono::milliseconds(50)) == std::future_status::ready;
            if (!ready && std::chrono::steady_clock::now() >= deadline && !(stopped && stopped())) {
                // Leave frames that still grow to the reader and queued work to the pool.
                // Only retire the quiet stream that missed this block, never a replacement.
                // A stuck circuit usually stops halfway through a block.
                std::scoped_lock lock(tor_peers_mutex);
                auto it = tor_peers.find(peer.address);
                if (it != tor_peers.end() && it->second == stream.lock()) {
                    const auto buffer = tor_buffers.find(peer.address);
                    const bool stuck = buffer != tor_buffers.end()
                        && buffer->second.stalled(std::chrono::steady_clock::now(), std::chrono::seconds(10));
                    if (stuck || !tor_busy(peer.address)) drop_tor_peer(peer.address);
                }
            }
        }
    } catch (const std::exception& e) {
        log_warn("Image request failed: {}", e.what());
    }
    if (!ready) {
        std::scoped_lock lock(pending_mutex);
        pending_requests.erase(tid);
        return std::nullopt;
    }
    auto data = reply.get();
    DhtMessage response;
    if (!response.ParseFromArray(data.data(), data.size()) || !response.has_response()) return std::string{};
    const auto& fields = response.response().response().data();
    const auto value = fields.find("value");
    if (value == fields.end() || value->second.size() > images::chunk_size / 3 * 4) return std::string{};
    return value->second;
}
#endif

std::deque<Peer> Node::send_get_providers(const std::string& key, std::chrono::steady_clock::time_point image_deadline,
        const std::function<bool()>& stopped) {
    std::deque<Peer> peers = {};
    std::set<std::pair<std::string, uint16_t>> unique_peers; // Set to store unique IP-port pairs

    //-----------------------------------------------------------
    // Transition from nlohmann-json to msgpack-c
    //-----------------------------------------------------------

    //-----------------------------------------------------------
    // Transition from nlohmann-json to Protobuf
    //-----------------------------------------------------------
    #if defined(NEROSHOP_USE_PROTOBUF)
    neroshop::Query query;
    query.set_query("get_providers");
    query.set_version(NEROSHOP_DHT_VERSION);
    auto* args_map = query.mutable_args();
    (*args_map)["id"] = this->get_id();
    (*args_map)["key"] = key;
    #endif

    std::vector<std::shared_ptr<Node>> closest_nodes = find_node(key, NEROSHOP_DHT_MAX_CLOSEST_NODES);

    std::random_device rd;
    std::mt19937 rng(rd());
    std::shuffle(closest_nodes.begin(), closest_nodes.end(), rng);

    #if defined(NEROSHOP_USE_PROTOBUF)
    for (auto const& node : closest_nodes) {
        if (node == nullptr) continue;
        if (node->get_status() != NodeStatus::Active) continue;
        if (image_deadline != std::chrono::steady_clock::time_point::max()) {
            if (!is_running() || (stopped && stopped()) || std::chrono::steady_clock::now() >= image_deadline) break;
            if (!images::provider_address(node->get_address(), node->get_port())) continue;
        }
        // Construct message with a unique tid
        std::string transaction_id = generate_transaction_id();
        query.set_tid(transaction_id);
        // Wrap Query in top-level DhtMessage
        neroshop::DhtMessage msg;
        *msg.mutable_query() = query;
        // Serialize to std::vector<uint8_t>
        std::vector<uint8_t> providers_request(msg.ByteSizeLong());
        msg.SerializeToArray(providers_request.data(), providers_request.size());

        // Setup promise/future
        std::promise<std::vector<uint8_t>> promise;
        std::future<std::vector<uint8_t>> future = promise.get_future();

        {
            std::scoped_lock lock(pending_mutex);
            pending_requests[transaction_id] = std::move(promise);
        }

        // Send get_providers query message to each node
        std::string node_dest = node->get_address();
        int node_port = node->get_port();
        log_debug("send_get_providers: Sending GET_PROVIDERS request to {}{}{}", "\033[36m", node_dest, color_reset);
        try {
            if (image_deadline == std::chrono::steady_clock::time_point::max())
                send_query(node_dest, node_port, providers_request);
            else send_query(node_dest, node_port, providers_request, image_deadline, stopped);
        } catch (const std::exception& e) {
            log_error("send_query: {}", e.what());
            std::scoped_lock lock(pending_mutex);
            pending_requests.erase(transaction_id);
            continue;
        }

        const auto until = std::min(image_deadline, std::chrono::steady_clock::now()
                                    + std::chrono::milliseconds(NEROSHOP_DHT_RECV_TIMEOUT));
        while (stopped && !stopped() && std::chrono::steady_clock::now() < until &&
               future.wait_for(std::chrono::milliseconds(50)) != std::future_status::ready) {}
        if ((stopped && stopped()) || std::chrono::steady_clock::now() >= image_deadline) {
            std::scoped_lock lock(pending_mutex);
            pending_requests.erase(transaction_id);
            break;
        }
        if (future.wait_until(until) != std::future_status::ready) {
            log_warn("send_get_providers: Timeout occurred. No response received for transaction ID: {}", transaction_id);
            std::scoped_lock lock(pending_mutex);
            pending_requests.erase(transaction_id);
            std::cerr << "Node \033[91m" << node_dest << "\033[0m did not respond" << std::endl;
            node->check_counter.fetch_add(1);
            continue; // Continue with the next node if this one fails
        }

        // Process the response here
        std::vector<uint8_t> providers_response;
        try {
            providers_response = future.get();
        } catch (const std::exception& e) {
            log_error("send_get_providers: Failed to parse future result for node: {}", node_dest);
        }

        DhtMessage resp_msg;
        if (!resp_msg.ParseFromArray(providers_response.data(), static_cast<int>(providers_response.size()))) {
            log_error("send_get_providers: Failed to parse DhtMessage from response");
            continue;
        }

        if (resp_msg.has_response()) {
            const auto& payload = resp_msg.response().response();
            // If using nodes
            for (const auto& n : payload.nodes()) {
                if (image_deadline != std::chrono::steady_clock::time_point::max() &&
                    !images::provider_address(n.address(), n.port())) continue;
                std::string peer_addr = n.address();
                uint16_t peer_port = static_cast<uint16_t>(n.port());
                // Check if the IP-port pair is already added
                if (unique_peers.insert({peer_addr, peer_port}).second) {
                    Peer provider = Peer{peer_addr, peer_port};
                    peers.push_back(provider);
                }
            }
        } else if (resp_msg.has_error()) {
            // Handle error...
            continue;
        }
    }
    #endif
    //-----------------------------------------------
    return peers;
}

//-----------------------------------------------------------------------------

void Node::refresh() {
    while(running) {
        std::unique_lock<std::mutex> lock(cv_mutex);
        cv.wait_for(lock, NEROSHOP_DHT_BUCKET_REFRESH_INTERVAL);
        if (!running) break; // Exit if not running during wait
        //------------------------------------------------------------
        for (int i = 0; i < 256; ++i) {
            std::chrono::steady_clock::time_point last_changed;
            {
                // Take a snapshot of the bucket's last_changed value
                const Bucket& bucket = routing_table->buckets[i];
                std::shared_lock lock(bucket.mutex);
                if (bucket.nodes.empty() || bucket.last_changed == std::chrono::steady_clock::time_point::min()) {
                    ////log_trace("refresh: Skipping empty or untouched bucket {}", i);
                    continue;
                }
                last_changed = bucket.last_changed;
            }

            auto now = std::chrono::steady_clock::now();
            auto one_hour = std::chrono::hours(1);

            if (now - last_changed < one_hour) {
                auto seconds_since_change = std::chrono::duration_cast<std::chrono::seconds>(now - last_changed).count();
                auto minutes = seconds_since_change / 60;
                auto seconds = seconds_since_change % 60;
                log_trace("refresh: Skipping fresh bucket {} (last changed: {} min, {} sec ago)", i, minutes, seconds);
                continue; // Skip fresh buckets
            }

            if (now - last_changed >= one_hour) {
                // It's been an hour or more since this bucket was last changed

                // Choose a random_id within bucket[i] range to perform refresh on
                std::string random_id = routing_table->generate_random_hex_string(i);

                std::vector<std::shared_ptr<Node>> closest_nodes = find_node(random_id, NEROSHOP_DHT_MAX_CLOSEST_NODES); // Note: routing_table->find_closest_nodes() which holds a shared_lock is called here

                for(const auto& neighbor : closest_nodes) {
                    log_debug("refresh: Sending FIND_NODE request to {} (bucket: {})", neighbor->get_address(), i);
                    auto nodes = send_find_node(random_id, neighbor->get_address(), neighbor->get_port());
                    if(nodes.empty()) {
                        log_error("refresh: No unique nodes found");
                        continue;
                    }

                    // Then add received nodes to the routing table
                    for (auto& node : nodes) {
                        // Ping the received nodes first
                        std::string node_addr = node->get_address();
                        uint16_t node_port = node->get_port();
                        if(!ping(node_addr, node_port)) {
                            continue; // Skip the node and continue with the next iteration
                        }
                        // Update the routing table with the received node
                        routing_table->add_node(std::move(node)); // unique_lock held here!
                    }
                }
            }
        }
    }

    log_info("[refresh] Exiting thread");
}

//-----------------------------------------------------------------------------

void Node::republish_once() {
    int total_responses = 0;
    int successful_puts = 0;
    int partial_puts = 0;
    int failed_puts = 0;
    int total_data = data.size();
    for (const auto& [key, value] : data) {
        int put_responses = send_put(key, value); // returns number of nodes that stored it

        if(put_responses >= NEROSHOP_DHT_REPLICATION_FACTOR) {  // A successful PUT query is one that has been responded to by the right number of nodes
            successful_puts += 1;
        } else if (put_responses > 0) {
            partial_puts++;
        } else {
            failed_puts++;
        }
        total_responses += put_responses; // total number of replies received across all puts
    }

    if(!data.empty()) {
        log_info("{}Republished {} keys: {} succeeded (>={} reps), {} partial (<{}), {} failed (0 responses), {} total responses{}",
            "\033[93m", total_data, successful_puts, NEROSHOP_DHT_REPLICATION_FACTOR,
            partial_puts, NEROSHOP_DHT_REPLICATION_FACTOR, failed_puts, total_responses, color_reset);
    }
}

//-----------------------------------------------------------------------------

void Node::republish() {
    while(running) {
        std::unique_lock<std::mutex> lock(cv_mutex);
        cv.wait_for(lock, NEROSHOP_DHT_DATA_REPUBLISH_INTERVAL);
        if (!running) break; // Exit if not running during wait
        //------------------------------------------------------------
        if(!data.empty()) { log_info("Performing periodic data propagation"); }

        republish_once();
    }

    log_info("[republish] Exiting thread");
}

//-----------------------------------------------------------------------------

bool Node::validate(const std::string& key, const std::string& value) {
    if(key.length() != 64) {
        log_error("validate: Invalid key length");
        return false;
    }

    // Ensure that the value is valid JSON
    if(value.empty()) { return false; }
    nlohmann::json json;
    try {
        json = nlohmann::json::parse(value);
    } catch (const nlohmann::json::parse_error& e) {
        log_error("validate: JSON parsing error: {}", e.what());
        return false;
    }

    // Make sure value contains a valid metadata field
    if(!json.is_object()) { return false; }
    // Copying json is recursive, so its depth has a limit
    if(!order_seal::is_shallow(json, 16)) {
        log_error("validate: The value is nested too deeply");
        return false;
    }
    if(!json.contains("metadata")) { return false; }
    if(!json["metadata"].is_string()) { return false; }
    std::string metadata = json["metadata"].get<std::string>();
    std::vector<std::string> valid_metadatas = { "user","listing","product_rating","seller_rating","order","message", };
    if (std::find(valid_metadatas.begin(), valid_metadatas.end(), metadata) == valid_metadatas.end()) {
        log_error("validate: Invalid metadata field: {}", metadata);
        return false;
    }

    // Orders and messages are found by their hash. If a peer answers with something else, the next one is asked
    if(is_misplaced(key, value)) {
        log_error("validate: The key is not the hash of the value");
        return false;
    }

    if(!validate_fields(value)) {
        return false;
    }

    // Verify the value using the signature field
    if(!verify(value)) {
        return false;
    }

    // Reject expired data and remove if previously stored
    db::Sqlite3 * database = neroshop::get_database();
    if(json.contains("expiration_date")) {
        if(!json["expiration_date"].is_string()) { return false; }
        std::string expiration_date = json["expiration_date"].get<std::string>();
        if(neroshop::timestamp::is_expired(expiration_date)) {
            log_warn("validate: Data has expired");
            {
                std::unique_lock<std::shared_mutex> lock(data_mutex); // read and write (exclusive)
                if((data.count(key) > 0)) {
                    data.erase(key); bool removed = (data.count(key) == 0);
                }
            }
            if(database->get_integer_params("SELECT EXISTS(SELECT key FROM hash_table WHERE key = ?1)", { key }) == 1) {
                database->execute_params("DELETE FROM hash_table WHERE key = ?1", { key });
            }
            if(database->get_integer_params("SELECT EXISTS(SELECT key FROM mappings WHERE key = ?1)", { key }) == 1) {
                database->execute_params("DELETE FROM mappings WHERE key = ?1", { key });
            }
            return false;
        }
    }

    return true;
}

//-----------------------------------------------------------------------------

bool Node::validate_fields(const std::string& value) {
    nlohmann::json json = nlohmann::json::parse(value);
    std::string metadata = json["metadata"].get<std::string>();

    if(metadata == "user") {
        if (!json.contains("created_at") && !json["created_at"].is_string()) { return false; }
        if (!json.contains("monero_address") && !json["monero_address"].is_string()) { return false; }
        if (!json.contains("public_key") && !json["public_key"].is_string()) { return false; }
        if (!json.contains("signature") && !json["signature"].is_string()) { return false; }
        // Optional fields
        if (json.contains("avatar")) {
            if(!json["avatar"].is_object()) { return false; }
            const auto& avatar = json["avatar"];
            if(!avatar.contains("name") && !avatar["name"].is_string()) { return false; }
            if(!avatar.contains("size") && !avatar["size"].is_number_integer()) { return false; }
            int size = avatar["size"].get<int>();
            if(size > NEROSHOP_MAX_IMAGE_SIZE) {
                log_warn("validate_fields: Invalid avatar image size (> 2MB)");
                return false;
            }
            if(!avatar.contains("pieces") && !avatar["pieces"].is_array()) { return false; }
            if(!avatar.contains("piece_size") && !avatar["piece_size"].is_number_integer()) { return false; }
        }
        if (json.contains("display_name")) {
            if(!json["display_name"].is_string()) { return false; }
            std::string display_name = json["display_name"].get<std::string>();
            if(!neroshop::string_tools::is_valid_username(display_name)) {
                log_warn("validate_fields: Invalid display name ({})", display_name);
                return false;
            }
            if((display_name.length() < NEROSHOP_MIN_USERNAME_LENGTH) ||
                (display_name.length() > NEROSHOP_MAX_USERNAME_LENGTH)) {
                log_warn("validate_fields: Invalid display name length ({})", display_name.length());
                return false;
            }
        }
    }

    return true;
}

//-----------------------------------------------------------------------------

// An empty wallet that only checks signatures. Making one takes a second or more, because it prepares 10000
// subaddresses, so there is one for all of them. Checking changes nothing in it, so threads can share it.
// It is never deleted, since a thread may still use it when the daemon exits
static const monero::monero_wallet_full& signature_wallet() {
    static const monero::monero_wallet_full * const wallet = [] {
        monero::monero_wallet_config wallet_config_obj;
        wallet_config_obj.m_path = "";
        wallet_config_obj.m_password = "";
        wallet_config_obj.m_network_type = monero_network_type::STAGENET;
        return monero::monero_wallet_full::create_wallet(wallet_config_obj, nullptr);
    }();
    return *wallet;
}

// Signature of a message made with the spend key of a primary address
static bool verify_order_signature(const std::string& message, const std::string& address, const std::string& signature) {
    if(!monero_utils::is_valid_address(address, monero_network_type::STAGENET)) return false;
    return neroshop::is_spend_key_signature(signature_wallet().verify_message(message, address, signature));
}

//-----------------------------------------------------------------------------

bool Node::verify(const std::string& value) const {
    nlohmann::json json = nlohmann::json::parse(value);

    // Get required fields from the value
    std::string metadata = json["metadata"].get<std::string>();
    std::string signed_message, signing_address, signature;
    // Messages don't need to be verified by peers since they will be encrypted then decrypted and verified by the intended recipient instead
    // Orders carry the buyer's signature. Old ones without it are still accepted, as unsigned
    if(metadata == "order") { return order_seal::check(json, verify_order_signature) != order_seal::Status::Invalid; }
    if(metadata == "message") { return true; } // Signing address is encrypted
    if(metadata == "user") {
        if(!json["monero_address"].is_string()) { return false; }
        signing_address = json["monero_address"].get<std::string>(); // user_id (monero primary address)
    }
    if(metadata == "listing") {
        if(!json["id"].is_string()) { return false; }
        if(!json["seller_id"].is_string()) { return false; }
        signing_address = json["seller_id"].get<std::string>(); // the seller_id (monero primary address) is the signing address
    }
    if(metadata == "product_rating" || metadata == "seller_rating") {
        if(!json["comments"].is_string()) { return false; }
        if(!json["rater_id"].is_string()) { return false; }
        signing_address = json["rater_id"].get<std::string>(); // the rater_id (monero primary address) is the signing address
    }

    // The signature covers the whole record
    signed_message = get_signed_text(value);
    if(signed_message.empty()) { return false; }

    // Get signature field
    if (json.contains("signature")) {
        if(!json["signature"].is_string()) { return false; }
        signature = json["signature"].get<std::string>(); // the signature may have been updated
    }

    // Validate signing address and signature
    auto network_type = monero_network_type::STAGENET;
    if(!monero_utils::is_valid_address(signing_address, network_type)) {
        log_error("verify: Invalid signing address");
        return false;
    }
    if(signature.length() != 93 || !neroshop::string_tools::contains_first_of(signature, "Sig")) {
        log_error("verify: Invalid signature");
        return false;
    }

    // Verify the signed message
    if(!signature_wallet().verify_message(signed_message, signing_address, signature).m_is_good) {
        log_error("verify: Data verification failed");
        return false;
    }

    return true;
}

//-----------------------------------------------------------------------------

void Node::expire(const std::string& key, const std::string& value) {
    db::Sqlite3 * database = neroshop::get_database();

    nlohmann::json json;
    try {
        json = nlohmann::json::parse(value);
    } catch (const nlohmann::json::parse_error& e) {
        std::cerr << "JSON parsing error: " << e.what() << std::endl;
        return; // Invalid value, exit function
    }

    if(json.contains("expiration_date")) {
        if(!json["expiration_date"].is_string()) {
            if(remove(key) == true) {
                int error = database->execute_params("DELETE FROM mappings WHERE key = ?1", { key });
                error = database->execute_params("DELETE FROM hash_table WHERE key = ?1", { key });
            }
            return; // Invalid expiration_date, exit function
        }
        std::string expiration_date = json["expiration_date"].get<std::string>();
        if(neroshop::timestamp::is_expired(expiration_date)) {
            // Remove the data from hash table if it was previously stored
            if((data.count(key) > 0)) {
                log_debug("expire: Data with key ({}) has expired. Removing from hash table ...", key);
                if(remove(key) == true) {
                    int error = database->execute_params("DELETE FROM mappings WHERE key = ?1", { key });
                    error = database->execute_params("DELETE FROM hash_table WHERE key = ?1", { key });
                }
            }
        }
    }
}

//-----------------------------------------------------------------------------

int Node::cache(const std::string& key, const std::string& value) {
    db::Sqlite3 * database = neroshop::get_database();
    int rescode = SQLITE_OK;

    // A UNIQUE INDEX is automatically created for "key" in the database: https://sqlite.org/lang_createtable.html#unique_constraints
    database->execute("CREATE TABLE IF NOT EXISTS hash_table("
        "key TEXT, value TEXT, UNIQUE(key));");

    // To prevent SQLite from throwing a UNIQUE constraint failed error
    // If the key already exists, just update the value to the one we tried to insert (excluded.value): https://sqlite.org/lang_upsert.html#examples
    rescode = database->execute_params("INSERT INTO hash_table (key, value) VALUES (?1, ?2) "
        "ON CONFLICT(key) DO UPDATE SET value = excluded.value;", { key, value });
    {
        std::scoped_lock lock(announce_mutex);
        announce_log.push_back(key); // announce() tells our peers about it
    }
    return (rescode == SQLITE_OK);
}

//-----------------------------------------------------------------------------

void Node::purge() {
    while (running) {
        std::unique_lock<std::mutex> lock(cv_mutex);
        cv.wait_for(lock, NEROSHOP_DHT_DATA_REMOVAL_INTERVAL);
        if (!running) break; // Exit if not running during wait
        //------------------------------------------------------------
        if(!data.empty()) { log_info("Performing periodic data removal"); }

        for (const auto& [key, value] : data) {
            expire(key, value);
        }
    }

    log_info("[purge] Exiting thread");
}

//-----------------------------------------------------------------------------

void Node::stop_threads() {
    running = false;

    cv.notify_all(); // Wake all sleeping threads like heartbeat(), refresh(), etc.
}

//-----------------------------------------------------------------------------

void Node::heartbeat() {
    // This code will run concurrently with the listen/receive loop
    while (running) {
        std::unique_lock<std::mutex> lock(cv_mutex);
        cv.wait_for(lock, NEROSHOP_DHT_NODE_HEARTBEAT_INTERVAL);
        if (!running) break; // Exit if not running during wait
        //------------------------------------------------------------
        int total_failures = 0;
        int total_successes = 0;

        auto start = std::chrono::high_resolution_clock::now();

        for (int i = 0; i < 256; ++i) {
            std::vector<std::weak_ptr<Node>> snapshot;

            { // scope for shared lock to take a snapshot (needed due to remove_node()'s internal unique_lock and this shared_lock causing a deadlock or silent failure in removing a node)
                const Bucket& bucket = routing_table->buckets[i];
                std::shared_lock lock(bucket.mutex);

                for (const auto& sptr : bucket.nodes) {
                    snapshot.emplace_back(sptr); // Avoids ref count bump here
                }
            }

            // Process snapshot after releasing the lock
            for (auto& weak_node : snapshot) {
                auto node = weak_node.lock(); // ref count +1 here // Lock so we can interact with the node (increases ref count by 1 but will decrease it at end of loop iteration or block)

                if (!node) continue; // skip null pointers
                if (node->is_hardcoded()) continue; // Skip the hardcoded nodes

                std::string node_dest = node->get_address();
                uint16_t node_port = node->get_port();

                auto result = ping_peer(node_dest, node_port);
                if (result == PingResult::Error) continue;

                if (result == PingResult::Pong) {
                    node->check_counter.store(0);
                    node->announce_retry.store(true);
                    total_successes += 1; // Count this success
                } else {
                    node->check_counter.fetch_add(1);
                    total_failures += 1; // Count this failure
                }

                log_debug("heartbeat: Checked on {}:{} (failures: {}, status: {})", node_dest, node_port, node->check_counter.load(), node->get_status_as_string());

                if (node->is_dead()) { // scope for unique_lock in remove_node()
                    routing_table->remove_node(node->get_id()); // Safe: no shared lock held
                }
            } // <-- ref count -1 here when `node` goes out of scope
        } // for loop

        auto end = std::chrono::high_resolution_clock::now();
        auto duration = std::chrono::duration_cast<std::chrono::milliseconds>(end - start);

        int total_nodes_checked = total_successes + total_failures;
        if(total_nodes_checked > 0) {
            log_info("PERIODIC health check completed in {}ms, {} failed, {} succeeded, {} total\n", duration.count(), total_failures, total_successes, total_nodes_checked);
        }
        // if the "completion time" ms is bigger than 800ms then it means it waited the full ping timeout ms of 800ms but the nodes were likely dead already
        // If the health check for a single node surpasses the ping timeout (800ms), for example: "completed in 1274ms, 1 failed, 0 succeeded, 1 total",
        // Subtract the ping timeout (800ms) from the "completion time": 1274ms - 800ms = 477ms
        // With this, you'll get the actual (true) ms it took to complete the node liveliness check for a single node
        // 1277ms, 1034ms, 1338ms, 1274ms, 1106ms, 1206ms --> Subtract 800ms --> 477ms, 234ms, 538ms, 474ms, 306ms, 406ms --> Actual ms (single node)
    }

    log_info("[heartbeat] Exiting thread");
}

//-----------------------------------------------------------------------------

void Node::on_ping(const std::vector<uint8_t>& buffer, const std::string& sender_dest) {
    if (buffer.empty()) return;
    #if defined(NEROSHOP_USE_PROTOBUF)
    neroshop::DhtMessage msg;
    if (!msg.ParseFromArray(buffer.data(), static_cast<int>(buffer.size()))) {
        log_warn("on_ping: invalid Protobuf payload");
        return;
    }

    if (!msg.has_query()) {
        // Not a query message
        return;
    }

    const neroshop::Query& query = msg.query();
    if (query.query() != "ping") {
        // Not a ping query
        return;
    }

    std::string sender_addr;
    auto network_type = get_network_type();

    switch(network_type) {
        case NetworkType::I2P:
            assert(!sender_dest.empty() && "sender destination is empty!");
            sender_addr = SamClient::to_i2p_address(sender_dest); // TODO: Fetch sender_dest from ping query rather than from function arg if possible
            break;
        case NetworkType::Tor:
            sender_addr = sender_dest; // TODO: Fetch from ping query if possible
            break;
    }

    const auto& args_map = query.args();

    auto id_it = args_map.find("id");
    if (id_it == args_map.end()) {
        log_warn("on_ping: missing sender id in ping args");
        return;
    }
    std::string sender_id = id_it->second;

    uint16_t sender_port = NEROSHOP_P2P_DEFAULT_PORT;
    auto port_it = args_map.find("port");
    if (port_it != args_map.end()) {
        try {
            sender_port = static_cast<uint16_t>(std::stoi(port_it->second));
        } catch (const std::exception& e) {
            log_warn("on_ping: invalid port value in args: {}", port_it->second);
            return;
        }
    }

    // Validate node id
    std::string calculated_node_id = generate_node_id(sender_addr);
    if (sender_id == calculated_node_id) {
        bool has_node = routing_table->has_node(sender_id);
        if (!has_node && !is_hardcoded(sender_addr, sender_port)) { // Exclude seed nodes from routing table
            auto node_that_pinged = std::make_unique<Node>(sender_addr, sender_port);
            bool added = routing_table->add_node(std::move(node_that_pinged)); // Already has internal write_lock
            persist_routing_table(sender_addr, sender_port);

            // Its bucket is full, but it still has to be told about our data
            if (!added && !routing_table->has_node(sender_id)) {
                std::scoped_lock lock(announce_mutex);
                auto it = std::find_if(announce_extra.begin(), announce_extra.end(), [&](const auto& node) { return node->get_id() == sender_id; });
                if (it != announce_extra.end()) {
                    (*it)->announce_retry.store(true);
                } else {
                    announce_extra.push_back(std::make_shared<Node>(sender_addr, sender_port));
                    if (announce_extra.size() > NEROSHOP_DHT_NODES_PER_BUCKET * 10) announce_extra.pop_front();
                }
            }
        }
    }
    #endif
}

//-----------------------------------------------------------------------------

void Node::on_map(const std::vector<uint8_t>& buffer, const std::string& sender_dest) {
    if (buffer.empty()) return;
    #if defined(NEROSHOP_USE_PROTOBUF)
    neroshop::DhtMessage msg;
    if (!msg.ParseFromArray(buffer.data(), static_cast<int>(buffer.size()))) {
        log_warn("on_map: invalid protobuf payload");
        return;
    }

    if (!msg.has_query()) {
        // Not a query message
        return;
    }

    const neroshop::Query& query = msg.query();
    if (query.query() != "map") {
        // Not a map query, ignore
        return;
    }

    std::string sender_addr;
    auto network_type = get_network_type();

    switch(network_type) {
        case NetworkType::I2P:
            assert(!sender_dest.empty() && "sender destination is empty!");
            sender_addr = SamClient::to_i2p_address(sender_dest); // TODO: Fetch sender_dest from map query rather than from function arg
            break;
        case NetworkType::Tor:
            sender_addr = sender_dest; // TODO: Fetch sender_dest from map query
            break;
    }

    const auto& args_map = query.args();

    auto id_it = args_map.find("id");
    if (id_it == args_map.end()) {
        log_warn("on_map: missing sender id in map args");
        return;
    }
    std::string sender_id = id_it->second;

    uint16_t sender_port = NEROSHOP_P2P_DEFAULT_PORT;
    auto port_it = args_map.find("port");
    if (port_it != args_map.end()) {
        try {
            sender_port = static_cast<uint16_t>(std::stoi(port_it->second));
        } catch (const std::exception& e) {
            log_warn("on_map: invalid port value in args: {}", port_it->second);
            return;
        }
    }

    auto key_it = args_map.find("key");
    if (key_it == args_map.end()) {
        log_warn("on_map: missing key in map args");
        return;
    }
    std::string key = key_it->second;

    // Validate node id
    std::string calculated_node_id = generate_node_id(sender_addr);
    if (sender_id == calculated_node_id) {
        // Save this peer as provider for the key
        add_provider(key, Peer{sender_addr, sender_port});
    }
    #endif
}

//-----------------------------------------------------------------------------

Node* Node::instance = nullptr;

std::atomic<bool> already_shutting_down;

void Node::signal_handler(int signum) {
    if (already_shutting_down.exchange(true)) return; // Prevent multiple triggers

    std::cout << "\n";
    if (Node::instance) {
        Node::instance->stop_threads(); // Safe call into instance
    }
}

//-----------------------------------------------------------------------------

void Node::run() {
    Node::instance = this; // Save this pointer for signal handling
    std::signal(SIGINT, Node::signal_handler); // Register signal handler - Handles Ctrl+C

    std::thread heartbeat_thread(&Node::heartbeat, this);
    std::thread refresh_thread(&Node::refresh, this);
    std::thread announce_thread(&Node::announce, this);

    switch (Node::network_type_) {
        case NetworkType::I2P:
            run_i2p();
            break;
        case NetworkType::Tor:
            run_tor();
            break;
        /*case NetworkType::Reticulum:
            run_reticulum();
            break;*/
        default:
            throw std::runtime_error("Unsupported network type");
    }

    heartbeat_thread.join();
    refresh_thread.join();
    announce_thread.join();
}

//-----------------------------------------------------------------------------

void Node::run_reticulum() {
    /*log_info("[run] Listening for Reticulum packets...");

    while (running) {
        reticulum_client->loop();
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }

    log_info("[run] Stopped listening for Reticulum packets.");*/
}

//-----------------------------------------------------------------------------

#if defined(NEROSHOP_USE_PROTOBUF)
void Node::handle_reply(const DhtMessage& msg, const std::vector<uint8_t>& message) {
    const auto& tid = msg.has_error() ? msg.error().tid() : msg.response().tid();
    if (tid.compare(0, 6, "image-") != 0) {
        if (msg.has_error()) {
            std::cout << "\033[91m" << msg.error().DebugString() << "\033[0m\n";
        }
        #ifdef NEROSHOP_DEBUG
        else {
            std::cout << "\033[32m" << msg.response().DebugString() << "\033[0m\n";
        }
        #endif
    }
    if (tid.empty()) return;

    std::scoped_lock lock(pending_mutex);
    auto it = pending_requests.find(tid);
    if (it != pending_requests.end()) {
        it->second.set_value(message);
        pending_requests.erase(it);
    }
}
#endif

void Node::handle_reticulum_message(const std::vector<uint8_t>& message) {
    // same ParseFromArray / msgpack_unpack_next dispatch as handle_tor_message,
    // then reticulum_client->send(sender_destination_hash, response) instead of send_query()
    #if defined(NEROSHOP_USE_PROTOBUF)
    neroshop::DhtMessage msg;
    if (!msg.ParseFromArray(message.data(), static_cast<int>(message.size()))) {
        log_warn("handle_reticulum_message: invalid protobuf payload");
        return;
    }

    if (msg.has_query()) {
        const auto& query = msg.query();
        const auto& args = query.args();

        auto it = args.find("address");
        if (it == args.end() || it->second.empty()) {
            log_warn("handle_reticulum_message: query missing sender address, cannot reply");
            return;
        }
        std::string sender_address = it->second;

        std::vector<uint8_t> response = neroshop::rpc::protobuf_process(message, *this, false);
        send_query(sender_address, 0, response); // port unused for Reticulum

        on_ping(message, sender_address);
        on_map(message, sender_address);
    }
    else if (msg.has_response() || msg.has_error()) {
        handle_reply(msg, message);
    }
    else {
        log_warn("handle_reticulum_message: Unknown protobuf message type received");
    }
    #endif
}

//-----------------------------------------------------------------------------

void Node::handle_reticulum_peer_discovered(const std::string& destination_hash_hex) {
    log_info("Discovered neroshop peer via Reticulum: {}", destination_hash_hex);
    auto node = std::make_unique<Node>(destination_hash_hex, 0); // port unused for Reticulum addressing
    routing_table->add_node(std::move(node));
}

//-----------------------------------------------------------------------------

void Node::handle_lxmf_message(const std::string& source_hash, const std::string& title, const std::string& content) {
    log_info("LXMF message from {}: \"{}\" — {}", source_hash, title, content);
}

//-----------------------------------------------------------------------------

void Node::run_i2p() {
    log_info("[run] Listening for I2P datagrams...");

    unsigned int threads = std::thread::hardware_concurrency();
    ThreadPool pool(threads);
    std::vector<char> buffer(SAM_DATAGRAM_BUFSIZE);
    bool session_lost = false;

    while (running) {
        if(!session_lost && !sam_client->is_session_alive()) {
            session_lost = true;
            log_error("run: The I2P router has closed the SAM session. Restart the daemon to rejoin the network");
        }

        fd_set readfds;
        FD_ZERO(&readfds);
        FD_SET(sam_client->get_socket(), &readfds);

        // Set timeout for select (e.g., 1 second)
        timeval timeout;
        timeout.tv_sec = 0;
        timeout.tv_usec = 100000; // 100 milliseconds

        int ready = sockets::select(sam_client->get_socket() + 1, &readfds, nullptr, nullptr, &timeout);
        if (ready < 0) {
            perror("select");
            break; // or continue, depending on our needs
        } else if (ready == 0) {
            // Timeout — no data available right now, loop again
            continue;
        }

        if (FD_ISSET(sam_client->get_socket(), &readfds)) {
            sockaddr_in from_addr = {};
            socklen_t addr_len = sizeof(from_addr);
            ssize_t received_bytes = sockets::recvfrom(sam_client->get_socket(), buffer.data(), buffer.size(), 0, (sockaddr*)&from_addr, &addr_len);

            if (received_bytes < 0) {
                if (errno == EAGAIN || errno == EWOULDBLOCK) {
                    // No data available right now — not an error
                    ////log_debug("No message received (timeout)");
                    continue; // timeout or non-blocking, ignore
                } else {
                    perror("recvfrom");
                    // Handle actual error
                    continue; // or break (depending on your use case)
                }
            }
            if (received_bytes == 0) {
                log_debug("run: Received 0 bytes, ignoring");
                continue;
            }
            if(sam_client->get_socket() < 0 && errno == ENOTCONN) {
                log_error("run: Socket is closed.");
                break; // Exit the loop as the socket is no longer valid
            }

            // Convert buffer to string (safely)
            std::string message(buffer.data(), received_bytes);
            std::string sender_ip = inet_ntoa(from_addr.sin_addr);
            int sender_port = ntohs(from_addr.sin_port);

            pool.enqueue([message, sender_ip, sender_port, this] { // Capture by reference (&) modifies the original variable (use 'mutable' to modify variables captured by value)
                log_info("RECEIVED from {}:{} ({} bytes)", sender_ip, sender_port, message.size());

                // Parse SAM message format and extract destination and payload
                std::string dest_b64, sender_i2p;
                std::vector<uint8_t> payload_bytes;
                try {
                    SamDatagram datagram = SamClient::datagram_parse(message);
                    dest_b64 = std::move(datagram.destination);
                    payload_bytes = std::move(datagram.payload);
                    // Convert base64 destination to I2P address
                    sender_i2p = SamClient::to_i2p_address(dest_b64);
                    sam_client->cache_destination(sender_i2p, dest_b64); // the callbacks below send to this address
                } catch (const std::exception& e) {
                    log_warn("run: ignoring malformed SAM datagram: {}", e.what());
                    return;
                }

                //-----------------------------------------------------------
                // Transition from nlohmann-json to Protobuf
                //-----------------------------------------------------------
                #if defined(NEROSHOP_USE_PROTOBUF)
                neroshop::DhtMessage msg;
                if (!msg.ParseFromArray(payload_bytes.data(), static_cast<int>(payload_bytes.size()))) {
                    log_warn("run: invalid Protobuf payload");
                    return;
                }

                if (msg.has_query()) {
                    const neroshop::Query& query = msg.query();

                    // Process query and obtain response bytes
                    std::vector<uint8_t> response = neroshop::rpc::protobuf_process(payload_bytes, *this, false);

                    // Send response
                    try {
                        sam_client->datagram_send(dest_b64, response);
                    } catch (const std::exception& e) {
                        log_error("run: {}", e.what());
                    }

                    // Run callbacks
                    on_ping(payload_bytes, dest_b64);
                    on_map(payload_bytes, dest_b64);
                }
                else if (msg.has_response() || msg.has_error()) {
                    handle_reply(msg, payload_bytes);
                }
                else {
                    log_warn("run: Unknown Protobuf message type received");
                }
                #endif

                //-----------------------------------------------------------
                // Transition from nlohmann-json to msgpack-cxx
                //-----------------------------------------------------------
                #if defined(NEROSHOP_USE_MSGPACK)
                try {
                    // Unpack the payload bytes
                    msgpack_unpacked msg;
                    msgpack_unpacked_init(&msg);
                    bool valid = msgpack_unpack_next(&msg, reinterpret_cast<const char*>(payload_bytes.data()), payload_bytes.size(), nullptr) == MSGPACK_UNPACK_SUCCESS;
                    if (!valid) {
                        log_warn("run: invalid MessagePack payload");
                        msgpack_unpacked_destroy(&msg);
                        return;
                    }
                    const msgpack_object& root = msg.data;
                    // Bug: Deformed "id" field on receiving ping reply (pong)
                    const msgpack_object* response_obj = rpc::msgpack_find(&root, "response");
                    if (response_obj && response_obj->type == MSGPACK_OBJECT_MAP) {
                        const msgpack_object* obj_id = rpc::msgpack_find(response_obj, "id");
                        if (obj_id && obj_id->type == MSGPACK_OBJECT_STR) {
                            // Deep copy string immediately here inside lambda scope
                            std::string id_str(obj_id->via.str.ptr, obj_id->via.str.size);
                            std::cout << "ID: " << id_str << "\n";
                        } else {
                            log_error("Invalid or missing id field in response");
                        }
                    } else {
                        log_error("Missing or invalid response field in root");
                    }
                    // Determine if this is a query or response by checking keys
                    const msgpack_object* query_obj = rpc::msgpack_find(&root, "query");
                    if (query_obj != nullptr && query_obj->type == MSGPACK_OBJECT_STR) {
                        // It's a request (query)
                        ////std::string query_str(query_obj->via.str.ptr, query_obj->via.str.size);

                        // Convert root to byte vector for msgpack_process
                        const char* buff = reinterpret_cast<const char*>(payload_bytes.data());
                        std::vector<uint8_t> request_bytes(buff, buff + payload_bytes.size());

                        // Process the request & get response as MessagePack bytes
                        std::vector<uint8_t> response = neroshop::rpc::msgpack_process(request_bytes, *this, false);

                        // Send response (exceptions are handled below)
                        sam_client->datagram_send(dest_b64, response);

                        // Run callbacks here
                        // ...
                    }
                    else {
                        // Check for response or error keys to handle accordingly
                        if (rpc::msgpack_find(&root, "response") != nullptr) {
                            // Print response
                            rpc::msgpack_print_object(&root, 1);
                            // Get tid key to fulfill promises and complete futures as before
                            const msgpack_object* tid_obj = rpc::msgpack_find(&root, "tid");
                            if (tid_obj && tid_obj->type == MSGPACK_OBJECT_STR) {
                                std::string tid(tid_obj->via.str.ptr, tid_obj->via.str.size);
                                std::scoped_lock lock(pending_mutex);
                                auto it = pending_requests.find(tid);
                                if (it != pending_requests.end()) {
                                    // Pass the original MessagePack bytes (payload_bytes) directly
                                    it->second.set_value(payload_bytes);  // Directly set the MessagePack object or wrapped buffer
                                    pending_requests.erase(it);
                                }
                            }
                        }
                        else if (rpc::msgpack_find(&root, "error") != nullptr) {
                            // Print error
                            rpc::msgpack_print_object(&root, 2);
                        }
                        else {
                            log_warn("run: Unknown MessagePack message type");
                        }
                    }

                    msgpack_unpacked_destroy(&msg);
                } catch (const std::exception& e) {
                    log_error("run: exception during message processing: {}", e.what());
                }
                #endif
                //-----------------------------------------------------------
                // Old nlohmann-json version
                //-----------------------------------------------------------
                /*// Test to see if payload is valid JSON
                nlohmann::json json_payload;
                try {
                    json_payload = nlohmann::json::from_msgpack(payload_bytes);
                } catch (const std::exception& e) {
                    std::cerr << "\033[91m" << e.what() << " \033[0m\n";
                }
                // ONLY queries can be replied to in this loop, NOT responses!!!
                if (json_payload.contains("query")) {
                    // Print out the parsed datagram
                    log_debug("run: \n{}\n{}{}{}", sender_i2p, "\033[33m", json_payload.dump(), color_reset);

                    // Process the payload (which should be in msgpack form)
                    std::vector<uint8_t> response = neroshop::rpc::msgpack_process(payload_bytes, *this, false);

                    // Now we need to construct a new SAM message for the SAM UDP bridge (port 7655)
                    // Construct SAM header
                    std::string header = "3.0 " + sam_client->get_nickname() + " " + dest_b64 + "\n";

                    // Compose datagram: header + response
                    std::vector<uint8_t> datagram;
                    datagram.reserve(header.size() + response.size()); // optional: improves performance
                    datagram.insert(datagram.end(), header.begin(), header.end());
                    datagram.insert(datagram.end(), response.begin(), response.end());

                    // Send back a response to the same from_addr we recvfrom (SAM UDP bridge at port 7655)
                    int bytes_sent = sockets::sendto(sam_client->get_socket(), datagram.data(), datagram.size(), 0,
                                    (sockaddr*)&from_addr, addr_len);
                    if (bytes_sent < 0) {
                        perror("sendto");
                    }

                    // Run callbacks —
                    on_ping(payload_bytes, dest_b64);
                    on_map(payload_bytes, dest_b64);
                    ////if(json_payload["query"] == "ping") {} // on_ping
                } else if (json_payload.contains("response")) {
                      // Print out the parsed datagram
                      log_debug("run: \n{}\n{}{}{}", sender_i2p, "\033[32m", json_payload.dump(), color_reset);

                      // Match this response to a pending TID/request, if you're tracking queries
                      std::string tid = json_payload["tid"].get<std::string>();
                      std::string version = json_payload["version"].get<std::string>();
                      std::string node_id = json_payload["response"]["id"].get<std::string>();

                      // This triggers future.get() in send_*() to return immediately.
                      if (tid.empty()) return;
                      std::scoped_lock lock(pending_mutex);
                      auto it = pending_requests.find(tid);
                      if (it != pending_requests.end()) {
                          it->second.set_value(json_payload); // fulfill the promise
                          pending_requests.erase(it);
                          return; // Done, don't double-handle it
                      }
                } else if (json_payload.contains("error")) {
                    // Print out the parsed datagram
                    log_debug("run: \n{}{}{}", "\033[91m", json_payload.dump(), color_reset);
                } else {
                    log_warn("Unknown message type — skipping");
                }*/
            });
        } // FD
    } // while(running)

    log_info("[run] Stopped listening for datagrams.");
}

//-----------------------------------------------------------------------------

void Node::run_tor() {
    log_info("[run] Listening for Tor TCP framed messages...");

    // Writing to a connection that the other side has closed must fail with EPIPE instead of killing the daemon
    #if defined(SIGPIPE) // Windows has no SIGPIPE
    std::signal(SIGPIPE, SIG_IGN);
    #endif

    unsigned int threads = std::max(1u, std::thread::hardware_concurrency());
    TorFrames frames;
    // A slow upload or large incoming reply must leave workers for small messages.
    TorUploads uploads; // Outlives the workers that add to it
    ThreadPool bulk(4);
    ThreadPool pool(threads);

    // --- Step 1: Setup a listening socket on localhost:50881 ---
    sockets::Handle listen_fd = sockets::socket(AF_INET, SOCK_STREAM, 0);
    if (listen_fd < 0) {
        log_error("Failed to create listening socket");
        return;
    }

    if (!sockets::selectable(listen_fd)) {
        sockets::close(listen_fd);
        throw std::runtime_error("Tor listener exceeds select descriptor limit");
    }

    #ifndef _WIN32
    int opt = 1;
    setsockopt(listen_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
    #endif

    sockaddr_in listen_addr{};
    listen_addr.sin_family = AF_INET;
    listen_addr.sin_port = htons(get_port()); // Use already-reserved port
    listen_addr.sin_addr.s_addr = inet_addr("127.0.0.1");//INADDR_ANY;

    if (sockets::bind(listen_fd, (sockaddr*)&listen_addr, sizeof(listen_addr)) < 0) {
        sockets::close(listen_fd);
        throw std::runtime_error(std::string("Failed to bind to port ") + std::to_string(get_port()));
    } else {
        log_info("Listening on 127.0.0.1:{} for incoming Tor connections...", get_port());
    }

    if (::listen(listen_fd, SOMAXCONN) < 0) {
        log_error("Failed to listen on 127.0.0.1:{}", static_cast<int>(get_port()));
        sockets::close(listen_fd);
        return;
    }


    // --- Step 2: Start main loop ---
    while (running) {
        fd_set readfds;
        FD_ZERO(&readfds);

        FD_SET(listen_fd, &readfds);
        sockets::Handle maxfd = listen_fd;

        bool paused = false;
        {
            std::scoped_lock lock(tor_peers_mutex);
            const auto now = TorFrames::Clock::now();
            std::vector<std::string> expired;
            for (const auto& [peer, client] : tor_peers) {
                const sockets::Handle fd = client->get_socket();
                auto& stream = tor_buffers[peer];
                if (!sockets::selectable(fd) || stream.expired(now)) {
                    expired.push_back(peer);
                    continue;
                }
                if (frames.readable(stream, now)) {
                    #ifdef _WIN32
                    if (readfds.fd_count >= FD_SETSIZE) {
                        expired.push_back(peer);
                        continue;
                    }
                    #endif
                    FD_SET(fd, &readfds);
                    maxfd = std::max(maxfd, fd);
                } else paused = true;
            }
            for (const auto& peer : expired) drop_tor_peer(peer);
        }

        // A paused socket may already be readable. Only poll it again after
        // a worker has had time to free space, even if no new data arrives.
        timeval timeout = {0, paused ? 20000 : 100000};
        int ready = sockets::select(maxfd + 1, &readfds, nullptr, nullptr, &timeout);
        if (ready < 0) {
            if (errno == EINTR || errno == EBADF) continue; // Interrupted, or a connection was just replaced
            log_error("select() failed: {}", strerror(errno));
            break;
        }
        if (ready == 0) continue; // Timeout, loop again

        // Step 3: Handle new incoming connections
        if (FD_ISSET(listen_fd, &readfds)) {
            sockaddr_in client_addr{};
            socklen_t client_len = sizeof(client_addr);
            sockets::Handle client_fd = sockets::accept(listen_fd, (sockaddr*)&client_addr, &client_len);
            if (client_fd < 0) {
                log_warn("Failed to accept incoming connection");
                continue;
            } else if (!sockets::selectable(client_fd)) {
                sockets::close(client_fd);
            } else {
                auto tm = socks5_client ? socks5_client->get_tor_manager() : nullptr;
                auto new_client = std::make_shared<Socks5Client>("127.0.0.1", tm ? tm->get_socks_port() : 9050);
                new_client->adopt_socket(client_fd); // <- you'll need to add this method

                {
                    std::scoped_lock lock(tor_peers_mutex); // optional, if multithreaded
                    // Not the fd: it gets reused, and a late reply would go to the wrong peer
                    std::string peer_id = "incoming_" + std::to_string(++tor_connection_count);
                    tor_peers[peer_id] = std::move(new_client);
                }

                log_info("Accepted incoming Tor connection (fd={})", client_fd);
            }
        }

        // Step 4: Handle data from connected peers
        std::vector<std::string> peers_to_remove;

        {
            std::scoped_lock lock(tor_peers_mutex);
            for (auto& [peer, client] : tor_peers) {
                const sockets::Handle fd = client->get_socket();
                if (!sockets::selectable(fd) || !FD_ISSET(fd, &readfds)) continue;
                auto& stream = tor_buffers[peer];
                if (!frames.start(stream)) continue;
                // Never consume bytes belonging to the next frame. Each ready
                // connection gets one read per round, including under load.
                const bool header = stream.received < 4;
                auto* dest = header ? reinterpret_cast<uint8_t*>(&stream.length) + stream.received
                                    : stream.frame->bytes.data() + (stream.received - 4);
                const auto remaining = (header ? 4 : stream.length + 4) - stream.received;
                const auto n = sockets::recv_nowait(fd, dest, remaining);
                if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) continue;
                if (n <= 0) {
                    peers_to_remove.push_back(peer);
                    continue;
                }
                tor_unanswered.erase(peer);
                stream.last = TorFrames::Clock::now();
                stream.received += n;
                if (header) {
                    if (stream.received == 4) {
                        stream.length = ntohl(stream.length);
                        if (!TorFrames::valid(stream.length)) peers_to_remove.push_back(peer);
                    }
                    continue;
                }
                if (stream.received < 4 + stream.length) continue;
                stream.received = 0;
                auto frame = std::move(stream.frame);
                auto& bytes = frame->bytes;
                std::string onion(reinterpret_cast<const char*>(bytes.data()), 56);
                onion += ".onion";
                tor_unanswered.erase(onion); // Older versions answer on a connection of their own
                const uint16_t port = (bytes[56] << 8) | bytes[57];
                auto& workers = frame->large() ? bulk : pool;
                workers.enqueue([this, &uploads, frame, onion, port, connection = std::weak_ptr<Socks5Client>(client)] {
                    try {
                        auto& data = frame->bytes;
                        data.erase(data.begin(), data.begin() + 58);
                        handle_tor_message(frame, onion, port, connection, uploads);
                    } catch (const std::exception& e) {
                        log_error("handle_tor_message: {}", e.what());
                    }
                });
            }

            // Remove disconnected peers and their buffers
            for (const auto& peer : peers_to_remove) drop_tor_peer(peer);
        } // Mutex released here
    }

    sockets::close(listen_fd);
    log_info("[run] Done listening for Tor TCP framed messages.");
}


//-----------------------------------------------------------------------------

void Node::handle_tor_message(const std::shared_ptr<TorFrames::Frame>& frame, const std::string& sender_onion,
        uint16_t sender_port, const std::weak_ptr<Socks5Client>& connection, TorUploads& uploads) {
    auto& message = frame->bytes;
    //-----------------------------------------------------------
    // Transition from nlohmann-json to Protobuf
    //-----------------------------------------------------------
    #if defined(NEROSHOP_USE_PROTOBUF)
    neroshop::DhtMessage msg;
    if (!msg.ParseFromArray(message.data(), static_cast<int>(message.size()))) {
        log_warn("handle_tor_message: invalid protobuf payload");
        return;
    }

    log_info("RECEIVED from {}:{} ({} bytes)", sender_onion, sender_port, message.size());

    if (msg.has_query()) {
        const auto& query = msg.query();
        // Even the largest manifest fits in 9 KiB. Do not echo arbitrary tids.
        if (query.query() == "get_image") {
            if (message.size() > 10240 || query.tid().size() > 64) return;
            // Keep the original charge until the reply has been written.
            uploads.enqueue(connection, [this, frame, connection] {
                if (connection.expired()) return;
                try {
                    send_tor_reply(connection, rpc::protobuf_process(frame->bytes, *this, false));
                } catch (const std::exception& e) {
                    log_error("get_image: {}", e.what());
                }
            });
            return;
        }

        // Process the query
        std::vector<uint8_t> response = neroshop::rpc::protobuf_process(message, *this, false);

        // Send back the response on the same connection. Connecting back takes another onion circuit,
        // and fails while the sender's hidden service is not published yet
        if (!send_tor_reply(connection, response)) {
            send_query(sender_onion, sender_port, response);
        }

        // Run callbacks here
        on_ping(message, sender_onion);
        on_map(message, sender_onion);
    }
    else if (msg.has_response() || msg.has_error()) {
        handle_reply(msg, message);
    }
    else {
        log_warn("handle_tor_message: Unknown protobuf message type received");
    }
    #endif

    //-----------------------------------------------------------
    // Transition from nlohmann-json to msgpack-c
    //-----------------------------------------------------------
    #if defined(NEROSHOP_USE_MSGPACK)
    try {
        // Unpack MessagePack bytes into msgpack_object
        msgpack_unpacked msg;
        msgpack_unpacked_init(&msg);
        bool valid = msgpack_unpack_next(&msg, reinterpret_cast<const char*>(message.data()), message.size(), nullptr) == MSGPACK_UNPACK_SUCCESS;
        if (!valid) {
            log_warn("run: invalid MessagePack payload");
            msgpack_unpacked_destroy(&msg);
            return;
        }
        const msgpack_object& root = msg.data;

        // Find key inside of the root map
        const msgpack_object* query_obj = rpc::msgpack_find(&root, "query");

        if (query_obj && query_obj->type == MSGPACK_OBJECT_STR) {
            // Handle query (request) message
            std::string query_str(query_obj->via.str.ptr, query_obj->via.str.size);

            // msgpack to JSON string representation
            std::string msgpack_str = rpc::msgpack_object_to_json(&root);
            log_info("RECEIVED from {}:{} ({} bytes)", sender_onion, sender_port, message.size());

            // Get sender's port from the MessagePack "args" map if present
            const msgpack_object* args_obj = rpc::msgpack_find(&root, "args");
            if (args_obj && args_obj->type == MSGPACK_OBJECT_MAP) {
                const msgpack_object* port_obj = rpc::msgpack_find(args_obj, "port");
                if (port_obj && port_obj->type == MSGPACK_OBJECT_POSITIVE_INTEGER) {
                    sender_port = static_cast<uint16_t>(port_obj->via.u64);
                }
            }

            // Process the query (request) and get the MessagePack response bytes
            std::vector<uint8_t> response = neroshop::rpc::msgpack_process(message, *this, false);

            // Send back the response on the same connection
            if (!send_tor_reply(connection, response)) {
                send_query(sender_onion, sender_port, response);
            }

            // TODO: Callbacks here
            // ...

            msgpack_unpacked_destroy(&msg);
        }
    } catch (const std::exception& ex) {
        log_error("Exception in handle_tor_message: {}", ex.what());
    }
    #endif
    //-----------------------------------------------------------
    // Old nlohmann-json version
    //-----------------------------------------------------------
    /*nlohmann::json json_payload;
    try {
        json_payload = nlohmann::json::from_msgpack(message);
    } catch (const std::exception& e) {
        log_error("handle_tor_message: Failed to parse message from {}: {}", sender_onion, e.what());
        return;
    }

    if (json_payload.contains("query")) {
        log_info("RECEIVED from {}:{} ({} bytes)", sender_onion, sender_port, message.size());

        // TODO: Get actual onion address from the message (since Tor doesn't show us the sender's .onion address)
        ////sender_onion = json_payload["args"]["address"].get<std::string>();

        // Get sender's port from the message
        if (json_payload.contains("args") && json_payload["args"].contains("port")) {
            sender_port = json_payload["args"]["port"];
        }

        std::vector<uint8_t> response = neroshop::rpc::msgpack_process(message, *this, false);
        send_query(sender_onion, sender_port, response);

        on_ping(message, sender_onion);
        on_map(message, sender_onion);
    } else if (json_payload.contains("response")) {
        log_info("RECEIVED from {}:{} ({} bytes)", sender_onion, sender_port, message.size());

        std::string tid = json_payload.value("tid", "");
        std::scoped_lock lock(pending_mutex);
        auto it = pending_requests.find(tid);
        if (it != pending_requests.end()) {
            it->second.set_value(json_payload);
            pending_requests.erase(it);
        }
    } else {
        log_warn("Unknown Tor message from {}:{}:\n{}", sender_onion, sender_port, json_payload.dump());
    }*/
}

//-----------------------------------------------------------------------------
//-----------------------------------------------------------------------------

void Node::set_network_type(NetworkType network_type) {
    Node::network_type_ = network_type;
}

//-----------------------------------------------------------------------------
//-----------------------------------------------------------------------------

std::string Node::get_id() const {
    return id;
}

//-----------------------------------------------------------------------------

/*Reticulum * Node::get_reticulum_client() const {
    return reticulum_client.get();
}*/

//-----------------------------------------------------------------------------

Socks5Client * Node::get_socks5_client() const {
    return socks5_client.get();
}

//-----------------------------------------------------------------------------

std::shared_ptr<TorManager> Node::get_tor_manager() const {
    if (!socks5_client) return nullptr;
    return socks5_client->get_tor_manager();
}

//-----------------------------------------------------------------------------

std::string Node::get_sam_version() const {
    assert(Node::network_type_ == NetworkType::I2P && "I2P is not the current network");
    if(!sam_client.get()) throw std::runtime_error("SAM client is not connected");

    return sam_client->get_sam_version();
}

//-----------------------------------------------------------------------------

SamClient * Node::get_sam_client() const {
    return sam_client.get();
}

//-----------------------------------------------------------------------------

std::string Node::get_i2p_address() const {
    assert(Node::network_type_ == NetworkType::I2P && "I2P is not the current network");
    if(sam_client) {
        return sam_client->get_i2p_address();
    }
    return i2p_address;
}

//-----------------------------------------------------------------------------

std::string Node::get_tor_address() const {
    assert(Node::network_type_ == NetworkType::Tor && "Tor is not the current network");
    if(socks5_client) {
        return socks5_client->get_tor_address();
    }
    return tor_address;
}

//-----------------------------------------------------------------------------

std::string Node::get_reticulum_address() const {
    /*if(reticulum_client) {
        //return reticulum_client->get_destination();
    }
    return reticulum_address;*/
    return "";
}

//-----------------------------------------------------------------------------

std::string Node::get_lxmf_address() const {
    return "";//return lxmf_router ? lxmf_router->delivery_address() : "";
}

//-----------------------------------------------------------------------------

std::string Node::get_address() const {
    switch(Node::network_type_) {
        case NetworkType::I2P:
            return get_i2p_address();
        case NetworkType::Tor:
            return get_tor_address();
        case NetworkType::Reticulum:
            return get_reticulum_address();
        default:
            return "";
    }
}

//-----------------------------------------------------------------------------

uint16_t Node::get_port() const {
    return port_;
}

//-----------------------------------------------------------------------------

NetworkType Node::get_network_type() {
    return Node::network_type_;
}

//-----------------------------------------------------------------------------

std::string Node::get_network_type_as_string() {
    switch(Node::network_type_) {
        case NetworkType::I2P:
            return "I2P";
        case NetworkType::Tor:
            return "Tor";
        case NetworkType::Reticulum:
            return "Reticulum";
        case NetworkType::Clearnet:
            return "Clearnet";
        default:
            throw std::runtime_error("Unknown network type");
    }
}

//-----------------------------------------------------------------------------

RoutingTable * Node::get_routing_table() const {
    if(!routing_table.get()) log_trace("get_routing_table: accessing uninitialized routing table");
    return routing_table.get();
}

//-----------------------------------------------------------------------------

std::vector<Peer> Node::get_peers() const {
    std::vector<Peer> peers_list;
    for (int i = 0; i < 256; ++i) {
        const Bucket& bucket = routing_table->buckets[i];
        std::shared_lock lock(bucket.mutex);
        for (const auto& node : bucket.nodes) {
            if (!node) continue;
            Peer peer;
            peer.address = node->get_address();
            peer.port = node->get_port();
            peer.id = node->get_id();
            peer.status = node->get_status();
            peer.distance = node->get_distance(this->get_id());
            peers_list.push_back(peer);
        }
    }
    return peers_list;
}

//-----------------------------------------------------------------------------

int Node::get_peer_count() const {
    return routing_table->get_node_count();
}

//-----------------------------------------------------------------------------

int Node::get_active_peer_count() const {
    int active_count = 0;
    for (int i = 0; i < 256; ++i) {
        const Bucket& bucket = routing_table->buckets[i];
        std::shared_lock lock(bucket.mutex);
        for (const auto& node : bucket.nodes) {
            if (!node) continue;
            if (node->get_status() == NodeStatus::Active) {
                active_count++;
            }
        }
    }
    return active_count;
}

//-----------------------------------------------------------------------------

int Node::get_idle_peer_count() const {
    int idle_count = 0;
    for (int i = 0; i < 256; ++i) {
        const Bucket& bucket = routing_table->buckets[i];
        std::shared_lock lock(bucket.mutex);
        for (const auto& node : bucket.nodes) {
            if (!node) continue;
            if (node->get_status() == NodeStatus::Inactive) {
                idle_count++;
            }
        }
    }
    return idle_count;
}

//-----------------------------------------------------------------------------

NodeStatus Node::get_status() const {
    int value = check_counter.load();
    if(value == 0) return NodeStatus::Active;
    if(value <= (NEROSHOP_DHT_MAX_HEALTH_CHECKS - 1)) return NodeStatus::Inactive;
    if(value >= NEROSHOP_DHT_MAX_HEALTH_CHECKS) return NodeStatus::Dead;
    return NodeStatus::Inactive;
}

//-----------------------------------------------------------------------------

std::string Node::get_status_as_string() const {
    int value = check_counter.load();
    if(value == 0) return "Active";
    if(value <= (NEROSHOP_DHT_MAX_HEALTH_CHECKS - 1)) return "Inactive";
    if(value >= NEROSHOP_DHT_MAX_HEALTH_CHECKS) return "Dead";
    return "Unknown";
}

//-----------------------------------------------------------------------------

std::chrono::seconds Node::get_uptime() const {
    auto now = std::chrono::steady_clock::now();
    return std::chrono::duration_cast<std::chrono::seconds>(now - start_time);
}

//-----------------------------------------------------------------------------

std::string Node::get_uptime_as_string() const {
    auto seconds = get_uptime().count();
    int h = seconds / 3600;
    int m = (seconds % 3600) / 60;
    int s = seconds % 60;

    std::ostringstream oss;
    oss << std::setfill('0') << std::setw(2) << h << ":"
        << std::setw(2) << m << ":"
        << std::setw(2) << s;
    return oss.str();
}

//-----------------------------------------------------------------------------

int Node::get_distance(const std::string& node_id) const {
    return RoutingTable::get_bucket_index(this->get_id(), node_id);
}

//-----------------------------------------------------------------------------

std::vector<std::string> Node::get_keys() const {
    std::shared_lock<std::shared_mutex> lock(data_mutex); // read only (shared)

    std::vector<std::string> keys(data.size());
    std::transform(data.begin(), data.end(), keys.begin(),
        [](const auto& pair) { return pair.first; });

    return keys;
}

//-----------------------------------------------------------------------------

std::vector<std::pair<std::string, std::string>> Node::get_data() const {
    std::shared_lock<std::shared_mutex> lock(data_mutex); // read only (shared)

    return { data.begin(), data.end() }; // constructs vector directly from map
}

//-----------------------------------------------------------------------------

int Node::get_data_count() const {
    std::shared_lock<std::shared_mutex> lock(data_mutex); // read only (shared)

    return data.size();
}

//-----------------------------------------------------------------------------

int Node::get_data_ram_usage() const {
    std::shared_lock<std::shared_mutex> lock(data_mutex); // read only (shared)

    size_t total_size = sizeof(data);

    for(const auto& [key, value] : data) {
        total_size += sizeof(std::pair<const std::string, std::string>);
        total_size += key.capacity();
        total_size += value.capacity();
    }

    // Note: this does not account for internal hash table overhead, which can vary by implementation
    return total_size;
}

//-----------------------------------------------------------------------------

std::string Node::get_cached(const std::string& key) {
    db::Sqlite3 * database = neroshop::get_database();
    if(!database) { throw std::runtime_error("database is not opened"); }
    if(!database->table_exists("hash_table")) { return ""; }

    return database->get_text_params("SELECT value FROM hash_table WHERE key = ?1 LIMIT 1", { key });
}

//-----------------------------------------------------------------------------

KeyMapper * Node::get_key_mapper() const {
    return key_mapper.get();
}

//-----------------------------------------------------------------------------

const std::vector<BootstrapNode>& Node::get_bootstrap_nodes(NetworkType type) {
    static const std::vector<BootstrapNode> i2p_nodes(std::begin(BOOTSTRAP_I2P_NODES), std::end(BOOTSTRAP_I2P_NODES));
    static const std::vector<BootstrapNode> tor_nodes(std::begin(BOOTSTRAP_TOR_NODES), std::end(BOOTSTRAP_TOR_NODES));
    static const std::vector<BootstrapNode> reticulum_nodes(std::begin(BOOTSTRAP_RETICULUM_NODES), std::end(BOOTSTRAP_RETICULUM_NODES));

    switch (type) {
        case NetworkType::I2P:
            return i2p_nodes;
        case NetworkType::Tor:
            return tor_nodes;
        case NetworkType::Reticulum:
            return reticulum_nodes;
        default:
            throw std::runtime_error("Unsupported network type");
    }
}

//-----------------------------------------------------------------------------

bool Node::has_key(const std::string& key) const {
    std::shared_lock<std::shared_mutex> lock(data_mutex); // read only (shared)

    return (data.count(key) > 0);
}

//-----------------------------------------------------------------------------

bool Node::has_key_cached(const std::string& key) const {
    db::Sqlite3 * database = neroshop::get_database();
    if(!database) { throw std::runtime_error("database is not opened"); }
    if(!database->table_exists("hash_table")) { return false; }

    return database->get_integer_params("SELECT EXISTS(SELECT key FROM hash_table WHERE key = ?1)", { key });
}

//-----------------------------------------------------------------------------

bool Node::has_value(const std::string& value) const {
    std::shared_lock<std::shared_mutex> lock(data_mutex); // read only (shared)

    for (const auto& pair : data) {
        if (pair.second == value) {
            return true;
        }
    }
    return false;
}

//-----------------------------------------------------------------------------

bool Node::is_hardcoded() const {
    const std::vector<BootstrapNode>& bootstrap_nodes = get_bootstrap_nodes(get_network_type());

    const std::string& address = get_address();
    uint16_t port = get_port();

    return std::find_if(bootstrap_nodes.begin(), bootstrap_nodes.end(),
        [&address, port](const BootstrapNode& node) {
            return node.address == address && node.port == port;
        }) != bootstrap_nodes.end();
}

//-----------------------------------------------------------------------------

bool Node::is_hardcoded(const std::string& address, uint16_t port) {
    const std::vector<BootstrapNode>& bootstrap_nodes = get_bootstrap_nodes(Node::network_type_);

    return std::find_if(bootstrap_nodes.begin(), bootstrap_nodes.end(),
        [&address, port](const BootstrapNode& node) {
            return address == node.address && port == node.port;
        }) != bootstrap_nodes.end();
}

//-----------------------------------------------------------------------------

bool Node::is_bootstrap_node() const {
    return bootstrap.load(std::memory_order_seq_cst) || is_hardcoded();
}

//-----------------------------------------------------------------------------

bool Node::is_dead() const {
    return (check_counter.load() >= NEROSHOP_DHT_MAX_HEALTH_CHECKS);
}

//-----------------------------------------------------------------------------

bool Node::is_running() const {
    return running.load();
}

//-----------------------------------------------------------------------------

bool Node::is_value_publishable(const std::string& value) {
    nlohmann::json json;
    try {
        json = nlohmann::json::parse(value);
    } catch (const nlohmann::json::parse_error& e) {
        return false; // Invalid value, return false
    }

    if(!json.is_object()) { return false; }
    if(!json.contains("metadata")) { return false; }
    if(!json["metadata"].is_string()) { return false; }
    std::string metadata = json["metadata"].get<std::string>();

    std::vector<std::string> non_publishable_metadatas = { "listing" };
    return (std::find(non_publishable_metadatas.begin(), non_publishable_metadatas.end(), metadata) == non_publishable_metadatas.end());
}

//-----------------------------------------------------------------------------

void Node::set_bootstrap(bool enabled) {
    bootstrap.store(enabled, std::memory_order_seq_cst);
}

//-----------------------------------------------------------------------------

}
