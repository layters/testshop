#include "escrow_controller.hpp"
#include "order_seal.hpp"

#include <algorithm>
#include <limits>

namespace neroshop {

using nlohmann::json;

void EscrowController::set_direct(DirectWallet& wallet, OrderSource source) {
    execute("CREATE TABLE IF NOT EXISTS direct_sale(seller TEXT, buyer TEXT, id TEXT, hash TEXT, address TEXT, value TEXT, queued INTEGER DEFAULT 0, minor INTEGER, "
        "PRIMARY KEY(seller,buyer,id), UNIQUE(seller,address));");
    execute("CREATE TABLE IF NOT EXISTS direct_purchase(buyer TEXT, id TEXT, hash TEXT, address TEXT, conflict INTEGER DEFAULT 0, "
        "PRIMARY KEY(buyer,id));");
    if(query("SELECT 1 FROM pragma_table_info('direct_sale') WHERE name='minor';").empty())
        execute("ALTER TABLE direct_sale ADD COLUMN minor INTEGER;");
    // Each party keeps the last snapshot it sent or accepted. Amounts can exceed SQLite's signed range.
    execute("CREATE TABLE IF NOT EXISTS direct_receipt(user_id TEXT, hash TEXT, address TEXT, seq INTEGER, received TEXT, locked TEXT, "
        "PRIMARY KEY(user_id,hash,address));");
    execute("CREATE TABLE IF NOT EXISTS order_shipping(user_id TEXT, hash TEXT, seq INTEGER DEFAULT 0, "
        "tracking TEXT DEFAULT '', completed INTEGER DEFAULT 0, peer_key TEXT, sale TEXT, PRIMARY KEY(user_id,hash));");
    direct = &wallet;
    order_source = std::move(source);
}

static std::string sale_label(const std::string& id, const std::string& buyer) {
    return "neroshop " + id + " " + escrow_hash(buyer);
}

struct SavedSale {
    std::string address, buyer, id;
    uint64_t minor; // zero only for pre-migration rows
};

// Account 0, rebuilt from wallet history once per poll. wallet2 normally looks
// ahead 200 minors. Two gaps of 96 still fit if a recent receipt disappears.
// Even expired orders leave real gaps in a seed scan.
struct DirectWindow {
    static constexpr unsigned width = 96, reserved = 16;
    unsigned last = 0, highest_paid = 0;
    bool loaded = false, scanned = false, missing = false;
    std::map<std::string, unsigned> indices;
    std::map<std::string, std::string> labels;
    std::set<std::string> outstanding;
    std::map<std::string, std::vector<DirectTransfer>> payments;

    std::set<std::string> payouts, registered, labelled; // addresses
    std::map<std::string, unsigned> matched; // registered and where the wallet derives them

    DirectAddress append(DirectWallet& wallet) {
        // A cache loss can put the next index inside an older escrow payout range.
        // Never put an order label on an address until we know whose it is.
        const auto fresh = wallet.create("");
        if(fresh.index != last + 1 || !wallet.valid(fresh.address)
            || !indices.emplace(fresh.address, fresh.index).second)
            throw std::runtime_error("Unexpected subaddress");
        last = fresh.index;
        return fresh;
    }

    void list(DirectWallet& wallet) {
        for(const auto& a : wallet.list()) {
            last = std::max(last, a.index);
            if(!indices.emplace(a.address, a.index).second) throw std::runtime_error("Duplicate subaddress");
            if(!a.index || a.label.empty()) continue;
            labelled.insert(a.address);
            if(!payouts.count(a.address) && !labels.emplace(a.label, a.address).second) labels[a.label].clear(); // ambiguous
        }
        if(indices.empty()) throw std::runtime_error("Wallet addresses unavailable");
    }

    // Seed logins have no wallet cache. Derive each saved address first and add
    // indices only up to the ones that match. A mismatch stops new addresses.
    void load(DirectWallet& wallet, const std::vector<SavedSale>& sales, const std::function<bool()>& interrupted) {
        list(wallet);
        unsigned target = last;
        std::set<std::string> unindexed; // rows from before the index was saved
        for(const auto& sale : sales) {
            registered.insert(sale.address);
            const auto found = indices.find(sale.address);
            const bool usable = !payouts.count(sale.address) && wallet.valid(sale.address);
            if(usable && found != indices.end() && found->second && (!sale.minor || sale.minor == found->second))
                matched.emplace(sale.address, found->second);
            else if(usable && sale.minor > last && sale.minor <= std::numeric_limits<unsigned>::max()
                && wallet.address_at(static_cast<unsigned>(sale.minor)) == sale.address) {
                matched.emplace(sale.address, static_cast<unsigned>(sale.minor));
                target = std::max(target, static_cast<unsigned>(sale.minor));
            } else if(usable && !sale.minor && found == indices.end()) unindexed.insert(sale.address);
            else missing = true;
        }
        // The usual gap is as far as an unindexed address can be.
        const auto horizon = uint64_t(target) + width;
        for(uint64_t i = uint64_t(last) + 1; !unindexed.empty() && i <= horizon; ++i) {
            if(interrupted && interrupted()) return;
            const auto address = wallet.address_at(static_cast<unsigned>(i));
            if(!unindexed.erase(address)) continue;
            matched.emplace(address, static_cast<unsigned>(i));
            target = std::max(target, static_cast<unsigned>(i));
        }
        bool changed = last < target;
        while(last < target) {
            if(interrupted && interrupted()) return;
            append(wallet);
        }
        for(const auto& sale : sales) {
            const auto match = matched.find(sale.address);
            if(match == matched.end()) continue;
            const auto found = indices.find(sale.address);
            if(found == indices.end() || found->second != match->second) throw std::runtime_error("Unexpected subaddress");
            if(!labelled.insert(sale.address).second) continue; // respect user edits
            const auto label = sale_label(sale.id, sale.buyer);
            wallet.set_label(match->second, label);
            labels.emplace(label, sale.address);
            changed = true;
        }
        if(changed) wallet.save();
        loaded = true;
        try {
            for(const auto& tx : wallet.incoming()) {
                auto it = indices.find(tx.address);
                if(it == indices.end() || !tx.amount) continue;
                if(tx.confirmed) highest_paid = std::max(highest_paid, it->second);
                payments[tx.address].push_back(tx);
            }
            for(const auto& sale : sales) {
                const auto match = matched.find(sale.address);
                if(match != matched.end() && match->second > highest_paid) outstanding.insert(sale.buyer);
            }
            scanned = true;
        } catch(const std::exception&) {} // still retry delivery of existing addresses
    }

    // Check before network I/O so blocked orders can't consume the lookup budget.
    std::string blocked(const std::string& label, const std::string& buyer) const {
        if(missing) return "missing"; // a restored wallet could reissue a stored address
        const auto match = labels.find(label);
        if(match != labels.end()) {
            if(match->second.empty() || registered.count(match->second)) return "conflict";
            const unsigned index = indices.at(match->second);
            if(index > highest_paid && index - highest_paid > width) return scanned ? "limit" : "history";
            return {};
        }
        if(!scanned) return "history";
        const unsigned gap = last - highest_paid;
        if(gap >= width || last == std::numeric_limits<unsigned>::max()) return "limit";
        if(gap >= width - reserved && outstanding.count(buyer)) return "reserved";
        return {};
    }

    // The label bridges a crash between wallet save and SQLite commit.
    std::string allocate(DirectWallet& wallet, const std::string& label, const std::string& buyer) {
        auto match = labels.find(label);
        while(match == labels.end()) {
            if(!blocked(label, buyer).empty()) return {};
            missing = true;
            const auto fresh = append(wallet);
            if(!fresh.used && !payouts.count(fresh.address) && !registered.count(fresh.address)) {
                wallet.set_label(fresh.index, label);
                match = labels.emplace(label, fresh.address).first;
            }
            missing = false;
        }
        const auto& address = match->second;
        if(indices.at(address) > highest_paid) outstanding.insert(buyer);
        if(!wallet.valid(address)) throw std::runtime_error("Invalid subaddress");
        wallet.save();
        return address;
    }
};

std::string EscrowController::direct_payout_address() {
    if(!direct->ready()) throw std::runtime_error("Wait for the wallet and its node to sync before opening escrow.");
    const auto rows = query("SELECT address FROM escrow_payout WHERE user_id=?1 UNION "
        "SELECT address FROM direct_sale WHERE seller=?1;", {identity.id()});
    std::set<std::string> claimed;
    for(const auto& row : rows) claimed.insert(row[0]);

    DirectWindow window;
    window.list(*direct);
    for(;;) {
        const auto fresh = window.append(*direct);
        if(fresh.used || claimed.count(fresh.address)) continue;
        direct->set_label(fresh.index, "neroshop escrow");
        direct->save();
        return fresh.address;
    }
}

static void payment_state(OrderView& view, uint64_t received, uint64_t unlocked, uint64_t due) {
    view.received = received;
    view.locked = received - unlocked;
    view.extra = unlocked > due ? unlocked - due : 0;
    view.direct = !received ? "unpaid" : received < due ? "partial" : unlocked < due ? "pending" : "paid";
}

static void receipts(OrderView& view, const std::vector<DirectTransfer>& transfers, uint64_t due) {
    uint64_t received = 0, unlocked = 0;
    for(const auto& tx : transfers) {
        if(tx.amount > UINT64_MAX - received) return;
        received += tx.amount;
        if(tx.unlocked) unlocked += tx.amount;
    }
    payment_state(view, received, unlocked, due);
}

void EscrowController::buyer_payment(OrderView& view, const std::string& hash, uint64_t due) {
    const auto rows = query("SELECT received,locked FROM direct_receipt WHERE user_id=?1 AND hash=?2 AND address=?3;",
        {identity.id(),hash,view.address});
    const uint64_t received = rows.empty() ? 0 : std::stoull(rows[0][0]);
    const uint64_t locked = rows.empty() ? 0 : std::stoull(rows[0][1]);
    payment_state(view, received, received - locked, due);
    if(!received) view.direct = "ready";
    if(view.direct == "paid") return;

    if(!outgoing_read) {
        outgoing_read = true;
        try {
            std::map<std::string, std::vector<DirectTransfer>> latest;
            for(const auto& tx : direct->outgoing()) latest[tx.address].push_back(tx);
            outgoing = std::move(latest);
        } catch(const std::exception&) {} // still syncing. Keep what was there, never offer a sent payment again
    }
    const auto found = outgoing.find(view.address);
    if(found == outgoing.end()) return;
    uint64_t sent = 0, unlocked = 0;
    for(const auto& tx : found->second) {
        if(tx.amount > UINT64_MAX - sent) return;
        sent += tx.amount;
        if(tx.unlocked) unlocked += tx.amount;
    }
    // Both sides can see the same payments. Never add the two totals.
    if(sent <= received) return;
    payment_state(view, sent, unlocked, due);
    if(sent < due) view.direct = "sent-partial";
    else if(unlocked < due || !rows.empty()) view.direct = "sent";
}

static bool requests_subaddress(const json& order, const std::string& seller) {
    if(order.value("direct_payment", "") != "subaddress-v1" || order.at("payment_coin") != "XMR"
        || order.at("total_piconero") == 0 || order.at("customer_id") == seller || seller.empty()) return false;
    for(const auto& item : order.at("items")) {
        if(item.at("seller_id") != seller || !item.at("quantity").is_number_unsigned() || item.at("quantity") == 0
            || item.at("listing_key").get<std::string>().empty()) return false;
    }
    return true;
}

bool EscrowController::read_orders(const std::function<bool()>& interrupted) {
    const auto me = identity.id();
    if(interrupted && interrupted()) return false;
    outgoing_read = false;
    auto values = order_source(interrupted);
    if(interrupted && interrupted()) return false;
    std::vector<SavedSale> stored;
    for(auto& row : query("SELECT value,address,buyer,id,COALESCE(minor,0) FROM direct_sale WHERE seller=?1 ORDER BY minor IS NULL,minor;", {me})) {
        values.push_back({false, std::move(row[0])});
        stored.push_back({row[1], row[2], row[3], std::stoull(row[4])});
    }
    // Keep the signed escrow sale with its shipment if the DHT order expires.
    for(auto& row : query("SELECT sale FROM order_shipping WHERE user_id=?1 AND sale IS NOT NULL;", {me}))
        values.push_back({false, std::move(row[0])});
    const auto verify = [this](const auto& text, const auto& id, const auto& sig) { return identity.verify(text, id, sig); };
    std::set<std::pair<bool, std::string>> seen;
    struct Sale {
        size_t position;
        std::string id, buyer, hash;
        uint64_t amount;
    };
    std::map<std::string, size_t> references;
    std::vector<Sale> sales;
    std::vector<OrderView> next;
    for(const auto& value : values) {
        if(interrupted && interrupted()) return false;
        try {
            const auto o = json::parse(value.value, nullptr, false);
            if(!order_seal::has_usual_labels(o) || o.at("metadata") != "order" || !o.at("items").is_array()) continue;
            const auto id = o.at("id").get<std::string>(), buyer = o.at("customer_id").get<std::string>();
            const auto seller = o.at("items").at(0).at("seller_id").get<std::string>();
            if((value.purchase ? buyer : seller) != me) continue;
            const auto status = order_seal::check(o, verify);
            if(status == order_seal::Status::Invalid) continue;
            const auto hash = escrow_hash(order_seal::signed_text(o));
            if(!seen.emplace(value.purchase, hash).second) continue;
            next.push_back({value, status == order_seal::Status::Signed});
            auto& view = next.back();
            view.content_id = escrow_hash(view.value);
            if(view.signed_order) {
                // Two signed versions under one reference cannot share a payment.
                const auto [it, unique] = references.emplace(ref_of(id, buyer), next.size() - 1);
                if(!unique) next[it->second].order_hash.clear();
                else if(!buyer.empty() && !seller.empty() && buyer != seller && o.at("total_piconero") != 0
                        && (o.value("status", "") == "New" || o.value("status", "") == "Pending")
                        && std::all_of(o["items"].begin(), o["items"].end(), [&](const auto& item) {
                            return item.contains("seller_id") && item["seller_id"] == seller;
                        })) view.order_hash = hash;
            }
            if(o.at("payment_option") != "Finalize") {
                view.escrow_ref = ref_of(id, buyer);
                continue;
            }
            view.direct = "legacy";
            if(!view.signed_order || buyer.empty() || !requests_subaddress(o, seller)) continue;
            const auto amount = o.at("total_piconero").get<uint64_t>();
            view.direct = "waiting";
            if(value.purchase) {
                const auto rows = query("SELECT hash,address,conflict FROM direct_purchase WHERE buyer=?1 AND id=?2;", {me,id});
                if(rows.empty()) continue;
                const auto& row = rows.front();
                if(row[0] != hash || row[2] != "0") view.direct = "conflict";
                else if(direct->valid(row[1])) {
                    view.address = row[1];
                    buyer_payment(view, hash, amount);
                }
                continue;
            }
            sales.push_back({next.size() - 1, id, buyer, hash, amount});
        } catch(const std::exception&) {} // malformed order
    }
    const auto now = clock();
    for(auto it = key_retries.begin(); it != key_retries.end();) {
        if(now > it->second.after + 300) it = key_retries.erase(it);
        else ++it;
    }
    if(sales.empty()) { views = std::move(next); return true; }

    DirectWindow window;
    std::string waiting = "waiting";
    bool ready = false;
    try {
        ready = direct->ready();
        if(!ready && direct->node_behind()) waiting = "node";
    } catch(const std::exception&) {} // connection or sync changed during the check
    if(ready) {
        try {
            for(const auto& row : query("SELECT address FROM escrow_payout WHERE user_id=?1;", {me}))
                window.payouts.insert(row[0]);
            window.load(*direct, stored, interrupted);
            if(interrupted && interrupted()) return false;
            for(const auto& sale : stored) {
                const auto match = window.matched.find(sale.address);
                if(!sale.minor && match != window.matched.end())
                    execute("UPDATE direct_sale SET minor=?3 WHERE seller=?1 AND address=?2 AND minor IS NULL;",
                        {me, sale.address, std::to_string(match->second)});
            }
        } catch(const std::exception&) { window.loaded = false; } // try again next round
    }
    // Keep the cursor until a ready wallet actually processes the round.
    const auto resume = std::find_if(sales.begin(), sales.end(), [&](const Sale& sale) { return sale.hash == resume_sale; });
    if(resume != sales.end()) std::rotate(sales.begin(), resume, sales.end());
    std::string deferred;
    std::map<std::string, std::optional<std::string>> keys;
    const auto until = clock() + limits.round_budget;
    for(const auto& sale : sales) {
        const auto& [position, id, buyer, hash, amount] = sale;
        if(interrupted && interrupted()) return false;
        auto& view = next[position];
        if(!window.loaded) { view.direct = waiting; continue; }
        try {
            const auto rows = query("SELECT hash,address,queued FROM direct_sale WHERE seller=?1 AND buyer=?2 AND id=?3;", {me,buyer,id});
            std::string address, label;
            uint64_t sequence = 0;
            if(rows.empty()) {
                label = sale_label(id, buyer);
                const auto reason = window.blocked(label, buyer);
                if(!reason.empty()) { view.direct = reason; continue; }
            } else {
                address = rows[0][1];
                if(rows[0][0] != hash || !direct->valid(address)) { view.direct = "conflict"; continue; }
                if(window.scanned && window.indices.count(address) && !window.payouts.count(address))
                    receipts(view, window.payments[address], amount);
                if(!window.matched.count(address)) {
                    if(!view.received) view.direct = "missing";
                    continue;
                }
                view.address = address; // verified against the seller's wallet
                if(rows[0][2] != "0") {
                    if(!window.scanned || view.direct == "waiting") continue;
                    const auto last = query("SELECT seq,received,locked FROM direct_receipt WHERE user_id=?1 AND hash=?2 AND address=?3;",
                        {me,hash,address});
                    if(last.empty() && !view.received) continue; // the original address already means unpaid
                    if(!last.empty() && last[0][1] == std::to_string(view.received)
                        && last[0][2] == std::to_string(view.locked)) continue;
                    // Once the buyer knows it's paid in full, anything extra that arrives later isn't news to them.
                    if(!last.empty() && std::stoull(last[0][1]) - std::stoull(last[0][2]) >= amount
                        && view.received - view.locked >= amount) continue;
                    // The clock keeps it rising if this database is lost or restored from a backup.
                    sequence = std::max<uint64_t>(last.empty() ? 1 : std::stoull(last[0][0]) + 1, clock());
                }
            }
            // A buyer with many old orders gets one attempt, then backs off.
            if(!sequence && !view.received) view.direct = "key";
            auto key = keys.find(buyer);
            if(key == keys.end()) {
                auto retry = key_retries.find(buyer);
                if(retry != key_retries.end() && clock() < retry->second.after) continue;
                if(clock() >= until) {
                    if(deferred.empty()) deferred = hash;
                    continue;
                }
                key = keys.emplace(buyer, std::string{}).first;
                try {
                    key->second = transport.lookup_direct_key(buyer, [&] {
                        return (interrupted && interrupted()) || clock() >= until;
                    });
                } catch(const std::exception&) {} // apply the same backoff to transport errors
                if(interrupted && interrupted()) return false;
                // Unfinished lookups go on next round, without a penalty. If this one used
                // up the round, the next buyer goes first.
                if(key->second && key->second->empty()) {
                    auto& failure = key_retries[buyer];
                    failure.after = clock() + failure.delay;
                    failure.delay = std::min<int64_t>(300, failure.delay * 2);
                } else if(key->second) key_retries.erase(buyer);
            }
            if(!key->second || key->second->empty()) continue;
            if(!sequence && !view.received) view.direct = "waiting";
            if(rows.empty()) {
                address = window.allocate(*direct, label, buyer);
                if(address.empty()) { view.direct = window.blocked(label, buyer); continue; }
                execute("INSERT INTO direct_sale(seller,buyer,id,hash,address,value,minor) VALUES(?1,?2,?3,?4,?5,?6,?7);",
                    {me,buyer,id,hash,address,view.value,std::to_string(window.indices.at(address))});
                window.registered.insert(address);
                view.address = address;
                if(window.scanned) receipts(view, window.payments[address], amount);
            }
            EscrowEnvelope e;
            e.message.type = sequence ? "direct-receipt-v1" : "direct-address-v1";
            e.message.order_id = id;
            e.message.terms_hash = hash;
            e.recipient_id = buyer;
            json payload{{"network", direct->network()}, {"amount", amount}, {"address", address}};
            if(sequence) {
                payload["seq"] = sequence;
                payload["received"] = view.received;
                payload["locked"] = view.locked;
            }
            e.message.payload = payload.dump();
            e.sender_key = identity.public_key();
            transaction([&] {
                // The verified key also lets the seller ship while the buyer is offline.
                execute("INSERT INTO order_shipping(user_id,hash,peer_key) VALUES(?1,?2,?3) "
                    "ON CONFLICT(user_id,hash) DO UPDATE SET peer_key=excluded.peer_key;", {me,sale.hash,*key->second});
                if(sequence) {
                    const auto slot = "receipt:" + sale.hash;
                    execute("DELETE FROM escrow_outbox WHERE user_id=?1 AND slot=?2;", {me,slot});
                    queue_envelope(slot, *key->second, e);
                    execute("INSERT OR REPLACE INTO direct_receipt(user_id,hash,address,seq,received,locked) VALUES(?1,?2,?3,?4,?5,?6);",
                        {me,sale.hash,address,std::to_string(sequence),std::to_string(view.received),std::to_string(view.locked)});
                    return;
                }
                queue_envelope("direct:" + sale.hash, *key->second, e);
                execute("UPDATE direct_sale SET queued=1 WHERE seller=?1 AND buyer=?2 AND id=?3;", {me,sale.buyer,sale.id});
            });
        } catch(const std::exception&) {} // malformed order, or wallet/storage not ready: retry next round
    }
    if(interrupted && interrupted()) return false;
    if(window.loaded) resume_sale = std::move(deferred);
    views = std::move(next);
    return true;
}

void EscrowController::acknowledge_order(const EscrowEnvelope& e, const std::string& digest) {
    EscrowEnvelope ack;
    ack.recipient_id = e.message.sender_id;
    ack.message.type = "ack";
    ack.message.order_id = e.message.order_id;
    ack.message.payload = digest;
    queue_envelope("direct-ack:" + digest, e.sender_key, ack);
}

// Only reached after the envelope signature and recipient have been checked.
bool EscrowController::receive_direct(const EscrowEnvelope& e, const std::string& digest) {
    const auto& msg = e.message;
    const auto payload = json::parse(msg.payload, nullptr, false);
    if(!payload.is_object() || !payload.contains("amount") || !payload["amount"].is_number_unsigned()
        || !payload.contains("address") || !payload["address"].is_string() || !payload.contains("network")
        || payload["network"] != direct->network()) return true;
    const auto address = payload["address"].get<std::string>();
    if(!direct->valid(address)) return true;
    bool known = false;
    for(auto& view : views) {
        if(!view.purchase) continue;
        const auto order = json::parse(view.value);
        if(order["id"] != msg.order_id) continue;
        known = true;
        if(view.direct.empty() || view.direct == "legacy" || order["items"][0]["seller_id"] != msg.sender_id
            || order["total_piconero"] != payload["amount"] || escrow_hash(order_seal::signed_text(order)) != msg.terms_hash) continue;
        if(msg.type == "direct-receipt-v1") {
            for(const auto field : {"seq", "received", "locked"})
                if(!payload.contains(field) || !payload[field].is_number_unsigned()) return true;
            const auto seq = payload["seq"].get<uint64_t>();
            if(!seq || seq > INT64_MAX || payload["locked"] > payload["received"]) return true;
            if(view.direct == "conflict") return true;
            if(view.address.empty()) return false; // address message may still be in flight
            if(view.address != address) return true;
            execute("INSERT INTO direct_receipt(user_id,hash,address,seq,received,locked) VALUES(?1,?2,?3,?4,?5,?6) "
                "ON CONFLICT(user_id,hash,address) DO UPDATE SET seq=excluded.seq,received=excluded.received,locked=excluded.locked "
                "WHERE excluded.seq > direct_receipt.seq;",
                {identity.id(),msg.terms_hash,address,std::to_string(seq),payload["received"].dump(),payload["locked"].dump()});
        } else {
            if(!view.address.empty() && address != view.address) {
                view.direct = "conflict";
                view.address.clear();
            }
            const std::vector<std::string> args{identity.id(), msg.order_id, msg.terms_hash, address};
            bool conflict = false;
            if(!transaction([&] {
                execute("INSERT OR IGNORE INTO direct_purchase(buyer,id,hash,address) VALUES(?1,?2,?3,?4);", args);
                // An address that already belongs to another order would show this one as paid.
                execute("UPDATE direct_purchase SET conflict=1 WHERE buyer=?1 AND id=?2 AND (hash!=?3 OR address!=?4 OR EXISTS("
                    "SELECT 1 FROM direct_purchase AS other WHERE other.buyer=?1 AND other.id!=?2 AND other.address=?4 AND other.conflict=0));", args);
                conflict = query("SELECT conflict FROM direct_purchase WHERE buyer=?1 AND id=?2;", {identity.id(),msg.order_id}).at(0)[0] != "0";
            })) return false;
            view.direct = conflict ? "conflict" : "ready";
            view.address = conflict ? "" : address;
        }
        if(!view.address.empty()) buyer_payment(view, msg.terms_hash, payload["amount"].get<uint64_t>());
        if(!e.sender_key.empty()) transaction([&] { acknowledge_order(e, digest); });
        return true;
    }
    // Checkout may have committed after the snapshot. Keep unknown orders in the bounded inbox.
    return known;
}

}
