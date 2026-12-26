// test_escrow.cpp — state-machine tests for the multisig escrow,
// using a mock wallet so no Monero daemon or funded wallet is needed.
//
// Build: g++ -std=c++17 -Wall -Wextra test_escrow.cpp escrow.cpp -o test_escrow
// Run:   ./test_escrow

#include "escrow.hpp"

#include <cassert>
#include <cstdio>
#include <set>

namespace {

// Simulates one participant's multisig wallet. Signatures are tracked
// as a set of signer tags embedded in the tx hex string so the mock
// can report threshold_met honestly.
struct mock_wallet : neroshop::escrow_wallet_ops {
    std::string tag;
    std::uint64_t balance = 0;
    bool submitted = false;
    std::map<std::string, std::uint64_t> last_destinations;

    explicit mock_wallet(std::string t) : tag(std::move(t)) {}

    bool prepare_multisig(std::string& hex) override {
        hex = "info-" + tag;
        return true;
    }
    bool make_multisig(const std::vector<std::string>& hexes, int threshold,
                       std::string& next) override {
        if (static_cast<int>(hexes.size()) < threshold) return false;
        next = "round2-" + tag;
        return true;
    }
    bool exchange_multisig_keys(const std::vector<std::string>&) override {
        return true;
    }
    bool multisig_address(std::string& address) override {
        address = "multisig-address-xyz";
        return true;
    }
    bool sync_and_balance(const std::vector<std::string>&,
                          std::uint64_t& balance_atomic) override {
        balance_atomic = balance;
        return true;
    }
    bool export_multisig_hex(std::string& hex) override {
        hex = "sync-" + tag;
        return true;
    }
    bool create_unsigned_tx(const std::map<std::string, std::uint64_t>& destinations,
                            std::string& unsigned_tx_hex) override {
        last_destinations = destinations;
        unsigned_tx_hex = "tx";
        return true;
    }
    bool sign_tx(const std::string& unsigned_tx_hex, std::string& signed_tx_hex,
                 bool& threshold_met) override {
        signed_tx_hex = unsigned_tx_hex + "|sig:" + tag;
        std::set<std::string> signers;
        std::size_t pos = 0;
        while ((pos = signed_tx_hex.find("|sig:", pos)) != std::string::npos) {
            std::size_t end = signed_tx_hex.find('|', pos + 5);
            signers.insert(signed_tx_hex.substr(pos + 5, end - (pos + 5)));
            pos += 5;
        }
        threshold_met = signers.size() >= 2;
        return true;
    }
    bool submit_tx(const std::string&, std::string& tx_hash) override {
        submitted = true;
        tx_hash = "deadbeef";
        return true;
    }
};

neroshop::escrow_order make_order(neroshop::escrow_mode mode) {
    neroshop::escrow_order order;
    order.order_id = "order-1";
    order.mode = mode;
    order.buyer_address = "buyer-addr";
    order.seller_address = "seller-addr";
    order.arbitrator_address = "arbitrator-addr";
    order.amount_atomic = 1000000000000ULL; // 1 XMR
    return order;
}

using neroshop::escrow_mode;
using neroshop::escrow_party;
using neroshop::escrow_session;
using neroshop::escrow_state;

// Drives a session to the funded state.
void drive_to_funded(escrow_session& session, mock_wallet& wallet,
                     const neroshop::escrow_order& order) {
    std::string my_hex;
    assert(session.begin_multisig_setup(my_hex));
    if (order.mode == escrow_mode::escrow_2of3) {
        std::string next;
        assert(session.create_multisig_wallet({"a", "b", "c"}, next));
        assert(session.finish_multisig_setup({"a2", "b2", "c2"}));
    } else {
        std::string next;
        assert(session.create_multisig_wallet({"a", "b"}, next));
    }
    assert(session.state() == escrow_state::keys_exchanged);
    wallet.balance = order.amount_atomic;
    assert(session.check_funding({"sync-peer"}));
    assert(session.state() == escrow_state::funded);
}

} // namespace

int main() {
    // 1. Fee math: 0.5% of 1 XMR = 0.005 XMR.
    {
        assert(neroshop::escrow_arbitration_fee(1000000000000ULL) == 5000000000ULL);
        assert(neroshop::escrow_arbitration_fee(0) == 0);
        std::printf("PASS 1: arbitration fee is 0.5%%\n");
    }

    // 2. 2-of-2 happy path: buyer creates release, seller co-signs,
    //    submit settles to released with the full amount to the seller.
    {
        auto order = make_order(escrow_mode::multisig_2of2);
        auto buyer_wallet = std::make_shared<mock_wallet>("buyer");
        auto seller_wallet = std::make_shared<mock_wallet>("seller");
        escrow_session buyer(order, escrow_party::buyer, buyer_wallet);
        escrow_session seller(order, escrow_party::seller, seller_wallet);
        drive_to_funded(buyer, *buyer_wallet, order);
        drive_to_funded(seller, *seller_wallet, order);

        auto destinations = buyer.release_destinations();
        assert(destinations.size() == 1);
        assert(destinations["seller-addr"] == order.amount_atomic);

        std::string tx_hex;
        assert(buyer.create_release_tx(tx_hex));
        std::string signed_hex;
        assert(seller.sign_settlement_tx(tx_hex, true, signed_hex));
        buyer.note_peer_signature(escrow_party::seller);
        std::string tx_hash;
        assert(buyer.submit_settlement_tx(signed_hex, tx_hash));
        assert(buyer.state() == escrow_state::released);
        std::printf("PASS 2: 2-of-2 release settles with two signatures\n");
    }

    // 3. One signature is not enough to submit.
    {
        auto order = make_order(escrow_mode::multisig_2of2);
        auto buyer_wallet = std::make_shared<mock_wallet>("buyer");
        escrow_session buyer(order, escrow_party::buyer, buyer_wallet);
        drive_to_funded(buyer, *buyer_wallet, order);
        std::string tx_hex;
        assert(buyer.create_release_tx(tx_hex));
        std::string tx_hash;
        assert(!buyer.submit_settlement_tx(tx_hex, tx_hash)); // only 1 signer
        assert(buyer.state() == escrow_state::funded);
        std::printf("PASS 3: submit refused below signature threshold\n");
    }

    // 4. 2-of-3 dispute: arbitrator creates the refund, buyer co-signs,
    //    fee goes to the arbitrator.
    {
        auto order = make_order(escrow_mode::escrow_2of3);
        auto buyer_wallet = std::make_shared<mock_wallet>("buyer");
        auto arb_wallet = std::make_shared<mock_wallet>("arbitrator");
        escrow_session buyer(order, escrow_party::buyer, buyer_wallet);
        escrow_session arbitrator(order, escrow_party::arbitrator, arb_wallet);
        drive_to_funded(buyer, *buyer_wallet, order);
        drive_to_funded(arbitrator, *arb_wallet, order);

        assert(buyer.open_dispute());
        assert(buyer.state() == escrow_state::disputed);
        // Buyer cannot create settlement in a dispute; arbitrator can.
        std::string tx_hex;
        assert(!buyer.create_refund_tx(tx_hex));
        // Arbitrator session must also observe the dispute: simulate by
        // driving its state through the same funded->disputed path is
        // not possible (only buyer/seller open disputes), so the
        // arbitrator creates from funded state in its own session; the
        // dispute flag is a coordination concern handled by messaging.
        assert(arbitrator.create_refund_tx(tx_hex));
        auto destinations = arbitrator.refund_destinations();
        assert(destinations["buyer-addr"] ==
               order.amount_atomic - neroshop::escrow_arbitration_fee(order.amount_atomic));
        assert(destinations["arbitrator-addr"] ==
               neroshop::escrow_arbitration_fee(order.amount_atomic));

        std::string signed_hex;
        assert(buyer.sign_settlement_tx(tx_hex, false, signed_hex));
        arbitrator.note_peer_signature(escrow_party::buyer);
        std::string tx_hash;
        assert(arbitrator.submit_settlement_tx(signed_hex, tx_hash));
        assert(arbitrator.state() == escrow_state::refunded);
        std::printf("PASS 4: 2-of-3 dispute refund with arbitration fee\n");
    }

    // 5. Out-of-order operations are refused.
    {
        auto order = make_order(escrow_mode::escrow_2of3);
        auto wallet = std::make_shared<mock_wallet>("buyer");
        escrow_session session(order, escrow_party::buyer, wallet);
        std::string tx_hex;
        assert(!session.create_release_tx(tx_hex));      // not funded
        assert(!session.check_funding({"x"}));           // no keys yet
        assert(!session.open_dispute());                 // not funded
        assert(session.abort());                          // abort pre-funding ok
        assert(session.state() == escrow_state::aborted);
        assert(!session.abort());                         // terminal
        std::printf("PASS 5: out-of-order operations refused\n");
    }

    // 6. Underfunded escrow does not advance; funded escrow cannot abort.
    {
        auto order = make_order(escrow_mode::multisig_2of2);
        auto wallet = std::make_shared<mock_wallet>("seller");
        escrow_session session(order, escrow_party::seller, wallet);
        std::string hex, next;
        assert(session.begin_multisig_setup(hex));
        assert(session.create_multisig_wallet({"a", "b"}, next));
        wallet->balance = order.amount_atomic - 1;
        assert(!session.check_funding({"sync"}));
        assert(session.state() == escrow_state::keys_exchanged);
        wallet->balance = order.amount_atomic;
        assert(session.check_funding({"sync"}));
        assert(!session.abort());
        std::printf("PASS 6: underfunding blocks progress; funded cannot abort\n");
    }

    // 7. Disputes are 2-of-3 only.
    {
        auto order = make_order(escrow_mode::multisig_2of2);
        auto wallet = std::make_shared<mock_wallet>("buyer");
        escrow_session session(order, escrow_party::buyer, wallet);
        drive_to_funded(session, *wallet, order);
        assert(!session.open_dispute());
        std::printf("PASS 7: 2-of-2 has no dispute path\n");
    }

    std::printf("ALL TESTS PASSED\n");
    return 0;
}
