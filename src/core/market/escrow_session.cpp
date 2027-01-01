// EscrowSession: the state machine of one escrow order. In this file: parsing of the message
// payloads, terms and fees, storage and crash recovery, setup, payouts, incoming messages,
// user decisions, status(). advance() is the loop that moves the order forward.

#include "escrow_session.hpp"

#include "../crypto/sha256.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <ctime>
#include <initializer_list>
#include <tuple>
#include <utility>

namespace neroshop {

using json = nlohmann::json;

namespace {

constexpr int state_version = 1;
constexpr int max_kex_round = 4;                      // 2-of-3 needs 0..2
constexpr size_t max_payload = 1024 * 1024;
constexpr size_t max_alerts = 32;
constexpr uint32_t max_reopens = 3;
constexpr size_t max_reason = 2000;
constexpr uint64_t min_surplus = 1000000000;          // 0.001 XMR, smaller overpayments stay behind (dust)
constexpr EscrowPath all_paths[] = { EscrowPath::Ruling, EscrowPath::Refund, EscrowPath::Release };

const char * role_name(EscrowRole role) {
    switch(role) {
        case EscrowRole::Buyer: return "buyer";
        case EscrowRole::Seller: return "seller";
        default: return "arbiter";
    }
}

const char * path_name(EscrowPath path) {
    switch(path) {
        case EscrowPath::Release: return "release";
        case EscrowPath::Refund: return "refund";
        default: return "ruling";
    }
}

std::string type_of(EscrowPath path, const char * part) { return std::string(path_name(path)) + "." + part; }

EscrowRole opener_of(EscrowPath path) {
    switch(path) {
        case EscrowPath::Release: return EscrowRole::Buyer;
        case EscrowPath::Refund: return EscrowRole::Seller;
        default: return EscrowRole::Arbiter;
    }
}

bool printable(const std::string& text) {
    return !text.empty() && std::all_of(text.begin(), text.end(), [](unsigned char c) { return c > 0x20 && c < 0x7f; });
}

bool is_setup(const std::string& type) { return type.compare(0, 6, "setup.") == 0; }

std::string slot_key(const std::string& type, uint32_t round) {
    return is_setup(type) ? type + "#" + std::to_string(round) : type;
}

// Parses an object that has exactly the given keys
json parse_object(const std::string& text, std::initializer_list<const char *> keys) {
    json object = json::parse(text, nullptr, false);
    if(!object.is_object() || object.size() != keys.size()) throw EscrowError("bad_message");
    for(const char * key : keys) if(!object.contains(key)) throw EscrowError("bad_message");
    return object;
}

std::string text_field(const json& object, const char * key) {
    const json& value = object.at(key);
    if(!value.is_string() || !printable(value.get_ref<const std::string&>())) throw EscrowError("bad_message");
    return value.get<std::string>();
}

uint64_t number_field(const json& object, const char * key, uint64_t max) {
    const json& value = object.at(key);
    if(!value.is_number_unsigned() || value.get<uint64_t>() > max) throw EscrowError("bad_message");
    return value.get<uint64_t>();
}

struct Open { std::string info; uint64_t total; uint32_t seen; EscrowRole winner; };

Open parse_open(EscrowPath path, const std::string& payload) {
    json object = path == EscrowPath::Ruling ? parse_object(payload, { "info", "total", "winner" })
                                             : parse_object(payload, { "info", "total", "seen" });
    Open open { text_field(object, "info"), number_field(object, "total", UINT64_MAX), 0,
        path == EscrowPath::Release ? EscrowRole::Seller : EscrowRole::Buyer };
    if(path == EscrowPath::Ruling) {
        std::string winner = text_field(object, "winner");
        if(winner != "buyer" && winner != "seller") throw EscrowError("bad_message");
        open.winner = winner == "buyer" ? EscrowRole::Buyer : EscrowRole::Seller;
    } else open.seen = static_cast<uint32_t>(number_field(object, "seen", UINT32_MAX));
    return open;
}

std::vector<std::string> txids_field(const json& object) {
    const json& list = object.at("txids");
    if(!list.is_array() || list.size() > 16) throw EscrowError("bad_message");
    std::vector<std::string> txids;
    for(const auto& txid : list) {
        if(!txid.is_string() || txid.get_ref<const std::string&>().size() > 64 || !printable(txid.get<std::string>())) throw EscrowError("bad_message");
        txids.push_back(txid.get<std::string>());
    }
    return txids;
}

std::vector<std::string> parse_done(const std::string& payload) { return txids_field(parse_object(payload, { "txids" })); }

// A later word on payouts that were reported with "done". No txids: the network lost all of them up to this round
struct Revised { uint32_t round; std::vector<std::string> txids; };

Revised parse_revised(const std::string& payload) {
    json object = parse_object(payload, { "round", "txids" });
    return { static_cast<uint32_t>(number_field(object, "round", UINT32_MAX)), txids_field(object) };
}

std::string parse_code(const std::string& payload) {
    std::string code = text_field(parse_object(payload, { "code" }), "code");
    if(code.size() > 32 || code.find_first_not_of("abcdefghijklmnopqrstuvwxyz_") != std::string::npos) throw EscrowError("bad_message");
    return code;
}

// Splits "release.tx" into path and part; false for setup and dispute messages
bool split_type(const std::string& type, EscrowPath& path, std::string& part) {
    for(EscrowPath candidate : all_paths) {
        std::string prefix = type_of(candidate, "");
        if(type.compare(0, prefix.size(), prefix) != 0) continue;
        path = candidate;
        part = type.substr(prefix.size());
        return part == "open" || part == "info" || part == "tx" || part == "done" || part == "reject" || part == "revised";
    }
    return false;
}

// Everything stored later has passed this check
void check_payload(const EscrowMessage& message) {
    if(message.payload.size() > max_payload) throw EscrowError("bad_message");
    EscrowPath path;
    std::string part;
    if(split_type(message.type, path, part)) {
        if(message.round == 0) throw EscrowError("bad_message");
        if(part == "open") parse_open(path, message.payload);
        else if(part == "info") text_field(parse_object(message.payload, { "info" }), "info");
        else if(part == "tx") text_field(parse_object(message.payload, { "tx" }), "tx");
        else if(part == "done") parse_done(message.payload);
        else if(part == "revised") parse_revised(message.payload);
        else parse_code(message.payload);
        return;
    }
    if(message.type == "dispute.open" && message.round == 0) {
        json object = parse_object(message.payload, { "reason" });
        if(!object["reason"].is_string() || object["reason"].get_ref<const std::string&>().size() > max_reason) throw EscrowError("bad_message");
        return;
    }
    bool known = (message.type == "setup.kex" && message.round <= max_kex_round) ||
        (message.round == 0 && (message.type == "setup.address" || message.type == "setup.ready" || message.type == "setup.ack"));
    if(!known || !printable(message.payload)) throw EscrowError("bad_message");
}

std::vector<std::string> clean_txids(std::vector<std::string> txids) {
    txids.erase(std::remove_if(txids.begin(), txids.end(), [](const std::string& id) { return !printable(id) || id.size() > 64; }), txids.end());
    if(txids.size() > 16) txids.resize(16);
    return txids;
}

std::string hash_text(const std::string& text) {
    std::string digest = crypto::sha256(text);
    if(digest.size() != 64) throw EscrowError("hash_failed");
    return digest;
}

}

//-----------------------------------------------------------------------------
// Terms

uint64_t escrow_fee(uint64_t amount, uint32_t bps) {
    if(bps > 10000) throw EscrowError("bad_fee");
    return amount / 10000 * bps + amount % 10000 * bps / 10000;
}

std::string canonical_escrow_terms(const EscrowTerms& terms, bool arbiter_fee_always) {
    std::string text = "neroshop-escrow-terms-1\n";
    auto add = [&text](const char * name, const std::string& value) {
        text += std::string(name) + "=" + std::to_string(value.size()) + ":" + value + "\n";
    };
    add("order_id", terms.order_id);
    add("mode", terms.mode == EscrowMode::TwoOfTwo ? "2of2" : "2of3");
    add("amount", std::to_string(terms.amount));
    add("buyer_id", terms.buyer_id);
    add("seller_id", terms.seller_id);
    add("arbiter_id", terms.arbiter_id);
    add("seller_payout", terms.seller_payout);
    add("buyer_refund", terms.buyer_refund);
    add("arbiter_fee_address", terms.arbiter_fee_address);
    add("arbiter_fee", std::to_string(terms.arbiter_fee));
    add("arbiter_fee_always", arbiter_fee_always ? "1" : "0");
    add("created_at", std::to_string(terms.created_at));
    return text;
}

std::string escrow_terms_hash(const EscrowTerms& terms, bool arbiter_fee_always) {
    return hash_text(canonical_escrow_terms(terms, arbiter_fee_always));
}

void validate_escrow_terms(const EscrowTerms& terms, const EscrowPolicy& policy) {
    const bool three = terms.mode == EscrowMode::TwoOfThree;
    std::vector<std::string> ids { terms.buyer_id, terms.seller_id }, addresses { terms.seller_payout, terms.buyer_refund };
    if(three) {
        ids.push_back(terms.arbiter_id);
        addresses.push_back(terms.arbiter_fee_address);
    } else if(!terms.arbiter_id.empty() || !terms.arbiter_fee_address.empty() || terms.arbiter_fee != 0) throw EscrowError("bad_terms");

    auto valid = [](std::vector<std::string> values) {
        for(const auto& value : values) if(!printable(value) || value.size() > 256) return false;
        std::sort(values.begin(), values.end());
        return std::adjacent_find(values.begin(), values.end()) == values.end();
    };
    if(!valid({ terms.order_id }) || !valid(ids) || !valid(addresses)) throw EscrowError("bad_terms");
    // An integrated address (106 characters) is described as its plain address and could never be verified
    for(const auto& address : addresses) if(address.size() == 106) throw EscrowError("bad_terms");
    if(terms.created_at <= 0 || terms.amount <= policy.max_network_fee) throw EscrowError("bad_terms");
    if(terms.arbiter_fee > escrow_fee(terms.amount, policy.arbiter_fee_bps)) throw EscrowError("bad_terms");
    // Every payout has to cover the arbiter fee and the network fee and still pay somebody
    if(terms.amount - terms.arbiter_fee <= policy.max_network_fee) throw EscrowError("bad_terms");
}

std::vector<Payout> escrow_payouts(const EscrowTerms& terms, EscrowPath path, EscrowRole winner, uint64_t total, bool arbiter_fee_always) {
    const uint64_t fee = total >= terms.amount && (path == EscrowPath::Ruling || arbiter_fee_always) ? terms.arbiter_fee : 0;
    std::vector<Payout> list;
    if(winner == EscrowRole::Seller) list.push_back({ terms.seller_payout, terms.amount - fee });
    else list.push_back({ terms.buyer_refund, total - fee });
    if(fee > 0) list.push_back({ terms.arbiter_fee_address, fee });
    if(winner == EscrowRole::Seller && total > terms.amount) list.push_back({ terms.buyer_refund, total - terms.amount });
    return list;
}

//-----------------------------------------------------------------------------
// Messages

std::string encode_escrow_message(const EscrowMessage& message) {
    try {
        return json { { "version", message.version }, { "order_id", message.order_id }, { "terms_hash", message.terms_hash },
            { "type", message.type }, { "sender_id", message.sender_id }, { "round", message.round }, { "payload", message.payload } }.dump();
    } catch(const json::exception&) { throw EscrowError("bad_message"); }
}

EscrowMessage decode_escrow_message(const std::string& text) {
    if(text.size() > 2 * max_payload + 4096) throw EscrowError("bad_message");
    json object = parse_object(text, { "version", "order_id", "terms_hash", "type", "sender_id", "round", "payload" });
    EscrowMessage message;
    message.version = static_cast<int>(number_field(object, "version", 1000));
    message.order_id = text_field(object, "order_id");
    message.terms_hash = text_field(object, "terms_hash");
    message.type = text_field(object, "type");
    message.sender_id = text_field(object, "sender_id");
    message.round = static_cast<uint32_t>(number_field(object, "round", UINT32_MAX));
    if(!object["payload"].is_string()) throw EscrowError("bad_message");
    message.payload = object["payload"].get<std::string>();
    return message;
}

//-----------------------------------------------------------------------------
// Construction and storage

EscrowSession::EscrowSession(const EscrowTerms& terms, EscrowRole self, MultisigWallet& wallet, Persist persist,
    const EscrowPolicy& policy, Clock clock) : terms(terms), self(self), wallet(wallet), persist(std::move(persist)),
    policy(policy), clock(clock ? std::move(clock) : Clock([] { return static_cast<int64_t>(std::time(nullptr)); }))
{
    validate_escrow_terms(terms, policy);
    if(self == EscrowRole::Arbiter && terms.mode == EscrowMode::TwoOfTwo) throw EscrowError("bad_terms");
    if(!this->persist) throw EscrowError("persist_required");
    hash = escrow_terms_hash(terms, policy.arbiter_fee_always);
}

std::unique_ptr<EscrowSession> EscrowSession::restore(const std::string& text, const EscrowTerms& terms, EscrowRole self,
    MultisigWallet& wallet, Persist persist, const EscrowPolicy& policy, Clock clock)
{
    // The rules this order was made under, not the ones of today's version
    EscrowPolicy agreed = policy;
    try {
        const json saved = json::parse(json::parse(text).at("state").get<std::string>()).at("policy");
        saved.at(0).get_to(agreed.arbiter_fee_bps);
        saved.at(1).get_to(agreed.arbiter_fee_always);
        saved.at(2).get_to(agreed.max_network_fee);
        // Not part of the agreement. A limit that never grows would lock old orders once fees go up.
        if(terms.arbiter_fee < terms.amount && terms.amount - terms.arbiter_fee > policy.max_network_fee)
            agreed.max_network_fee = std::max(agreed.max_network_fee, policy.max_network_fee);
    } catch(const json::exception&) { throw EscrowError("bad_state"); }
    std::unique_ptr<EscrowSession> session(new EscrowSession(terms, self, wallet, std::move(persist), agreed, std::move(clock)));
    session->load(text);
    session->recover();
    return session;
}

std::string EscrowSession::serialize() const {
    auto slots = [](const std::map<std::string, Slot>& from) {
        json object = json::object();
        for(const auto& [key, slot] : from) object[key] = { slot.round, slot.payload };
        return object;
    };
    json alerts = json::array();
    for(const auto& entry : state.alerts) alerts.push_back({ entry.code, entry.from, entry.at });
    const Attempt& a = state.attempt;
    json kept = json::array();
    for(const Attempt& k : state.kept) kept.push_back({ static_cast<int>(k.path), k.round, static_cast<int>(k.winner), k.total, k.txids, k.signed_tx, k.watch_only, k.relay_unknown, k.inputs, k.relay_rejected });
    json body {
        { "started", state.started }, { "halted", state.halted }, { "setup_done", state.setup_done }, { "nonces_used", state.nonces_used },
        { "kex_round", state.kex_round }, { "address", state.address }, { "pending", state.pending },
        { "sent", slots(state.sent) }, { "received", slots(state.received) }, { "handled", state.handled },
        { "relay_checkpoint", true },
        { "attempt", { { "path", static_cast<int>(a.path) }, { "round", a.round }, { "seen", a.seen }, { "winner", static_cast<int>(a.winner) },
            { "relay_unknown", a.relay_unknown }, { "watch_only", a.watch_only },
            { "relay_rejected", a.relay_rejected }, { "inputs", a.inputs }, { "total", a.total }, { "surplus", a.surplus }, { "txids", a.txids }, { "step", static_cast<int>(a.step) }, { "reopens", a.reopens }, { "info", a.info }, { "tx", a.tx }, { "signed_tx", a.signed_tx } } },
        { "balance", state.balance }, { "funded", state.funded }, { "ruled_for", state.ruled_for }, { "ruled_at", state.ruled_at }, { "final", state.final },
        { "policy", { policy.arbiter_fee_bps, policy.arbiter_fee_always, policy.max_network_fee } }, { "last_error", state.last_error }, { "outcome", state.outcome },
        { "txids", state.txids }, { "alerts", alerts }, { "last_progress", state.last_progress },
        { "kept", kept }, { "payout_inputs", state.payout_inputs }, { "legacy_payouts", state.legacy_payouts },
        { "missing_payouts", state.missing_payouts }, { "money", state.money },
    };
    std::string text = body.dump();
    // The digest catches truncated or damaged files, it does not authenticate them
    return json { { "version", state_version }, { "self", role_name(self) }, { "terms_hash", hash }, { "digest", hash_text(text) }, { "state", text } }.dump();
}

void EscrowSession::load(const std::string& text) {
    try {
        json outer = json::parse(text);
        const std::string inner = outer.at("state").get<std::string>();
        if(outer.at("version").get<int>() != state_version || outer.at("self").get<std::string>() != role_name(self) ||
            outer.at("terms_hash").get<std::string>() != hash || outer.at("digest").get<std::string>() != hash_text(inner)) throw EscrowError("bad_state");
        json body = json::parse(inner);
        auto slots = [](const json& object) {
            std::map<std::string, Slot> to;
            for(const auto& [key, value] : object.items()) to[key] = Slot { value.at(0).get<uint32_t>(), value.at(1).get<std::string>() };
            return to;
        };
        auto in_range = [](int value, int last) { if(value < 0 || value > last) throw EscrowError("bad_state"); return value; };
        body.at("started").get_to(state.started);
        body.at("halted").get_to(state.halted);
        body.at("setup_done").get_to(state.setup_done);
        body.at("nonces_used").get_to(state.nonces_used);
        body.at("kex_round").get_to(state.kex_round);
        body.at("address").get_to(state.address);
        body.at("pending").get_to(state.pending);
        state.sent = slots(body.at("sent"));
        state.received = slots(body.at("received"));
        body.at("handled").get_to(state.handled);
        const bool checkpointed = body.value("relay_checkpoint", false);
        const json& a = body.at("attempt");
        state.attempt.path = static_cast<EscrowPath>(in_range(a.at("path").get<int>(), static_cast<int>(EscrowPath::Ruling)));
        a.at("round").get_to(state.attempt.round);
        a.at("seen").get_to(state.attempt.seen);
        a.at("reopens").get_to(state.attempt.reopens);
        state.attempt.winner = static_cast<EscrowRole>(in_range(a.at("winner").get<int>(), static_cast<int>(EscrowRole::Seller)));
        a.at("total").get_to(state.attempt.total);
        state.attempt.surplus = in_range(a.at("surplus").get<int>(), 2);
        a.at("txids").get_to(state.attempt.txids);
        state.attempt.step = static_cast<Step>(in_range(a.at("step").get<int>(), static_cast<int>(Step::Void)));
        state.attempt.relay_unknown = a.value("relay_unknown", false);
        state.attempt.watch_only = a.value("watch_only", false);
        state.attempt.relay_rejected = a.value("relay_rejected", false);
        state.attempt.inputs = a.value("inputs", std::vector<std::string>{});
        a.at("info").get_to(state.attempt.info);
        a.at("tx").get_to(state.attempt.tx);
        a.at("signed_tx").get_to(state.attempt.signed_tx);
        // Old versions could stop inside submit() without writing the risk first.
        if(!checkpointed && state.pending != "sign" && !state.attempt.signed_tx.empty() &&
           (state.attempt.step == Step::NeedSubmit || (state.attempt.step == Step::Done && !body.at("final").get<bool>())))
            state.attempt.relay_unknown = true;
        body.at("balance").get_to(state.balance);
        body.at("funded").get_to(state.funded);
        state.ruled_for = in_range(body.at("ruled_for").get<int>() + 1, 2) - 1;
        body.at("ruled_at").get_to(state.ruled_at);
        body.at("final").get_to(state.final);
        body.at("last_error").get_to(state.last_error);
        if(state.last_error == "payout_not_sent") state.last_error.clear();
        body.at("outcome").get_to(state.outcome);
        body.at("txids").get_to(state.txids);
        for(const auto& entry : body.at("alerts")) state.alerts.push_back({ entry.at(0).get<std::string>(), entry.at(1).get<std::string>(), entry.at(2).get<int64_t>() });
        body.at("last_progress").get_to(state.last_progress);
        for(const auto& entry : body.value("kept", json::array())) { // both are missing in a session of an older version
            Attempt k;
            k.path = static_cast<EscrowPath>(in_range(entry.at(0).get<int>(), static_cast<int>(EscrowPath::Ruling)));
            entry.at(1).get_to(k.round);
            k.winner = static_cast<EscrowRole>(in_range(entry.at(2).get<int>(), static_cast<int>(EscrowRole::Seller)));
            entry.at(3).get_to(k.total);
            entry.at(4).get_to(k.txids);
            entry.at(5).get_to(k.signed_tx);
            k.watch_only = entry.size() < 7 || entry.at(6).get<bool>();
            k.relay_unknown = entry.size() >= 8 ? entry.at(7).get<bool>() : !checkpointed;
            if(entry.size() >= 9) entry.at(8).get_to(k.inputs);
            if(entry.size() >= 10) entry.at(9).get_to(k.relay_rejected);
            k.step = Step::Done;
            state.kept.push_back(k);
        }
        if(body.contains("payout_inputs")) {
            body.at("payout_inputs").get_to(state.payout_inputs);
            body.at("legacy_payouts").get_to(state.legacy_payouts);
            body.at("missing_payouts").get_to(state.missing_payouts);
        } else {
            // 98bc8053 could overwrite proposals and kept at most eight signed attempts.
            if(!checkpointed && state.kept.size() >= 8) state.missing_payouts = true;
            auto add_proposal = [&](const Slot& tx) {
                state.legacy_payouts.push_back(text_field(parse_object(tx.payload, { "tx" }), "tx"));
            };
            for(EscrowPath path : all_paths) {
                const auto type = type_of(path, "tx");
                if(const Slot* tx = mine(type)) {
                    if(tx->round > 1) state.missing_payouts = true;
                    add_proposal(*tx);
                }
                if(checkpointed) continue;
                const auto joined = state.handled.find(path_name(path));
                const Slot* peer_tx = got(type, opener_of(path));
                if(!peer_tx || joined == state.handled.end() || !joined->second) continue;
                if(peer_tx->round > 1) state.missing_payouts = true;
                if(peer_tx->round <= joined->second) add_proposal(*peer_tx);
            }
            auto& attempt = state.attempt;
            if(!checkpointed && attempt.step == Step::Void && !attempt.signed_tx.empty()) {
                // A pre-checkpoint cancellation could leave a sent payout in the active record.
                attempt.relay_unknown = true;
                attempt.watch_only = true;
                keep(attempt);
            }
            if(!attempt.tx.empty()) state.legacy_payouts.push_back(attempt.tx);
            if(!attempt.signed_tx.empty()) state.legacy_payouts.push_back(attempt.signed_tx);
            for(const auto& old : state.kept) state.legacy_payouts.push_back(old.signed_tx);
            if(state.legacy_payouts.empty() && body.value("least_input", uint64_t(0))) state.missing_payouts = true;
        }
        state.money = body.value("money", uint64_t(0));
    } catch(const json::exception&) { throw EscrowError("bad_state"); }
    catch(const EscrowError&) { throw EscrowError("bad_state"); }
}

// The state is always written before wallet.save(), so after a crash the wallet
// is either in step or exactly one change behind. wallet2 also writes its files
// by itself while it signs, so there it can be one change ahead: that costs a
// new round. During key exchange the wallet layer has to prevent it (work on a
// copy until save()), otherwise the session halts before any money is involved.
void EscrowSession::recover() {
    Attempt& a = state.attempt;
    if(state.pending == "prepare") { // nothing was sent yet, start over
        state.kex_round = -1;
        state.sent.erase("setup.kex#0"); // the next one is signed again, two different ones would stop the order
    }
    else if(state.pending == "kex") {
        std::vector<std::string> inputs;
        for(EscrowRole peer : peers()) inputs.push_back(got("setup.kex#" + std::to_string(state.kex_round - 1), peer)->payload);
        try { // refused if the wallet had already been saved
            if(state.kex_round == 1) wallet.make(inputs, 2);
            else if(!wallet.ready()) wallet.exchange(inputs);
        } catch(const std::exception&) {}
    }
    else if(state.pending == "export") { a.info.clear(); state.nonces_used = true; } // never sent, export again
    else if(state.pending == "import" && is_opener()) a.step = Step::WaitPeer;       // import again
    else if(state.pending.empty() && is_opener() && a.step == Step::NeedCreate && a.tx.empty()) reopen(); // may have died while building
    // create, sign, submit: the result is in the state and the nonces are marked as used
    // Still marked as pending until the wallet is saved: the power can fail again right here
    if(!state.pending.empty()) commit_wallet(std::string(state.pending));
    if(!state.address.empty() && !state.halted) {
        std::string address;
        try { address = wallet.address(); } catch(const std::exception&) {}
        if(address != state.address) throw EscrowError("wrong_wallet");
        restore_payout_inputs();
        if(dirty) flush();
    }
}

void EscrowSession::guard() const {
    if(broken) throw EscrowError("reload_needed"); // storage failed half way: restore() from what is on disk
}

void EscrowSession::flush() {
    try { persist(serialize()); } catch(...) { broken = true; throw; }
    dirty = false;
}

void EscrowSession::commit_wallet(const std::string& change) {
    state.pending = change;
    flush();
    try { wallet.save(); } catch(...) { broken = true; throw; }
    state.pending.clear();
    flush();
}

std::vector<EscrowMessage> EscrowSession::take_messages() {
    if(dirty) flush();
    return std::exchange(out, {});
}

//-----------------------------------------------------------------------------
// Helpers

std::vector<EscrowRole> EscrowSession::peers() const {
    std::vector<EscrowRole> roles;
    for(EscrowRole role : { EscrowRole::Buyer, EscrowRole::Seller, EscrowRole::Arbiter }) {
        if(role != self && !(role == EscrowRole::Arbiter && terms.mode == EscrowMode::TwoOfTwo)) roles.push_back(role);
    }
    return roles;
}

const std::string& EscrowSession::id_of(EscrowRole role) const {
    return role == EscrowRole::Buyer ? terms.buyer_id : role == EscrowRole::Seller ? terms.seller_id : terms.arbiter_id;
}

EscrowMessage EscrowSession::message(const std::string& type, const Slot& slot) const {
    return { escrow_message_version, terms.order_id, hash, type, id_of(self), slot.round, slot.payload };
}

void EscrowSession::send(const std::string& type, uint32_t round, const std::string& payload) {
    Slot slot { round, payload };
    state.sent[slot_key(type, round)] = slot;
    out.push_back(message(type, slot));
    progress();
}

const EscrowSession::Slot* EscrowSession::got(const std::string& type, EscrowRole from) const {
    auto found = state.received.find(type + "@" + role_name(from));
    return found == state.received.end() ? nullptr : &found->second;
}

const EscrowSession::Slot* EscrowSession::mine(const std::string& type) const {
    auto found = state.sent.find(type);
    return found == state.sent.end() ? nullptr : &found->second;
}

void EscrowSession::alert(const std::string& code, EscrowRole from) {
    for(const auto& entry : state.alerts) if(entry.code == code && entry.from == role_name(from)) return;
    if(state.alerts.size() >= max_alerts) return;
    state.alerts.push_back({ code, role_name(from), clock() });
    dirty = true;
}

void EscrowSession::halt(const std::string& code, EscrowRole from) {
    alert(code, from);
    state.halted = true;
    progress();
}

void EscrowSession::progress() {
    state.last_progress = clock();
    dirty = true;
}

// Wallet errors are kept as a fixed code: their text may contain addresses
template <typename F> bool EscrowSession::try_wallet(const char * code, F&& call, bool record_failure) {
    try { call(); } catch(const std::exception&) {
        if(record_failure && state.last_error != code) { state.last_error = code; dirty = true; }
        return false;
    }
    if(state.last_error == code) { state.last_error.clear(); dirty = true; }
    return true;
}

bool EscrowSession::has_payout_history() const {
    return !state.payout_inputs.empty() || !state.legacy_payouts.empty() || state.missing_payouts;
}

void EscrowSession::remember_inputs(const std::vector<std::string>& inputs) {
    if(std::find(state.payout_inputs.begin(), state.payout_inputs.end(), inputs) != state.payout_inputs.end()) return;
    state.payout_inputs.push_back(inputs);
    dirty = true;
}

void EscrowSession::restore_payout_inputs() {
    auto read = [&](const std::string& hex) -> std::vector<std::string> {
        if(hex.empty()) return {};
        try { return wallet.describe(hex).inputs; }
        catch(const std::exception&) { return {}; }
    };
    auto restore = [&](Attempt& a) {
        if(!a.inputs.empty()) return;
        a.inputs = read(a.signed_tx.empty() ? a.tx : a.signed_tx);
        if(!a.inputs.empty()) remember_inputs(a.inputs);
    };
    restore(state.attempt);
    for(auto& old : state.kept) restore(old);
    auto& legacy = state.legacy_payouts;
    legacy.erase(std::remove_if(legacy.begin(), legacy.end(), [&](const std::string& hex) {
        const auto inputs = read(hex);
        if(inputs.empty()) return false;
        remember_inputs(inputs);
        dirty = true;
        return true;
    }), legacy.end());
}

void EscrowSession::refresh_balance(bool required) {
    uint64_t balance = 0;
    // A failed required check is reported to the caller without leaving a retry notice to save later.
    balance_current = try_wallet("unlocked_balance", [&] { balance = wallet.unlocked_balance(); locked = wallet.locked_balance(); }, !required);
    if(required && !balance_current) throw EscrowError("wallet_not_available");
    if(balance_current && has_payout_history() && balance + locked > state.money) { state.money = balance + locked; dirty = true; }
    if(!balance_current || balance == state.balance) return;
    state.balance = balance;
    if(balance >= terms.amount) state.funded = true;
    progress();
}

bool EscrowSession::is_opener() const { return opener_of(state.attempt.path) == self; }

bool EscrowSession::attempt_live() const { return state.attempt.step != Step::Void && state.attempt.step != Step::Done; }

bool EscrowSession::dispute_known() const {
    return mine("dispute.open") || got("dispute.open", EscrowRole::Buyer) || got("dispute.open", EscrowRole::Seller);
}

//-----------------------------------------------------------------------------
// Setup: prepare -> make -> exchange until ready -> compare addresses

void EscrowSession::advance() {
    while(state.started && !state.halted && state.outcome.empty() && (state.setup_done ? (settled_by_peer() || join_attempt() || advance_attempt()) : advance_setup())) {}
}

bool EscrowSession::advance_setup() {
    const std::vector<EscrowRole> others = peers();
    if(state.kex_round < 0) {
        std::string hex;
        if(!try_wallet("prepare", [&] { hex = wallet.prepare(); })) return false;
        if(!printable(hex)) { halt("setup_failed", self); return false; }
        state.kex_round = 0;
        send("setup.kex", 0, hex);
        commit_wallet("prepare");
        return true;
    }
    if(state.address.empty()) {
        bool ready = false;
        if(!try_wallet("ready", [&] { ready = wallet.ready(); })) return false;
        if(!ready) {
            std::vector<std::string> inputs;
            for(EscrowRole peer : others) {
                const Slot * slot = got("setup.kex#" + std::to_string(state.kex_round), peer);
                if(!slot) return false;
                inputs.push_back(slot->payload);
            }
            // wallet2 skips our own message without a word and builds a smaller group
            std::vector<std::string> all = inputs;
            all.push_back(mine("setup.kex#" + std::to_string(state.kex_round))->payload);
            std::sort(all.begin(), all.end());
            if(std::adjacent_find(all.begin(), all.end()) != all.end()) { halt("copied_key_exchange", self); return false; }
            // No money is involved yet, so any failure here ends the session
            std::string hex;
            bool ok = try_wallet("key_exchange", [&] {
                hex = state.kex_round == 0 ? wallet.make(inputs, 2) : wallet.exchange(inputs);
                ready = wallet.ready();
            });
            if(!ok || (!ready && (!printable(hex) || state.kex_round >= max_kex_round))) { halt("setup_failed", self); return false; }
            state.kex_round++;
            if(!ready) send("setup.kex", static_cast<uint32_t>(state.kex_round), hex);
            commit_wallet("kex");
            return true;
        }
        std::string address;
        if(!try_wallet("address", [&] { address = wallet.address(); })) return false;
        if(!printable(address)) { halt("setup_failed", self); return false; }
        state.address = address;
        send("setup.address", 0, address);
        return true;
    }
    if(!mine("setup.ready#0")) {
        for(EscrowRole peer : others) {
            const Slot * slot = got("setup.address#0", peer);
            if(slot && slot->payload != state.address) { halt("address_mismatch", peer); return false; }
        }
        for(EscrowRole peer : others) if(!got("setup.address#0", peer)) return false;
        send("setup.ready", 0, "ok");
        return true;
    }
    // The address is final. Somebody who holds back "ready" may stop the deposit (see status()),
    // but must not stop us from signing once money or a payout request is there.
    if(!everyone_ready() && state.balance == 0 && !payout_requested()) return false;
    state.setup_done = true;
    if(!balance_current) refresh_balance();
    progress();
    return true;
}

//-----------------------------------------------------------------------------
bool EscrowSession::everyone_ready() const {
    for(EscrowRole peer : peers()) if(!got("setup.ready#0", peer) && !got("setup.ack#0", peer)) return false;
    return true;
}

bool EscrowSession::payout_requested() const {
    for(EscrowPath path : all_paths) if(got(type_of(path, "open"), opener_of(path))) return true;
    return dispute_known();
}

// Payout: the side that gives the money up opens the attempt and proposes the
// transaction, the side that receives it checks, signs and submits.
//   opener:   open(info) ............ tx ........
//   cosigner: ........... info ......... done | reject

bool EscrowSession::newer_than_active(EscrowPath path, uint32_t round, uint32_t seen) const {
    const Attempt& a = state.attempt;
    if(!attempt_live()) return true;
    // A ruling can rescue a rejected payout, never an uncertain submission.
    if(a.step == Step::NeedSubmit) return path == EscrowPath::Ruling && a.path != path && can_replace();
    if(path == EscrowPath::Ruling) return a.path != EscrowPath::Ruling || round > a.round;
    if(a.path == EscrowPath::Ruling) return false; // or the losing side could block the ruling
    if(a.path == path) return round > a.round;
    // Buyer and seller opened at the same time: the one that knew of the other wins, else the refund
    if(seen >= a.round) return true;
    if(a.seen >= round) return false;
    return path == EscrowPath::Refund;
}

bool EscrowSession::join_attempt() {
    if(kept_relay_unknown()) return false;
    for(EscrowPath path : all_paths) {
        if(opener_of(path) == self) continue;
        const Slot * slot = got(type_of(path, "open"), opener_of(path));
        if(!slot || slot->round <= state.handled[path_name(path)]) continue;
        Open open = parse_open(path, slot->payload);
        if(open.winner != self || !newer_than_active(path, slot->round, open.seen)) continue;
        Attempt a;
        a.path = path;
        a.round = slot->round;
        a.seen = open.seen;
        a.winner = open.winner;
        a.total = open.total;
        a.step = path == EscrowPath::Ruling && !dispute_known() ? Step::NeedConfirm : Step::NeedExport;
        if(state.attempt.step == Step::NeedSubmit) {
            try { if(!recheck_rejected_payout()) return false; }
            catch(const EscrowError&) { return false; }
            keep(state.attempt);
        }
        state.attempt = a;
        forget_attempt_error();
        state.handled[path_name(path)] = slot->round;
        progress();
        return true;
    }
    return false;
}

// The error belonged to the attempt that ends here. A wallet that cannot be read is still one.
void EscrowSession::forget_attempt_error() {
    if(state.last_error != "unlocked_balance") state.last_error.clear();
}

void EscrowSession::refuse(const std::string& code, bool tell) {
    Attempt& a = state.attempt;
    a.step = Step::Void;
    a.info.clear();
    forget_attempt_error();
    state.nonces_used = true;
    if(tell) send(type_of(a.path, "reject"), a.round, json { { "code", code } }.dump());
    progress();
}

void EscrowSession::settle(EscrowPath path, EscrowRole winner, const std::vector<std::string>& txids) {
    state.txids = txids;
    state.outcome = path_name(path);
    if(path == EscrowPath::Ruling) state.outcome += std::string(":") + role_name(winner);
    state.attempt.step = Step::Done;
    progress();
}

EscrowSession::Report EscrowSession::report(EscrowPath path, EscrowRole winner) const {
    const EscrowRole opener = opener_of(path);
    const Slot * tx = opener == self ? mine(type_of(path, "tx")) : got(type_of(path, "tx"), opener);
    Report said;
    if(!tx) return said;
    const Slot * done = got(type_of(path, "done"), winner), * later = got(type_of(path, "revised"), winner);
    if(later) {
        Revised revised = parse_revised(later->payload);
        if(revised.round <= tx->round && (!done || done->round <= revised.round)) {
            said.word = revised.txids.empty() ? Report::Lost : Report::Paid;
            said.round = revised.round;
            said.txids = !revised.txids.empty() || !done ? revised.txids : parse_done(done->payload);
            return said;
        }
    }
    if(done && done->round == tx->round) { said.word = Report::Paid; said.round = done->round; said.txids = parse_done(done->payload); }
    return said;
}

// The receiving side finished a payout we had signed, even if we moved on to another attempt since
bool EscrowSession::settled_by_peer() {
    for(EscrowPath path : all_paths) {
        if(!mine(type_of(path, "tx"))) continue;
        const EscrowRole winner = path == EscrowPath::Release ? EscrowRole::Seller : path == EscrowPath::Refund ? EscrowRole::Buyer
            : static_cast<EscrowRole>(state.ruled_for);
        const Report said = report(path, winner);
        if(said.word == Report::Nothing) continue;
        // "Lost", but the money has left: it was paid after all. Unless another way out explains that.
        if(said.word == Report::Lost && (!balance_current || !paid_out() || attempt_live() || (path != EscrowPath::Ruling && got("ruling.done", winner)))) continue;
        if(state.attempt.path != path) {
            if(state.attempt.step == Step::NeedSubmit) keep(state.attempt);
            state.attempt = Attempt();
            state.attempt.path = path;
            state.attempt.winner = winner;
        }
        settle(path, winner, said.txids);
        return true;
    }
    return false;
}

// We closed the order on the word of the receiving side, and now it says that the payout was lost.
// Only believed if our own wallet still has all the money, and never once the payout has 10 confirmations.
void EscrowSession::review_outcome() {
    if(state.outcome.empty() || !is_opener() || state.final) return;
    const EscrowRole winner = state.attempt.winner;
    const Report said = report(state.attempt.path, winner);
    if(said.word == Report::Paid && said.txids != state.txids) { state.txids = said.txids; dirty = true; }
    if(said.word != Report::Lost) return;
    try {
        if(!state.txids.empty() && wallet.payout_state(state.txids) == PayoutState::Final) { state.final = true; progress(); return; }
    } catch(const std::exception&) {} // the balance decides
    refresh_balance();
    if(!balance_current || paid_out()) return; // poll() looks again
    state.outcome.clear();
    state.txids.clear();
    alert("payout_lost", winner);
    refuse("", false);
}

void EscrowSession::reopen() {
    Attempt& a = state.attempt;
    a.round++;
    a.reopens++;
    a.info.clear();
    a.tx.clear();
    a.inputs.clear();
    a.step = Step::NeedExport;
    state.nonces_used = true;
    progress();
    flush();
}

bool EscrowSession::advance_attempt() {
    if(!attempt_live()) return false;
    return is_opener() ? advance_opener() : advance_cosigner();
}

bool EscrowSession::advance_opener() {
    Attempt& a = state.attempt;
    const EscrowRole other = a.winner; // the receiving side signs second
    if(a.step == Step::WaitPeer || a.step == Step::WaitDone) {
        const Slot * reject = got(type_of(a.path, "reject"), other);
        if(reject && reject->round == a.round) {
            const std::string code = parse_code(reject->payload);
            // The other wallet lost its nonces, usually in a crash: same payout, new round
            if(code == "sign_failed" && a.reopens < max_reopens) { reopen(); return true; }
            alert("rejected:" + code, other);
            refuse("", false);
            return true;
        }
    }
    if(a.step == Step::WaitDone) { // "done" got lost, or comes later
        const Report said = report(a.path, other);
        if(said.word == Report::Lost && said.round == a.round) { refuse("", false); return true; }
    }
    switch(a.step) {
        case Step::NeedExport: {
            if(a.info.empty()) {
                std::string info;
                if(!try_wallet("export_info", [&] { info = wallet.export_info(); }) || !printable(info)) return false;
                a.info = info;
                state.nonces_used = false;
                commit_wallet("export");
            }
            json open { { "info", a.info }, { "total", a.total } };
            if(a.path == EscrowPath::Ruling) open["winner"] = role_name(a.winner);
            else open["seen"] = a.seen;
            a.step = Step::WaitPeer;
            send(type_of(a.path, "open"), a.round, open.dump());
            return true;
        }
        case Step::WaitPeer: {
            const Slot * slot = got(type_of(a.path, "info"), other);
            if(!slot || slot->round != a.round) return false;
            std::string info = text_field(parse_object(slot->payload, { "info" }), "info");
            if(!try_wallet("import_info", [&] { wallet.import_info({ info }); })) return false;
            a.step = Step::NeedCreate;
            commit_wallet("import");
            return true;
        }
        case Step::NeedCreate: {
            if(a.tx.empty()) {
                if(state.nonces_used) { alert("nonces_used", self); refuse("", false); return true; }
                if(has_payout_history()) {
                    refresh_balance();
                    if(!balance_current) return false;
                    if(!escrow_empty() && paid_out()) { alert("own_payout:already_paid", self); refuse("", false); return true; }
                }
                std::string hex, problem;
                std::vector<std::string> inputs;
                if(!try_wallet("create_payout", [&] { hex = wallet.create_payout(payouts(a), true); })) return false;
                state.nonces_used = true;
                if(!printable(hex)) problem = "unreadable_tx";
                else if(!try_wallet("describe", [&] {
                    const TxSummary tx = wallet.describe(hex);
                    problem = check_payout(a, tx);
                    inputs = tx.inputs;
                })) problem = "unreadable_tx";
                if(!problem.empty()) { alert("own_payout:" + problem, self); refuse("", false); return true; }
                a.tx = hex;
                a.inputs = std::move(inputs);
                remember_inputs(a.inputs);
                state.money = std::max(state.money, state.balance + locked);
                if(a.path == EscrowPath::Ruling) { state.ruled_for = static_cast<int>(a.winner); state.ruled_at = clock(); }
                commit_wallet("create");
            }
            a.step = Step::WaitDone;
            send(type_of(a.path, "tx"), a.round, json { { "tx", a.tx } }.dump());
            return true;
        }
        default: return false; // WaitDone: see settled_by_peer()
    }
}

bool EscrowSession::advance_cosigner() {
    Attempt& a = state.attempt;
    const EscrowRole other = opener_of(a.path);
    switch(a.step) {
        case Step::NeedConfirm:
            if(a.surplus == 1 || !dispute_known()) return false;
            a.step = Step::NeedExport;
            progress();
            return true;
        case Step::NeedExport: {
            if(a.info.empty()) {
                const bool short_deposit = a.total < terms.amount;
                refresh_balance();
                if(a.total == 0 || (short_deposit && a.winner == EscrowRole::Seller)) { alert("bad_total", other); refuse("bad_total", true); return true; }
                if(state.last_error == "unlocked_balance" || state.balance < a.total) return false; // our wallet is behind, poll() tries again
                const bool leaves_surplus = a.winner == EscrowRole::Buyer && state.balance + locked >= min_surplus && state.balance + locked - min_surplus >= a.total;
                if(a.total != terms.amount && a.total != state.balance) { alert("bad_total", other); refuse("bad_total", true); return true; }
                // Refusing for good would let anybody who sends dust lock the money, so the user decides
                if(leaves_surplus && a.surplus == 0) { a.surplus = 1; a.step = Step::NeedConfirm; progress(); return true; }
                std::string info;
                if(!try_wallet("export_info", [&] { info = wallet.export_info(); }) || !printable(info)) return false;
                a.info = info;
                state.nonces_used = false;
                commit_wallet("export");
            }
            const Slot * slot = got(type_of(a.path, "open"), other);
            if(!slot || slot->round != a.round) { refuse("", false); return true; } // replaced by a newer attempt
            std::string info = parse_open(a.path, slot->payload).info;
            if(!try_wallet("import_info", [&] { wallet.import_info({ info }); })) return false;
            commit_wallet("import");
            a.step = Step::WaitPeer;
            send(type_of(a.path, "info"), a.round, json { { "info", a.info } }.dump());
            return true;
        }
        case Step::WaitPeer: {
            const Slot * slot = got(type_of(a.path, "tx"), other);
            if(!slot || slot->round != a.round) return false;
            // A cancelled transaction may have arrived via another node since
            // the new offer. Let poll() recover it before signing anything else.
            for(const auto& old : state.kept) {
                PayoutState seen;
                if(!try_wallet("payout_state", [&] { seen = wallet.payout_state(old.txids); }) || seen != PayoutState::Missing) return false;
            }
            if(!state.kept.empty() || has_payout_history()) {
                refresh_balance();
                if(!balance_current || state.balance < a.total) return false;
            }
            std::string hex = text_field(parse_object(slot->payload, { "tx" }), "tx"), problem;
            std::vector<std::string> inputs;
            if(state.nonces_used) problem = "nonces_used";
            else if(!try_wallet("describe", [&] {
                const TxSummary tx = wallet.describe(hex);
                problem = check_payout(a, tx);
                inputs = tx.inputs;
            })) problem = "unreadable_tx";
            if(!problem.empty()) { alert("refused:" + problem, other); refuse(problem, true); return true; }
            a.inputs = std::move(inputs);
            remember_inputs(a.inputs);
            flush(); // the proposal and its inputs are on disk before sign()
            SignResult result;
            // Signing needs no daemon, so trying again cannot help: the nonces are gone
            if(!try_wallet("sign", [&] { result = wallet.sign(hex); })) { state.last_error.clear(); refuse("sign_failed", true); return true; }
            state.nonces_used = true;
            if(!result.complete || !printable(result.hex)) { alert("refused:incomplete", other); refuse("incomplete", true); return true; }
            state.money = std::max(state.money, state.balance + locked);
            a.signed_tx = result.hex;
            a.txids = clean_txids(result.txids);
            a.step = Step::NeedSubmit;
            progress();
            commit_wallet("sign");
            return true;
        }
        case Step::NeedSubmit: {
            const auto lookup = [&] {
                if(a.txids.empty()) return false;
                try {
                    const auto seen = wallet.payout_state(a.txids);
                    payout_visible = seen != PayoutState::Missing;
                    if(seen == PayoutState::Final) state.final = true;
                } catch(const std::exception&) { payout_visible.reset(); return false; }
                return *payout_visible;
            };
            std::vector<std::string> txids;
            if((!a.watch_only && !a.relay_unknown) || !lookup()) {
                if(a.watch_only || (!balance_current && state.last_error == "unlocked_balance")) return false;
                if(submit_payout(a, txids) != Relay::Sent && !lookup()) {
                    refresh_balance();
                    return false;
                }
            }
            payout_visible = true;
            state.last_error.clear();
            if(txids.empty()) txids = a.txids;
            else a.txids = txids;
            settle(a.path, a.winner, txids);
            send(type_of(a.path, "done"), a.round, json { { "txids", txids } }.dump());
            commit_wallet("submit");
            return true;
        }
        default: return false;
    }
}

// Persist the risk before crossing the wallet boundary. If the process dies
// in submit(), a later refusal cannot erase a possibly successful relay.
EscrowSession::Relay EscrowSession::submit_payout(Attempt& a, std::vector<std::string>& ids) {
    const bool previous = a.relay_unknown;
    if(!previous) {
        a.relay_unknown = true;
        flush();
    }
    Relay result = Relay::Sent;
    try {
        ids = clean_txids(wallet.submit(a.signed_tx));
        if(ids.empty() || (!a.txids.empty() && ids != a.txids)) {
            ids.clear();
            result = Relay::Unknown;
        }
    } catch(const std::exception& error) {
        const std::string code = error.what();
        result = code == "payout_rejected" ? Relay::Rejected :
                 code == "payout_not_sent" ? Relay::NotSent : Relay::Unknown;
    }
    // Rejection only proves that the whole submission failed for a single transaction.
    if(result == Relay::Rejected && a.txids.size() != 1) result = Relay::Unknown;
    if(!previous && result != Relay::Unknown) {
        a.relay_unknown = false;
        if(result == Relay::Rejected) a.watch_only = true;
    }
    const bool first_rejection = result == Relay::Rejected && !a.relay_rejected;
    if(first_rejection) a.relay_rejected = true;
    if(&a == &state.attempt) {
        const char* error = !a.watch_only && a.relay_unknown && result != Relay::Sent ? "submit" : "";
        if(state.last_error != error) { state.last_error = error; dirty = true; }
    }
    // Save a known failure before any more wallet calls. A success is saved by
    // the caller together with its receipt and the new settlement state.
    if(first_rejection || (!previous && (result == Relay::Rejected || result == Relay::NotSent))) flush();
    return result;
}

bool EscrowSession::can_replace(bool allow_unknown) const {
    const auto& a = state.attempt;
    const bool rejected = a.watch_only && !a.relay_unknown && !payout_visible.value_or(false);
    const bool rejected_after_unknown = allow_unknown && a.relay_unknown && a.relay_rejected &&
        payout_visible == false && replaceable(a);
    return (rejected || rejected_after_unknown) && !kept_relay_unknown() &&
        a.txids.size() == 1 && state.balance >= a.total;
}

bool EscrowSession::recheck_rejected_payout(bool allow_unknown) {
    try { payout_visible = wallet.payout_state(state.attempt.txids) != PayoutState::Missing; }
    catch(const std::exception&) {
        if(state.attempt.relay_unknown) payout_visible.reset();
        throw EscrowError("wallet_not_available");
    }
    if(*payout_visible) return false;
    refresh_balance(true);
    return can_replace(allow_unknown);
}

bool EscrowSession::escrow_empty() const { return state.balance < min_surplus; } // dust may stay behind

// A payout can leave a whole deposit behind when the buyer paid twice. So for the one who signed it, the payout
// is only lost while everything is there that was there at that time, except for dust.
bool EscrowSession::paid_out() const { return escrow_empty() || state.balance + locked + min_surplus <= state.money; }

// We are the receiving side, our payout was sent and is neither in the pool nor in the chain any more, and
// the network refuses it: the fee is too low by now, or a reorganization took the outputs it refers to
bool EscrowSession::payout_lost() const {
    return !state.outcome.empty() && !is_opener() && !state.final && payout_visible == false && can_replace(true)
        && !state.attempt.signed_tx.empty();
}

// The other side of it: the payout that we signed was lost. We gave that money up and may only sign it again.
bool EscrowSession::own_payout_lost() const {
    return (self == EscrowRole::Buyer && report(EscrowPath::Release, EscrowRole::Seller).word == Report::Lost)
        || (self == EscrowRole::Seller && report(EscrowPath::Refund, EscrowRole::Buyer).word == Report::Lost);
}

void EscrowSession::keep(const Attempt& attempt) {
    for(Attempt& k : state.kept) {
        if(k.path != attempt.path || k.round != attempt.round) continue;
        k.relay_unknown = k.relay_unknown || attempt.relay_unknown;
        k.watch_only = k.watch_only || attempt.watch_only;
        k.relay_rejected = k.relay_rejected || attempt.relay_rejected;
        if(k.inputs.empty()) k.inputs = attempt.inputs;
        return;
    }
    state.kept.push_back(attempt);
    state.kept.back().watch_only = attempt.watch_only || (attempt.step == Step::NeedSubmit && !attempt.relay_unknown);
    state.kept.back().step = Step::Done;
}

// Tells the others what became of our payouts since "done". Covers every round we signed on this path.
void EscrowSession::revise(const Attempt& attempt, const std::vector<std::string>& txids) {
    uint32_t round = attempt.round;
    for(const Attempt& k : state.kept) if(k.path == attempt.path) round = std::max(round, k.round);
    const std::string type = type_of(attempt.path, "revised");
    const Slot * last = mine(type);
    send(type, (last ? last->round : 0) + 1, json { { "round", round }, { "txids", txids } }.dump());
}

bool EscrowSession::payout_history_complete() const {
    return state.legacy_payouts.empty() && !state.missing_payouts;
}

// Of two payouts that share an input only one can confirm
bool EscrowSession::conflicts_with_every_payout(const std::vector<std::string>& inputs) const {
    return payout_history_complete() && std::all_of(state.payout_inputs.begin(), state.payout_inputs.end(), [&](const auto& old) {
        return std::find_first_of(old.begin(), old.end(), inputs.begin(), inputs.end()) != old.end();
    });
}

// This payout may have been sent. check_payout() makes every later one share an input with it, so only one
// of them can confirm. Never for a ruling: the arbiter cannot see what became of it.
bool EscrowSession::replaceable(const Attempt& old) const {
    return old.path != EscrowPath::Ruling && !old.inputs.empty() && payout_history_complete();
}

bool EscrowSession::kept_relay_unknown() const {
    return std::any_of(state.kept.begin(), state.kept.end(), [this](const Attempt& a) {
        return a.relay_unknown && !(a.watch_only && replaceable(a));
    });
}

// An older signed payout of ours is in the network again, or the network takes it again
bool EscrowSession::kept_payout_back() {
    for(size_t i = state.kept.size(); i-- > 0;) {
        Attempt& saved = state.kept[i];
        if(!state.outcome.empty() && saved.path == state.attempt.path && saved.round == state.attempt.round) continue;
        PayoutState seen;
        try { seen = wallet.payout_state(saved.txids); }
        catch(const std::exception&) { continue; }
        const bool sent = seen == PayoutState::Missing;
        if(sent) {
            // Retry a previously acknowledged or uncertain payout while idle.
            // A cancelled first refusal is only watched for a later appearance.
            if(saved.watch_only || attempt_live()) continue;
            // Once settled this is only reached when that payout is gone too: ask about one we never got an answer for.
            if(!state.outcome.empty() && !(saved.relay_unknown && conflicts_with_every_payout(saved.inputs))) continue;
            if(!saved.relay_unknown && (i + 1 != state.kept.size() || kept_relay_unknown())) continue;
            std::vector<std::string> ids;
            const Relay result = submit_payout(saved, ids);
            if(result == Relay::Rejected && saved.relay_unknown && replaceable(saved) && balance_current && state.balance >= saved.total) {
                saved.watch_only = true; // from now on like a cancelled one
                dirty = true;
                if(state.outcome.empty() && !kept_relay_unknown()) revise(saved, {});
            }
            if(result != Relay::Sent) continue;
        }
        const Attempt back = saved;
        if(state.attempt.step == Step::NeedSubmit || (!state.outcome.empty() && !is_opener())) keep(state.attempt); // may still win
        state.attempt = back;
        payout_visible = true;
        state.nonces_used = true;
        state.last_error.clear();
        settle(back.path, back.winner, back.txids);
        if(seen == PayoutState::Final) state.final = true;
        revise(back, back.txids);
        if(sent) commit_wallet("submit");
        return true;
    }
    return false;
}

std::vector<Payout> EscrowSession::payouts(const Attempt& a) const {
    return escrow_payouts(terms, a.path, a.winner, a.total, policy.arbiter_fee_always);
}

// Empty if the transaction pays exactly what the terms say
std::string EscrowSession::check_payout(const Attempt& a, const TxSummary& tx) const {
    std::vector<Payout> expected = payouts(a), actual = tx.outputs;
    if(tx.fee == 0 || tx.fee > policy.max_network_fee || tx.fee >= expected[0].amount) return "network_fee";
    if(tx.change > 0 && !tx.change_is_ours) return "foreign_change";
    expected[0].amount -= tx.fee;
    if(actual.size() != expected.size()) return "outputs";
    auto order = [](const Payout& x, const Payout& y) { return std::tie(x.address, x.amount) < std::tie(y.address, y.amount); };
    std::sort(expected.begin(), expected.end(), order);
    std::sort(actual.begin(), actual.end(), order);
    for(size_t i = 0; i < expected.size(); ++i) {
        if(actual[i].address != expected[i].address) return "wrong_address";
        if(actual[i].amount != expected[i].amount) return "wrong_amount";
    }
    if(tx.inputs.empty()) return "unreadable_tx";
    return conflicts_with_every_payout(tx.inputs) ? "" : "other_deposit";
}

//-----------------------------------------------------------------------------
// Input

std::vector<EscrowMessage> EscrowSession::start() {
    guard();
    if(state.started) return resend();
    out.clear();
    state.started = true;
    progress();
    advance();
    return take_messages();
}

std::vector<EscrowMessage> EscrowSession::on_message(const EscrowMessage& message, const std::string& authenticated_sender) {
    guard();
    out.clear();
    auto reject = [this](EscrowReceipt reason) { receipt = reason; return take_messages(); };

    if(message.version != escrow_message_version || message.order_id != terms.order_id) return reject(EscrowReceipt::NotForUs);
    EscrowRole from = self;
    for(EscrowRole peer : peers()) if(id_of(peer) == authenticated_sender) from = peer;
    if(from == self || message.sender_id != authenticated_sender) return reject(EscrowReceipt::NotParticipant);
    if(message.terms_hash != hash) {
        alert("terms_mismatch", from);
        return reject(EscrowReceipt::WrongTerms);
    }
    try { check_payload(message); } catch(const std::exception&) { return reject(EscrowReceipt::Malformed); }

    EscrowPath path = EscrowPath::Release;
    std::string part;
    const bool payout = split_type(message.type, path, part);
    if(payout) {
        const bool opening = part == "open" || part == "tx";
        const bool allowed = opening ? from == opener_of(path)
            : path == EscrowPath::Ruling ? from != EscrowRole::Arbiter
            : from == (path == EscrowPath::Release ? EscrowRole::Seller : EscrowRole::Buyer);
        if(!allowed || (path == EscrowPath::Ruling && terms.mode == EscrowMode::TwoOfTwo)) return reject(EscrowReceipt::WrongRole);
    } else if(message.type == "dispute.open" && (from == EscrowRole::Arbiter || terms.mode == EscrowMode::TwoOfTwo)) return reject(EscrowReceipt::WrongRole);

    if(!state.outcome.empty() && !is_setup(message.type) && part != "revised") {
        // Whoever is still waiting has missed how it ended. "done", "reject" and "revised" are never answered.
        for(EscrowPath ended : all_paths) for(const char * word : { "done", "revised" }) {
            const Slot * slot = mine(type_of(ended, word));
            if(slot && (!payout || (part != "done" && part != "reject"))) out.push_back(this->message(type_of(ended, word), *slot));
        }
        return reject(EscrowReceipt::Stale);
    }

    const std::string key = slot_key(message.type, message.round);
    if(const Slot * known = got(key, from)) {
        if(message.round < known->round) return reject(EscrowReceipt::Stale);
        if(message.round == known->round && message.payload == known->payload) {
            // The sender is still waiting, so our answer got lost
            if(message.type == "setup.ready" && mine("setup.ready#0")) out.push_back(this->message("setup.ack", { 0, "ok" }));
            if(payout && (part == "open" || part == "tx")) {
                const Slot * slot = mine(type_of(path, "reject"));
                if(slot && slot->round == message.round) out.push_back(this->message(type_of(path, "reject"), *slot));
                slot = mine(type_of(path, "revised"));
                if(slot && parse_revised(slot->payload).round >= message.round) out.push_back(this->message(type_of(path, "revised"), *slot));
            }
            return reject(EscrowReceipt::Duplicate);
        }
        if(message.round == known->round) {
            alert("conflict:" + message.type, from);
            const Attempt& a = state.attempt;
            if(!mine("setup.ready#0")) halt("conflict:" + message.type, from);
            else if(payout && part != "revised" && state.outcome.empty()) {
                // Only this attempt stops. Halting for good would let one side lock the money.
                if(attempt_live() && a.step != Step::NeedSubmit && a.path == path && a.round == message.round) refuse("conflict", !is_opener());
                else if(part == "open") state.handled[path_name(path)] = std::max(state.handled[path_name(path)], message.round);
                dirty = true;
            }
            return reject(EscrowReceipt::Conflict);
        }
    }
    state.received[key + "@" + role_name(from)] = Slot { message.round, message.payload };
    progress();
    flush();
    receipt = EscrowReceipt::Accepted;
    if(part == "revised") review_outcome();
    advance();
    return take_messages();
}

std::vector<EscrowMessage> EscrowSession::poll() {
    guard();
    out.clear();
    if(!state.started || state.halted) return {};
    // Until final, watch for eviction or a reorg. Only retry a payout that is still relayable.
    if(!state.outcome.empty() && !state.final && !state.attempt.signed_tx.empty() && !is_opener()) {
        auto& a = state.attempt;
        PayoutState seen = PayoutState::Missing;
        if(try_wallet("payout_state", [&] { seen = wallet.payout_state(a.txids); })) {
            payout_visible = seen != PayoutState::Missing;
            if(seen == PayoutState::Final) { state.final = true; progress(); }
            if(*payout_visible) {
                if(state.last_error == "submit" || state.last_error == "unlocked_balance") {
                    state.last_error.clear();
                    dirty = true;
                }
            } else {
                std::vector<std::string> ids;
                if(!a.watch_only && submit_payout(a, ids) == Relay::Sent) {
                    payout_visible = true;
                    commit_wallet("submit");
                } else {
                    refresh_balance();
                    if(kept_payout_back()) return take_messages();
                }
            }
        } else if(a.relay_unknown) payout_visible.reset();
        return take_messages();
    }
    review_outcome();
    if(!state.outcome.empty()) return take_messages();
    if(mine("setup.ready#0")) refresh_balance();
    if(kept_payout_back()) return take_messages();
    advance();
    return take_messages();
}

// A crash can come between our state and the outbox at any step, so nothing we sent may be missing
// here only because we went on since. The caller skips what it still has.
std::vector<EscrowMessage> EscrowSession::resend() const {
    guard();
    std::vector<EscrowMessage> list;
    if(!state.started || state.halted) return list;
    auto add = [&](const std::string& type) { if(const Slot * slot = mine(type)) list.push_back(message(type, *slot)); };
    if(!state.outcome.empty()) {
        for(EscrowPath path : all_paths) { add(type_of(path, "done")); add(type_of(path, "revised")); } // the others cannot finish without it
        return list;
    }
    for(int round = 0; round <= max_kex_round; ++round) {
        if(const Slot * slot = mine("setup.kex#" + std::to_string(round))) list.push_back(message("setup.kex", *slot));
    }
    for(const char * type : { "setup.address", "setup.ready" }) {
        if(const Slot * slot = mine(slot_key(type, 0))) list.push_back(message(type, *slot));
    }
    if(!state.setup_done) return list;
    if(terms.mode == EscrowMode::TwoOfThree && !got("ruling.open", EscrowRole::Arbiter)) add("dispute.open");
    const Attempt& a = state.attempt;
    if(a.step == Step::WaitPeer) add(type_of(a.path, is_opener() ? "open" : "info"));
    // Also for attempts we dropped: the other side may have completed them, then the answer is "done"
    for(EscrowPath path : all_paths) { add(type_of(path, "tx")); add(type_of(path, "reject")); add(type_of(path, "revised")); }
    return list;
}

//-----------------------------------------------------------------------------
// User decisions

bool EscrowSession::ruling_blocked(EscrowRole winner) const {
    return state.ruled_for >= 0 && state.ruled_for != static_cast<int>(winner) && clock() - state.ruled_at <= policy.stall_after;
}

// What every user decision about the money needs
void EscrowSession::require_open() const {
    if(state.halted) throw EscrowError("halted");
    if(!state.setup_done) throw EscrowError("setup_not_finished");
    if(!state.outcome.empty()) throw EscrowError("already_settled");
}

void EscrowSession::begin(EscrowPath path, EscrowRole winner, bool leave_surplus) {
    guard();
    require_open();
    const Attempt& active = state.attempt;
    if(active.step == Step::NeedSubmit || kept_relay_unknown()) throw EscrowError("payout_already_signed");
    if(attempt_live() && active.path == EscrowPath::Ruling && self != EscrowRole::Arbiter) throw EscrowError("ruling_in_progress");
    if(path != EscrowPath::Ruling && !state.kept.empty()) throw EscrowError("payout_lost"); // the other side signs again, the same way
    // The first winner may still complete the transaction it got
    if(path == EscrowPath::Ruling && ruling_blocked(winner)) throw EscrowError("payout_already_sent");
    out.clear();
    refresh_balance(true);
    if(state.balance == 0 || (state.balance < terms.amount && winner == EscrowRole::Seller)) throw EscrowError("not_funded");
    // Nothing can be paid out once this is settled, so wait for it. Not for a ruling: the losing side could
    // go on sending small amounts. A refund asks the buyer, see advance_cosigner().
    if(path == EscrowPath::Release && !leave_surplus && locked >= min_surplus) throw EscrowError("deposit_still_arriving");
    Attempt a;
    a.path = path;
    const Slot * last = mine(type_of(path, "open"));
    a.round = std::max(last ? last->round : 0, active.path == path ? active.round : 0) + 1;
    if(path != EscrowPath::Ruling) {
        const EscrowPath opposite = path == EscrowPath::Release ? EscrowPath::Refund : EscrowPath::Release;
        const Slot * theirs = got(type_of(opposite, "open"), opener_of(opposite));
        if(theirs) {
            a.seen = theirs->round;
            state.handled[path_name(opposite)] = std::max(state.handled[path_name(opposite)], theirs->round);
        }
    }
    a.winner = winner;
    a.total = state.balance;
    if(state.balance > terms.amount && (leave_surplus || state.balance - terms.amount < min_surplus)) a.total = terms.amount;
    a.step = Step::NeedExport;
    state.attempt = a;
    if(state.last_error == "create_payout") state.last_error.clear();
    progress();
    flush();
    advance();
}

std::vector<EscrowMessage> EscrowSession::approve_release(bool leave_surplus) {
    if(self != EscrowRole::Buyer) throw EscrowError("not_allowed");
    begin(EscrowPath::Release, EscrowRole::Seller, leave_surplus);
    return take_messages();
}

std::vector<EscrowMessage> EscrowSession::request_refund(bool leave_surplus) {
    if(self != EscrowRole::Seller) throw EscrowError("not_allowed");
    begin(EscrowPath::Refund, EscrowRole::Buyer, leave_surplus);
    return take_messages();
}

std::vector<EscrowMessage> EscrowSession::open_dispute(const std::string& reason) {
    guard();
    if(self == EscrowRole::Arbiter || terms.mode == EscrowMode::TwoOfTwo) throw EscrowError("not_allowed");
    require_open();
    if(state.balance == 0) throw EscrowError("not_funded");
    if(own_payout_lost()) throw EscrowError("payout_lost"); // it could not be disputed while it was paid either
    if(mine("dispute.open")) throw EscrowError("dispute_already_open");
    if(reason.size() > max_reason) throw EscrowError("bad_reason");
    std::string payload;
    try { payload = json { { "reason", reason } }.dump(); } catch(const json::exception&) { throw EscrowError("bad_reason"); }
    out.clear();
    send("dispute.open", 0, payload);
    advance();
    return take_messages();
}

std::vector<EscrowMessage> EscrowSession::rule_dispute(EscrowRole winner, bool leave_surplus) {
    if(self != EscrowRole::Arbiter || winner == EscrowRole::Arbiter) throw EscrowError("not_allowed");
    if(!dispute_known()) throw EscrowError("no_dispute");
    begin(EscrowPath::Ruling, winner, leave_surplus);
    return take_messages();
}

std::vector<EscrowMessage> EscrowSession::confirm_ruling() {
    guard();
    if(state.attempt.step != Step::NeedConfirm) throw EscrowError("nothing_to_confirm");
    out.clear();
    if(state.attempt.surplus == 1) state.attempt.surplus = 2;
    state.attempt.step = Step::NeedExport;
    progress();
    advance();
    return take_messages();
}

std::vector<EscrowMessage> EscrowSession::cancel_attempt() {
    guard();
    const bool submitting = state.attempt.step == Step::NeedSubmit;
    if(submitting && !can_replace(true)) throw EscrowError("payout_already_signed");
    if(submitting || payout_lost()) { // since the last poll() it may have come back, or the money may be gone
        if(!recheck_rejected_payout(true)) throw EscrowError("nothing_to_cancel");
        out.clear();
        state.attempt.watch_only = true;
        keep(state.attempt);
        const Attempt lost = state.attempt;
        state.outcome.clear();
        state.txids.clear();
        refuse("", false);
        state.attempt.tx.clear();
        state.attempt.signed_tx.clear();
        state.attempt.inputs.clear();
        revise(lost, {});
        advance();
        return take_messages();
    }
    if(!attempt_live() || !state.outcome.empty()) throw EscrowError("nothing_to_cancel");
    out.clear();
    refuse("cancelled", !is_opener());
    advance();
    return take_messages();
}

//-----------------------------------------------------------------------------
// Status

std::string EscrowSession::dispute_reason() const {
    const Slot * slot = got("dispute.open", EscrowRole::Buyer);
    if(!slot) slot = got("dispute.open", EscrowRole::Seller);
    if(!slot) slot = mine("dispute.open");
    return slot ? json::parse(slot->payload).at("reason").get<std::string>() : "";
}

// Our signature for the other side is out. It stays valid whatever is said or started later.
bool EscrowSession::signed_away() const {
    return (self == EscrowRole::Seller && mine("refund.tx")) || (self == EscrowRole::Buyer && mine("release.tx"));
}

bool EscrowSession::safe_to_pay() const {
    if(!state.setup_done || state.halted || !state.outcome.empty() || !everyone_ready() || attempt_live() || dispute_known()) return false;
    if(!balance_current || locked || state.funded) return false;
    for(const auto& entry : state.alerts) if(entry.code.compare(0, 15, "conflict:setup.") == 0) return false;
    // A signed payout does not cover money that arrives after it
    for(EscrowPath path : all_paths) if(mine(type_of(path, "tx")) || got(type_of(path, "tx"), opener_of(path))) return false;
    return true;
}

EscrowStatus EscrowSession::status() const {
    EscrowStatus s;
    s.balance = state.balance;
    s.last_progress = state.last_progress;
    s.last_error = state.last_error;
    s.outcome = state.outcome;
    s.txids = state.txids;
    s.alerts = state.alerts;
    if(terms.mode == EscrowMode::TwoOfTwo) s.warning = "2-of-2: buyer and seller must both sign. If either side disappears or refuses, "
        "the money is locked forever and nobody can recover it.";
    if(safe_to_pay()) s.deposit_address = state.address;

    auto names = [&s] {
        std::string text;
        for(EscrowRole role : s.waiting_on) text += (text.empty() ? "the " : " and the ") + std::string(role_name(role));
        return text;
    };
    auto missing = [&](const std::string& slot) {
        for(EscrowRole peer : peers()) if(!got(slot, peer) && !(slot == "setup.ready#0" && got("setup.ack#0", peer))) s.waiting_on.push_back(peer);
    };
    const Attempt& a = state.attempt;
    bool can_stall = true;

    // Payouts between the other two participants, as they report them
    std::string observed;
    bool ruled_against_us = false, only_a_claim = false, taken_back = false;
    for(EscrowPath path : all_paths) {
        const Slot * open = got(type_of(path, "open"), opener_of(path));
        if(!open) continue;
        const EscrowRole winner = parse_open(path, open->payload).winner;
        if(winner == self) continue;
        if(path == EscrowPath::Ruling) ruled_against_us = true;
        if(peers().size() < 2) continue;
        const Slot * tx = got(type_of(path, "tx"), opener_of(path));
        const Report said = report(path, winner);
        const bool lost = said.word == Report::Lost;
        // The one that was paid need not be the last one proposed. Only a ruling can change its winner in between.
        if(lost ? observed.empty() && balance_current && escrow_empty() : said.word == Report::Paid
            && (path != EscrowPath::Ruling || tx->round == open->round || got(type_of(path, "revised"), winner))) {
            observed = path_name(path);
            if(path == EscrowPath::Ruling) observed += std::string(":") + role_name(winner);
            s.txids = said.txids;
            taken_back = lost;
        }
    }

    const bool emptied = escrow_empty();
    // We missed the ruling itself. The winner's word counts only once the money is really gone,
    // and before the deposit there was none.
    if(observed.empty() && state.funded && emptied) for(EscrowRole winner : { EscrowRole::Buyer, EscrowRole::Seller }) {
        const Slot * done = winner == self ? nullptr : got("ruling.done", winner);
        if(!done) continue;
        observed = std::string("ruling:") + role_name(winner);
        s.txids = parse_done(done->payload);
        only_a_claim = true; // nobody else confirms it, and the money may come back: keep watching
    }

    const std::string unverified = "We can’t confirm the payout yet. Keep neroshop open to retry the same transaction.";
    const std::string incomplete = "This order’s payout records from an earlier version are incomplete, so it isn’t safe to sign a new payout. ";
    const std::string retrying = "Keep neroshop open to retry the original.", watching = "We’ll keep checking the original.";
    const auto sending = [&] {
        std::string text;
        if(can_replace(true)) text = "The Monero node rejected the payout. You can cancel and ask for a new fee.";
        else if(balance_current && emptied) text = "The money has left the escrow. Check your wallet and contact the other party.";
        else if(a.watch_only) text = "The Monero node rejected the payout. We’ll keep checking for it.";
        else if(a.relay_unknown) text = a.relay_rejected && !payout_history_complete() ? incomplete + retrying : unverified;
        else text = "Waiting to send the signed payout.";
        if(self == EscrowRole::Seller) text += " Do not ship.";
        return text;
    };
    if(state.halted) {
        s.phase = EscrowPhase::Halted;
        s.text = "Stopped during setup, before any payment address was shown. Do not pay. Start a new order.";
        can_stall = false;
    } else if(!state.started) {
        s.text = "Not started. Do not send any money.";
        can_stall = false;
    } else if(!state.outcome.empty() && !is_opener() && !state.final && !a.signed_tx.empty() && payout_visible == false) {
        s.phase = EscrowPhase::Broadcasting;
        s.text = sending();
        can_stall = false;
    } else if(!state.outcome.empty() || (!observed.empty() && (a.step != Step::NeedSubmit || a.watch_only || state.last_error == "submit"))) {
        s.phase = EscrowPhase::Settled;
        if(state.outcome.empty()) {
            s.outcome = observed;
            s.text = only_a_claim ? "One participant reports a payout. This wallet has not verified it. Check your own wallet before you rely on it."
                : "Settled, as reported by the other participants. This wallet does not track confirmations. Nothing else to do here.";
        } else if(is_opener()) s.text = "Settled. The recipient reports that the payout was sent. This wallet does not track confirmations. Nothing else to do here.";
        else if(state.final) s.text = "Settled on chain";
        else {
            s.text = "Waiting for 10 confirmations.";
            if(self == EscrowRole::Seller) s.text += " Do not ship yet.";
        }
        s.finished = state.outcome.empty() ? a.step != Step::NeedSubmit && !only_a_claim : is_opener() || state.final; // keep trying to send ours
        // The receiving side says "lost" and our wallet says "gone": keep looking until one of them is certainly out of date
        if(!state.outcome.empty() && is_opener() && !state.final) taken_back = report(a.path, a.winner).word == Report::Lost;
        if(taken_back && clock() - state.last_progress <= policy.stall_after) s.finished = false;
        s.deposit_address.clear();
        can_stall = false;
    } else if(!state.setup_done) {
        if(state.address.empty()) {
            s.phase = EscrowPhase::KeyExchange;
            if(state.kex_round >= 0) missing("setup.kex#" + std::to_string(state.kex_round));
            s.text = "Creating the shared wallet";
        } else {
            s.phase = EscrowPhase::AddressCheck;
            missing("setup.address#0");
            if(s.waiting_on.empty()) missing("setup.ready#0");
            s.text = "Checking that everyone has the same escrow address";
        }
        if(!s.waiting_on.empty()) s.text += ", waiting for " + names();
        s.text += ". Do not pay yet.";
    } else if(a.step == Step::NeedSubmit) {
        s.phase = EscrowPhase::Broadcasting;
        s.text = sending();
        can_stall = false;
    } else if(attempt_live()) {
        s.phase = a.path == EscrowPath::Release ? EscrowPhase::Releasing : a.path == EscrowPath::Refund ? EscrowPhase::Refunding : EscrowPhase::Ruling;
        s.text = a.path == EscrowPath::Release ? "Releasing the money to the seller" : a.path == EscrowPath::Refund ? "Refunding the buyer"
            : std::string("The arbiter ruled for the ") + role_name(a.winner);
        s.needs_confirmation = a.step == Step::NeedConfirm;
        if(s.needs_confirmation && a.surplus == 1) s.text += locked >= min_surplus
            ? ", but a payment is still arriving and would stay behind for good. Cancel and ask for a new payout in 20 minutes, or confirm to accept that."
            : ", but this payout does not move everything in escrow, and the rest would be stuck there for good. Cancel and ask for a new payout, or confirm to accept that.";
        else if(s.needs_confirmation) s.text += ", but your app has not seen a dispute for this order. Confirm only if you accept the ruling and the arbiter fee.";
        if(a.step == Step::WaitPeer || a.step == Step::WaitDone) {
            s.waiting_on = { is_opener() ? a.winner : opener_of(a.path) };
            s.text += ", waiting for " + names();
        } else if(a.step == Step::NeedExport && a.total > state.balance) s.text += ", waiting for the escrow wallet to sync";
    } else if(ruled_against_us) {
        s.phase = EscrowPhase::Ruling;
        s.text = "The arbiter ruled for the other side, so this payout goes to them";
        can_stall = false;
    } else if(state.funded && emptied) {
        s.phase = EscrowPhase::DepositMissing;
        s.text = "The money has left the escrow. Check your wallet and contact the other party.";
        if(self == EscrowRole::Seller) s.text += " Do not ship.";
    } else if(kept_relay_unknown()) {
        s.phase = EscrowPhase::Broadcasting;
        const bool retry = std::any_of(state.kept.begin(), state.kept.end(), [](const Attempt& old) { return old.relay_unknown && !old.watch_only; });
        s.text = !payout_history_complete() ? incomplete + (retry ? retrying : watching) : retry ? unverified : "We can’t confirm the original payout yet. We’ll keep checking for it.";
        if(self == EscrowRole::Seller) s.text += " Do not ship.";
        can_stall = false;
    } else if(dispute_known()) {
        s.phase = EscrowPhase::Disputed;
        if(self != EscrowRole::Arbiter) s.waiting_on = { EscrowRole::Arbiter };
        s.text = self == EscrowRole::Arbiter ? "Dispute open, your decision is needed. Rule for the buyer or for the seller." : "Dispute open, waiting for the arbiter";
    } else if(!state.kept.empty()) {
        const EscrowRole signer = opener_of(state.kept.back().path);
        s.phase = EscrowPhase::Broadcasting;
        s.waiting_on = { signer };
        s.text = std::string("The original payout could still go through. Waiting for the ") + role_name(signer) + " to sign again.";
        if(self == EscrowRole::Seller) s.text += " Do not ship.";
    } else if(signed_away()) {
        s.phase = EscrowPhase::SignedAway;
        s.text = "Paid into escrow";
    } else if(state.funded && state.balance < terms.amount) {
        s.phase = EscrowPhase::DepositMissing;
        s.text = "Your wallet no longer sees the full payment in escrow. Do not ship or pay again. Wait, and if this stays, ask the other side.";
    } else if(state.funded) {
        s.phase = EscrowPhase::Funded;
        if(self != EscrowRole::Buyer) s.waiting_on = { EscrowRole::Buyer };
        s.text = self == EscrowRole::Buyer ? "Paid into escrow. Release the money after the order arrives."
            : "Paid into escrow, waiting for the buyer to release the money";
        can_stall = false;
    } else {
        s.phase = state.balance > 0 ? EscrowPhase::PartlyFunded : EscrowPhase::AwaitingDeposit;
        if(self != EscrowRole::Buyer) s.waiting_on = { EscrowRole::Buyer };
        s.text = state.balance > 0 ? "The deposit is too small so far, the rest of the price is still missing" : "Waiting for the deposit";
    }
    if((!balance_current || locked) && (s.phase == EscrowPhase::AwaitingDeposit || s.phase == EscrowPhase::PartlyFunded || s.phase == EscrowPhase::Funded)) {
        s.text = balance_current ? "A payment is awaiting confirmation. Do not pay again or ship yet."
            : "Waiting for the escrow wallet to sync. Do not pay or ship yet.";
        s.waiting_on.clear();
        can_stall = false;
    }
    if(s.phase == EscrowPhase::Broadcasting && s.last_error == "submit")
        s.last_error.clear(); // the card already explains the payout state
    if(signed_away() && s.phase != EscrowPhase::Settled) {
        if(s.text.back() != '.') s.text += ".";
        s.text += self == EscrowRole::Seller ? " You signed a refund. The buyer can complete it at any time, even after saying otherwise. Do not ship."
            : " You signed a release. The seller can complete it at any time.";
    }
    bool reported_lost = false;
    if(state.outcome.empty() && s.phase != EscrowPhase::Settled && !attempt_live() && !emptied) for(EscrowPath path : all_paths) {
        for(EscrowRole winner : { EscrowRole::Buyer, EscrowRole::Seller }) if(winner != self && report(path, winner).word == Report::Lost) {
            reported_lost = true;
            if(s.text.back() != '.') s.text += ".";
            s.text += std::string(" The ") + role_name(winner) + " couldn’t confirm the original " + path_name(path) + " payout.";
            if(opener_of(path) == self) s.text += " Sign it again to use the current network fee. The original transaction could still go through.";
            if(path == EscrowPath::Release && self == EscrowRole::Buyer) s.text += " Do not sign again if you have sent more money to the escrow since you first signed.";
        }
    }
    if(self == EscrowRole::Seller && ruled_against_us && s.phase == EscrowPhase::Releasing) s.text += ". The arbiter ruled for the other side meanwhile. Do not ship.";
    s.may_ship = self == EscrowRole::Seller && state.setup_done && !state.halted && state.last_error.empty() && !signed_away() && (s.outcome == "release" ? s.finished :
        s.outcome.empty() && state.kept.empty() && balance_current && !locked && state.balance >= terms.amount && !dispute_known() && !ruled_against_us &&
        (s.phase == EscrowPhase::Funded || s.phase == EscrowPhase::Releasing));
    if(can_stall && clock() - state.last_progress > policy.stall_after) {
        s.stalled = true;
        if(s.text.back() != '.') s.text += ".";
        s.text += " No progress for a long time, ask the others to open neroshop.";
        if(state.setup_done && terms.mode == EscrowMode::TwoOfTwo) s.text += " Without the other side the money cannot be moved.";
        else if(!state.setup_done) s.text += " No money is at risk, the order can be dropped.";
    }

    // Phase alone cannot distinguish a participant in a ruling from an observer,
    // or a failed first broadcast from a retry of a completed payout.
    const bool active = state.setup_done && !state.halted && s.outcome.empty();
    const bool money = active && balance_current && state.balance > 0 && state.last_error != "unlocked_balance";
    const bool dispute = money && self != EscrowRole::Arbiter && terms.mode == EscrowMode::TwoOfThree
        && !dispute_known() && s.phase != EscrowPhase::Ruling && !own_payout_lost();
    if(dispute) {
        s.actions.emplace_back("dispute");
        if(s.stalled) s.text += " You can open a dispute.";
    }
    if((active && attempt_live() && (a.step != Step::NeedSubmit || can_replace(true))) || payout_lost()) s.actions.emplace_back("cancel");
    if(money && a.step != Step::NeedSubmit && !kept_relay_unknown()) {
        if(self == EscrowRole::Arbiter && dispute_known()) {
            if(!ruling_blocked(EscrowRole::Buyer)) s.actions.emplace_back("rule_buyer");
            if(state.balance >= terms.amount && !ruling_blocked(EscrowRole::Seller)) s.actions.emplace_back("rule_seller");
        } else if(state.kept.empty() && (!attempt_live() || a.path != EscrowPath::Ruling)) {
            if(self == EscrowRole::Buyer && s.phase != EscrowPhase::Releasing && state.balance >= terms.amount && locked < min_surplus)
                s.actions.emplace_back("release");
            if(self == EscrowRole::Seller && s.phase != EscrowPhase::Refunding) s.actions.emplace_back("refund");
        }
    }
    // A funded order can still carry a warning. Never replace it with a short instruction.
    if(s.outcome == "ruling:buyer" || s.outcome == "ruling:seller" ||
        (s.phase == EscrowPhase::Broadcasting && a.path == EscrowPath::Ruling)) s.hint = "ruling";
    else if(!reported_lost && s.may_ship && s.outcome.empty()) s.hint = "ship";
    else if(!reported_lost && s.phase == EscrowPhase::Funded && self == EscrowRole::Buyer && balance_current && !locked)
        s.hint = "release";
    return s;
}

}
