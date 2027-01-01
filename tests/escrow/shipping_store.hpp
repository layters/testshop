#pragma once

#include "lab.hpp"
#include "../fake_multisig_wallet.hpp"
#include "core/market/order_seal.hpp"

using namespace lab;
#define CHECK(condition) do { if(!(condition)) throw std::runtime_error("line " + std::to_string(__LINE__) + ": " #condition); } while(0)

constexpr uint64_t due = order_seal::PICONERO_PER_XMR;

struct Wallet : DirectWallet {
    std::string owner;
    std::vector<DirectAddress> addresses{{0, "primary", ""}};
    std::vector<DirectTransfer> transfers;
    explicit Wallet(std::string name) : owner(std::move(name)) {}
    bool ready() override { return true; }
    std::string network() override { return "testnet"; }
    bool valid(const std::string& a) override { return a.find("sub-") == 0; }
    std::vector<DirectAddress> list() override { return addresses; }
    std::string address_at(unsigned n) override { return "sub-" + owner + std::to_string(n); }
    DirectAddress create(const std::string& label) override {
        const auto n = static_cast<unsigned>(addresses.size());
        addresses.push_back({n, address_at(n), label});
        return addresses.back();
    }
    void set_label(unsigned n, const std::string& label) override { addresses.at(n).label = label; }
    void save() override {}
    std::vector<DirectTransfer> incoming() override { return transfers; }
    std::vector<DirectTransfer> outgoing() override { return {}; } // payment made elsewhere
};

static OrderView card(Party& p) { return p.escrow->orders().at(0); }

struct Store {
    Dht dht;
    FakeChain chain;
    EscrowArbiter market{"arbiter", "fee", 50};
    Wallet sw{"seller"}, bw{"buyer"};
    Party seller, buyer;
    std::string value, hash, terms;
    EscrowSessionFactory factory(const std::string& name) {
        EscrowWalletSource wallets;
        wallets.open = [this, name](const EscrowTerms&, EscrowRole, bool) {
            return std::make_unique<FakeMultisigWallet>(chain, name);
        };
        return make_escrow_session_factory(wallets, {}, [] { return now; });
    }
    explicit Store(const std::string& option = "Finalize", const std::string& status = "New")
        : seller(dht, std::make_unique<Identity>(dht, "seller"), "seller.db", factory("seller"), market),
          buyer(dht, std::make_unique<Identity>(dht, "buyer"), "buyer.db", factory("buyer"), market) {
        json order = {{"id", "a"}, {"customer_id", "buyer"}, {"created_at", "2026-12-01"}, {"status", status},
            {"metadata", "order"}, {"payment_option", option}, {"payment_coin", "XMR"},
            {"subtotal", 1.0}, {"shipping_cost", 0.0}, {"discount", 0.0},
            {"items", {{{"seller_id", "seller"}, {"listing_key", "abc"}, {"quantity", 1}}}}};
        CHECK(order_seal::seal(order, "", [&](const auto& text) { return buyer.identity->sign(text); }).empty());
        value = order.dump();
        hash = escrow_hash(value);
        terms = escrow_hash(order_seal::signed_text(order));
        seller.enabled = buyer.enabled = option != "Finalize";
        restart();
    }
    void restart() {
        seller.restart();
        buyer.restart();
        seller.escrow->set_direct(sw, [this](const auto&) { return std::vector<OrderValue>{{false, value}}; });
        buyer.escrow->set_direct(bw, [this](const auto&) { return std::vector<OrderValue>{{true, value}}; });
        seller.escrow->poll();
        buyer.escrow->poll();
    }
    void pay() {
        sw.transfers = {{sw.address_at(1), due, true}};
        seller.escrow->poll();
        buyer.escrow->poll();
        seller.escrow->poll();
    }
    std::string ship(const std::string& tracking = "") { return seller.escrow->mark_as_shipped(hash, tracking); }
    std::string receive() { return buyer.escrow->confirm_received(hash); }

    // Send a fresh envelope, including when replaying an old signed payload.
    void send(Party& to, EscrowIdentity& from, const json& payload, bool valid = true,
              const std::string& other = "", const std::string& sender_key = "") {
        const auto id = to.identity->id();
        EscrowEnvelope e;
        e.recipient_id = id;
        e.sender_key = sender_key.empty() ? from.public_key() : sender_key;
        e.message.order_id = "shipping:a";
        e.message.terms_hash = other.empty() ? terms : other;
        e.message.type = id == "buyer" ? "order-shipped-v1" : "order-received-v1";
        e.message.sender_id = from.id();
        e.message.payload = payload.dump();
        e.signature = valid ? from.sign(escrow_signing_text(e)) : "invalid";
        const auto blob = escrow_seal(to.identity->public_key(), id, escrow_envelope_to_json(e).dump());
        for(const auto& value : escrow_split(blob, escrow_mailbox(id), to.transport.now(), to.transport.expiration()))
            dht.store(value);
        to.escrow->poll();
    }
};
