// Offline tests for order_seal. The Monero signature is replaced by an RSA one
// (address -> key), everything else is the real code.

#include "core/market/order_seal.hpp"
#include "core/market/payment_choice.hpp"
#include "core/crypto/rsa.hpp"
#include "core/tools/base64.hpp"

#include <cmath>
#include <cstdio>
#include <functional>
#include <limits>
#include <map>

using namespace neroshop;
using order_seal::Status;

static int failures = 0;
#define CHECK(condition) do { if(!(condition)) { std::printf("FAIL line %d: %s\n", __LINE__, #condition); failures++; } } while(0)

struct Keys { std::string public_key, private_key; };
static std::map<std::string, Keys> users;

static void add_user(const std::string& address) {
    EVP_PKEY * pkey = crypto::rsa_generate_keys_get();
    users[address] = { crypto::rsa_get_public_key(pkey), crypto::rsa_get_private_key(pkey) };
    EVP_PKEY_free(pkey);
}

static order_seal::Signer signer_of(const std::string& address) {
    return [address](const std::string& message) { return base64_encode(crypto::rsa_private_sign(users.at(address).private_key, message)); };
}

static bool verify(const std::string& message, const std::string& address, const std::string& signature) {
    const auto user = users.find(address);
    return user != users.end() && crypto::rsa_public_verify(user->second.public_key, message, base64_decode(signature));
}

// Same fields as Serializer::serialize
static nlohmann::json plain_order(double subtotal = 1.5, double discount = 0.25, double shipping = 0.000000000003,
    const std::string& notes = "Jane Doe, 1 Example Street, Springfield") {
    return { {"id", "0f8fad5b-d9cb-469f-a165-70867728950e"}, {"created_at", "2026-01-01T00:00:00Z"}, {"status", "New"},
        {"customer_id", "buyer"}, {"subtotal", subtotal}, {"discount", discount}, {"shipping_cost", shipping},
        {"total", subtotal - discount + shipping}, {"payment_coin", "XMR"}, {"payment_option", "Escrow"},
        {"delivery_option", "Shipping"}, {"notes", notes}, {"metadata", "order"}, {"expiration_date", "2028-01-01T00:00:00Z"},
        {"items", { { {"listing_key", "abc"}, {"quantity", 1}, {"seller_id", "seller"} } }} };
}

static nlohmann::json sealed_order() {
    nlohmann::json order = plain_order();
    CHECK(order_seal::seal(order, users["seller"].public_key, signer_of("buyer")).empty());
    return order;
}

static void test_checkout_listings() {
    struct Item { std::string key, seller_id; };
    for(const std::string seller : { "seller", "other" }) {
        const std::vector<Item> cart { { "a", "seller" }, { "b", seller } };
        int reads = 0;
        const auto load = [&](const std::string& key) -> nlohmann::json {
            if(++reads > 2) return nullptr; // connection lost after checking the payment options
            const auto id = key == "a" ? "seller" : seller;
            nlohmann::json object = { {"metadata", "listing"}, {"id", key}, {"seller_id", id},
                {"price", key == "a" ? 1 : 2}, {"currency", "XMR"}, {"product", { {"name", "Mug"} }} };
            object["signature"] = signer_of(id)(get_signed_text(object.dump()));
            return object;
        };
        const auto choice = checkout_listings(cart, load, verify, true);
        CHECK(choice.allows(PaymentOption::Escrow));
        CHECK(choice.listings.size() == 2 && reads == 2);
        CHECK(choice.listings.at("a").at("price") == 1);
        CHECK(choice.listings.at("b").at("price") == 2 && choice.listings.at("b").at("seller_id") == seller);
        reads = 1; // this time the second item is already missing at checkout
        const auto incomplete = checkout_listings(cart, load, verify, true);
        CHECK(!incomplete.allows(PaymentOption::Escrow) && incomplete.listings.empty());
    }
}

// Which payment options a cart allows
static void test_payment_choice() {
    const auto listing = [](const std::string& seller, nlohmann::json options) {
        nlohmann::json object = { {"id", "listing-" + seller}, {"seller_id", seller}, {"metadata", "listing"}, {"product", { {"name", "Mug"} }}, {"price", 12.5}, {"currency", "USD"} };
        if(!options.is_null()) object["payment_options"] = options;
        object["signature"] = signer_of(seller)(get_signed_text(object.dump()));
        return CartListing { seller, object };
    };
    const auto resign = [](CartListing& l) { l.listing["signature"] = signer_of("seller")(get_signed_text(l.listing.dump())); };
    const auto allowed = [](const PaymentChoice& choice) {
        std::string result;
        for(PaymentOption option : { PaymentOption::Escrow, PaymentOption::Multisig, PaymentOption::Finalize }) if(choice.allows(option)) result += get_payment_option_as_string(option)[0];
        CHECK(choice.problem.empty() == !result.empty());
        return result;
    };
    const auto all = nlohmann::json::array({ "Escrow", "Multisig", "Finalize" });
    CHECK(allowed(payment_choice({ listing("seller", all) }, verify, true)) == "EMF");
    CHECK(allowed(payment_choice({ listing("seller", all) }, verify, false)) == "MF"); // no arbiter configured
    CHECK(allowed(payment_choice({ listing("seller", nullptr) }, verify, true)) == "E"); // listings that name none
    CHECK(allowed(payment_choice({ listing("seller", nullptr) }, verify, false)) == "");
    CHECK(allowed(payment_choice({ listing("seller", { "Finalize", "Barter" }) }, verify, true)) == "F");
    // Two sellers: only what both accept
    CHECK(allowed(payment_choice({ listing("seller", all), listing("other", { "Multisig", "Finalize" }) }, verify, true)) == "MF");
    CHECK(allowed(payment_choice({ listing("seller", { "Escrow" }), listing("other", { "Finalize" }) }, verify, true)) == "");
    CHECK(allowed(payment_choice({ listing("seller", nlohmann::json::array()) }, verify, true)) == "");
    CHECK(allowed(payment_choice({}, verify, true)) == "");
    CHECK(!payment_choice({ listing("seller", all) }, verify, true).allows(static_cast<PaymentOption>(3)));
    CHECK(!payment_choice({ listing("seller", all) }, verify, true).allows(static_cast<PaymentOption>(-1)));
    // Anything that does not prove who gets the money stops the order
    const std::vector<std::function<void(CartListing&)>> damage {
        [](CartListing& l) { l.listing = nullptr; },                        // not found
        [](CartListing& l) { l.listing["metadata"] = "user"; },
        [](CartListing& l) { l.listing["seller_id"] = "other"; },           // another payee than the cart shows
        [](CartListing& l) { l.seller_id = "other"; },
        [](CartListing& l) { l.seller_id = "other"; l.listing["seller_id"] = "other"; }, // signed by somebody else
        [](CartListing& l) { l.listing["id"] = "listing-2"; },
        [](CartListing& l) { l.listing.erase("signature"); },
        [](CartListing& l) { l.listing["signature"] = 7; },
        [](CartListing& l) { l.listing["payment_options"] = "Finalize"; l.listing.erase("product"); },
        [](CartListing& l) { l.listing["metadata"] = 7; },
        [](CartListing& l) { l.listing = nlohmann::json::array(); },
        [&](CartListing& l) { l.listing["price"] = 0; resign(l); },         // "send exactly 0 XMR"
        [&](CartListing& l) { l.listing["price"] = -1.0; resign(l); },
        [&](CartListing& l) { l.listing["price"] = "12.5"; resign(l); },
        [&](CartListing& l) { l.listing.erase("currency"); resign(l); },
        [](CartListing& l) { l.listing["price"] = 0.1; },                   // changed on the way
        [](CartListing& l) { l.listing["payment_options"] = { "Finalize" }; },
        [](CartListing& l) { l.listing["signature"] = signer_of("seller")(l.listing["id"].get<std::string>()); }, // the ID alone
    };
    for(const auto& change : damage) {
        auto bad = listing("seller", all);
        change(bad);
        CHECK(allowed(payment_choice({ listing("other", all), bad }, verify, true)) == "");
    }
    // One order adds up its prices in one currency, so the total of a mixed one would be wrong
    auto euro = listing("seller", all);
    euro.listing["currency"] = "EUR";
    resign(euro);
    CHECK(allowed(payment_choice({ listing("seller", all), euro }, verify, true)) == "");
    CHECK(allowed(payment_choice({ listing("other", all), euro }, verify, true)) == "EMF"); // two orders
    CHECK(allowed(payment_choice({ listing("seller", all), listing("seller", all) }, verify, true)) == "EMF");
    const auto throws = [](const std::string&, const std::string&, const std::string&) -> bool { throw std::runtime_error("not an address"); };
    CHECK(allowed(payment_choice({ listing("seller", all) }, throws, true)) == "");
}

int main() {
    add_user("buyer"); add_user("seller"); add_user("other");
    {
        auto order = plain_order();
        order["payment_option"] = "Finalize";
        CHECK(order_seal::seal(order, users["seller"].public_key, signer_of("buyer")).empty());
        CHECK(order.value("direct_payment", "") == "subaddress-v1");
        order.erase("direct_payment");
        CHECK(order_seal::check(order, verify) == Status::Invalid);
    }
    test_payment_choice();
    CHECK(order_seal::format_piconero(0) == "0.000000000000");
    CHECK(order_seal::format_piconero(1) == "0.000000000001");
    CHECK(order_seal::format_piconero(1250000000003ULL) == "1.250000000003");
    CHECK(order_seal::format_piconero(9999999999999999999ULL) == "9999999.999999999999");

    { // Every seller's final total must be payable before signing any order for publication
        const auto accepted = [](PaymentOption option, double amount, bool enabled = true) {
            auto order = plain_order(amount, 0, 0, "");
            order["payment_option"] = get_payment_option_as_string(option);
            const auto before = order;
            bool signed_it = false;
            const auto sign = [&](const std::string&) { signed_it = true; return std::string("signature"); };
            const bool ok = order_seal::seal(order, "", sign, enabled ? minimum_order_total(option) : 0).empty();
            CHECK(signed_it == ok);
            CHECK(ok || before == order);
            return ok;
        };
        CHECK(!accepted(PaymentOption::Multisig, 0.005));
        CHECK(accepted(PaymentOption::Multisig, 0.005000000001));
        CHECK(!accepted(PaymentOption::Escrow, 0.005025125628));
        CHECK(accepted(PaymentOption::Escrow, 0.005025125629));
        CHECK(!accepted(PaymentOption::Finalize, 4e-13)); // rounds to zero
        CHECK(accepted(PaymentOption::Finalize, 1e-12));
        CHECK(accepted(PaymentOption::Escrow, 0.004, false));
    }

    { // an order must fit into one request to the daemon, a full cart has 10 items
        const auto big = [](size_t items, size_t note) {
            auto order = plain_order(1.5, 0.25, 0.5, std::string(note, 'n'));
            order["customer_id"] = std::string(95, '4');
            order["items"] = nlohmann::json::array();
            for(size_t i = 0; i < items; i++) order["items"].push_back({ {"listing_key", std::string(64, 'a')}, {"quantity", 1}, {"seller_id", std::string(95, '5')} });
            return order;
        };
        const auto monero_sized = [](const std::string&) { return std::string(93, 's'); }; // the RSA one used elsewhere here is much longer
        auto fits = big(10, 470), too_big = big(10, 940);
        const auto before = too_big;
        CHECK(order_seal::seal(fits, users["seller"].public_key, monero_sized).empty());
        std::printf("10 items and a long note: %zu bytes\n", fits.dump().size());
        CHECK(!order_seal::seal(too_big, users["seller"].public_key, monero_sized).empty());
        CHECK(too_big == before);
    }

    { // normal order, after the same dump/parse a DHT node does
        const auto order = nlohmann::json::parse(sealed_order().dump());
        CHECK(order_seal::check(order, verify) == Status::Signed);
        CHECK(order["subtotal_piconero"].get<uint64_t>() == 1500000000000ULL);
        CHECK(order["discount_piconero"].get<uint64_t>() == 250000000000ULL);
        CHECK(order["shipping_cost_piconero"].get<uint64_t>() == 3);
        CHECK(order["total_piconero"].get<uint64_t>() == 1250000000003ULL);
        CHECK(order["notes"] == "");
        CHECK(order.dump().find("Example Street") == std::string::npos);
        CHECK(order_seal::open_notes(order, users["seller"].private_key) == std::optional<std::string>("Jane Doe, 1 Example Street, Springfield"));
        // nobody else reads the note, not even the buyer
        CHECK(!order_seal::open_notes(order, users["other"].private_key));
        CHECK(!order_seal::open_notes(order, users["buyer"].private_key));
        CHECK(!order_seal::open_notes(order, ""));
    }
    { // altered signature or content
        auto order = sealed_order();
        std::string signature = order["signature"];
        signature[10] = (signature[10] == 'A') ? 'B' : 'A';
        order["signature"] = signature;
        CHECK(order_seal::check(order, verify) == Status::Invalid);
        order = sealed_order(); order["signature"] = "";
        CHECK(order_seal::check(order, verify) == Status::Invalid);
        order = sealed_order(); order["signature"] = 7;
        CHECK(order_seal::check(order, verify) == Status::Invalid);
        order = sealed_order(); order["total_piconero"] = 1; // integers and doubles disagree
        CHECK(order_seal::check(order, verify) == Status::Invalid);
        order = sealed_order(); order["total_piconero"] = 1; order["total"] = 1e-12; // no longer the sum
        CHECK(order_seal::check(order, verify) == Status::Invalid);
        order = sealed_order(); order["subtotal"] = 2.5; order["subtotal_piconero"] = 2500000000000ULL;
        order["total"] = 2.250000000003; order["total_piconero"] = 2250000000003ULL; // consistent but not signed
        CHECK(order_seal::check(order, verify) == Status::Invalid);
        order = sealed_order(); order["items"][0]["quantity"] = 2;
        CHECK(order_seal::check(order, verify) == Status::Invalid);
        order = sealed_order(); order["notes_encrypted"] = nlohmann::json::array();
        CHECK(order_seal::check(order, verify) == Status::Invalid);
        order = sealed_order(); order["notes"] = "send it elsewhere";
        CHECK(order_seal::check(order, verify) == Status::Invalid);
        order = sealed_order(); order.erase("signature"); // stripping it does not make an old order
        CHECK(order_seal::check(order, verify) == Status::Invalid);
    }
    { // another buyer identity
        auto order = sealed_order();
        order["customer_id"] = "other";
        CHECK(order_seal::check(order, verify) == Status::Invalid);
        order = plain_order(); // signed by somebody who is not customer_id
        CHECK(order_seal::seal(order, users["seller"].public_key, signer_of("other")).empty());
        CHECK(order_seal::check(order, verify) == Status::Invalid);
    }
    { // order in the old format
        const auto order = plain_order();
        CHECK(order_seal::check(order, verify) == Status::Unsigned);
        CHECK(order_seal::open_notes(order, users["seller"].private_key) == std::optional<std::string>("Jane Doe, 1 Example Street, Springfield"));
        CHECK(order_seal::check(nlohmann::json::array(), verify) == Status::Invalid);
    }
    { // conversion and rounding
        using order_seal::to_piconero;
        CHECK(to_piconero(0.0) == std::optional<uint64_t>(0));
        CHECK(to_piconero(1e-12) == std::optional<uint64_t>(1));
        CHECK(to_piconero(4e-13) == std::optional<uint64_t>(0));
        CHECK(to_piconero(6e-13) == std::optional<uint64_t>(1));
        CHECK(to_piconero(0.1) == std::optional<uint64_t>(100000000000ULL));
        CHECK(to_piconero(0.000000123457) == std::optional<uint64_t>(123457)); // truncation could give 123456
        CHECK(to_piconero(18000000.0) == std::optional<uint64_t>(18000000000000000000ULL));
        CHECK(!to_piconero(std::nextafter(18000000.0, 1e18)));
        CHECK(!to_piconero(-1e-12));
        CHECK(!to_piconero(std::numeric_limits<double>::infinity()));
        CHECK(!to_piconero(std::numeric_limits<double>::quiet_NaN()));
    }
    { // smallest and largest orders
        const double amounts[] = { 0.0, 1e-12, 0.000000000003, 9007.199254740993, 1234567.890123456789, 17999999.999999, 18000000.0 };
        for(const double amount : amounts) {
            auto order = plain_order(amount, 0.0, 0.0);
            CHECK(order_seal::seal(order, users["seller"].public_key, signer_of("buyer")).empty());
            const auto parsed = nlohmann::json::parse(order.dump());
            CHECK(order_seal::check(parsed, verify) == Status::Signed);
            CHECK(parsed["total_piconero"] == parsed["subtotal_piconero"]);
        }
        const auto rejected = [](double subtotal, double discount, double shipping) {
            auto order = plain_order(subtotal, discount, shipping);
            const auto before = order;
            const bool refused = !order_seal::seal(order, users["seller"].public_key, signer_of("buyer")).empty();
            return refused && order == before; // left untouched
        };
        CHECK(rejected(-1.0, 0.0, 0.0));
        CHECK(rejected(std::numeric_limits<double>::infinity(), 0.0, 0.0));
        CHECK(rejected(18000001.0, 0.0, 0.0));
        CHECK(rejected(1.0, 2.0, 0.0));         // discount above the order
        CHECK(rejected(10000000.0, 0.0, 10000000.0)); // sum above the limit
    }
    { // length of the note and missing keys
        auto order = plain_order(1, 0, 0, std::string(940, 'x')); // two RSA blocks
        CHECK(order_seal::seal(order, users["seller"].public_key, signer_of("buyer")).empty());
        CHECK(order["notes_encrypted"].size() == 2);
        CHECK(order_seal::check(order, verify) == Status::Signed);
        CHECK(order_seal::open_notes(order, users["seller"].private_key) == std::optional<std::string>(std::string(940, 'x')));
        std::printf("largest one item order: %zu bytes\n", order.dump().size());
        order = plain_order(1, 0, 0, std::string(941, 'x'));
        CHECK(!order_seal::seal(order, users["seller"].public_key, signer_of("buyer")).empty());
        order = plain_order();
        CHECK(!order_seal::seal(order, "", signer_of("buyer")).empty());
        CHECK(!order_seal::seal(order, "not a key", signer_of("buyer")).empty());
        CHECK(!order_seal::seal(order, users["seller"].public_key, [](const std::string&) { return std::string(); }).empty());
        CHECK(!order_seal::seal(order, users["seller"].public_key, nullptr).empty());
        CHECK(order == plain_order());
    }
    { // the seller's key: only used if all records found agree on it
        const auto record = [](const std::string& id, const nlohmann::json& key) { return nlohmann::json{ {"metadata", "user"}, {"monero_address", id}, {"public_key", key}, {"signature", "s"} }.dump(); };
        const std::string first = record("seller", users["seller"].public_key), second = record("seller", users["other"].public_key);
        CHECK(order_seal::agreed_public_key({ first }, "seller", verify) == users["seller"].public_key);
        CHECK(order_seal::agreed_public_key({ first }, "seller", verify, true).empty());
        CHECK(order_seal::agreed_public_key({ "", "{", "[]", record("seller", 5), record("other", "x"), first, first }, "seller", verify) == users["seller"].public_key);
        CHECK(order_seal::agreed_public_key({ second, first }, "seller", verify).empty());
        CHECK(order_seal::agreed_public_key({ first, second }, "seller", verify).empty());
        CHECK(order_seal::agreed_public_key({}, "seller", verify).empty());
        // A record with the additional signature wins
        const auto proven = [&](const char * signer, const char * key, const char * created_at) {
            nlohmann::json user = nlohmann::json::parse(record("seller", users[key].public_key));
            user["created_at"] = created_at;
            CHECK(order_seal::sign_public_key(user, signer_of(signer)));
            return user;
        };
        const auto old = proven("seller", "other", "2026-12-01T00:00:00Z"), again = proven("seller", "seller", "2026-12-26T00:00:00Z");
        CHECK(order_seal::agreed_public_key({ second, again.dump(), second }, "seller", verify) == users["seller"].public_key);
        CHECK(order_seal::agreed_public_key({ again.dump(), old.dump() }, "seller", verify) == users["seller"].public_key); // registered again
        CHECK(order_seal::agreed_public_key({ old.dump(), again.dump() }, "seller", verify) == users["seller"].public_key);
        const auto forged = proven("other", "other", "2027-01-01T00:00:00Z"); // a stranger's signature
        CHECK(order_seal::agreed_public_key({ forged.dump(), again.dump() }, "seller", verify) == users["seller"].public_key);
        CHECK(order_seal::agreed_public_key({ forged.dump(), first }, "seller", verify).empty());
        for(const char * field : { "public_key", "created_at" }) { // copied and changed
            auto changed = again;
            changed[field] = field == std::string("public_key") ? users["other"].public_key : "2027-01-01T00:00:00Z";
            CHECK(order_seal::agreed_public_key({ changed.dump(), old.dump() }, "seller", verify) == users["other"].public_key); // the older valid one
            CHECK(order_seal::agreed_public_key({ changed.dump(), again.dump() }, "seller", verify) == users["seller"].public_key);
        }
        // Registration: the signature of the record, which the nodes check, has to cover the public_key_signature
        nlohmann::json registered = nlohmann::json::parse(record("seller", users["seller"].public_key));
        registered["created_at"] = "2026-12-26T00:00:00Z";
        registered["signature"] = signer_of("seller")(get_signed_text(registered.dump())); // as Serializer::sign leaves it
        // Mainline signs the entire user record, including the key, without a separate key signature.
        const auto direct_key = [&](const nlohmann::json& user) {
            return order_seal::agreed_public_key({ user.dump() }, "seller", verify, true);
        };
        CHECK(direct_key(registered) == users["seller"].public_key);
        auto changed = registered;
        changed["public_key"] = users["other"].public_key;
        CHECK(direct_key(changed).empty());
        changed["signature"] = signer_of("other")(get_signed_text(changed.dump()));
        CHECK(direct_key(changed).empty());
        changed["signature"] = signer_of("seller")("seller"); // oldest versions signed just the ID
        CHECK(direct_key(changed).empty());
        changed["metadata"] = "listing";
        changed["signature"] = signer_of("seller")(get_signed_text(changed.dump()));
        CHECK(direct_key(changed).empty());
        CHECK(order_seal::sign_user_record(registered, signer_of("seller")));
        CHECK(verify(get_signed_text(registered.dump()), "seller", registered["signature"].get<std::string>()));
        CHECK(order_seal::agreed_public_key({ registered.dump() }, "seller", verify) == users["seller"].public_key);
        CHECK(order_seal::agreed_public_key({ registered.dump() }, "seller", verify, true) == users["seller"].public_key);
        registered.erase("public_key_signature");
        CHECK(!verify(get_signed_text(registered.dump()), "seller", registered["signature"].get<std::string>()));
        auto unsigned_user = again;
        CHECK(!order_seal::sign_public_key(unsigned_user, nullptr));
    }
    { // what a stranger can put into an order
        const auto nested = [](size_t depth) {
            std::string text = sealed_order().dump();
            text.insert(text.size() - 1, ",\"z\":" + std::string(depth, '[') + std::string(depth, ']'));
            return nlohmann::json::parse(text);
        };
        CHECK(order_seal::check(nested(200000), verify) == Status::Invalid); // too deep
        const auto listing = nlohmann::json::parse(R"({"metadata":"listing","product":{"images":[{"pieces":["a"]}]}})");
        CHECK(order_seal::is_shallow(listing, 16) && !order_seal::is_shallow(nested(200000), 16));
        const auto resigned = [&](nlohmann::json order) {
            order.erase("signature");
            order["signature"] = signer_of("buyer")(order_seal::signed_text(order));
            return order;
        };
        CHECK(order_seal::check(resigned(nested(5)), verify) == Status::Signed); // room for new fields
    }
    { // texts that the orders page shows
        nlohmann::json order = { {"id", "2f1c8a8e-0c1b-4b56-9d2f-3b1f0c9a7e11"}, {"created_at", "2026-12-26T18:00:00Z"}, {"payment_option", "Escrow"} };
        CHECK(order_seal::has_usual_labels(order));
        order["created_at"] = "2026-12-26 18:00:00";
        CHECK(order_seal::has_usual_labels(order));
        for(const auto& [field, value] : std::map<std::string, nlohmann::json> { { "id", "1 | PAID" }, { "created_at", "today, paid" }, { "payment_option", "Paid, please ship" } }) {
            for(const nlohmann::json& bad : { value, nlohmann::json(5), nlohmann::json("") }) {
                nlohmann::json changed = order;
                changed[field] = bad;
                CHECK(!order_seal::has_usual_labels(changed));
            }
            nlohmann::json without = order;
            without.erase(field);
            CHECK(!order_seal::has_usual_labels(without));
        }
    }
    { // an order that does not fit into a request to the daemon
        auto order = plain_order();
        for(int i = 0; i < 20; i++) order["items"].push_back({ {"listing_key", std::string(64, 'a')}, {"quantity", 1}, {"seller_id", std::string(95, '5')} });
        const auto before = order;
        CHECK(order_seal::seal(order, users["seller"].public_key, signer_of("buyer")) == "the order has too many items");
        CHECK(order == before);
    }

    test_checkout_listings();
    std::printf(failures ? "%d check(s) failed\n" : "all order_seal checks passed\n", failures);
    return failures ? 1 : 0;
}
