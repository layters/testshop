// Real SQLite, signed order codec and encrypted mailbox. Wallet, spend signatures and DHT are simulated.
#include "lab.hpp"
#include "core/market/escrow_worker.hpp"
#include <future>
#include "core/market/order_seal.hpp"

using namespace lab;
#define CHECK(condition) do { if(!(condition)) throw std::runtime_error("line " + std::to_string(__LINE__) + ": " #condition); } while(0)

struct Wallet : DirectWallet {
    bool behind = false, synced = false, fail_save = false, fail_scan = false, fail_ready = false;
    std::function<void()> on_scan;
    int saves = 0;
    std::string prefix = "sub-";
    std::set<unsigned> used;
    std::vector<DirectAddress> addresses{{0, "primary", ""}};
    std::vector<DirectTransfer> transfers, sent;
    std::vector<DirectTransfer> outgoing() override {
        if(fail_scan) throw std::runtime_error("not synced");
        return sent;
    }
    bool ready() override {
        if(fail_ready) throw std::runtime_error("node went away");
        return synced && !behind;
    }
    bool node_behind() const override { return behind; }
    std::string network() override { return "testnet"; }
    bool valid(const std::string& a) override { return a.find("sub-") == 0; }
    std::vector<DirectAddress> list() override { return addresses; }
    std::string address_at(unsigned index) override { return prefix + std::to_string(index); }
    DirectAddress create(const std::string& label) override {
        const auto index = static_cast<unsigned>(addresses.size());
        addresses.push_back({index, prefix + std::to_string(index), label, used.count(index) != 0});
        return addresses.back();
    }
    void set_label(unsigned index, const std::string& label) override {
        addresses.at(index).label = label;
    }
    void save() override {
        if(fail_save) throw std::runtime_error("disk full");
        ++saves;
    }
    std::vector<DirectTransfer> incoming() override {
        if(on_scan) on_scan();
        if(fail_scan) throw std::runtime_error("not synced");
        return transfers;
    }
};

int main() {
    Dht dht;
    Party seller(dht, std::make_unique<Identity>(dht, "seller"), "seller.db", {}, {});
    Party buyer(dht, std::make_unique<Identity>(dht, "buyer"), "buyer.db", {}, {});
    Identity stranger(dht, "stranger");
    Wallet sw, bw;
    bw.synced = true;
    seller.enabled = buyer.enabled = false;
    std::vector<OrderValue> sales, purchases;
    const auto restart = [&] {
        seller.restart();
        buyer.restart();
        seller.escrow->set_direct(sw, [&](const auto&) { return sales; });
        buyer.escrow->set_direct(bw, [&](const auto&) { return purchases; });
    };
    restart();
    const auto order = [&](std::string id) {
        json o = {{"id", id}, {"customer_id", "buyer"}, {"created_at", "2026-12-01"}, {"status", "New"},
            {"metadata", "order"}, {"payment_option", "Finalize"}, {"payment_coin", "XMR"},
            {"subtotal", 1.0}, {"shipping_cost", 0.0}, {"discount", 0.0},
            {"items", {{{"seller_id", "seller"}, {"listing_key", "abc"}, {"quantity", 1}}}}};
        CHECK(order_seal::seal(o, "", [&](const auto& text) { return buyer.identity->sign(text); }).empty());
        return o;
    };
    const auto resign = [&](json o) {
        o["signature"] = buyer.identity->sign(order_seal::signed_text(o));
        return o.dump();
    };
    // Escrow payout missing after a cache loss, or carrying a stale direct label.
    for(bool stale : {false, true}) {
        Party shop(dht, std::make_unique<Identity>(dht, "seller"), "mixed.db", {}, {});
        Wallet w;
        w.synced = true;
        if(stale) w.create("neroshop direct " + escrow_hash("buyer"));
        const auto label = stale ? w.addresses[1].label : "";
        CHECK(sqlite3_exec(shop.database, "INSERT INTO escrow_payout VALUES('esc','buyer','seller','sub-1')",
            nullptr, nullptr, nullptr) == SQLITE_OK);
        const auto source = [&](const auto&) { return std::vector<OrderValue>{{false, order("direct").dump()}}; };
        for(int i = 0; i < 2; ++i) {
            shop.restart();
            shop.escrow->set_direct(w, source);
            shop.escrow->poll();
            CHECK(shop.escrow->orders().at(0).direct == "unpaid");
            CHECK(w.addresses.size() == 3 && w.addresses[1].label == label);
            CHECK(w.addresses[2].label.find("neroshop direct ") == 0);
        }
    }
    // An old buyer consumes a whole round. Resume at the deferred order
    // even when enough time has elapsed for the first buyer to retry.
    {
        Party shop(dht, std::make_unique<Identity>(dht, "seller"), "fair.db", {}, {});
        Wallet w;
        w.synced = true;
        auto old = order("old");
        old["customer_id"] = "stranger";
        old["signature"] = stranger.sign(order_seal::signed_text(old));
        shop.escrow->set_direct(w, [&](const auto&) {
            return std::vector<OrderValue>{{false, old.dump()}, {false, order("new").dump()}};
        });
        int calls = 0;
        dht.on_request = [&] { ++calls; dht.wait(20); };
        shop.escrow->poll();
        CHECK(calls == 1 && shop.escrow->orders().at(1).direct == "key");
        dht.wait(20);
        shop.escrow->poll();
        CHECK(w.addresses.size() == 2 && w.addresses[1].label.find("neroshop new ") == 0);
        dht.on_request = [&] { ++calls; };
        shop.escrow->poll();
        const int before = calls;
        shop.escrow->poll();
        CHECK(before == calls && shop.escrow->orders().at(0).direct == "key");
        dht.on_request = [] {};
    }
    // Three sales, then only the primary address survives (seed or lost cache).
    {
        Party shop(dht, std::make_unique<Identity>(dht, "seller"), "restore.db", {}, {});
        Wallet w;
        w.synced = true;
        std::vector<OrderValue> batch;
        auto reload = [&] {
            shop.restart();
            shop.escrow->set_direct(w, [&](const auto&) { return batch; });
            shop.escrow->poll();
        };
        for(const char * id : {"one", "two", "three"}) batch.push_back({false, order(id).dump()});
        reload();
        const auto first = w.addresses;
        CHECK(first.size() == 4);
        w.addresses.resize(1);
        w.used.insert(2); // a paid index is still valid for its original order
        batch = {{false, order("four").dump()}};
        reload();
        CHECK(w.addresses.size() == 5 && w.addresses[4].label.find("neroshop four ") == 0);
        for(unsigned i = 1; i <= 3; ++i)
            CHECK(w.addresses[i].address == first[i].address && w.addresses[i].label == first[i].label);
        CHECK(shop.escrow->orders().size() == 4);
        w.addresses[2].label.clear();
        reload();
        CHECK(w.addresses[2].label == first[2].label);
        // Simulate the old schema, with no minor index. Recover and backfill.
        CHECK(sqlite3_exec(shop.database, "ALTER TABLE direct_sale RENAME TO old;"
            "CREATE TABLE direct_sale AS SELECT seller,buyer,id,hash,address,value,queued FROM old;",
            nullptr, nullptr, nullptr) == SQLITE_OK);
        w.addresses.resize(1);
        reload();
        CHECK(w.addresses.size() == 5 && w.addresses[2].label == first[2].label);
        batch = {{false, order("five").dump()}};
        w.addresses.resize(1);
        w.prefix = "sub-other-";
        reload();
        CHECK(shop.escrow->orders().at(0).direct == "missing");
        CHECK(w.addresses.size() == 1);
        CHECK(sqlite3_exec(shop.database, "UPDATE direct_sale SET minor=1000000", nullptr, nullptr, nullptr) == SQLITE_OK);
        reload();
        CHECK(w.addresses.size() == 1 && shop.escrow->orders().at(0).direct == "missing");
    }
    // One bad row stops new addresses. The other cards still show their payments.
    {
        Party shop(dht, std::make_unique<Identity>(dht, "seller"), "badrow.db", {}, {});
        Wallet w;
        w.synced = true;
        std::vector<OrderValue> batch{{false, order("one").dump()}, {false, order("two").dump()}};
        shop.escrow->set_direct(w, [&](const auto&) { return batch; });
        shop.escrow->poll();
        const auto sql = [&](const char * text) { CHECK(sqlite3_exec(shop.database, text, nullptr, nullptr, nullptr) == SQLITE_OK); };
        const auto shown = [&](size_t i) { return shop.escrow->orders().at(i).direct; };
        sql("UPDATE direct_sale SET minor=7 WHERE id='one'");
        w.transfers = {{"sub-2", order_seal::PICONERO_PER_XMR, true}};
        batch.push_back({false, order("three").dump()});
        shop.escrow->poll();
        CHECK(shown(0) == "missing" && shown(1) == "paid" && shown(2) == "missing" && w.addresses.size() == 3);
        w.transfers.push_back({"sub-1", 1, true}); // still in the wallet
        shop.escrow->poll();
        CHECK(shown(0) == "partial" && shown(2) == "missing");
        // A node that drops out between two calls says nothing about the addresses.
        w.fail_ready = true;
        shop.escrow->poll();
        for(size_t i = 0; i < 3; ++i) CHECK(shown(i) == "waiting");
        w.fail_ready = false;
        // An old row that matches nothing nearby. No addresses are added for it, new orders go on.
        sql("UPDATE direct_sale SET minor=NULL,address='sub-900' WHERE id='one'");
        shop.escrow->poll();
        CHECK(shown(0) == "missing" && shown(2) == "unpaid" && w.addresses.size() == 4);
        // Far beyond the first few thousand, with only the primary address left.
        sql("UPDATE direct_sale SET minor=5000,address='sub-5000' WHERE id='two'");
        w.transfers = {{"sub-5000", order_seal::PICONERO_PER_XMR, true}};
        w.addresses.resize(1);
        shop.escrow->poll();
        CHECK(w.addresses.size() == 5001 && shown(1) == "paid");
        CHECK(w.addresses[3].label.find("neroshop three ") == 0 && w.addresses[5000].label.find("neroshop two ") == 0);
    }
    // Escrow takes its payout address from the same allocator.
    {
        Party shop(dht, std::make_unique<Identity>(dht, "seller"), "payout.db",
            [](auto&&...) -> std::unique_ptr<EscrowSessionPort> { throw std::runtime_error("no session in this test"); }, {});
        Wallet w;
        std::vector<OrderValue> batch{{false, order("one").dump()}};
        shop.escrow->set_direct(w, [&](const auto&) { return batch; });
        const auto offer = [&](const char * id) {
            return shop.escrow->offer(id, order_seal::PICONERO_PER_XMR, EscrowMode::TwoOfTwo, "buyer", {}, 1);
        };
        CHECK(!offer("esc").empty() && w.addresses.size() == 1); // not synced, could be used already
        w.synced = true;
        shop.escrow->poll();
        const auto label = w.addresses.at(1).label;
        // Seed login: escrow is opened before the sale was restored, and index 2 was paid once.
        w.addresses.resize(1);
        w.used.insert(2);
        const int saves = w.saves;
        CHECK(offer("esc").empty());
        CHECK(w.addresses.size() == 4 && w.saves == saves + 1);
        CHECK(w.addresses[1].label.empty() && w.addresses[2].label.empty() && w.addresses[3].label == "neroshop escrow");
        shop.escrow->poll();
        CHECK(w.addresses[1].label == label && w.addresses[3].label == "neroshop escrow");
        CHECK(shop.escrow->orders().at(0).direct == "unpaid");
    }
    // A long lookup goes on in the next round, without a penalty and without holding up others.
    {
        Party shop(dht, std::make_unique<Identity>(dht, "seller"), "pages.db", {}, {});
        Wallet w;
        w.synced = true;
        auto slow = order("slow");
        slow["customer_id"] = "stranger";
        slow["signature"] = stranger.sign(order_seal::signed_text(slow));
        shop.escrow->set_direct(w, [&](const auto&) {
            return std::vector<OrderValue>{{false, slow.dump()}, {false, order("quick").dump()}};
        });
        int steps = 0, asked = 0;
        shop.transport.on_direct_key = [&](const std::string& id) -> std::optional<std::string> {
            ++asked;
            if(id == "buyer") return buyer.identity->public_key();
            dht.wait(20); // the whole round
            if(++steps < 7) return std::nullopt;
            return stranger.public_key();
        };
        shop.escrow->poll();
        CHECK(steps == 1 && asked == 1 && w.addresses.size() == 1);
        w.synced = false; // for a moment, the turn is kept
        shop.escrow->poll();
        w.synced = true;
        shop.escrow->poll();
        CHECK(w.addresses.size() == 2 && w.addresses[1].label.find("neroshop quick ") == 0);
        int rounds = 0;
        while(w.addresses.size() == 2 && rounds < 20) { shop.escrow->poll(); ++rounds; }
        CHECK(steps == 7 && rounds <= 7 && w.addresses[2].label.find("neroshop slow ") == 0);
    }
    dht.mail.clear(); dht.values.clear(); dht.said.clear();
    auto a = order("a"), b = order("b"), bad = a;
    bad["signature"] = "bad";
    sales.push_back({false, bad.dump()});
    bad = a; bad["items"][0]["seller_id"] = "stranger";
    sales.push_back({false, resign(bad)});
    bad = a; bad["items"].push_back({{"seller_id", "stranger"}});
    sales.push_back({false, resign(bad)});
    bad = a; bad["payment_option"] = "Escrow";
    sales.push_back({false, resign(bad)});
    bad = a; bad.erase("direct_payment");
    sales.push_back({false, resign(bad)});
    purchases.push_back({true, resign(bad)});
    sw.synced = true;
    seller.escrow->poll(); buyer.escrow->poll();
    CHECK(sw.addresses.size() == 1 && dht.said.empty());
    CHECK(buyer.escrow->orders().at(0).direct == "legacy");

    sales = {{false, a.dump()}, {false, a.dump()}};
    purchases = {{true, a.dump()}, {true, b.dump()}};
    sw.synced = false;
    seller.escrow->poll(); buyer.escrow->poll();
    CHECK(sw.addresses.size() == 1 && dht.said.empty());
    CHECK(buyer.escrow->orders()[0].direct == "waiting"); // old seller never replies
    sw.synced = sw.behind = true;
    seller.escrow->poll();
    CHECK(seller.escrow->orders().at(0).direct == "node" && sw.addresses.size() == 1);
    sw.behind = false;
    sw.fail_save = true;
    seller.escrow->poll();
    CHECK(sw.addresses.size() == 2 && dht.said.empty());
    CHECK(sw.addresses.back().label.find("neroshop a ") == 0);
    restart();
    sw.fail_save = false;
    seller.power.off = true; // SQLite commit fails after wallet save
    try { seller.escrow->poll(); } catch(const std::runtime_error&) { CHECK(seller.power.off); }
    CHECK(sw.saves && dht.said.empty());
    restart();
    sw.fail_scan = true;
    dht.drop_percent = 100;
    seller.escrow->poll();
    CHECK(sw.addresses.size() == 2 && !dht.said.empty() && dht.values.empty());
    restart();
    sw.fail_scan = false;
    dht.drop_percent = 0;
    dht.wait(3600);
    sales.clear(); // retry without downloading the sale again
    seller.escrow->poll();
    CHECK(seller.transport.stored_first && !dht.values.empty());
    EscrowReassembler r;
    for(const auto& [k, v] : dht.values) {
        CHECK(v.find("sub-1") == std::string::npos);
        r.add(k, v);
    }
    const auto original = dht.values;
    const auto blob = r.complete().at(0).first;
    CHECK(!escrow_open(seller.identity->private_key(), "buyer", blob));
    const auto text = escrow_open(buyer.identity->private_key(), "buyer", blob);
    CHECK(text);
    const auto good = escrow_envelope_from_json(json::parse(*text));
    dht.mail.clear(); dht.values.clear();
    const auto send = [&](EscrowEnvelope e, EscrowIdentity * signer = nullptr) {
        if(signer) e.signature = signer->sign(escrow_signing_text(e));
        const auto encrypted = escrow_seal(buyer.identity->public_key(), "buyer", escrow_envelope_to_json(e).dump());
        for(const auto& v : escrow_split(encrypted, escrow_mailbox("buyer"), buyer.transport.now(), buyer.transport.expiration())) dht.store(v);
        buyer.escrow->poll();
    };
    const auto change = [&](std::string key, json value) {
        auto e = good;
        auto payload = json::parse(e.message.payload);
        payload[key] = value;
        e.message.payload = payload.dump();
        return e;
    };
    auto fake = good; fake.signature = "bad"; send(fake);
    fake = good; fake.recipient_id = "stranger"; send(fake, seller.identity.get());
    fake = good; fake.message.sender_id = "stranger"; send(fake, &stranger);
    fake = good; fake.message.order_id = "b"; send(fake); send(fake, seller.identity.get());
    fake = good; fake.message.terms_hash = escrow_hash("wrong order"); send(fake, seller.identity.get());
    send(change("address", "sub-other"));
    send(change("amount", 1));
    send(change("amount", 1), seller.identity.get());
    send(change("address", "primary"), seller.identity.get());
    send(change("network", "mainnet"), seller.identity.get());
    for(const auto& row : buyer.escrow->orders()) CHECK(row.address.empty());
    purchases[0] = {true, b.dump()};
    for(const auto& [key, value] : original) dht.store(value);
    buyer.escrow->poll();
    CHECK(buyer.escrow->orders()[0].address.empty());
    purchases[0] = {true, a.dump()}; // checkout finished while the mailbox was being read
    buyer.escrow->poll();
    seller.escrow->poll();
    dht.said.clear();
    dht.wait(7200);
    seller.escrow->poll();
    CHECK(dht.said.empty()); // the signed acknowledgement stopped repeats
    CHECK(buyer.escrow->orders()[0].address == "sub-1" && buyer.escrow->orders()[1].address.empty());
    restart();
    buyer.escrow->poll();
    CHECK(buyer.escrow->orders()[0].address == "sub-1");
    constexpr uint64_t total = order_seal::PICONERO_PER_XMR;
    const auto card = [&] { return buyer.escrow->orders().at(0); };
    const auto refresh = [&] { buyer.escrow->poll(); return card(); };
    // Old sellers only send an address. Count each destination, including pool spends.
    bw.sent = {{"sub-other", total, false}, {"sub-1", total-1, false}};
    CHECK(refresh().direct == "sent-partial" && card().received == total-1);
    bw.sent.push_back({"sub-1", 1, false});
    CHECK(refresh().direct == "sent");
    restart();
    CHECK(refresh().direct == "sent" && card().address == "sub-1");
    for(auto& tx : bw.sent) tx.confirmed = true;
    CHECK(refresh().direct == "sent"); // one block isn't final yet
    bw.fail_scan = true; // syncing again, so keep the last known payments
    CHECK(refresh().direct == "sent");
    bw.fail_scan = false;
    for(auto& tx : bw.sent) tx.unlocked = true;
    CHECK(refresh().direct == "paid");
    bw.sent.clear();
    CHECK(refresh().direct == "ready");

    // Even a valid signature from another account cannot attest to this sale.
    auto receipt = good;
    receipt.message.type = "direct-receipt-v1";
    auto payload = json::parse(good.message.payload);
    payload.update({{"received",total},{"locked",0},{"seq",99}});
    receipt.message.payload = payload.dump();
    send(receipt); // address signature doesn't cover the receipt
    CHECK(card().direct == "ready");
    auto forged = receipt;
    forged.message.sender_id = "stranger";
    send(forged, &stranger);
    CHECK(card().direct == "ready");
    auto future = receipt;
    future.message.type = "direct-receipt-v2";
    send(future, seller.identity.get());
    CHECK(card().direct == "ready" && buyer.escrow->list().empty());
    const json invalid{{"address","sub-wrong"},{"amount",1},{"network","mainnet"},
                       {"seq",0},{"locked",total+1},{"received",1.5}};
    for(const auto& field : invalid.items()) {
        auto wrong = payload;
        wrong[field.key()] = field.value();
        auto message = receipt;
        message.message.payload = wrong.dump();
        send(message, seller.identity.get());
        CHECK(card().direct == "ready");
    }

    // A receipt can arrive first, but cannot assign an address itself.
    auto early = receipt;
    early.message.order_id = "b";
    early.message.terms_hash = escrow_hash(order_seal::signed_text(b));
    payload["address"] = "sub-2";
    early.message.payload = payload.dump();
    send(early, seller.identity.get());
    CHECK(buyer.escrow->orders()[1].direct == "waiting" && buyer.escrow->orders()[1].address.empty());
    auto second = change("address", "sub-2");
    second.message.order_id = "b";
    second.message.terms_hash = early.message.terms_hash;
    send(second, seller.identity.get());
    CHECK(buyer.escrow->orders()[1].direct == "paid");
    // Another order's address would make this one look paid.
    const auto c = order("c");
    purchases.push_back({true, c.dump()});
    auto reused = good;
    reused.message.order_id = "c";
    reused.message.terms_hash = escrow_hash(order_seal::signed_text(c));
    send(reused, seller.identity.get());
    CHECK(buyer.escrow->orders()[2].direct == "conflict" && buyer.escrow->orders()[2].address.empty());
    send(good); // the order that had it first keeps it
    CHECK(card().direct == "ready" && card().address == "sub-1");
    purchases.pop_back();
    seller.escrow->poll();

    // First installment lost. Retry the same encrypted snapshot, even after a restart.
    sw.transfers = {{"sub-1", total-1, true}};
    dht.said.clear();
    dht.drop_percent = 100;
    seller.transport.late = 1; // the daemon did not answer either
    seller.escrow->poll();
    const auto lost = dht.said;
    CHECK(!lost.empty());
    seller.transport.late = 0;
    dht.said.clear();
    seller.escrow->poll();
    CHECK(dht.said.empty());
    dht.wait(60);
    seller.escrow->poll(); // published, but still lost
    CHECK(dht.said == lost);
    dht.drop_percent = 0;
    dht.said.clear();
    seller.escrow->poll();
    CHECK(dht.said.empty());
    restart();
    dht.wait(120);
    seller.escrow->poll();
    CHECK(dht.said == lost);
    EscrowReassembler parts;
    for(const auto& [k,v] : lost) {
        CHECK(v.find("sub-1") == std::string::npos);
        parts.add(k,v);
    }
    const auto sealed = parts.complete().at(0).first;
    CHECK(!escrow_open(stranger.private_key(), "buyer", sealed));
    const auto opened = escrow_open(buyer.identity->private_key(), "buyer", sealed);
    CHECK(opened);
    const auto first_receipt = escrow_envelope_from_json(json::parse(*opened));
    CHECK(first_receipt.message.type == "direct-receipt-v1");
    CHECK(refresh().direct == "partial" && card().received == total-1);
    bw.sent = sw.transfers;
    CHECK(refresh().direct == "partial" && card().received == total-1); // same money
    bw.sent.push_back({"sub-1", 1, false});
    CHECK(refresh().direct == "sent");
    bw.sent.clear();
    seller.escrow->poll(); // read the acknowledgement
    restart();
    dht.said.clear();
    dht.wait(7200);
    seller.escrow->poll();
    CHECK(dht.said.empty() && refresh().direct == "partial");
    // The seller lost what it had sent. New receipts must still count as newer.
    CHECK(sqlite3_exec(seller.database, "DELETE FROM direct_receipt;", nullptr, nullptr, nullptr) == SQLITE_OK);

    sw.transfers.push_back({"sub-1", 1, false});
    seller.escrow->poll();
    CHECK(refresh().direct == "pending" && card().received == total && card().locked == 1);
    bw.sent = {{"sub-1", total, false}};
    CHECK(refresh().direct == "pending"); // the seller already has all of it
    bw.sent.clear();
    sw.transfers.back().unlocked = sw.transfers.back().confirmed = true;
    seller.escrow->poll();
    CHECK(refresh().direct == "paid" && card().locked == 0);
    seller.escrow->poll();
    dht.said.clear();
    sw.transfers.push_back({"sub-1", 7, true});
    seller.escrow->poll();
    CHECK(dht.said.empty());
    CHECK(refresh().direct == "paid" && card().received == total); // nothing to add once it's paid
    restart();
    bw.fail_scan = true; // no local history available on login
    CHECK(refresh().direct == "paid");
    send(first_receipt); // different ciphertext, older signed sequence
    CHECK(card().direct == "paid" && card().received == total);
    send(good); // replaying the address cannot bring back a pay button either
    CHECK(card().direct == "paid");
    bw.fail_scan = false;
    sw.fail_scan = true;
    seller.escrow->poll();
    CHECK(refresh().direct == "paid");
    sw.fail_scan = false;
    sw.transfers.clear(); // a newer snapshot can legitimately decrease
    bw.sent = {{"sub-1", total, false}};
    seller.escrow->poll();
    CHECK(refresh().direct == "sent");
    bw.sent.clear();
    CHECK(refresh().direct == "ready");

    send(change("address", "sub-other"), seller.identity.get());
    restart();
    send(good);
    CHECK(buyer.escrow->orders()[0].direct == "conflict" && buyer.escrow->orders()[0].address.empty());

    sqlite3_stmt * first = nullptr;
    CHECK(sqlite3_prepare_v2(buyer.database, "SELECT address FROM direct_purchase WHERE id='a'", -1, &first, nullptr) == SQLITE_OK);
    CHECK(sqlite3_step(first) == SQLITE_ROW && std::string(reinterpret_cast<const char *>(sqlite3_column_text(first, 0))) == "sub-1");
    sqlite3_finalize(first);

    // A receipt for the first sale mustn't hold up the address for the second one.
    sales = {{false, a.dump()}, {false, b.dump()}};
    sw.transfers = {{"sub-1", 5, false}};
    dht.posted.clear();
    seller.escrow->poll();
    CHECK(sw.addresses.size() == 3 && dht.posted.size() >= 2);
    EscrowReassembler order_of;
    for(const auto& v : dht.posted) {
        order_of.add(escrow_hash(v),v);
        const auto done = order_of.complete();
        if(done.empty()) continue;
        const auto opened_first = escrow_open(buyer.identity->private_key(), "buyer", done.at(0).first);
        CHECK(opened_first && escrow_envelope_from_json(json::parse(*opened_first)).message.type == "direct-address-v1");
        break;
    }
    const auto status = [&] {
        seller.escrow->poll();
        for(auto& row : seller.escrow->orders()) if(json::parse(row.value)["id"] == "a") return row;
        throw std::runtime_error("missing sale");
    };
    sw.transfers = {{"sub-2", total, true}, {"primary", total, true}};
    CHECK(status().direct == "unpaid");
    sw.transfers.push_back({"sub-1", total-1, true});
    CHECK(status().direct == "partial");
    sw.transfers.push_back({"sub-1", 2, false});
    CHECK(status().direct == "pending" && status().extra == 0 && status().locked == 2);
    sw.transfers.back().confirmed = sw.transfers.back().unlocked = true;
    CHECK(status().direct == "paid" && status().received == total+1);
    CHECK(status().extra == 1 && !status().locked);
    sw.transfers = {{"sub-1", total, true}, {"sub-1", 2 * total, false}};
    for(bool confirmed : {false, true}) {
        sw.transfers.back().confirmed = confirmed;
        auto paid = status();
        CHECK(paid.direct == "paid" && paid.extra == 0 && paid.locked == 2 * total);
    }
    sw.transfers.back().unlocked = true;
    CHECK(status().extra == 2 * total && status().locked == 0);
    sw.transfers.clear();
    CHECK(status().direct == "unpaid");
    const auto saved = sw.addresses;
    sw.addresses.resize(1);
    CHECK(status().direct == "unpaid");
    CHECK(sw.addresses.size() == saved.size() && sw.addresses[1].label == saved[1].label);
    bad = a;
    bad["customer_id"] = "stranger";
    bad["signature"] = stranger.sign(order_seal::signed_text(bad));
    sales.push_back({false, bad.dump()});
    seller.escrow->poll();
    CHECK(sw.addresses.size() == 3 && seller.escrow->orders()[2].direct == "key");
    dht.public_keys["stranger"] = stranger.public_key();
    dht.wait(15);
    seller.escrow->poll();
    CHECK(sw.addresses.size() == 4 && sw.addresses[1].label != sw.addresses[3].label);
    const auto fill = [&](unsigned last) {
        while(sw.addresses.size() <= last) sw.create("manual");
    };
    fill(128);
    sales.push_back({false, order("c").dump()});
    const auto state = [&] {
        seller.escrow->poll();
        return seller.escrow->orders()[3].direct;
    };
    CHECK(state() == "limit" && sw.addresses.size() == 129);
    sw.transfers = {{"sub-128", 1, false}}; // pool only
    CHECK(state() == "limit");
    sw.transfers = {{"sub-128", 0, true}, {"unknown", 1, true}};
    CHECK(state() == "limit");
    sw.transfers = {{"sub-128", 1, false, true}}; // confirmed, still locked
    CHECK(state() == "unpaid" && sw.addresses.back().address == "sub-129");
    restart();
    CHECK(state() == "unpaid" && sw.addresses.size() == 130);
    fill(208); // 80 after the last receipt, one of them for this buyer
    sales[3] = {false, order("d").dump()};
    int lookups = 0;
    dht.on_request = [&] { ++lookups; };
    CHECK(state() == "reserved" && sw.addresses.size() == 209);
    CHECK(!lookups); // blocked orders shouldn't use up the next buyer's lookup budget
    dht.on_request = [] {};
    auto other = order("e");
    other["customer_id"] = "stranger";
    other["signature"] = stranger.sign(order_seal::signed_text(other));
    sales[3] = {false, other.dump()};
    CHECK(state() == "unpaid" && sw.addresses.back().address == "sub-209");
    sw.transfers.push_back({"sub-129", 1, true});
    fill(224);
    sales[3] = {false, order("f").dump()};
    sw.fail_scan = true;
    CHECK(state() == "history" && sw.addresses.size() == 225);
    sw.fail_scan = false;
    CHECK(state() == "unpaid" && sw.addresses.back().address == "sub-225");
    sales[3] = {false, order("g").dump()};
    dht.wait(180 * 86400); // time alone cannot move wallet2's scan range
    restart();
    CHECK(state() == "limit" && sw.addresses.size() == 226);
    sw.transfers.push_back({"sub-225", 1, true});
    CHECK(state() == "unpaid" && sw.addresses.back().address == "sub-226");
    CHECK(sw.addresses[129].label.find("neroshop c ") == 0);
    sw.transfers.clear(); // history lost or reorganized, no new allocations
    CHECK(state() == "unpaid" && sw.addresses.size() == 227);
    sales[3] = {false, order("h").dump()};
    CHECK(state() == "limit" && sw.addresses.size() == 227);
    // Several hundred ordinary orders in batches, restarted between payments.
    sw.transfers = {{"sub-128", 1, true}, {"sub-225", 1, true}, {"sub-226", total, true}};
    for(int batch = 0; batch < 5; ++batch) {
        sales.clear();
        const auto before = sw.addresses.size();
        for(int i = 0; i < 50; ++i)
            sales.push_back({false, order("batch-" + std::to_string(before + i)).dump()});
        restart();
        seller.escrow->poll();
        CHECK(sw.addresses.size() == before + sales.size());
        for(size_t i = before; i < sw.addresses.size(); ++i) {
            CHECK(sw.addresses[i].label.find("neroshop batch-" + std::to_string(i) + " ") == 0);
            sw.transfers.push_back({sw.addresses[i].address, total, true});
        }
    }
    seller.escrow->poll();
    const auto snapshot_size = seller.escrow->orders().size();
    // Hold the wallet call open. Reading a snapshot must not wait for it.
    std::promise<void> entered, resume;
    auto gate = resume.get_future();
    sw.on_scan = [&] { entered.set_value(); gate.wait_for(std::chrono::seconds(5)); };
    auto controller = std::shared_ptr<EscrowController>(std::move(seller.escrow));
    EscrowWorker worker([&] { return controller; }, [] {});
    CHECK(entered.get_future().wait_for(std::chrono::seconds(5)) == std::future_status::ready);
    const auto start = std::chrono::steady_clock::now();
    CHECK(worker.snapshot().orders.size() == snapshot_size);
    CHECK(std::chrono::steady_clock::now() - start < std::chrono::seconds(1));
    resume.set_value();
    worker.stop();
    {
        std::promise<void> notified;
        EscrowWorker failed([]() -> std::shared_ptr<EscrowController> {
            throw std::runtime_error("cannot open database");
        }, [&] { notified.set_value(); });
        CHECK(notified.get_future().wait_for(std::chrono::seconds(2)) == std::future_status::ready);
        CHECK(failed.snapshot().orders_failed);
    }
    // Block a ten-second transport call until stop() shuts down the connection.
    for(bool key : {false, true}) {
        Party shop(dht, std::make_unique<Identity>(dht, "seller"), "stop.db", {}, {});
        Wallet w;
        w.synced = true;
        std::promise<void> waiting, shutdown;
        auto closed = shutdown.get_future();
        auto stall = [&] { waiting.set_value(); closed.wait_for(std::chrono::seconds(10)); };
        shop.transport.on_cancel = [&] { shutdown.set_value(); };
        dht.on_request = [&] { if(key) stall(); };
        shop.escrow->set_direct(w, [&](const auto& interrupted) {
            if(!key) stall();
            return std::vector<OrderValue>{{false, order("slow").dump()}};
        });
        auto instance = std::shared_ptr<EscrowController>(std::move(shop.escrow));
        EscrowSnapshot before;
        before.orders = {{OrderValue{true, "previous"}}};
        EscrowWorker slow([&] { return instance; }, [] {}, {}, before);
        CHECK(waiting.get_future().wait_for(std::chrono::seconds(2)) == std::future_status::ready);
        CHECK(slow.snapshot().orders.at(0).value == "previous");
        const auto then = std::chrono::steady_clock::now();
        slow.stop();
        const auto elapsed = std::chrono::steady_clock::now() - then;
        std::cout << (key ? "key" : "orders") << " stop: " << std::chrono::duration<double, std::milli>(elapsed).count() << " ms\n";
        CHECK(elapsed < std::chrono::seconds(1) && w.addresses.size() == 1);
        dht.on_request = [] {};
    }
    // After a failed login the cards stay, also when a click cuts the first read short.
    {
        Party shop(dht, std::make_unique<Identity>(dht, "seller"), "kept.db", {}, {});
        Wallet w;
        w.synced = true;
        std::promise<void> reading, clicked;
        auto click = clicked.get_future();
        bool first = true;
        shop.escrow->set_direct(w, [&](const auto&) {
            if(first) { first = false; reading.set_value(); click.wait_for(std::chrono::seconds(5)); }
            return std::vector<OrderValue>{{false, order("fresh").dump()}};
        });
        auto instance = std::shared_ptr<EscrowController>(std::move(shop.escrow));
        EscrowSnapshot before;
        before.orders = {{OrderValue{true, "previous"}}};
        before.records.resize(1);
        EscrowWorker kept([&] { return instance; }, [] {}, {}, before);
        CHECK(reading.get_future().wait_for(std::chrono::seconds(2)) == std::future_status::ready);
        CHECK(kept.snapshot().records.size() == 1);
        std::string seen;
        std::promise<void> acted;
        kept.submit("x", [&](EscrowController& c) {
            seen = std::to_string(c.orders_loaded()) + kept.snapshot().orders.at(0).value;
            acted.set_value();
            return std::string{};
        });
        clicked.set_value();
        CHECK(acted.get_future().wait_for(std::chrono::seconds(5)) == std::future_status::ready);
        CHECK(seen == "0previous");
        for(int i = 0; i < 200 && kept.snapshot().orders.at(0).value == "previous"; ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        CHECK(json::parse(kept.snapshot().orders.at(0).value)["id"] == "fresh" && kept.snapshot().records.empty());
    }
    std::puts("direct_test: ok");
}
