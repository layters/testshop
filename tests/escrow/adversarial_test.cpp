// What a cheating seller, a stranger or bad luck must not be able to do to an order.
// The parties, wallets and chain are those of flow_test.cpp, with the real EscrowSession.
// SIMULATED: wallets, chain, DHT, signatures and time. No Monero, no network, no real funds.

#define main flow_test_main
#include "flow_test.cpp"
#undef main

#include "core/market/escrow_worker.hpp"
#include "core/market/escrow_text.hpp"
#include "core/market/order_seal.hpp"
#include "core/wallet/monero/signature.hpp"

#include <filesystem>
#include <fstream>
#include <future>

static const uint64_t FEE = AMOUNT / 200;

// Signs with `from`'s key and puts the message into `to`'s mailbox
static void deliver(Dht& dht, EscrowIdentity& from, EscrowIdentity& to, const EscrowMessage& message, const std::string& sender_key = "-") {
    EscrowEnvelope e;
    e.message = message;
    e.message.sender_id = from.id();
    e.recipient_id = to.id();
    e.sender_key = sender_key == "-" ? from.public_key() : sender_key;
    e.signature = from.sign(escrow_signing_text(e));
    for(const auto& value : escrow_split(escrow_seal(to.public_key(), to.id(), escrow_envelope_to_json(e).dump()), escrow_mailbox(to.id()), "t", "x")) dht.store(value);
}

static std::string column(Party& party, const std::string& sql) {
    sqlite3_stmt * statement = nullptr;
    if(sqlite3_prepare_v2(party.database, sql.c_str(), -1, &statement, nullptr) != SQLITE_OK) throw std::runtime_error(sqlite3_errmsg(party.database));
    std::string text;
    if(sqlite3_step(statement) == SQLITE_ROW && sqlite3_column_text(statement, 0)) text = reinterpret_cast<const char *>(sqlite3_column_text(statement, 0));
    sqlite3_finalize(statement);
    return text;
}
static int number(Party& party, const std::string& sql) { return std::stoi(column(party, sql)); }

static void rounds(World& world, int count = 6) {
    for(int i = 0; i < count; ++i) { for(auto& party : world.parties) party->escrow->poll(); now += 61; }
}

// Up to the point where the money is in escrow
static Order funded(World& world, EscrowMode mode) {
    Order order = world.order("order-1", mode, Goal::Release);
    world.dht.orders[order.id] = { { "buyer", "seller", AMOUNT } };
    check(world.buyer().escrow->offer(order.id, AMOUNT, mode, "seller", world.buyer().trusted, 1).empty(), "offered");
    rounds(world, 2);
    check(world.seller().escrow->accept(order.id).empty(), "accepted");
    rounds(world, 2);
    if(mode == EscrowMode::TwoOfThree) check(world.arbiter().escrow->accept(order.id).empty(), "the arbiter joined");
    rounds(world);
    order.address = world.buyer().record(order.id).status.address;
    check(!order.address.empty(), "all agree on the address");
    order.deposit(order.address, AMOUNT);
    rounds(world, 3);
    check(contains(world.buyer().record(order.id).status.state, "Paid into escrow"), "paid");
    return order;
}

// What the worker can show before and after a balance check, including the first snapshot after a restart.
static void deposit_in_progress() {
    for(const auto mode : { EscrowMode::TwoOfTwo, EscrowMode::TwoOfThree }) {
        context = mode == EscrowMode::TwoOfTwo ? "deposit 2-of-2" : "deposit 2-of-3";
        World world;
        Party& buyer = world.buyer();
        Party& seller = world.seller();
        const auto shown = [](Party& p) { return p.escrow->list().at(0).status; };
        world.dht.orders["order-1"] = { { "buyer", "seller", AMOUNT } };
        check(buyer.escrow->offer("order-1", AMOUNT, mode, "seller", buyer.trusted, 1).empty(), "offered");
        rounds(world, 2);
        check(seller.escrow->accept("order-1").empty(), "accepted");
        rounds(world, 2);
        if(mode == EscrowMode::TwoOfThree) check(world.arbiter().escrow->accept("order-1").empty(), "joined");
        rounds(world);
        const std::string address = shown(buyer).address;
        check(!address.empty(), "the address is available before the first payment");
        buyer.restart();
        check(shown(buyer).address.empty(), "the first snapshot cannot ask for payment");
        world.chain.balance_unavailable = true;
        rounds(world, 1);
        check(shown(buyer).address.empty(), "no payment request without a balance");
        world.chain.balance_unavailable = false;
        world.chain.locked[address] = AMOUNT;
        rounds(world, 1);
        check(shown(buyer).address.empty() && contains(shown(buyer).state, "confirmation"), "first payment is arriving");
        // A replacement payment covers only part of the total.
        world.chain.locked[address] = AMOUNT / 2;
        world.chain.unlock(address);
        rounds(world, 1);
        check(shown(buyer).address == address && shown(buyer).phase == "partly_funded", "only now ask for the difference");
        world.chain.locked[address] = AMOUNT - AMOUNT / 2;
        rounds(world, 1);
        check(shown(buyer).address.empty() && contains(shown(buyer).state, "confirmation"), "the difference is arriving");
        check(!contains(shown(seller).state, "You can ship"), "wait for the rest to unlock");
        world.chain.unlock(address);
        rounds(world, 1);
        check(shown(buyer).address.empty() && contains(shown(seller).state, "You can ship"), "now fully paid");
        // Enough is unlocked, but another payment is still arriving.
        world.chain.locked[address] = 1000;
        rounds(world, 1);
        check(!contains(shown(seller).state, "You can ship"), "wait while anything is still arriving");
        world.chain.unlock(address);
        rounds(world, 1);
        check(contains(shown(seller).state, "You can ship"), "the extra payment has unlocked");
        seller.restart();
        check(!contains(shown(seller).state, "You can ship"), "no stale shipping instruction at startup");
        decltype(world.disk) unavailable;
        unavailable.swap(world.disk);
        check(!seller.escrow->poll() && !contains(shown(seller).state, "You can ship"), "cannot open the wallet");
        unavailable.swap(world.disk);
        world.chain.balance_unavailable = true;
        rounds(world, 1);
        check(!contains(shown(seller).state, "You can ship"), "no shipping instruction while offline");
        check(contains(shown(seller).state, "escrow wallet to sync. Do not pay or ship yet.")
            && shown(seller).hint.empty() && shown(seller).actions.empty(), "offline seller waits for the escrow wallet");
        check(shown(buyer).hint.empty() && shown(buyer).actions.empty() && shown(buyer).address.empty(), "no payment or release while offline");
        world.chain.balance_unavailable = false;
        rounds(world, 1);
        check(contains(shown(seller).state, "You can ship"), "fresh balance after reconnect");
    }
}

// The seller signs a second accept with another payout address once the money is in escrow
static void second_accept() {
    for(const Case& test : cases) {
        context = std::string("second accept, ") + test.name;
        World world;
        Order order = funded(world, test.mode);
        order.goal = test.goal;
        const EscrowTerms agreed = world.buyer().record(order.id).terms;
        EscrowTerms other = agreed;
        other.seller_payout = "payout-other";
        EscrowMessage accept;
        accept.order_id = order.id; accept.type = "accept"; accept.terms_hash = escrow_negotiation_hash(other);
        accept.payload = json{ {"terms", escrow_terms_to_json(other)}, {"offer", json::parse(column(world.seller(), "SELECT offer FROM escrow_session;"))} }.dump();
        deliver(world.dht, *world.seller().identity, *world.buyer().identity, accept);
        rounds(world, 2);
        const EscrowRecord r = world.buyer().record(order.id);
        check(r.status.alarm.empty() && !r.finished, "a paid escrow is not stopped");
        check(contains(r.status.notice, "different terms"), "the buyer is told");
        check(escrow_negotiation_hash(r.terms) == escrow_negotiation_hash(agreed), "the terms stay as agreed");
        const std::string problem = world.play(order); // release, refund and dispute all go on
        check(problem.empty(), problem);
        if(problem.empty()) world.check_money(test.goal, test.mode);
    }
}

static EscrowMessage offer_of(const EscrowTerms& terms, const json& fee_always = true) {
    EscrowMessage offer;
    offer.order_id = terms.order_id; offer.type = "offer"; offer.terms_hash = escrow_negotiation_hash(terms);
    json payload = escrow_terms_to_json(terms);
    if(!fee_always.is_null()) payload["arbiter_fee_always"] = fee_always;
    offer.payload = payload.dump();
    return offer;
}

static EscrowTerms terms_of(const std::string& order_id, const std::string& buyer, EscrowMode mode) {
    EscrowTerms terms;
    terms.order_id = order_id; terms.mode = mode; terms.amount = AMOUNT; terms.created_at = 1;
    terms.buyer_id = buyer; terms.seller_id = "seller"; terms.buyer_refund = "payout-" + buyer;
    if(mode == EscrowMode::TwoOfThree) { terms.arbiter_id = "arbiter"; terms.arbiter_fee_address = "payout-arbiter"; terms.arbiter_fee = FEE; }
    return terms;
}

// Terms that the session would refuse are refused before anybody agrees to them
static void bad_terms() {
    context = "bad terms";
    World world;
    EscrowController& buyer = *world.buyer().escrow;
    const EscrowArbiter market = world.buyer().trusted, greedy { market.id, market.fee_address, 51 };
    check(!buyer.offer("small", 5000000000, EscrowMode::TwoOfTwo, "seller", market, 1).empty(), "less than a network fee");
    check(!buyer.offer("greedy", AMOUNT, EscrowMode::TwoOfThree, "seller", greedy, 1).empty(), "a fee above 0.5%");
    check(buyer.offer("fair", AMOUNT, EscrowMode::TwoOfThree, "seller", market, 1).empty(), "a fee of 0.5%");
    check(buyer.list().size() == 1, "nothing else was stored");

    const auto offered = [&](const std::string& id, const std::function<void(EscrowTerms&)>& change) {
        EscrowTerms terms = terms_of(id, "buyer", EscrowMode::TwoOfThree);
        change(terms);
        world.dht.orders[id] = { { terms.buyer_id, terms.seller_id, terms.amount } };
        deliver(world.dht, *world.buyer().identity, *world.seller().identity, offer_of(terms));
        world.seller().escrow->poll();
        return world.seller().record(id).stage == "offered";
    };
    check(offered("t1", [](EscrowTerms&) {}), "good terms arrive");
    check(!offered("t2", [](EscrowTerms& t) { t.arbiter_fee = t.amount / 100; }), "a fee of 1%");
    check(!offered("t3", [](EscrowTerms& t) { t.amount = 5000000000; t.arbiter_fee = 0; }), "a tiny amount");
    check(!offered("t4", [](EscrowTerms& t) { t.buyer_refund = std::string(106, '4'); }), "an integrated address");
    check(!offered("t5", [](EscrowTerms& t) { t.buyer_refund = t.arbiter_fee_address; }), "one address for two parties");
    check(!offered("t6", [](EscrowTerms& t) { t.arbiter_id = t.seller_id; }), "the seller as arbiter");
    check(!offered("t7", [](EscrowTerms& t) { t.created_at = 0; }), "no date");

    // Another fee rule than ours, or none named: shown with the reason, and nobody can accept it
    for(const json& rule : { json(true), json(false), json() }) for(EscrowMode mode : { EscrowMode::TwoOfTwo, EscrowMode::TwoOfThree }) {
        const std::string id = "rule-" + rule.dump() + (mode == EscrowMode::TwoOfTwo ? "-2" : "-3");
        const EscrowTerms terms = terms_of(id, "buyer", mode);
        world.dht.orders[id] = { { terms.buyer_id, terms.seller_id, terms.amount } };
        deliver(world.dht, *world.buyer().identity, *world.seller().identity, offer_of(terms, rule));
        world.seller().escrow->poll();
        const EscrowRecord r = world.seller().record(id);
        const bool ours = rule == json(true);
        check(r.stage == "offered" && r.arbiter_fee_always == ours && r.error.empty() == ours, "the seller sees the rule of " + id);
        check((r.status.actions == std::vector<std::string>{"accept"}) == ours, "only a compatible offer can be accepted");
        check(world.seller().escrow->accept(id).empty() == ours, "only our rule is accepted, " + id);
        check(world.seller().record(id).stage == (ours ? "waiting" : "offered") || (ours && mode == EscrowMode::TwoOfTwo), "stage of " + id);
        if(!ours) continue;
        world.arbiter().escrow->poll();
        if(mode == EscrowMode::TwoOfThree) check(world.arbiter().record(id).arbiter_fee_always, "the arbiter sees it too");
    }

    // A buyer cannot talk the arbiter down: less than the configured fee is shown with the reason and nobody can accept it
    for(uint64_t fee : { uint64_t(0), FEE - 1 }) {
        const std::string id = "fee-" + std::to_string(fee);
        EscrowTerms terms = terms_of(id, "buyer", EscrowMode::TwoOfThree);
        terms.arbiter_fee = fee;
        world.dht.orders[id] = { { terms.buyer_id, terms.seller_id, terms.amount } };
        const EscrowMessage offer = offer_of(terms);
        deliver(world.dht, *world.buyer().identity, *world.seller().identity, offer);
        world.seller().escrow->poll();
        check(!world.seller().record(id).error.empty(), "the seller sees what is wrong with " + id);
        check(!world.seller().escrow->accept(id).empty(), "the seller cannot accept " + id);
        // A seller who agrees with the buyer about it does not get past the arbiter either
        EscrowEnvelope signed_offer;
        signed_offer.message = offer;
        signed_offer.message.sender_id = "buyer";
        signed_offer.recipient_id = "seller";
        signed_offer.sender_key = world.buyer().identity->public_key();
        signed_offer.signature = world.buyer().identity->sign(escrow_signing_text(signed_offer));
        terms.seller_payout = "payout-seller";
        EscrowMessage accept;
        accept.order_id = id; accept.type = "accept"; accept.terms_hash = escrow_negotiation_hash(terms);
        accept.payload = json{ {"terms", escrow_terms_to_json(terms)}, {"offer", escrow_envelope_to_json(signed_offer)} }.dump();
        deliver(world.dht, *world.seller().identity, *world.arbiter().identity, accept);
        world.arbiter().escrow->poll();
        check(world.arbiter().record(id).stage == "offered", "it reaches the arbiter, " + id);
        check(!world.arbiter().escrow->accept(id).empty(), "the arbiter cannot join " + id);
    }

    // An accept that the session would refuse does not reach the buyer's terms
    EscrowTerms bad = world.buyer().record("fair").terms;
    bad.seller_payout = bad.buyer_refund;
    EscrowMessage accept;
    accept.order_id = "fair"; accept.type = "accept"; accept.terms_hash = escrow_negotiation_hash(bad);
    accept.payload = json{ {"terms", escrow_terms_to_json(bad)}, {"offer", json::parse(column(world.buyer(), "SELECT offer FROM escrow_session;"))} }.dump();
    deliver(world.dht, *world.seller().identity, *world.buyer().identity, accept);
    buyer.poll();
    check(world.buyer().record("fair").stage == "offered", "a payout address that is the buyer's own");
}

// The order as it is on the DHT, signed by `signer`
static std::string order_record(EscrowIdentity& signer, const std::string& id, const std::string& customer, const std::vector<std::string>& sellers = { "seller" }) {
    json order { {"id", id}, {"metadata", "order"}, {"customer_id", customer}, {"subtotal", AMOUNT * 1e-12}, {"discount", 0.0}, {"shipping_cost", 0.0},
        {"total", AMOUNT * 1e-12}, {"notes", "an address"}, {"items", json::array()} };
    for(const auto& seller : sellers) order["items"].push_back({ {"seller_id", seller} });
    const std::string error = order_seal::seal(order, keys_of("seller").first, [&](const std::string& text) { return signer.sign(text); });
    if(!error.empty()) throw std::runtime_error(error);
    return order.dump();
}

// Anybody can use the id of an order again: with a forged order, or with a real one of their own
static void same_order_id() {
    context = "same order id";
    World world({ "buyer", "seller", "arbiter", "mallory" });
    Party& mallory = *world.parties[3];
    EscrowController& seller = *world.seller().escrow;
    const std::string id = "order-1", real = id + "@buyer", other = id + "@mallory";
    const auto store = [&](const std::string& record) { // what DhtEscrowTransport::lookup_order does
        const auto parties = order_seal::read_signed(record, id, [&](const std::string& text, const std::string& address, const std::string& signature) {
            return mallory.identity->verify(text, address, signature); });
        if(parties) world.dht.orders[id].push_back({ parties->customer_id, parties->seller_id, parties->total });
        return parties.has_value();
    };
    json unsigned_order = json::parse(order_record(*mallory.identity, id, "buyer"));
    for(const char * name : { "signature", "notes_encrypted", "subtotal_piconero", "discount_piconero", "shipping_cost_piconero", "total_piconero" }) unsigned_order.erase(name);
    check(!store(unsigned_order.dump()), "an order without a signature says nothing");
    check(!store(order_record(*mallory.identity, id, "buyer")), "an order somebody else signed says nothing");
    check(!store(order_record(*world.buyer().identity, "order-2", "buyer")), "nor does one with another id");
    check(!store(order_record(*world.buyer().identity, id, "buyer", { "seller", "mallory" })), "nor one with two sellers");
    check(!store("{") && !store("[]") && !store("{\"id\":\"order-1\"}"), "nor does junk");

    // Mallory is first, with an order of her own under the same id
    check(store(order_record(*mallory.identity, id, "mallory")), "her own order is a real one");
    check(mallory.escrow->offer(id, AMOUNT, EscrowMode::TwoOfThree, "seller", mallory.trusted, 1).empty(), "her offer");
    seller.poll();
    check(world.seller().record(id).terms.buyer_id == "mallory", "is offered");
    check(world.buyer().escrow->offer(id, AMOUNT, EscrowMode::TwoOfThree, "seller", mallory.trusted, 1).empty(), "the buyer's offer");
    seller.poll();
    check(!seller.find(real), "waits for the order");
    check(store(order_record(*world.buyer().identity, id, "buyer")), "which arrives last");
    rounds(world, 1);
    check(seller.find(real) && seller.find(real)->stage == "offered", "and is offered too");
    check(seller.list().size() == 2, "both are shown");
    check(!seller.find(id) && !seller.accept(id).empty(), "the id alone could mean either");

    // The same seller and arbiter in both escrows at once: nothing gets mixed up
    for(const auto& ref : { real, other }) check(seller.accept(ref).empty(), "accept " + ref);
    rounds(world, 2);
    for(const auto& ref : { real, other }) check(world.arbiter().escrow->accept(ref).empty(), "join " + ref);
    rounds(world);
    std::set<std::string> addresses;
    for(Party * party : { &world.buyer(), &mallory }) {
        const std::string address = party->record(id).status.address;
        check(!address.empty() && address == party->escrow->find(id)->status.address, "an address for " + party->file);
        check(seller.find(id + "@" + party->identity->id())->status.address == address, "the same for the seller");
        addresses.insert(address);
        world.chain.deposit(address, AMOUNT);
    }
    check(addresses.size() == 2, "two wallets");
    rounds(world, 3);
    check(world.buyer().escrow->approve_release(id).empty(), "the buyer releases");
    check(seller.request_refund(other).empty(), "Mallory is refunded");
    rounds(world, 12);
    check(world.chain.paid == std::map<std::string, uint64_t> { { "payout-seller", AMOUNT - AMOUNT / 200 - world.chain.fee },
        { "payout-mallory", AMOUNT - AMOUNT / 200 - world.chain.fee }, { "payout-arbiter", 2 * (AMOUNT / 200) } }, "each escrow paid the right party");
    for(auto& party : world.parties) for(const auto& r : party->escrow->list()) check(r.finished && r.status.alarm.empty() && r.error.empty(), party->file + ": " + r.ref + " " + r.status.alarm + r.error);
    check(!world.chain.nonce_reused(), "no nonce was used twice");
}

// Like a wallet: every call makes another subaddress
struct Numbered : Identity {
    using Identity::Identity;
    int taken = 0;
    std::string payout_address() override { return "payout-" + name + "-" + std::to_string(++taken); }
};
static Numbered& numbered(Party& party) {
    party.stop();
    auto made = std::make_unique<Numbered>(party.dht, party.identity->id());
    Numbered& identity = *made;
    party.identity = std::move(made);
    party.start();
    return identity;
}

static void payout_addresses() {
    context = "payout addresses";
    World world;
    Party& buyer = world.buyer(), & seller = world.seller();
    Numbered& b = numbered(buyer), & s = numbered(seller);
    const EscrowArbiter market = buyer.trusted;
    for(int i = 0; i < 5; ++i) { buyer.restart(); seller.restart(); rounds(world, 1); }
    check(b.taken == 0 && s.taken == 0, "none is made by starting the program");
    check(!buyer.escrow->offer("o0", 1, EscrowMode::TwoOfTwo, "seller", market, 1).empty() && b.taken == 0, "nor by an offer that is refused");

    world.dht.public_keys.erase("seller"); // the offer cannot be encrypted
    for(int i = 0; i < 3; ++i) { check(!buyer.escrow->offer("o1", AMOUNT, EscrowMode::TwoOfTwo, "seller", market, 1).empty(), "the offer fails"); buyer.restart(); }
    world.dht.public_keys["seller"] = s.public_key();
    check(buyer.escrow->offer("o1", AMOUNT, EscrowMode::TwoOfTwo, "seller", market, 1).empty(), "and works later");
    check(b.taken == 1 && buyer.record("o1").terms.buyer_refund == "payout-buyer-1", "all with one address");
    b.taken = 0; // a wallet that lives in memory only starts over
    for(const char * id : { "o2", "o3" }) check(buyer.escrow->offer(id, AMOUNT, EscrowMode::TwoOfTwo, "seller", market, 1).empty(), id);
    check(buyer.record("o2").terms.buyer_refund == "payout-buyer-2" && buyer.record("o3").terms.buyer_refund == "payout-buyer-3", "every order has its own");

    for(const char * id : { "o1", "o2", "o3" }) world.dht.orders[id] = { { "buyer", "seller", AMOUNT } };
    rounds(world, 1);
    check(s.taken == 0, "receiving offers takes none");
    check(seller.escrow->accept("o1").empty() && seller.escrow->decline("o2").empty() && seller.escrow->accept("o3").empty(), "answered");
    check(s.taken == 2 && seller.record("o1").terms.seller_payout == "payout-seller-1" && seller.record("o3").terms.seller_payout == "payout-seller-2", "one for each accepted order");
    for(int i = 0; i < 3; ++i) { buyer.restart(); seller.restart(); rounds(world, 2); }
    check(b.taken == 3 && s.taken == 2, "restarts and messages take no more");
    check(buyer.record("o1").terms.seller_payout == "payout-seller-1" && !buyer.record("o1").status.address.empty(), "both agree");
}

// Broken messages are dropped once and for all, and do not disturb other orders
static void broken_messages() {
    context = "broken messages";
    World world({ "buyer", "seller", "arbiter", "mallory" });
    funded(world, EscrowMode::TwoOfTwo);
    Party& seller = world.seller();
    EscrowIdentity& mallory = *world.parties[3]->identity;
    const auto dropped = [&](const std::string& what, const EscrowMessage& message, const std::string& key = "-") {
        deliver(world.dht, mallory, *seller.identity, message, key);
        check(seller.escrow->poll(), what + ": not an error");
        const int opened = world.opened;
        bool ok = true;
        for(int i = 0; i < 5; ++i) ok = seller.escrow->poll() && ok;
        check(ok && world.opened == opened, what + ": no wallet is opened again");
        check(number(seller, "SELECT COUNT(*) FROM escrow_chunk;") == 0, what + ": not kept");
        check(seller.escrow->list().size() == 1 && seller.record("order-1").error.empty(), what + ": no trace");
    };
    const EscrowTerms terms = terms_of("z", "mallory", EscrowMode::TwoOfTwo);
    world.dht.orders["z"] = { { "mallory", "seller", AMOUNT } };
    for(const auto& [name, value] : std::map<std::string, json> { { "mode", "x" }, { "mode ", 1 }, { "amount", -1 }, { "arbiter_fee", 0.5 }, { "created_at", "now" } }) {
        json bad = escrow_terms_to_json(terms);
        bad[name.substr(0, name.find(' '))] = value;
        EscrowMessage offer = offer_of(terms);
        offer.payload = bad.dump();
        dropped(name + " " + value.dump(), offer);
        offer.type = "accept";
        offer.payload = json{ {"terms", bad}, {"offer", json::object()} }.dump();
        dropped("accept, " + name + " " + value.dump(), offer);
    }
    dropped("broken key", offer_of(terms), "junk");
    dropped("no key", offer_of(terms), "");
}

// Strangers fill the mailbox. Little of it is kept, and it does not push out what matters
static void flood() {
    context = "flood";
    World world({ "buyer", "seller", "arbiter", "mallory" });
    Party& buyer = world.buyer(), & seller = world.seller();
    EscrowIdentity& mallory = *world.parties[3]->identity;
    seller.limits.stranger_chunks = 40; seller.limits.escrow_chunks = 30; seller.limits.waiting = 8; seller.limits.open_per_buyer = 3;
    seller.restart();
    Dht& dht = world.dht;
    const std::string box = escrow_mailbox("seller");
    const auto stored = [&](const std::string& where = "1") { return number(seller, "SELECT COUNT(*) FROM escrow_chunk WHERE " + where + ";"); };

    for(int i = 0; i < 200; ++i) dht.store(json{ {"recipient_id", box}, {"content", "junk" + std::to_string(i)} }.dump());
    for(const auto& value : escrow_split(std::string(ESCROW_CHUNK_SIZE * 17, 'x'), box, "t", "x")) dht.store(value);
    seller.escrow->poll();
    check(stored() == 0, "no chunks, or too many for an offer: nothing is kept");
    check(number(seller, "SELECT COUNT(*) FROM escrow_seen;") == 217, "and nothing is read twice");

    // Half of a real message, then a flood of halves, then the rest
    Order order = world.order("order-1", EscrowMode::TwoOfTwo, Goal::Release);
    dht.orders[order.id] = { { "buyer", "seller", AMOUNT } };
    check(buyer.escrow->offer(order.id, AMOUNT, order.mode, "seller", buyer.trusted, 1).empty(), "offered");
    rounds(world, 1);
    check(seller.escrow->accept(order.id).empty(), "accepted");
    seller.escrow->poll();
    buyer.escrow->poll(); // the accept arrives, the setup starts
    buyer.escrow->poll();
    // The fake wallets only make short messages, so this long one is made here
    EscrowEnvelope e;
    e.message.order_id = order.id; e.message.type = "note"; e.message.payload = std::string(ESCROW_CHUNK_SIZE, 'p');
    e.message.terms_hash = escrow_negotiation_hash(buyer.record(order.id).terms);
    e.message.sender_id = "buyer"; e.recipient_id = "seller";
    e.signature = buyer.identity->sign(escrow_signing_text(e));
    const auto parts = escrow_split(escrow_seal(seller.identity->public_key(), "seller", escrow_envelope_to_json(e).dump()), box, "t", "x", escrow_secret(buyer.record(order.id).terms));
    check(parts.size() > 1, "a message in several parts");
    for(const auto& value : parts) dht.store(value);
    auto& keys = dht.mail[box];
    const auto part = keys.end() - 1;
    const std::string last = *part;
    keys.erase(part);
    seller.escrow->poll();
    const int half = stored("owner = 'order-1@buyer'");
    check(half > 0, "the first part is here and known to belong to the order");
    for(int i = 0; i < 300; ++i) {
        now += 1;
        dht.store(escrow_split(std::string(ESCROW_CHUNK_SIZE + 1, 'a') + std::to_string(i), box, "t", "x")[0]);
        if(i % 50 == 49) seller.escrow->poll();
    }
    check(stored("owner = ''") <= 40, "a limited part of the flood is kept");
    check(stored("owner = 'order-1@buyer'") == half, "and all of the real message");
    for(int i = 0; i < 60; ++i) { // the tag is public, so copies of a real part count as this order's
        json copy = json::parse(parts[0]);
        copy["copy"] = i;
        dht.store(copy.dump());
        if(i % 20 == 19) seller.escrow->poll();
    }
    check(stored("owner = 'order-1@buyer'") == half, "copies of a part are not kept and do not push the message out");
    dht.mail[box].push_back(last);
    seller.escrow->poll();
    check(stored("owner = 'order-1@buyer'") == 0, "the message is read once it is complete");
    order.goal = Goal::Release;
    const std::string problem = world.play(order);
    check(problem.empty(), problem);
    if(problem.empty()) world.check_money(Goal::Release, order.mode);

    // Offers for orders that do not exist, then offers for many real orders of one buyer
    for(int i = 0; i < 30; ++i) deliver(dht, mallory, *seller.identity, offer_of(terms_of("none-" + std::to_string(i), "mallory", EscrowMode::TwoOfTwo)));
    seller.escrow->poll();
    check(number(seller, "SELECT COUNT(DISTINCT message) FROM escrow_chunk WHERE owner = '';") <= 5 + 40, "few of them wait");
    now += seller.limits.later + 1;
    for(int i = 0; i < 30; ++i) {
        const std::string id = "many-" + std::to_string(i);
        dht.orders[id] = { { "mallory", "seller", AMOUNT } };
        deliver(dht, mallory, *seller.identity, offer_of(terms_of(id, "mallory", EscrowMode::TwoOfTwo)));
    }
    rounds(world, 3);
    check(number(seller, "SELECT COUNT(*) FROM escrow_session WHERE buyer_id = 'mallory';") == 3, "one buyer has a limited number of open offers");
    dht.orders["order-2"] = { { "buyer", "seller", AMOUNT } };
    check(buyer.escrow->offer("order-2", AMOUNT, EscrowMode::TwoOfTwo, "seller", buyer.trusted, 1).empty(), "another buyer");
    rounds(world, 1);
    check(seller.record("order-2").stage == "offered", "still gets through");
    // Once there is room again the others follow
    for(int i = 0; i < 3; ++i) {
        const std::string ref = column(seller, "SELECT order_id FROM escrow_session WHERE buyer_id = 'mallory' AND stage = 'offered';") + "@mallory";
        check(seller.escrow->decline(ref).empty(), "declined " + ref);
    }
    for(int i = 0; i < 3; ++i) { now += seller.limits.later + 1; seller.escrow->poll(); }
    check(number(seller, "SELECT COUNT(*) FROM escrow_session WHERE buyer_id = 'mallory';") == 6, "nothing real was lost");
}

// Somebody copies a waiting offer under another key, and later nothing is left of the copy
static void copied_offer() {
    context = "copied offer";
    World world({ "buyer", "seller", "arbiter", "mallory" });
    Party& buyer = world.buyer(), & seller = world.seller();
    seller.limits.stranger_chunks = 10;
    seller.restart();
    auto& box = world.dht.mail[escrow_mailbox("seller")];
    check(buyer.escrow->offer("order-1", AMOUNT, EscrowMode::TwoOfTwo, "seller", buyer.trusted, 1).empty(), "offered");
    const std::vector<std::string> real = box;
    for(const auto& key : real) {
        json copy = json::parse(world.dht.values[key]);
        copy["copy"] = 1;
        world.dht.store(copy.dump());
    }
    seller.escrow->poll(); // the order is not here yet, so the offer waits
    for(int i = 0; i < 12; ++i) {
        now += 1;
        world.dht.store(escrow_split(std::string(ESCROW_CHUNK_SIZE + 1, 'a') + std::to_string(i), escrow_mailbox("seller"), "t", "x")[0]);
    }
    seller.escrow->poll();
    check(number(seller, "SELECT COUNT(*) FROM escrow_chunk WHERE owner = '';") <= 10, "no room for the offer");
    box = real; // only the buyer's own message is still on the DHT
    world.dht.orders["order-1"] = { { "buyer", "seller", AMOUNT } };
    for(int i = 0; i < 3; ++i) { now += seller.limits.later + 1; seller.escrow->poll(); }
    check(seller.record("order-1").stage == "offered", "the offer is read once there is room");
}

// A click in the middle of a round: what was not looked at yet does not count as waiting for its order
static void click_while_reading() {
    context = "click while reading";
    World world;
    Party& seller = world.seller();
    const int count = static_cast<int>(seller.limits.waiting_per_sender) + 3;
    for(int i = 0; i < count; ++i) {
        const std::string id = "click-" + std::to_string(i);
        world.dht.orders[id] = { { "buyer", "seller", AMOUNT } };
        check(world.buyer().escrow->offer(id, AMOUNT, EscrowMode::TwoOfTwo, "seller", world.buyer().trusted, 1).empty(), "offered");
    }
    world.buyer().escrow->poll();
    seller.escrow->poll([&] { return !seller.escrow->list().empty(); });
    check(seller.escrow->list().size() == 1, "interrupted after the first offer");
    now += 1;
    seller.escrow->poll();
    check(static_cast<int>(seller.escrow->list().size()) == count, "the next round reads all the others: " + std::to_string(seller.escrow->list().size()));
}

// `days` pass. The parties in `online` keep polling, and the DHT drops what is older than 30 days.
static void pass_days(World& world, int days, const std::vector<Party *>& online) {
    static std::map<std::string, int64_t> born;
    for(int day = 0; day < days; ++day) {
        for(Party * party : online) party->escrow->poll();
        for(auto& [box, keys] : world.dht.mail) {
            keys.erase(std::remove_if(keys.begin(), keys.end(), [&](const std::string& key) { return born.emplace(key, now).first->second + 30 * 86400 < now; }), keys.end());
        }
        now += 86400;
    }
}

static void long_absence() {
    for(const Case& test : cases) for(int away = 0; away < 3; ++away) {
        if(away == 2 && test.mode == EscrowMode::TwoOfTwo) continue;
        context = std::string("40 days, ") + test.name + ", away " + std::to_string(away);
        World world;
        Order order = world.order("order-1", test.mode, test.goal);
        std::vector<Party *> online;
        for(int i = 0; i < 3; ++i) if(i != away) online.push_back(world.parties[i].get());
        // After the offer, after the accept, in the middle of the setup, and with the money in escrow
        std::string problem;
        for(int step = 0; step < 6; ++step) {
            problem = run(order, world.buyer(), world.seller(), world.arbiter(), 1);
            pass_days(world, 40, online);
        }
        if(!problem.empty()) problem = run(order, world.buyer(), world.seller(), world.arbiter());
        check(problem.empty(), problem);
        if(problem.empty()) world.check_money(test.goal, test.mode);
    }
    context = "40 days, nobody there";
    {
        World world;
        world.dht.orders["order-1"] = { { "buyer", "seller", AMOUNT } };
        const EscrowArbiter market = world.buyer().trusted;
        const auto offer = [&](uint64_t amount) { return world.buyer().escrow->offer("order-1", amount, EscrowMode::TwoOfTwo, "seller", market, now); };
        check(offer(AMOUNT).empty(), "offered");
        pass_days(world, 40, {});
        pass_days(world, 1, {}); // what is left on the DHT goes too
        check(world.dht.mail["escrow:seller"].empty(), "the DHT forgot the offer");
        world.seller().escrow->poll();
        world.buyer().restart();
        world.buyer().escrow->poll();
        world.seller().escrow->poll();
        check(world.seller().record("order-1").stage == "offered", "the buyer sends it again after a restart");
        world.dht.mail.clear();
        const EscrowTerms before = world.buyer().record("order-1").terms;
        check(offer(AMOUNT).empty() && !world.dht.mail["escrow:seller"].empty(), "asking again sends it at once");
        check(escrow_negotiation_hash(world.buyer().record("order-1").terms) == escrow_negotiation_hash(before), "with the same terms");
        check(!offer(AMOUNT + 1).empty(), "but not with others");
    }
    context = "a seller who never comes back";
    {
        World world;
        world.buyer().limits.renewals = 2;
        world.buyer().restart();
        check(world.buyer().escrow->offer("order-1", AMOUNT, EscrowMode::TwoOfTwo, "seller", world.buyer().trusted, 1).empty(), "offered");
        pass_days(world, 70, { &world.buyer() });
        check(number(world.buyer(), "SELECT COUNT(*) FROM escrow_outbox;") > 0, "still trying after 70 days");
        pass_days(world, 30, { &world.buyer() });
        check(number(world.buyer(), "SELECT COUNT(*) FROM escrow_outbox;") == 0, "but not forever");
    }
}

// The fields of monero::monero_message_signature_result. With real wallets: real_flow_test.cpp
static void signature_kinds() {
    context = "signatures";
    enum Type { SIGN_WITH_SPEND_KEY, SIGN_WITH_VIEW_KEY };
    struct Result { bool m_is_good; uint32_t m_version; bool m_is_old; Type m_signature_type; };
    check(is_spend_key_signature(Result { true, 2, false, SIGN_WITH_SPEND_KEY }), "spend key");
    check(!is_spend_key_signature(Result { true, 2, false, SIGN_WITH_VIEW_KEY }), "view key");
    check(!is_spend_key_signature(Result { true, 1, true, SIGN_WITH_SPEND_KEY }), "old format");
    check(!is_spend_key_signature(Result { false, 2, false, SIGN_WITH_SPEND_KEY }), "wrong");
    check(!is_spend_key_signature(Result {}), "not a signature");

    // SIMULATED: a wallet that counts how often it is asked, and what counts as an address
    struct FakeWallet {
        mutable int asked = 0;
        int get_network_type() const { return 0; }
        Result verify_message(const std::string&, const std::string&, const std::string& signature) const {
            ++asked;
            if(signature == "throws") throw std::runtime_error("bad signature");
            return { true, 2, false, SIGN_WITH_SPEND_KEY };
        }
    } wallet;
    const auto is_address = [](const std::string& text, int) { return text == "4address"; };
    for(const std::string name : { "name.example.com", "user@example.com", "" })
        check(!is_signed_by(wallet, is_address, "text", name, "s"), "not an address: " + name);
    check(wallet.asked == 0, "names are never looked up");
    check(is_signed_by(wallet, is_address, "text", "4address", "s"), "signed by the address");
    check(!is_signed_by(wallet, is_address, "text", "4address", "throws"), "an error is not a signature");
}

// The user turns escrow off, or the settings file is damaged, while money is in escrow
static void switched_off() {
    for(const Case& test : cases) {
        context = std::string("switched off, ") + test.name;
        World world;
        Order order = funded(world, test.mode);
        order.goal = test.goal;
        for(auto& party : world.parties) { party->enabled = false; party->restart(); }
        check(world.buyer().escrow->list().size() == 1 && world.buyer().escrow->has_ongoing(), "it is still shown");
        world.buyer().escrow->poll();
        const auto actions = world.buyer().record(order.id).status.actions;
        check(std::find(actions.begin(), actions.end(), "release") != actions.end(), "existing orders can still be released");
        const std::string problem = world.play(order);
        check(problem.empty(), problem);
        if(problem.empty()) world.check_money(test.goal, test.mode);
    }
    context = "switched off, new escrows";
    World world;
    Party& buyer = world.buyer(), & seller = world.seller();
    const auto offer = [&](const std::string& id) {
        world.dht.orders[id] = { { "buyer", "seller", AMOUNT } };
        return buyer.escrow->offer(id, AMOUNT, EscrowMode::TwoOfTwo, "seller", buyer.trusted, 1);
    };
    check(offer("o1").empty() && offer("o2").empty(), "two offers");
    rounds(world, 1);
    check(seller.record("o1").status.actions == std::vector<std::string>{"accept"}, "accept is available");
    seller.enabled = false; seller.restart();
    check(seller.record("o1").status.actions.empty(), "accept goes away when switched off");
    check(!seller.escrow->accept("o1").empty() && seller.record("o1").stage == "offered", "no new one is accepted");
    check(seller.escrow->decline("o2").empty(), "but declined");
    check(offer("o3").empty(), "a third offer");
    rounds(world, 2);
    check(seller.record("o3").stage.empty(), "is not taken in");
    buyer.enabled = false; buyer.restart();
    check(!offer("o4").empty() && buyer.record("o4").stage.empty(), "none is opened");
    seller.enabled = true; seller.restart();
    rounds(world, 2);
    check(seller.record("o3").stage == "offered", "switched on again, it is there");

    const std::string path = "escrow-adversarial-stored.sqlite3";
    std::remove(path.c_str());
    check(!has_stored_escrows(path, "buyer"), "no file");
    check(!std::filesystem::exists(path), "and none is made");
    check(has_stored_escrows(buyer.file, "buyer") && !has_stored_escrows(buyer.file, "somebody"), "only for the user who has some");
    std::ofstream(path) << std::string(5000, 'x');
    check(has_stored_escrows(path, "buyer"), "a damaged file is not taken for an empty one");
    std::remove(path.c_str());
}

static void retry_after_payout_checkpoint_write_fails() {
    context = "payout checkpoint write fails";
    World world;
    const auto order = funded(world, EscrowMode::TwoOfTwo);
    auto& seller = world.seller();
    auto& wallet = *world.disk.at("seller-" + escrow_negotiation_hash(seller.record(order.id).terms).substr(0, 8));
    world.chain.online = false;
    check(world.buyer().escrow->approve_release(order.id).empty(), "release requested");
    // Exchange the proposal with a working wallet. Go offline just as the signed
    // transaction is about to be submitted, leaving a clean retry on disk.
    world.chain.online = true;
    wallet.before_submit = [&] { world.chain.online = false; };
    rounds(world, 3);
    wallet.before_submit = {};
    world.chain.online = true;
    const auto calls = wallet.submitted.size();
    check(calls > 0 && wallet.signatures == 1 && world.chain.relayed.empty(), "first call stopped before sending");
    check(sqlite3_exec(seller.database, "CREATE TEMP TRIGGER fail_checkpoint BEFORE UPDATE OF session ON escrow_session "
        "BEGIN SELECT RAISE(FAIL, 'checkpoint write failed'); END;", nullptr, nullptr, nullptr) == SQLITE_OK, "install write failure");
    seller.escrow->poll();
    check(wallet.submitted.size() == calls && world.chain.relayed.empty(), "no submit after a failed checkpoint");
    check(sqlite3_exec(seller.database, "DROP TRIGGER fail_checkpoint;", nullptr, nullptr, nullptr) == SQLITE_OK, "restore writes");
    world.chain.min_fee = world.chain.fee * 2;
    rounds(world, 3);
    const auto status = seller.escrow->list().at(0).status;
    check(contains(status.state, "rejected") && !contains(status.notice, "retrying: submit"), "card shows a clear rejection");
    check(std::find(status.actions.begin(), status.actions.end(), "cancel") != status.actions.end(), "cancel returns without restarting");
    world.chain.online = false;
    check(seller.escrow->cancel_attempt(order.id) == "wallet_not_available", "offline cancel reports a connection problem");
    seller.escrow->poll();
    const auto offline = seller.escrow->list().at(0).status;
    check(std::find(offline.actions.begin(), offline.actions.end(), "cancel") != offline.actions.end(), "the recorded rejection still offers cancel in this fixture");
    const auto opened = world.opened;
    world.refresh_unavailable = true;
    check(!seller.escrow->poll(), "daemon refresh reports a transient failure");
    const auto actions = seller.escrow->list().at(0).status.actions;
    check(actions == offline.actions, "a settings refresh error leaves this card's actions as they were");
    world.refresh_unavailable = false;
    seller.escrow->poll();
    check(world.opened == opened, "daemon recovery reuses the open wallet");
    seller.restart();
    seller.escrow->poll();
    const auto restarted = seller.escrow->list().at(0).status;
    check(std::find(restarted.actions.begin(), restarted.actions.end(), "cancel") != restarted.actions.end(),
        "cancel returns after restarting offline without another submit");
}

// The program is closed right after a click
static void click_and_quit() {
    context = "click and quit";
    World world;
    Party& buyer = world.buyer();
    world.dht.orders["o1"] = world.dht.orders["o2"] = { { "buyer", "seller", AMOUNT } };
    {
        EscrowWorker worker([&] {
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
            return std::shared_ptr<EscrowController>(buyer.escrow.get(), [](EscrowController *) {});
        }, [] {});
        for(const std::string id : { "o1", "o2" }) {
            check(worker.submit(id, [&buyer, id](EscrowController& c) { return c.offer(id, AMOUNT, EscrowMode::TwoOfTwo, "seller", buyer.trusted, 1); }), "taken");
        }
    }
    check(buyer.record("o1").stage == "offered" && buyer.record("o2").stage == "offered", "both are done");
    check(world.dht.values.empty(), "nothing was sent while the program waits to end");
    buyer.restart();
    rounds(world, 1);
    check(world.seller().record("o1").stage == "offered" && world.seller().record("o2").stage == "offered", "the next start sends them");
}

static void private_file() {
    context = "database file";
#ifndef _WIN32
    const std::string path = "escrow-adversarial-private.sqlite3";
    const auto mode = [](const std::string& file) { return static_cast<unsigned>(std::filesystem::status(file).permissions()); };
    for(const bool existing : { false, true }) {
        std::remove(path.c_str());
        if(existing) { // made by an older version
            std::ofstream(path).put('\n');
            std::ofstream(path, std::ios::trunc);
            std::filesystem::permissions(path, std::filesystem::perms(0644));
        }
        sqlite3 * database = open_escrow_database(path);
        check(mode(path) == 0600, "only the owner can read it");
        sqlite3_exec(database, "CREATE TABLE t(x); BEGIN; INSERT INTO t VALUES(1);", nullptr, nullptr, nullptr);
        check(mode(path + "-journal") == 0600, "nor its journal");
        sqlite3_exec(database, "COMMIT;", nullptr, nullptr, nullptr);
        sqlite3_close(database);
        check(mode(path) == 0600, "later neither");
    }
    std::remove(path.c_str());
    bool thrown = false;
    try { open_escrow_database("no such directory/x"); } catch(const std::exception&) { thrown = true; }
    check(thrown, "an error is reported");
#endif
}

// A message of a later version waits, unanswered, until this side is updated
static void newer_version() {
    for(const std::string type : { "accept", "release.open", "ack", "something.new" }) {
        context = "newer version, " + type;
        World world;
        funded(world, EscrowMode::TwoOfTwo);
        Party& buyer = world.buyer(), & seller = world.seller();
        rounds(world, 3);
        const int seen = number(seller, "SELECT COUNT(*) FROM escrow_seen;"), sent = number(seller, "SELECT seq FROM sqlite_sequence WHERE name = 'escrow_outbox';");
        EscrowMessage message;
        message.version = 2; message.order_id = "order-1"; message.type = type; message.payload = "{}";
        deliver(world.dht, *buyer.identity, *seller.identity, message);
        for(int i = 0; i < 3; ++i) seller.escrow->poll();
        check(number(seller, "SELECT COUNT(*) FROM escrow_seen;") == seen, "not marked as read");
        check(number(seller, "SELECT COUNT(*) FROM escrow_chunk;") > 0, "kept");
        check(number(seller, "SELECT seq FROM sqlite_sequence WHERE name = 'escrow_outbox';") == sent, "not acknowledged");
        check(contains(seller.record("order-1").error, "newer version"), "the user is told");
        check(seller.escrow->list().at(0).status.phase == "funded", "a version warning keeps the live session visible");
        world.refresh_unavailable = true;
        check(!seller.escrow->poll() && !contains(seller.escrow->list().at(0).status.state, "You can ship"),
            "a version warning does not conceal a failed wallet refresh");
        world.refresh_unavailable = false;
        seller.escrow->poll();
        check(seller.escrow->list().at(0).status.phase == "funded", "the wallet caught up");
        // and does not disturb the rest
        check(buyer.escrow->approve_release("order-1").empty(), "release");
        rounds(world, 12);
        check(buyer.record("order-1").finished && seller.record("order-1").finished, "the escrow goes on");
    }
}

// Buyer and seller may have settled in another way after a refusal, it must not come back to life
static void join_after_decline() {
    context = "join after decline";
    World world;
    world.dht.orders["order-1"] = { { "buyer", "seller", AMOUNT } };
    Party& buyer = world.buyer(), & seller = world.seller(), & arbiter = world.arbiter();
    check(buyer.escrow->offer("order-1", AMOUNT, EscrowMode::TwoOfThree, "seller", buyer.trusted, 1).empty(), "offered");
    rounds(world, 2);
    check(seller.escrow->accept("order-1").empty(), "accepted");
    rounds(world, 2);
    check(arbiter.escrow->decline("order-1").empty(), "the arbiter declines");
    rounds(world, 2);
    check(buyer.record("order-1").stage == "declined" && seller.record("order-1").stage == "declined", "both know");
    for(Party * party : { &buyer, &seller }) {
        EscrowMessage join;
        join.order_id = "order-1"; join.type = "join"; join.terms_hash = escrow_negotiation_hash(party->record("order-1").terms);
        deliver(world.dht, *arbiter.identity, *party->identity, join);
        party->escrow->poll();
        check(party->record("order-1").stage == "declined", party->identity->id() + " stays declined");
    }
}

// Keys without a value in the mailbox, each of them costs a timeout
static void dead_keys() {
    context = "dead keys";
    World world;
    world.dht.timeout = 5;
    for(int i = 0; i < 200; ++i) world.dht.mail[escrow_mailbox("seller")].push_back("dead " + std::to_string(i));
    world.dht.orders["order-1"] = { { "buyer", "seller", AMOUNT } };
    check(world.buyer().escrow->offer("order-1", AMOUNT, EscrowMode::TwoOfTwo, "seller", world.buyer().trusted, 1).empty(), "offered");
    int polls = 0;
    while(!world.seller().escrow->find("order-1@buyer") && polls < 200) { world.seller().escrow->poll(); ++polls; }
    std::cout << "an offer behind 200 dead keys arrives with poll " << polls << "\n";
    check(polls <= 2, "the offer does not wait for all of them");
}

// The arbiter cannot be reached, so every put of the buyer takes longer than the time for a whole round
// (35 seconds, seen over Tor) and seems to fail. What the seller sends still has to be read
static void one_unreachable() {
    context = "one unreachable";
    World world;
    Party& buyer = world.buyer();
    world.dht.orders["order-1"] = { { "buyer", "seller", AMOUNT } };
    buyer.transport.late = 35;
    check(buyer.escrow->offer("order-1", AMOUNT, EscrowMode::TwoOfThree, "seller", buyer.trusted, 1).empty(), "offered");
    for(int i = 0; i < 3; ++i) { buyer.escrow->poll(); world.seller().escrow->poll(); }
    check(world.seller().escrow->accept("order-1").empty(), "accepted");
    for(int i = 0; i < 3; ++i) buyer.escrow->poll();
    check(buyer.record("order-1").stage == "waiting", "the buyer knows that the seller accepted: " + buyer.record("order-1").stage);
}

// The buyer signs an order for the full price, then another one with the same id and offers escrow for that
static void two_totals() {
    context = "two totals";
    World world;
    EscrowController& seller = *world.seller().escrow;
    world.dht.orders["order-1"] = { { "buyer", "seller", 10 * AMOUNT }, { "buyer", "seller", AMOUNT } };
    check(world.buyer().escrow->offer("order-1", AMOUNT, EscrowMode::TwoOfTwo, "seller", world.buyer().trusted, 1).empty(), "offered");
    rounds(world, 1);
    check(!seller.accept("order-1").empty() && world.seller().record("order-1").stage == "offered", "the seller cannot accept the cheap one");
    check(seller.decline("order-1").empty(), "but decline it");
}

// The seller tells the arbiter that it was already paid by a ruling. As long as there is no money in
// escrow that looks true, and an escrow that is over is never opened again.
static void early_done() {
    for(const bool deposited : { false, true }) {
        context = std::string("early done, ") + (deposited ? "after" : "before") + " the deposit";
        World world;
        Order order = world.order("order-1", EscrowMode::TwoOfThree, Goal::RuleForBuyer);
        const auto deposit = order.deposit;
        if(!deposited) order.deposit = [](const std::string&, uint64_t) {};
        else order.goal = Goal::Release;
        world.dht.orders[order.id] = { { "buyer", "seller", AMOUNT } };
        check(world.buyer().escrow->offer(order.id, AMOUNT, order.mode, "seller", world.buyer().trusted, 1).empty(), "offered");
        rounds(world, 2);
        check(world.seller().escrow->accept(order.id).empty(), "accepted");
        rounds(world, 2);
        check(world.arbiter().escrow->accept(order.id).empty(), "the arbiter joined");
        rounds(world);
        order.address = world.buyer().record(order.id).status.address;
        check(!order.address.empty(), "all agree on the address");
        if(deposited) { deposit(order.address, AMOUNT); rounds(world, 3); }
        EscrowMessage lie;
        lie.order_id = order.id; lie.type = "ruling.done"; lie.round = 1;
        lie.terms_hash = escrow_terms_hash(world.arbiter().record(order.id).terms, EscrowPolicy{}.arbiter_fee_always);
        lie.payload = json{ {"txids", json::array({ std::string(64, 'a') })} }.dump();
        deliver(world.dht, *world.seller().identity, *world.arbiter().identity, lie);
        rounds(world, 2);
        check(!world.arbiter().record(order.id).finished, "the arbiter goes on: " + world.arbiter().record(order.id).status.state);
        if(!deposited) { deposit(order.address, AMOUNT); rounds(world, 3); }
        check(world.buyer().escrow->open_dispute(order.id).empty(), "a dispute can be opened");
        rounds(world, 3);
        const std::string error = world.arbiter().escrow->rule_dispute(order.id, EscrowRole::Buyer);
        check(error.empty(), "the arbiter can still rule: " + error);
        rounds(world, 12);
        check(world.buyer().record(order.id).finished && world.chain.paid["payout-buyer"] > 0, "the buyer gets the money back");
    }
}

// Everybody has closed the order and its wallet. Then the network loses the payout and refuses it from then on.
static void lost_payout() {
    slow_blocks = true;
    for(const Case& test : cases) for(const bool dispute : { false, true }) {
        const bool ruling = test.goal >= Goal::RuleForBuyer, to_buyer = test.goal == Goal::Refund || test.goal == Goal::RuleForBuyer;
        if(dispute && (ruling || test.mode == EscrowMode::TwoOfTwo)) continue;
        context = std::string("lost payout, ") + test.name + (dispute ? ", then a dispute" : "");
        World world;
        Order order = funded(world, test.mode);
        const uint64_t deposit = world.chain.balance(order.address);
        Party& winner = to_buyer ? world.buyer() : world.seller(), & opener = ruling ? world.arbiter() : to_buyer ? world.seller() : world.buyer();
        const EscrowRole favoured = to_buyer ? EscrowRole::Buyer : EscrowRole::Seller;
        const auto sign = [&](bool by_ruling) {
            return by_ruling ? world.arbiter().escrow->rule_dispute(order.id, favoured)
                : to_buyer ? world.seller().escrow->request_refund(order.id) : world.buyer().escrow->approve_release(order.id);
        };
        const auto shown = [&](Party& p) { return p.record(order.id); };
        const auto offers = [&](Party& p, const char * action) {
            const auto list = p.escrow->list().at(0).status.actions;
            return std::find(list.begin(), list.end(), action) != list.end();
        };
        if(ruling) { check(world.buyer().escrow->open_dispute(order.id).empty(), "dispute"); rounds(world, 3); }
        check(sign(ruling).empty(), "signed");
        rounds(world, 8);
        check(shown(opener).finished, "the opener is done");
        // Being told so is not enough
        EscrowMessage lie;
        lie.order_id = order.id; lie.round = 1; lie.payload = json{ {"round", 1}, {"txids", json::array()} }.dump();
        lie.type = std::string(ruling ? "ruling" : to_buyer ? "refund" : "release") + ".revised";
        lie.terms_hash = escrow_terms_hash(shown(opener).terms, EscrowPolicy{}.arbiter_fee_always);
        if(dispute) { // here it was true: the message is the one the winner is going to send
            check(!sign(false).empty(), "a closed order cannot be paid twice");
        } else {
            deliver(world.dht, *winner.identity, *opener.identity, lie);
            rounds(world, 2);
            check(contains(shown(opener).status.state, "Settled") && !sign(ruling).empty(), "still settled: " + shown(opener).status.state);
            lie.round = 2; lie.payload = json{ {"round", 1}, {"txids", json::array({ "txid-n" })} }.dump();
            deliver(world.dht, *winner.identity, *opener.identity, lie);
            rounds(world, 2);
            check(shown(opener).finished, "and closed again");
            continue;
        }
        world.chain.coins[order.address] = { { deposit, false } };
        world.chain.paid.clear(); world.chain.relayed.clear();
        world.chain.fee *= 3; world.chain.min_fee = world.chain.fee - 1;
        rounds(world, 3);
        for(auto& party : world.parties) { party->restart(); }
        rounds(world, 1);
        check(shown(winner).status.phase == "broadcasting" && offers(winner, "cancel"), "the winner sees that it is not paid: " + shown(winner).status.state);
        check(winner.escrow->cancel_attempt(order.id).empty(), "asks for a new payout");
        check(winner.escrow->open_dispute(order.id).empty(), "and for the arbiter");
        rounds(world, 8);
        check(!shown(world.arbiter()).finished && offers(world.arbiter(), to_buyer ? "rule_buyer" : "rule_seller"), "the arbiter can rule: " + shown(world.arbiter()).status.state);
        check(sign(true).empty(), "ruled");
        rounds(world, 12);
        check(world.chain.paid[to_buyer ? "payout-buyer" : "payout-seller"] == AMOUNT - FEE - world.chain.fee, "paid by the ruling");
        check(world.chain.relayed.size() == 1 && !world.chain.nonce_reused(), "once");
    }
    // Without a dispute, with the program closed at both sides in between
    for(const Case& test : cases) {
        const bool ruling = test.goal >= Goal::RuleForBuyer, to_buyer = test.goal == Goal::Refund || test.goal == Goal::RuleForBuyer;
        context = std::string("lost payout signed again, ") + test.name;
        World world;
        Order order = funded(world, test.mode);
        Party& winner = to_buyer ? world.buyer() : world.seller(), & opener = ruling ? world.arbiter() : to_buyer ? world.seller() : world.buyer();
        const auto sign = [&] {
            return ruling ? world.arbiter().escrow->rule_dispute(order.id, to_buyer ? EscrowRole::Buyer : EscrowRole::Seller)
                : to_buyer ? world.seller().escrow->request_refund(order.id) : world.buyer().escrow->approve_release(order.id);
        };
        if(ruling) { check(world.buyer().escrow->open_dispute(order.id).empty(), "dispute"); rounds(world, 3); }
        check(sign().empty(), "signed");
        rounds(world, 8);
        world.chain.coins[order.address] = { { AMOUNT, false } };
        world.chain.paid.clear(); world.chain.relayed.clear();
        world.chain.fee *= 3; world.chain.min_fee = world.chain.fee - 1;
        rounds(world, 3);
        winner.restart();
        rounds(world, 1);
        check(winner.escrow->cancel_attempt(order.id).empty(), "asks for a new payout");
        winner.restart(); opener.restart();
        rounds(world, 6);
        for(auto& party : world.parties) if(!party->record(order.id).stage.empty()) check(!party->record(order.id).finished, "open again");
        const std::string error = sign();
        check(error.empty(), "signed again: " + error);
        rounds(world, 3);
        winner.restart(); opener.restart();
        rounds(world, 8);
        slow_blocks = false;
        rounds(world, 3);
        for(auto& party : world.parties) if(!party->record(order.id).stage.empty()) check(party->record(order.id).finished, "over: " + party->record(order.id).status.state);
        world.check_money(test.goal, test.mode);
        slow_blocks = true;
    }
    slow_blocks = false;
}

// A click during a slow refresh must survive even when that refresh throws.
static void manual_refresh(bool during_poll) {
    using namespace std::chrono_literals;
    context = during_poll ? "refresh during a poll" : "refresh during backoff";
    World world;
    funded(world, EscrowMode::TwoOfTwo);
    std::promise<void> entered, unblock, recovered;
    auto gate = unblock.get_future();
    std::atomic<int> calls{0};
    world.on_refresh = [&] {
        if(++calls == 1) {
            entered.set_value();
            gate.wait();
            throw EscrowError("no_daemon");
        }
        if(calls == 2) recovered.set_value();
    };
    std::shared_ptr<EscrowController> seller(std::move(world.seller().escrow));
    EscrowWorker worker([&] { return seller; }, [] {}, {30s, 30s, 30s, 30s, 30s});
    check(entered.get_future().wait_for(3s) == std::future_status::ready, "poll started");
    if(!during_poll) {
        unblock.set_value();
        for(int i = 0; i < 200 && worker.snapshot().records.at(0).error.empty(); ++i) std::this_thread::sleep_for(10ms);
        const auto failed = worker.snapshot().records.at(0);
        check(failed.error == "no_daemon" && failed.status.hint.empty(), "failed refresh hides shipping");
    }
    for(int i = 0; i < 100; ++i) worker.refresh();
    check(worker.snapshot().pending.empty(), "refresh is not an order action");
    if(during_poll) {
        check(calls == 1, "no parallel poll");
        unblock.set_value();
    }
    check(recovered.get_future().wait_for(2s) == std::future_status::ready, "click bypasses 30s retry");
    for(int i = 0; i < 100; ++i) worker.refresh();
    std::this_thread::sleep_for(100ms);
    worker.stop();
    check(calls == 2, "one extra poll for a burst of clicks");
    const auto record = worker.snapshot().records.at(0);
    check(record.status.hint == "ship" && record.error.empty(), "only a fresh balance restores shipping");
}

int main() {
    std::cout << std::unitbuf;
    files = "escrow-adversarial-"; // flow_test may run at the same time
    retry_after_payout_checkpoint_write_fails();
    deposit_in_progress();
    manual_refresh(true);
    manual_refresh(false);
    context = "escrow wallet messages";
    for(const auto code : {"no_daemon", "daemon_not_synced", "wallet_not_available"})
        check(contains(escrow_text::explain(code), "escrow wallet"), std::string("name the escrow wallet for ") + code);
    second_accept();
    bad_terms();
    same_order_id();
    payout_addresses();
    broken_messages();
    flood();
    copied_offer();
    click_while_reading();
    long_absence();
    signature_kinds();
    switched_off();
    click_and_quit();
    private_file();
    newer_version();
    join_after_decline();
    dead_keys();
    one_unreachable();
    two_totals();
    early_done();
    lost_payout();
    std::cout << checks << " checks, " << failures << " failed\n";
    return failures ? 1 : 0;
}
