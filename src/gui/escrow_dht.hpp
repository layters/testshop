#pragma once

// Connects EscrowWorker to the logged in user: wallet signatures, the user's
// RSA keys and the DHT through the local daemon.

#include "../core/market/order_inbox.hpp"
#include "../core/market/order_seal.hpp"
#include "../core/market/escrow_worker.hpp"
#include "../core/market/user.hpp"
#include "../core/protocol/transport/client.hpp"

#include <memory>
#include <mutex>

namespace neroshop {

// Used by the escrow thread only. Must not outlive the user or the wallet
class UserEscrowIdentity : public EscrowIdentity, public DirectWallet {
public:
    explicit UserEscrowIdentity(const User& user);
    std::string id() const override;
    std::string sign(const std::string& text) override;
    bool verify(const std::string& text, const std::string& address, const std::string& signature) override;
    std::string public_key() const override;
    std::string private_key() const override;
    bool ready() override;
    bool node_behind() const override { return behind; }
    std::string network() override;
    bool valid(const std::string& address) override;
    std::vector<DirectAddress> list() override;
    std::string address_at(unsigned index) override;
    DirectAddress create(const std::string& label) override;
    void set_label(unsigned index, const std::string& label) override;
    void save() override;
    std::vector<DirectTransfer> incoming() override;
    std::vector<DirectTransfer> outgoing() override;
private:
    std::unique_lock<std::mutex> lock_backend();
    bool behind = false;
    const User& user;
    std::string user_id, public_pem, private_pem;
};

// Has its own connections to the daemon, so that the window never waits for the escrow thread, and a slow put does
// not hold up what the others sent. And its own read-only database handle
class DhtEscrowTransport : public EscrowTransport {
public:
    DhtEscrowTransport();
    ~DhtEscrowTransport() override;
    void set_order_verifier(order_seal::Verifier verifier) { verify_order = std::move(verifier); } // required by lookup_order and lookup_public_key
    bool publish(const std::string& value) override;
    std::vector<std::string> mailbox_keys(const std::string& mailbox) override;
    std::string get(const std::string& key) override;
    std::string key_for(const std::string& value) override;
    std::vector<EscrowOrderInfo> lookup_order(const std::string& order_id) override;
    std::string lookup_public_key(const std::string& user_id) override;
    void cancel() noexcept override;
    std::optional<std::string> lookup_direct_key(const std::string& user_id, const std::function<bool()>& interrupted) override;
    std::vector<OrderValue> orders(const std::string& user_id, const std::function<bool()>& interrupted);
    std::string now() override;
    std::string expiration() override;
private:
    Client * connected(std::unique_ptr<Client>& client);
    std::mutex connections;
    std::atomic<bool> stopped{false};
    std::map<std::string, std::map<std::string, std::string>> key_scans;
    std::string ask(const std::string& key);
    std::vector<std::string> mapped_keys(const std::string& search_term, const std::string& content);
    std::unique_ptr<Client> reader, writer;
    sqlite3 * mappings = nullptr;
    order_seal::Verifier verify_order;
    OrderInbox inbox;
    std::map<std::pair<std::string, std::string>, std::optional<order_seal::Parties>> known_orders; // order id, DHT key -> what a signed order says
};

// Off unless settings.json has "experimental_escrow": true
bool experimental_escrow_enabled();
// Optional settings.json entry: "escrow_arbiter": { "id": "...", "fee_address": "..." }
EscrowArbiter configured_escrow_arbiter();

}
