// Delivery updates use the payment mailbox. They never enter an escrow session.
#include "escrow_controller.hpp"
#include "escrow_text.hpp"

#include <algorithm>
#include <chrono>

namespace neroshop {

using nlohmann::json;

namespace {

// A separate reference prevents older clients from routing an unknown message
// to a live escrow with the same order id. The signature also covers the hash
// of the complete order, both participants, the network and the revision.
std::string shipping_ref(const json& order) {
    return "shipping:" + order.at("id").get<std::string>();
}

bool valid_tracking(const std::string& text) {
    return text.size() <= 512 && std::none_of(text.begin(), text.end(), [](unsigned char c) {
        return c < 32 && c != '\n' && c != '\r' && c != '\t';
    });
}

bool matches(const EscrowRecord& record, const json& order, bool purchase) {
    const auto& terms = record.terms;
    return record.role == (purchase ? EscrowRole::Buyer : EscrowRole::Seller)
        && order["payment_option"] == (terms.mode == EscrowMode::TwoOfThree ? "Escrow" : "Multisig")
        && terms.order_id == order["id"] && terms.buyer_id == order["customer_id"]
        && terms.seller_id == order["items"][0]["seller_id"] && terms.amount == order["total_piconero"];
}

} // namespace

void EscrowController::update_shipping() {
    std::map<std::string, std::pair<std::string, bool>> shipments;
    for(auto& row : query("SELECT hash,tracking,completed FROM order_shipping WHERE user_id=?1 AND seq>0;", {identity.id()}))
        shipments.emplace(row[0], std::make_pair(std::move(row[1]), row[2] == "1"));
    std::map<std::string, bool> outbox;
    for(const auto& row : query("SELECT slot,MIN(acked) FROM escrow_outbox WHERE user_id=?1 AND slot LIKE 'shipping:%' GROUP BY slot;", {identity.id()}))
        outbox.emplace(row[0], row[1] == "0");

    for(auto& view : views) {
        const auto& hash = view.order_hash;
        if(hash.empty()) continue;
        const auto slot = outbox.find("shipping:" + hash);
        view.shipping_pending = slot != outbox.end() && slot->second;
        view.can_ship = view.can_receive = false;
        view.shipping_status.clear();
        view.tracking.clear();
        const auto saved = shipments.find(hash);
        if(saved != shipments.end()) {
            view.tracking = saved->second.first;
            view.shipping_status = saved->second.second ? "completed" : "shipped";
        }
        bool finished = view.shipping_status == "completed";
        if(!view.direct.empty()) {
            if(view.direct == "paid" && !view.address.empty()) {
                view.can_ship = !view.purchase && view.shipping_status != "completed";
                view.can_receive = view.purchase && view.shipping_status == "shipped";
            }
        } else {
            try {
                const auto order = json::parse(view.value);
                const auto record = find(view.escrow_ref);
                if(!record || !matches(*record, order, view.purchase)) continue;
                finished = record->finished;
                if(finished && record->status.phase == "settled")
                    view.shipping_status = escrow_text::ends_with(record->status.state, escrow_text::refund) ? "refunded" : "completed";
                else view.can_ship = !view.purchase && record->stage == "active" && !finished
                    && (record->status.phase == "funded" || record->status.phase == "releasing")
                    && !record->status.needs_confirmation && record->status.may_ship && record->status.hint == "ship";
            } catch(const std::exception&) { continue; } // A damaged escrow cannot authorize shipping.
        }
        // A direct buyer still needs to deliver the confirmation until the seller replies.
        if(finished && !view.purchase && slot != outbox.end()) {
            execute("DELETE FROM escrow_outbox WHERE user_id=?1 AND slot=?2;", {identity.id(),slot->first});
            view.shipping_pending = false;
        }
    }
}

std::string EscrowController::mark_as_shipped(const std::string& content_id, const std::string& tracking) {
    return send_shipping(content_id, &tracking);
}

std::string EscrowController::confirm_received(const std::string& content_id) {
    return send_shipping(content_id, nullptr);
}

std::string EscrowController::send_shipping(const std::string& content_id, const std::string* tracking) {
    if(tracking && !valid_tracking(*tracking)) return "Use plain text up to 512 bytes.";
    const auto it = std::find_if(views.begin(), views.end(), [&](const OrderView& view) {
        return !view.order_hash.empty() && view.purchase == (tracking == nullptr) && view.content_id == content_id;
    });
    if(it == views.end()) return "This order is unavailable. Refresh your orders.";
    const auto& view = *it;
    const auto& hash = view.order_hash;
    const auto me = identity.id();
    update_shipping(); // another action may have started a refund or a dispute
    if(tracking) {
        if(!view.can_ship) return "This order is not ready to ship.";
        if(view.shipping_status == "shipped" && view.tracking == *tracking) return {};
    } else {
        if(!view.direct.empty() && view.shipping_status == "completed") return {};
        if(!view.can_receive) return "This order cannot be confirmed yet.";
    }

    const auto order = json::parse(view.value);
    const std::string buyer = order.at("customer_id"), seller = order.at("items")[0].at("seller_id");
    const auto saved = query("SELECT seq,peer_key FROM order_shipping WHERE user_id=?1 AND hash=?2;", {me,hash});
    uint64_t seq = saved.empty() ? 0 : std::stoull(saved[0][0]);
    std::string key = saved.empty() ? "" : saved[0][1];
    if(view.direct.empty()) key = escrow_buyer_key(view.escrow_ref);
    else if(tracking && key.empty()) {
        // Orders paid before the upgrade have no cached buyer key.
        const auto until = clock() + limits.round_budget;
        const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(limits.round_budget);
        const auto stop = [&] {
            return (interrupt && interrupt()) || clock() >= until || std::chrono::steady_clock::now() >= end;
        };
        // Share one deadline across pages. Bound even a stalled scan that returns
        // immediately with no result. The transport keeps its place for a retry.
        for(unsigned page = 0; page < 32 && !stop(); ++page) {
            const auto result = transport.lookup_direct_key(buyer, stop);
            if(!result) continue;
            if(!stop()) key = *result;
            break;
        }
    }
    if(key.empty()) return "Could not find the other person's signed key. Try again later.";

    if(tracking && !view.direct.empty()) {
        // Only unlocked funds at the assigned wallet address count. Never
        // accept an external receipt or a stale card as authorization.
        const auto due = order.at("total_piconero").get<uint64_t>();
        uint64_t remaining = due;
        if(direct->ready()) {
            for(const auto& tx : direct->incoming()) {
                if(tx.address == view.address && tx.confirmed && tx.unlocked)
                    remaining -= std::min(remaining, tx.amount);
            }
        }
        if(remaining) return "Wait for the full payment to unlock before shipping.";
    }

    EscrowEnvelope e;
    e.message.type = tracking ? "order-shipped-v1" : "order-received-v1";
    e.message.order_id = shipping_ref(order);
    e.message.terms_hash = hash;
    e.recipient_id = tracking ? buyer : seller;
    e.sender_key = identity.public_key();
    if(e.sender_key.empty()) return "Restore your account keys and sign in again.";
    if(tracking) ++seq;
    json payload{{"network", direct->network()}, {"seq", seq}};
    if(tracking) payload["tracking"] = *tracking;
    const auto slot = "shipping:" + hash;
    if(!transaction([&] {
        e.message.payload = payload.dump();
        execute("DELETE FROM escrow_outbox WHERE user_id=?1 AND slot=?2;", {me,slot});
        queue_envelope(slot, key, e);
        if(tracking) {
            execute("INSERT INTO order_shipping(user_id,hash,seq,tracking,peer_key,sale) VALUES(?1,?2,?3,?4,?5,NULLIF(?6,'')) "
                "ON CONFLICT(user_id,hash) DO UPDATE SET seq=excluded.seq,tracking=excluded.tracking,peer_key=excluded.peer_key;",
                {me,hash,std::to_string(seq),*tracking,key,view.direct.empty() ? view.value : ""});
        } else execute("UPDATE order_shipping SET completed=1 WHERE user_id=?1 AND hash=?2;", {me,hash});
    })) return "Could not save the update. Try again.";
    update_shipping();
    try_flush();
    return {};
}

// Called only after decryption and verification of the sender and recipient.
bool EscrowController::receive_shipping(const EscrowEnvelope& e, const std::string& digest) {
    const auto& msg = e.message;
    const bool shipment = msg.type == "order-shipped-v1";
    const auto payload = json::parse(msg.payload, nullptr, false);
    if(!payload.is_object() || !payload.contains("network") || payload["network"] != direct->network()
        || !payload.contains("seq") || !payload["seq"].is_number_unsigned()) return true;
    const auto seq = payload["seq"].get<uint64_t>();
    if(!seq || seq > INT64_MAX) return true;
    std::string tracking;
    if(shipment) {
        if(!payload.contains("tracking") || !payload["tracking"].is_string()) return true;
        tracking = payload["tracking"].get<std::string>();
        if(!valid_tracking(tracking)) return true;
    }
    const auto& hash = msg.terms_hash;
    for(const auto& view : views) {
        if(hash.empty() || hash != view.order_hash) continue;
        const auto order = json::parse(view.value);
        if(shipping_ref(order) != msg.order_id || view.purchase != shipment
            || msg.sender_id != (shipment ? order["items"][0]["seller_id"] : order["customer_id"])) return true;
        if(view.direct.empty()) {
            if(!shipment) return true; // only the escrow itself can complete this order
            const auto record = find(view.escrow_ref);
            if(!record || !matches(*record, order, true)) return false;
            if(record->stage != "active") return record->stage == "declined";
            // The seller can see the deposit before the buyer does. Hold an
            // early update in the inbox until this side has also seen funding.
            const auto& status = record->status;
            if(status.phase == "settled") {
                if(escrow_text::ends_with(status.state, escrow_text::refund)) return true;
            } else if(status.phase != "funded" && status.phase != "releasing") return record->finished;
        } else if(view.direct == "conflict" || view.direct == "legacy") return true;
        else if(shipment && view.direct != "paid") return false; // receipt may arrive later

        const auto me = identity.id();
        const auto revision = std::to_string(seq);
        if(shipment) {
            // A late correction may change the text, never undo completion.
            execute("INSERT INTO order_shipping(user_id,hash,seq,tracking,peer_key) VALUES(?1,?2,?3,?4,?5) "
                "ON CONFLICT(user_id,hash) DO UPDATE SET seq=excluded.seq,tracking=excluded.tracking,peer_key=excluded.peer_key "
                "WHERE excluded.seq > order_shipping.seq;", {me,hash,revision,tracking,e.sender_key});
        } else {
            const auto saved = query("SELECT seq FROM order_shipping WHERE user_id=?1 AND hash=?2;", {me,hash});
            if(saved.empty() || seq > std::stoull(saved[0][0])) return true;
            execute("UPDATE order_shipping SET completed=1 WHERE user_id=?1 AND hash=?2;", {me,hash});
            // Even if a correction crossed the receipt, no more tracking is due.
            execute("DELETE FROM escrow_outbox WHERE user_id=?1 AND slot=?2;", {me,"shipping:" + hash});
        }
        acknowledge_order(e, digest);
        return true;
    }
    return false; // checkout can race the bounded inbox
}

}
