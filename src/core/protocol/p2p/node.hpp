#pragma once

#include "tor_frames.hpp"
#include "tor_uploads.hpp"
#include <optional>
#include <iostream>
#include <string>
#include <unordered_map>
#include <vector>
#include <memory> // std::unique_ptr
#include <functional> // std::function
#include <shared_mutex>
#include <deque>
#include <mutex>
#include <future>
#include <atomic>
#include <chrono>

class ThreadPool;

namespace neroshop {

//class Reticulum;
class DhtMessage;
class SamClient;
class Socks5Client;
class RoutingTable;
class KeyMapper;
struct BootstrapNode;
class TorManager;
//class LXMFRouter;

enum class NetworkType { I2P, Tor, Reticulum, Clearnet };

enum class NodeStatus { Dead, Inactive, Active };

struct Peer {
    std::string address;
    uint16_t port;
    std::string id;
    NodeStatus status;
    int distance;
};

class Node {
public:
    explicit Node(NetworkType network_type, std::shared_ptr<neroshop::TorManager> tor_manager = nullptr); // Constructor for local node (you run it)
    explicit Node(const std::string& address, uint16_t port); // Constructor for outside (remote) node
    ~Node();
    
    bool operator==(const Node& other) const {
        switch (Node::network_type_) {
            case NetworkType::I2P:
                return i2p_address == other.i2p_address;
            case NetworkType::Tor:
                return tor_address == other.tor_address;
            default:
                throw std::runtime_error("Unsupported network type in equality comparison");
        }
    }

    bool join(); // Sends a join message to the bootstrap peer to join the network. False if a peer that it named did not answer
    void join_until_connected(); // Repeats join() until the routing table has peers, and again when all are lost. Returns when the node is stopped
    void run(); // Main loop that listens for incoming messages
    void republish_once();
    bool validate(const std::string& key, const std::string& value); // Validates data before storing it
    int cache(const std::string& key, const std::string& value); // Cache data created by local client
    //---------------------------------------------------
    void persist_routing_table(const std::string& address, uint16_t port); // JIC bootstrap node faces outage and needs to recover
    void rebuild_routing_table(); // Re-builds routing table from data stored on disk

    // Identify the pooled stream without keeping a disconnected socket alive.
    std::weak_ptr<Socks5Client> send_query(const std::string& destination, uint16_t port,
        const std::vector<uint8_t>& payload, std::optional<std::chrono::steady_clock::time_point> image_deadline = {},
        const std::function<bool()>& stopped = {});
    
    bool send_ping(const std::string& destination, uint16_t port);
    std::vector<std::unique_ptr<Node>> send_find_node(const std::string& target_id, const std::string& destination, uint16_t port);
    int send_put(const std::string& key, const std::string& value);
    int send_store(const std::string& key, const std::string& value);
    std::string send_get(const std::string& key);
    std::string send_find_value(const std::string& key);
    void send_remove(const std::string& key);
    void send_map(const std::string& destination, uint16_t port); // Distributes indexing data to a single node
    std::future<std::vector<uint8_t>> send_map_v2(const std::string& destination, uint16_t port, const std::string& key, std::string& transaction_id);
    // Empty optional: no reply in time. An empty string: the peer answered without the photo.
    std::optional<std::string> send_get_image(const Peer& peer, const std::string& key, std::size_t offset,
        std::chrono::steady_clock::time_point deadline, const std::function<bool()>& stopped);
    std::deque<Peer> send_get_providers(const std::string& data_hash,
        std::chrono::steady_clock::time_point image_deadline = std::chrono::steady_clock::time_point::max(),
        const std::function<bool()>& stopped = {});

    // DHT Query Types
    bool ping(const std::string& destination, uint16_t port); // A simple query to check if a node is online and responsive.
    std::vector<std::shared_ptr<Node>> find_node(const std::string& target_id, int count) const;// override; // A query to find the contact information for a specific node in the DHT. // Finds the node closest to the target_id
    bool put(const std::string& key, const std::string& value); // A query to store a value in the DHT.    // Stores the key-value pair in the DHT
    bool store(const std::string& key, const std::string& value);
    std::string get(const std::string& key) const; // A query to get a specific value stored in the DHT.         // Retrieves the value associated with the key from the DHT
    std::string find_value(const std::string& key) const;
    bool remove(const std::string& key); // Remove a key-value pair from the DHT
    bool remove_all(); // Remove all data from in-memory hash table
    void map(const std::string& key, const std::string& value); // Maps search terms to keys
    void add_provider(const std::string& data_hash, const Peer& peer);
    void remove_providers(const std::string& data_hash);
    void remove_provider(const std::string& data_hash, const std::string& address, uint16_t port);
    std::deque<Peer> get_providers(const std::string& data_hash) const; // A query to get a list of peers for a specific torrent or infohash.
    
    // Setters
    static void set_network_type(NetworkType network_type);
    
    // Getters
    std::string get_id() const; // get ID of this node
    //Reticulum * get_reticulum_client() const;
    Socks5Client * get_socks5_client() const;
    std::shared_ptr<TorManager> get_tor_manager() const;
    SamClient * get_sam_client() const;
    std::string get_sam_version() const;
    //std::string get_public_key() const; // base64 public key
    //std::string get_private_key() const; // destination
    std::string get_address() const;
    uint16_t get_port() const;
    static NetworkType get_network_type();
    static std::string get_network_type_as_string();
    RoutingTable * get_routing_table() const;
    std::vector<Peer> get_peers() const; // Returns a list of connected peers
    int get_peer_count() const; // Returns the total number of nodes in routing table
    int get_active_peer_count() const;
    int get_idle_peer_count() const;
    NodeStatus get_status() const;
    std::string get_status_as_string() const;
    std::chrono::seconds get_uptime() const;
    std::string get_uptime_as_string() const;
    int get_distance(const std::string& node_id) const;
    std::vector<std::string> get_keys() const;
    std::vector<std::pair<std::string, std::string>> get_data() const;
    int get_data_count() const; // Returns the total number of in-memory hash table data
    int get_data_ram_usage() const;
    std::string get_cached(const std::string& key);
    KeyMapper * get_key_mapper() const;
    static const std::vector<BootstrapNode>& get_bootstrap_nodes(NetworkType type);
    
    void set_bootstrap(bool bootstrap);
    
    bool is_bootstrap_node() const;
    
    bool has_key(const std::string& key) const;
    bool is_hardcoded() const;
    static bool is_hardcoded(const std::string& address, uint16_t port);
    
    bool has_key_cached(const std::string& key) const;
    bool has_value(const std::string& value) const;
    bool is_dead() const;
    static bool is_value_publishable(const std::string& value);
    
    bool is_running() const;
    // Friends
    friend class RoutingTable;
private:
    std::string get_i2p_address() const; // base32 public key
    std::string get_tor_address() const;
    std::string get_reticulum_address() const;
    std::string get_lxmf_address() const;
    ////std::string get_clearnet_address() const;
    enum class PingResult { Pong, Error, NoReply };
    PingResult ping_peer(const std::string& destination, uint16_t port);
    void handle_reply(const DhtMessage& msg, const std::vector<uint8_t>& message);
    // Callbacks
    void on_ping(const std::vector<uint8_t>& buffer, const std::string& destination);
    void on_map(const std::vector<uint8_t>& buffer, const std::string& destination);
    // Background Threads
    void heartbeat();
    void refresh(); // Periodically sends find_node queries
    void republish(); // Periodically republishes in-memory hash table data
    void announce(); // Tells peers about our data
    void purge(); // Periodically removes expired in-memory hash table data
    // Main loops
    void run_i2p();
    void run_tor();
    void run_reticulum();
    
    std::string generate_node_id(const std::string& address, int port = -1); // Use integer for checking invalids
    // Determines if node1 is closer to the target_id than node2
    bool is_closer(const std::string& target_id, const std::string& node1_id, const std::string& node2_id);
    //---------------------------------------------------
    bool set(const std::string& key, const std::string& value); // Updates the value without changing the key. set cannot be accessed directly but only through put
    bool verify(const std::string& value) const;
    void expire(const std::string& key, const std::string& value); // Removes any expired data from hash table
    bool validate_fields(const std::string& value);
    
    std::string id; // immutable and set only once in constructor so a mutex wouldn't make sense
    std::string i2p_address; // immutable and set only once in constructor so a mutex wouldn't make sense
    std::string tor_address;
    std::string reticulum_address;
    std::atomic<uint16_t> port_;
    static NetworkType network_type_;
    std::unordered_map<std::string, std::string> data; // internal hash table that stores key-value pairs 
    mutable std::shared_mutex data_mutex;
    std::unordered_map<std::string, std::deque<Peer>> providers; // maps a data's hash (key) to a vector of Peers who have the data
    mutable std::shared_mutex providers_mutex;
    std::unique_ptr<SamClient> sam_client;
    std::unique_ptr<Socks5Client> socks5_client;
    /*std::unique_ptr<Reticulum> reticulum_client;
    std::unique_ptr<LXMFRouter> lxmf_router;*/
    std::unique_ptr<RoutingTable> routing_table;
    std::unique_ptr<KeyMapper> key_mapper;
    std::atomic<bool> bootstrap;
    std::atomic<int> check_counter; // Counter to track the number of consecutive failed checks
    std::unordered_map<std::string, std::promise<std::vector<uint8_t>>> pending_requests; // Shared between sender and listener
    std::mutex pending_mutex;
    // Announcing our data
    std::vector<std::string> announce_log; // Every key we cached, oldest first
    std::deque<std::shared_ptr<Node>> announce_extra; // Nodes that pinged us but did not fit in the routing table
    std::mutex announce_mutex; // For the two above
    // (remote node) What this peer still has to be told. Only used by the announce() thread, except for announce_retry
    size_t announced = 0; // Position in announce_log
    std::deque<std::string> unconfirmed; // Keys that were sent without a reply
    size_t announce_retries = 0;
    int announce_misses = 0; // Consecutive
    std::atomic<bool> announce_retry{false}; // Set by heartbeat() and send_put()
    // Connection pool
    std::unordered_map<std::string, std::shared_ptr<Socks5Client>> tor_peers;
    std::unordered_map<std::string, TorFrames::Stream> tor_buffers; // Received bytes that are not a full message yet. Guarded by tor_peers_mutex
    std::unordered_map<std::string, std::chrono::steady_clock::time_point> tor_unanswered; // When to reconnect if still silent. Guarded by tor_peers_mutex
    std::mutex tor_peers_mutex;
    uint64_t tor_connection_count = 0; // Makes tor_peers keys unique. Guarded by tor_peers_mutex
    // With tor_peers_mutex held. A reply deadline cannot distinguish silence from local backpressure.
    bool tor_busy(const std::string& peer) const {
        auto it = tor_buffers.find(peer);
        return it != tor_buffers.end() && (it->second.received || it->second.used->load());
    }
    void handle_tor_message(const std::shared_ptr<TorFrames::Frame>& frame, const std::string& sender_onion,
        uint16_t sender_port, const std::weak_ptr<Socks5Client>& connection, TorUploads& uploads);
    void drop_tor_peer(std::string peer); // With tor_peers_mutex held
    std::vector<uint8_t> frame_tor_message(const std::vector<uint8_t>& payload) const;
    bool send_tor_reply(const std::weak_ptr<Socks5Client>& connection, const std::vector<uint8_t>& payload); // Answers on the connection that the query came from
    void handle_reticulum_message(const std::vector<uint8_t>& message);
    void handle_reticulum_peer_discovered(const std::string& destination_hash_hex);
    void handle_lxmf_message(const std::string& source_hash, const std::string& title, const std::string& content);
    std::chrono::steady_clock::time_point start_time;
    // For all background threads
    void stop_threads();
    static void signal_handler(int signum);
    static Node* instance;
    std::atomic<bool> running;
    std::mutex cv_mutex;
    std::condition_variable cv;
};

}
