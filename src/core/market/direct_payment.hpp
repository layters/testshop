#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace neroshop {

struct DirectAddress { unsigned index; std::string address, label; bool used = false; };
struct DirectTransfer {
    std::string address;
    uint64_t amount;
    bool unlocked;
    bool confirmed = unlocked; // pool payments count towards receipts, never towards recovery
};

// Account zero. No spending operations.
class DirectWallet {
public:
    virtual ~DirectWallet() = default;
    virtual bool ready() = 0;
    virtual bool node_behind() const { return false; }
    virtual std::string network() = 0;
    virtual bool valid(const std::string& address) = 0; // subaddress on this network
    virtual std::vector<DirectAddress> list() = 0;
    virtual std::string address_at(unsigned index) = 0; // derive without adding to the wallet
    virtual DirectAddress create(const std::string& label) = 0;
    virtual void set_label(unsigned index, const std::string& label) = 0;
    virtual void save() = 0;
    virtual std::vector<DirectTransfer> incoming() = 0;
    virtual std::vector<DirectTransfer> outgoing() = 0; // one entry per known destination
};

struct OrderValue {
    bool purchase; // only from local my_order
    std::string value;
};

struct OrderView : OrderValue {
    bool signed_order = false;
    std::string direct, address;
    uint64_t received = 0, extra = 0, locked = 0;
    std::string content_id; // exact order displayed on the card
    std::string escrow_ref; // a shipment and escrow actions share this reference
    std::string order_hash; // canonical signed order, empty for ambiguous or ineligible orders
    std::string shipping_status, tracking;
    bool can_ship = false, can_receive = false, shipping_pending = false;
};

}
