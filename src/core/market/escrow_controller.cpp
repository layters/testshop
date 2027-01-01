// EscrowController: everything around the sessions. In this file, in this order: the database,
// outgoing messages (seal, queue, repeat), sessions, the actions of the user, incoming
// messages (offer, accept, join, then the session's own), poll() and the list for the window.

#include "escrow_controller.hpp"
#include "escrow_text.hpp"

#include "../tools/base64.hpp"

#include <openssl/evp.h>

#include <algorithm>
#include <array>
#include <ctime>
#include <filesystem>
#include <set>
#include <stdexcept>
#include <tuple>
#include <utility>

#ifndef _WIN32
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace neroshop {

// Negotiation types handled here; every other type goes to the session
static const std::string TYPE_OFFER = "offer", TYPE_ACCEPT = "accept", TYPE_JOIN = "join", TYPE_DECLINE = "decline";
static const std::string TYPE_ACK = "ack"; // payload: digest of the message that arrived

static std::string escrow_digest(const std::string& text) {
    unsigned char out[EVP_MAX_MD_SIZE];
    unsigned int length = 0;
    if(EVP_Digest(text.data(), text.size(), out, &length, EVP_sha256(), nullptr) != 1) throw std::runtime_error("sha256 failed");
    return base64_encode(std::string(reinterpret_cast<const char *>(out), length));
}

struct EscrowController::Row {
    EscrowTerms terms;
    EscrowRole role = EscrowRole::Buyer;
    std::string stage;
    nlohmann::json keys = nlohmann::json::object(); // user id -> RSA public key from a signed message
    std::string offer;   // the buyer's signed offer envelope
    std::string blob;    // session state, base64
    std::string state, address, alarm, error, notice, phase;
    std::string warning; // like notice, but it stays
    bool confirm = false, done = false;
    bool finished() const { return done || !alarm.empty() || stage == "declined"; }
    auto outcome() const { return std::tie(blob, state, address, alarm, error, notice, phase, confirm, done); } // what drive() sets
};

EscrowController::EscrowController(sqlite3 * database, EscrowIdentity& identity, EscrowTransport& transport,
    EscrowSessionFactory factory, bool enabled, const EscrowArbiter& trusted_arbiter, EscrowClock clock, const EscrowLimits& limits)
    : database(database), identity(identity), transport(transport), factory(std::move(factory)), enabled(enabled),
      trusted(trusted_arbiter), clock(clock ? std::move(clock) : [] { return static_cast<int64_t>(std::time(nullptr)); }), limits(limits) {
    // A step has to be on the disk before the wallet file changes or a message leaves. In the default
    // modes SQLite may lose the last transaction in a power cut.
    execute("PRAGMA synchronous = EXTRA;");
    execute("PRAGMA fullfsync = ON;"); // macOS
    // New tables only, so an existing database keeps working with old and new builds
    execute("CREATE TABLE IF NOT EXISTS escrow_session(order_id TEXT NOT NULL, buyer_id TEXT NOT NULL, user_id TEXT NOT NULL, role INTEGER NOT NULL, "
        "stage TEXT NOT NULL, terms TEXT NOT NULL, keys TEXT NOT NULL, offer TEXT NOT NULL, session TEXT NOT NULL, "
        "state TEXT NOT NULL, address TEXT NOT NULL, alarm TEXT NOT NULL, error TEXT NOT NULL, notice TEXT NOT NULL, confirm INTEGER NOT NULL, "
        "done INTEGER NOT NULL, warning TEXT NOT NULL, phase TEXT NOT NULL, PRIMARY KEY(order_id, buyer_id, user_id));");
    execute("CREATE TABLE IF NOT EXISTS escrow_payout(order_id TEXT NOT NULL, buyer_id TEXT NOT NULL, user_id TEXT NOT NULL, address TEXT NOT NULL, "
        "PRIMARY KEY(order_id, buyer_id, user_id));");
    // One row per chunk. `slot` names the message so that a repeat is not queued twice.
    // delay 0: sent once (acknowledgements). Otherwise repeated until acknowledged or expired.
    execute("CREATE TABLE IF NOT EXISTS escrow_outbox(id INTEGER PRIMARY KEY AUTOINCREMENT, user_id TEXT NOT NULL, slot TEXT NOT NULL, "
        "recipient TEXT NOT NULL, digest TEXT NOT NULL, value TEXT NOT NULL, next_try INTEGER NOT NULL, delay INTEGER NOT NULL, "
        "fails INTEGER NOT NULL, acked INTEGER NOT NULL, expires INTEGER NOT NULL, "
        "renewals INTEGER NOT NULL, text TEXT NOT NULL, " // text: on the first chunk, what is needed to seal the message again
        "sent INTEGER NOT NULL);"); // when it last went out
    execute("CREATE INDEX IF NOT EXISTS escrow_outbox_due ON escrow_outbox(user_id, acked, next_try);");
    execute("CREATE INDEX IF NOT EXISTS escrow_outbox_slot ON escrow_outbox(user_id, slot);");
    execute("CREATE TABLE IF NOT EXISTS escrow_seen(user_id TEXT NOT NULL, dht_key TEXT NOT NULL, received INTEGER NOT NULL, "
        "PRIMARY KEY(user_id, dht_key));");
    execute("CREATE TABLE IF NOT EXISTS escrow_chunk(user_id TEXT NOT NULL, dht_key TEXT NOT NULL, value TEXT NOT NULL, "
        "message TEXT NOT NULL, owner TEXT NOT NULL, " // owner: the escrow it is tagged for, empty for strangers
        "received INTEGER NOT NULL, PRIMARY KEY(user_id, dht_key));");
}

bool EscrowController::available() const { return enabled && static_cast<bool>(factory); }

sqlite3 * open_escrow_database(const std::string& path) {
#ifndef _WIN32 // there the user's profile directory is private already
    // SQLite gives its journal the permissions of the database
    const int file = ::open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    const bool ok = file >= 0 && ::fchmod(file, 0600) == 0;
    if(file >= 0) ::close(file);
    if(!ok) throw std::runtime_error("Cannot open the escrow database. Do not pay or ship. Close other copies of neroshop and start it again.");
#endif
    sqlite3 * database = nullptr;
    if(sqlite3_open(path.c_str(), &database) != SQLITE_OK) {
        sqlite3_close(database);
        throw std::runtime_error("Cannot open the escrow database. Do not pay or ship. Close other copies of neroshop and start it again.");
    }
    return database;
}

bool has_stored_escrows(const std::string& path, const std::string& user_id) {
    std::error_code error;
    if(!std::filesystem::exists(path, error)) return static_cast<bool>(error);
    sqlite3 * database = nullptr;
    sqlite3_stmt * statement = nullptr;
    int code = sqlite3_open_v2(path.c_str(), &database, SQLITE_OPEN_READONLY, nullptr);
    if(code == SQLITE_OK) code = sqlite3_prepare_v2(database, "SELECT 1 FROM escrow_session WHERE user_id = ?1 LIMIT 1;", -1, &statement, nullptr);
    if(code == SQLITE_OK) code = sqlite3_bind_text(statement, 1, user_id.data(), user_id.size(), SQLITE_TRANSIENT);
    if(code == SQLITE_OK) code = sqlite3_step(statement);
    sqlite3_finalize(statement);
    sqlite3_close(database);
    return code != SQLITE_DONE;
}

std::vector<std::vector<std::string>> EscrowController::query(const std::string& sql, const std::vector<std::string>& args) {
    sqlite3_stmt * raw = nullptr;
    if(sqlite3_prepare_v2(database, sql.c_str(), -1, &raw, nullptr) != SQLITE_OK) throw std::runtime_error(sqlite3_errmsg(database));
    std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)> statement(raw, &sqlite3_finalize);
    for(size_t i = 0; i < args.size(); i++) {
        if(sqlite3_bind_text(raw, i + 1, args[i].data(), args[i].size(), SQLITE_TRANSIENT) != SQLITE_OK) throw std::runtime_error(sqlite3_errmsg(database));
    }
    std::vector<std::vector<std::string>> rows;
    int code;
    while((code = sqlite3_step(raw)) == SQLITE_ROW) {
        std::vector<std::string> row;
        for(int i = 0; i < sqlite3_column_count(raw); i++) {
            const unsigned char * text = sqlite3_column_text(raw, i);
            row.emplace_back(text ? reinterpret_cast<const char *>(text) : "", text ? sqlite3_column_bytes(raw, i) : 0);
        }
        rows.push_back(std::move(row));
    }
    if(code != SQLITE_DONE) throw std::runtime_error(sqlite3_errmsg(database));
    return rows;
}

void EscrowController::execute(const std::string& sql, const std::vector<std::string>& args) { query(sql, args); }

bool EscrowController::transaction(const std::function<void()>& work, std::string * error) {
    try {
        execute("SAVEPOINT escrow;");
        work();
        execute("RELEASE escrow;");
        return true;
    } catch(const std::exception& e) {
        sqlite3_exec(database, "ROLLBACK TO escrow; RELEASE escrow;", nullptr, nullptr, nullptr);
        if(error) *error = e.what();
        return false;
    }
}

std::string EscrowController::ref_of(const std::string& order_id, const std::string& buyer_id) const {
    return buyer_id == identity.id() ? order_id : order_id + "@" + buyer_id;
}

std::vector<std::string> EscrowController::split(const std::string& ref) {
    const size_t at = ref.rfind('@');
    if(at != std::string::npos) return { ref.substr(0, at), ref.substr(at + 1) };
    const auto rows = query("SELECT buyer_id FROM escrow_session WHERE order_id = ?1 AND user_id = ?2;", { ref, identity.id() });
    for(const auto& row : rows) if(row[0] == identity.id()) return { ref, row[0] };
    if(rows.size() != 1) return {};
    return { ref, rows[0][0] };
}

std::optional<EscrowController::Row> EscrowController::load(const std::string& ref) {
    const auto name = split(ref);
    if(name.empty()) return std::nullopt;
    auto rows = query("SELECT role, stage, terms, keys, offer, session, state, address, alarm, error, notice, confirm, done, warning, phase FROM escrow_session "
        "WHERE order_id = ?1 AND buyer_id = ?2 AND user_id = ?3;", { name[0], name[1], identity.id() });
    if(rows.empty()) return std::nullopt;
    const auto& c = rows[0];
    Row row;
    row.role = static_cast<EscrowRole>(std::stoi(c[0]));
    row.stage = c[1];
    row.terms = escrow_terms_from_json(nlohmann::json::parse(c[2]));
    row.keys = nlohmann::json::parse(c[3]);
    row.offer = c[4]; row.blob = c[5]; row.state = c[6]; row.address = c[7]; row.alarm = c[8]; row.error = c[9];
    row.notice = c[10]; row.confirm = (c[11] == "1"); row.done = (c[12] == "1"); row.warning = c[13]; row.phase = c[14];
    return row;
}

std::string EscrowController::escrow_buyer_key(const std::string& ref) {
    const auto row = load(ref);
    return row ? row->keys.value(row->terms.buyer_id, "") : "";
}

void EscrowController::save(const Row& row) {
    execute("INSERT OR REPLACE INTO escrow_session(order_id, buyer_id, user_id, role, stage, terms, keys, offer, session, state, address, alarm, error, notice, confirm, done, warning, phase) "
        "VALUES(?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9, ?10, ?11, ?12, ?13, ?14, ?15, ?16, ?17, ?18);",
        { row.terms.order_id, row.terms.buyer_id, identity.id(), std::to_string(static_cast<int>(row.role)), row.stage,
          escrow_terms_to_json(row.terms).dump(), row.keys.dump(), row.offer, row.blob, row.state, row.address, row.alarm, row.error, row.notice,
          row.confirm ? "1" : "0", row.done ? "1" : "0", row.warning, row.phase });
}

// Taken only when the user opens or accepts an escrow, and stored before it is used: another try
// or a restart gets the same address again. Unused ones would pile up, and a wallet restored
// from its seed only looks a limited number of addresses ahead.
std::string EscrowController::payout_address(const EscrowTerms& terms) {
    const auto stored = query("SELECT address FROM escrow_payout WHERE order_id = ?1 AND buyer_id = ?2 AND user_id = ?3;", { terms.order_id, terms.buyer_id, identity.id() });
    if(!stored.empty()) return stored[0][0];
    std::string address = direct ? direct_payout_address() : identity.payout_address(), last;
    // A wallet that was never saved hands out the same addresses again
    while(address != last && !query("SELECT 1 FROM escrow_payout WHERE user_id = ?1 AND address = ?2;", { identity.id(), address }).empty()) {
        last = address;
        address = identity.payout_address();
    }
    execute("INSERT INTO escrow_payout(order_id, buyer_id, user_id, address) VALUES(?1, ?2, ?3, ?4);", { terms.order_id, terms.buyer_id, identity.id(), address });
    return address;
}

static std::vector<std::string> participants(const EscrowTerms& terms) {
    std::vector<std::string> ids = { terms.buyer_id, terms.seller_id };
    if(terms.mode == EscrowMode::TwoOfThree) ids.push_back(terms.arbiter_id);
    return ids;
}

static bool is_participant(const EscrowTerms& terms, const std::string& id) {
    auto ids = participants(terms);
    return std::find(ids.begin(), ids.end(), id) != ids.end();
}

// The fee rule the buyer signed. Offers of older builds do not name one, they only charged for a ruling
static bool fee_always(const std::string& offer) {
    try {
        const auto terms = nlohmann::json::parse(nlohmann::json::parse(offer).at("payload").get<std::string>());
        return terms.value("arbiter_fee_always", false);
    } catch(const nlohmann::json::exception&) {
        return false;
    }
}

std::optional<EscrowController::Row> EscrowController::row_for(const EscrowMessage& message) {
    std::vector<Row> rows;
    for(const auto& found : query("SELECT buyer_id FROM escrow_session WHERE order_id = ?1 AND user_id = ?2;", { message.order_id, identity.id() })) {
        try {
            auto row = load(message.order_id + "@" + found[0]);
            if(row && is_participant(row->terms, message.sender_id)) rows.push_back(std::move(*row));
        } catch(const nlohmann::json::exception&) {} // a damaged row
    }
    if(rows.size() == 1) return rows[0];
    for(const auto& row : rows) { // one arbiter or seller in several escrows with this order id: the terms decide
        if(message.terms_hash == escrow_negotiation_hash(row.terms) || message.terms_hash == escrow_terms_hash(row.terms, fee_always(row.offer))) return row;
    }
    return std::nullopt;
}

static const char * const ARBITER_MISMATCH = "the arbiter or fee address in this offer is not the one configured here";
static const char * const FEE_MISMATCH = "the arbiter fee in this offer is not the one configured here";
static const char * const RULE_MISMATCH = "the buyer's version of neroshop has another rule for the arbiter fee, both need the same version";

// Why the seller or the arbiter cannot accept this offer here, empty if they can
static std::string refusal(const EscrowTerms& terms, const std::string& offer, const EscrowArbiter& trusted, const EscrowPolicy& policy) {
    if(terms.mode == EscrowMode::TwoOfThree) {
        if(trusted.id != terms.arbiter_id || trusted.fee_address != terms.arbiter_fee_address) return ARBITER_MISMATCH;
        // The session only knows the upper limit. Without this a buyer could offer the arbiter nothing
        if(terms.arbiter_fee != escrow_fee(terms.amount, trusted.fee_basis_points)) return FEE_MISMATCH;
    }
    // The sessions would refuse to talk to each other, better say so now
    if(fee_always(offer) != policy.arbiter_fee_always) return RULE_MISMATCH;
    return "";
}

// The rules of the session, applied before anybody agrees to terms it would refuse.
// Payout addresses may still be missing at this point.
static bool acceptable(EscrowTerms terms, const EscrowPolicy& policy) {
    if((terms.order_id + terms.buyer_id).find('@') != std::string::npos) return false; // see EscrowRecord
    if(terms.buyer_refund.empty()) terms.buyer_refund = "(buyer)";
    if(terms.seller_payout.empty()) terms.seller_payout = "(seller)";
    try {
        validate_escrow_terms(terms, policy);
        return true;
    } catch(const EscrowError&) {
        return false;
    }
}
// Nobody could be answered with a broken key
static bool usable_key(const std::string& public_key) {
    try {
        escrow_seal(public_key, "", "test");
        return true;
    } catch(const std::exception&) {
        return false;
    }
}
static const char * const BAD_TERMS = "Escrow cannot be used for this order: the amount is too small, or the arbiter fee or an address is not accepted. No money has moved.";

static std::string slot_of(const EscrowTerms& terms, const EscrowMessage& message, const std::string& recipient) {
    return escrow_digest(nlohmann::json{ terms.order_id, terms.buyer_id, recipient, message.type, message.round, message.payload }.dump());
}

//-----------------------------------------------------------------------------
// Outgoing messages

// Encrypts a signed message and stores its chunks for flush()
void EscrowController::seal(const std::string& slot, const std::string& recipient, const std::string& text, int64_t delay, int renewals) {
    const auto parts = nlohmann::json::parse(text);
    const std::string blob = escrow_seal(parts.at("key").get<std::string>(), recipient, parts.at("envelope").get<std::string>());
    bool first = delay > 0; // acknowledgements are never renewed
    for(const auto& value : escrow_split(blob, escrow_mailbox(recipient), transport.now(), transport.expiration(), parts.at("secret").get<std::string>())) {
        execute("INSERT INTO escrow_outbox(user_id, slot, recipient, digest, value, next_try, delay, fails, acked, expires, renewals, text, sent) "
            "VALUES(?1, ?2, ?3, ?4, ?5, 0, ?6, 0, 0, ?7, ?8, ?9, 0);", { identity.id(), slot, recipient, escrow_digest(blob), value,
            std::to_string(delay), std::to_string(clock() + limits.message_ttl), std::to_string(renewals), first ? text : "" });
        first = false;
    }
}

// DHT values expire. Whoever was away for longer than that still has to get the message, so it is
// sealed again with a new date: other bytes, other keys, same content.
void EscrowController::renew() {
    for(const auto& row : query("SELECT slot, recipient, text, delay, renewals FROM escrow_outbox WHERE user_id = ?1 AND acked = 0 AND text != '' AND expires <= ?2;",
            { identity.id(), std::to_string(clock() + limits.renew_before) })) {
        if(std::stoi(row[4]) >= limits.renewals) continue;
        transaction([&] {
            execute("DELETE FROM escrow_outbox WHERE user_id = ?1 AND slot = ?2;", { identity.id(), row[0] });
            seal(row[0], row[1], row[2], limits.republish, std::stoi(row[4]) + 1);
        });
    }
}

void EscrowController::queue_envelope(const std::string& slot, const std::string& key, EscrowEnvelope& envelope, const std::string& secret) {
    envelope.message.sender_id = identity.id();
    envelope.signature = identity.sign(escrow_signing_text(envelope));
    if(envelope.signature.empty()) throw std::runtime_error("Cannot sign payment message");
    seal(slot, envelope.recipient_id, nlohmann::json{ {"key", key}, {"secret", secret}, {"envelope", escrow_envelope_to_json(envelope).dump()} }.dump(),
        envelope.message.type == TYPE_ACK ? 0 : limits.republish, 0);
}

// Signs, encrypts and stores the message for every recipient; flush() sends it
void EscrowController::queue(const Row& row, const EscrowMessage& message, const std::string& only_recipient) {
    for(const auto& recipient : participants(row.terms)) {
        if(recipient == identity.id() || (!only_recipient.empty() && recipient != only_recipient)) continue;
        const bool ack = message.type == TYPE_ACK;
        const std::string slot = slot_of(row.terms, message, recipient);
        if(!query("SELECT 1 FROM escrow_outbox WHERE user_id = ?1 AND slot = ?2 LIMIT 1;", { identity.id(), slot }).empty()) continue;
        std::string key = row.keys.value(recipient, "");
        if(key.empty() && message.type == TYPE_OFFER) key = transport.lookup_public_key(recipient);
        if(key.empty()) {
            if(message.type == TYPE_DECLINE || ack) continue;
            throw std::runtime_error("no public key for a participant");
        }
        EscrowEnvelope envelope;
        envelope.message = message;
        envelope.message.order_id = row.terms.order_id;
        if(envelope.message.terms_hash.empty()) envelope.message.terms_hash = escrow_negotiation_hash(row.terms);
        envelope.recipient_id = recipient;
        // Only these introduce a participant, and the key is longer than most messages
        if(message.type == TYPE_OFFER || message.type == TYPE_ACCEPT || message.type == TYPE_JOIN) envelope.sender_key = identity.public_key();
        queue_envelope(slot, key, envelope, escrow_secret(row.terms));
    }
}

// Tells a participant to stop repeating. Never repeated itself: if it is lost, the sender
// goes on repeating, ever more slowly.
void EscrowController::acknowledge(const Row& row, const std::string& sender, const std::string& digest) {
    if(sender == identity.id() || !is_participant(row.terms, sender)) return;
    EscrowMessage message;
    message.type = TYPE_ACK;
    message.payload = digest;
    try { queue(row, message, sender); } catch(const std::exception&) {} // no reason to refuse what has arrived
}

// Publishing is not delivery: a message stays here and goes out again until it is acknowledged
bool EscrowController::flush(const std::function<bool()>& interrupted) {
    const int64_t now = clock();
    bool ok = true;
    int failures = 0;
    std::vector<std::vector<std::string>> sent, failed;
    for(const auto& row : query("SELECT id, value, delay, next_try, slot FROM escrow_outbox WHERE user_id = ?1 AND acked = 0 AND next_try <= ?2 "
            "AND expires > ?2 ORDER BY fails, slot LIKE 'receipt:%', delay = 0, next_try, id;" /* new messages first, then repeats and acknowledgements, receipts last */, { identity.id(), std::to_string(now) })) {
        if(failures >= 3 || (deadline && clock() >= deadline) || (interrupted && interrupted())) break;
        if(transport.publish(row[1])) { // same bytes, same DHT key: safe to repeat
            sent.push_back(row);
            failures = 0;
            if(row[3] == "0") ++moved; // not a repeat
        } else {
            failed.push_back(row);
            failures++;
            ok = false;
        }
    }
    transaction([&] {
        for(const auto& row : failed) {
            if(row[4].find("receipt:") == 0) {
                // A timeout can mean the receipt was published. Back off even without a reply.
                execute("UPDATE escrow_outbox SET fails=fails+1, sent=?2, next_try=?2+delay, delay=MIN(delay*2,CAST(?3 AS INTEGER)) WHERE id=?1;",
                    {row[0], std::to_string(now), std::to_string(limits.republish_max)});
            } else execute("UPDATE escrow_outbox SET fails = fails + 1 WHERE id = ?1;", { row[0] });
        }
        for(const auto& row : sent) {
            const int64_t delay = std::stoll(row[2]);
            if(delay == 0) execute("DELETE FROM escrow_outbox WHERE id = ?1;", { row[0] });
            else execute("UPDATE escrow_outbox SET next_try = ?1, delay = ?2, fails = 0, sent = ?4 WHERE id = ?3;",
                { std::to_string(now + delay), std::to_string(std::min(delay * 2, limits.republish_max)), row[0], std::to_string(now) });
        }
    });
    return ok;
}

// The pauses between repeats grow to hours. Once somebody is back, what they have not acknowledged goes
// out at the next flush, but never sooner than the shortest pause after the last time.
void EscrowController::hurry(const std::string& recipient) {
    execute("UPDATE escrow_outbox SET next_try = MIN(next_try, sent + ?2) WHERE user_id = ?1 AND acked = 0 AND delay > 0 AND (?3 = '' OR recipient = ?3);",
        { identity.id(), std::to_string(limits.republish), recipient });
}

void EscrowController::try_flush() {
    try { flush(interrupt); } catch(const std::exception&) {} // already stored, poll() sends it
}

//-----------------------------------------------------------------------------
// Sessions

void EscrowController::activate_if_ready(Row& row) {
    for(const auto& id : participants(row.terms)) {
        if(id != identity.id() && row.keys.value(id, "").empty()) return;
    }
    row.stage = "active";
}

EscrowSessionPort& EscrowController::session(const Row& row) {
    const std::string ref = ref_of(row.terms), order_id = row.terms.order_id, buyer_id = row.terms.buyer_id, user_id = identity.id();
    auto found = sessions.find(ref);
    if(found != sessions.end()) return *found->second;
    refreshed.erase(ref);
    const EscrowPersist persist = [this, order_id, buyer_id, user_id](const std::string& state) {
        execute("UPDATE escrow_session SET session = ?1 WHERE order_id = ?2 AND buyer_id = ?3 AND user_id = ?4;", { base64_encode(state), order_id, buyer_id, user_id });
    };
    auto port = factory(row.terms, row.role, row.blob.empty() ? std::string() : base64_decode(row.blob), persist);
    if(!port) throw std::runtime_error("cannot open the escrow wallet");
    if(!row.blob.empty()) { // queue what a crash may have swallowed; known messages are skipped
        std::string error; // all or nothing: a message with a part missing would count as known
        if(!transaction([&] { for(const auto& message : port->resend()) queue(row, message); }, &error)) throw std::runtime_error(error);
    }
    return *(sessions[ref] = std::move(port));
}

void EscrowController::mark_read(const std::vector<std::string>& keys) {
    for(const auto& key : keys) {
        execute("INSERT OR IGNORE INTO escrow_seen(user_id, dht_key, received) VALUES(?1, ?2, ?3);", { identity.id(), key, std::to_string(clock()) });
        execute("DELETE FROM escrow_chunk WHERE user_id = ?1 AND dht_key = ?2;", { identity.id(), key });
    }
}

void EscrowController::postpone(const std::vector<std::string>& keys) {
    for(const auto& key : keys) {
        execute("DELETE FROM escrow_chunk WHERE user_id = ?1 AND dht_key = ?2;", { identity.id(), key });
        missing[key] = { clock() + limits.later, limits.later };
    }
}

void EscrowController::trim(const std::string& owner, size_t limit) {
    size_t total = 0;
    for(const auto& row : query("SELECT message, COUNT(*) FROM escrow_chunk WHERE user_id = ?1 AND owner = ?2 GROUP BY message ORDER BY MIN(received) DESC;", { identity.id(), owner })) {
        total += std::stoul(row[1]);
        if(total <= limit) continue;
        std::vector<std::string> keys;
        for(const auto& chunk : query("SELECT dht_key FROM escrow_chunk WHERE user_id = ?1 AND owner = ?2 AND message = ?3;", { identity.id(), owner, row[0] })) keys.push_back(chunk[0]);
        postpone(keys);
    }
}

bool EscrowController::room_for_offer(const EscrowTerms& terms) {
    const std::string open = "SELECT COUNT(*) FROM escrow_session WHERE user_id = ?1 AND stage = 'offered' AND role != " + std::to_string(static_cast<int>(EscrowRole::Buyer));
    return std::stoul(query(open + ";", { identity.id() })[0][0]) < limits.open_offers
        && std::stoul(query(open + " AND buyer_id = ?2;", { identity.id(), terms.buyer_id })[0][0]) < limits.open_per_buyer;
}

void EscrowController::drive(const std::string& ref, const std::function<std::vector<EscrowMessage>(EscrowSessionPort&)>& action,
    const std::vector<std::string>& seen, const std::function<void()>& also, bool reopen) {
    auto row = load(ref);
    if(!row || row->stage != "active") throw std::runtime_error("the escrow session is not active yet");
    if(row->finished() && !reopen) throw std::runtime_error("this escrow is over or stopped");
    EscrowSessionPort& port = session(*row);
    const std::vector<EscrowMessage> messages = action(port); // the session stores itself through `persist`
    const std::string blob = base64_encode(port.serialize());
    const EscrowSessionStatus status = port.status();
    std::string error;
    bool done = false;
    transaction([&] {
        Row current = *load(ref);
        const Row stored = current;
        for(const auto& message : messages) queue(current, message);
        current.blob = blob;
        current.state = status.state; current.address = status.address;
        if(!status.alarm.empty()) current.alarm = status.alarm; // an alarm never goes away
        current.notice = status.notice; current.confirm = status.needs_confirmation;
        current.done = status.finished; current.phase = status.phase;
        current.error.clear();
        done = current.finished();
        // Nearly every poll changes nothing: then there is nothing to force to the disk
        if(messages.empty() && seen.empty() && !also && current.outcome() == stored.outcome()) return;
        save(current);
        mark_read(seen);
        if(also) also();
    }, &error);
    if(!error.empty()) {
        sessions.erase(ref_of(row->terms)); // it is ahead of what is stored
        throw std::runtime_error(error);
    }
    if(done) {
        refreshed.erase(ref_of(row->terms));
        sessions.erase(ref_of(row->terms)); // closes the escrow wallet
    }
}

//-----------------------------------------------------------------------------
// Actions of the user

std::string EscrowController::offer(const std::string& order_id, uint64_t amount, EscrowMode mode,
    const std::string& seller_id, const EscrowArbiter& arbiter, int64_t created_at) {
    if(!available()) return "Escrow is turned off or not supported by this version, so nothing was sent.";
    if(order_id.empty() || amount == 0 || seller_id.empty()) return "This order is missing information, so escrow was not opened. No money has moved.";
    if(seller_id == identity.id()) return "You cannot open escrow with yourself. No money has moved.";
    Row row;
    row.role = EscrowRole::Buyer;
    row.stage = "offered";
    row.terms.order_id = order_id;
    row.terms.mode = mode;
    row.terms.amount = amount;
    row.terms.buyer_id = identity.id();
    row.terms.seller_id = seller_id;
    row.terms.created_at = created_at;
    if(mode == EscrowMode::TwoOfThree) {
        if(arbiter.id.empty() || arbiter.fee_address.empty()) return "no arbiter is configured";
        if(arbiter.id == identity.id() || arbiter.id == seller_id) return "The arbiter cannot be the buyer or the seller. Choose another arbiter in Settings and sign in again. No money has moved.";
        row.terms.arbiter_id = arbiter.id;
        row.terms.arbiter_fee_address = arbiter.fee_address;
        row.terms.arbiter_fee = escrow_fee(amount, arbiter.fee_basis_points);
    }
    if(!acceptable(row.terms, limits.policy)) return BAD_TERMS;
    try {
        if(auto old = load(order_id + "@" + identity.id())) {
            EscrowTerms same = old->terms;
            same.buyer_refund = row.terms.buyer_refund;
            same.created_at = row.terms.created_at;
            if(old->stage != "offered" || escrow_negotiation_hash(same) != escrow_negotiation_hash(row.terms)) return "This order already has an escrow. Look at it on the Orders page.";
            const EscrowMessage message = escrow_envelope_from_json(nlohmann::json::parse(old->offer)).message;
            std::string error;
            if(transaction([&] {
                execute("DELETE FROM escrow_outbox WHERE user_id = ?1 AND slot = ?2;", { identity.id(), slot_of(old->terms, message, seller_id) });
                queue(*old, message, seller_id);
            }, &error)) try_flush();
            return error;
        }
        row.terms.buyer_refund = payout_address(row.terms);
    } catch(const std::exception& e) {
        return e.what();
    }
    if(!acceptable(row.terms, limits.policy)) return BAD_TERMS;
    std::string error;
    transaction([&] {
        EscrowMessage message;
        message.type = TYPE_OFFER;
        auto payload = escrow_terms_to_json(row.terms);
        payload["arbiter_fee_always"] = limits.policy.arbiter_fee_always; // so that nobody agrees to another rule
        message.payload = payload.dump();
        queue(row, message, seller_id);
        // Keep our own signed copy: the arbiter gets it inside the seller's accept
        EscrowEnvelope own;
        own.message = message;
        own.message.order_id = order_id;
        own.message.terms_hash = escrow_negotiation_hash(row.terms);
        own.message.sender_id = identity.id();
        own.recipient_id = seller_id;
        own.sender_key = identity.public_key();
        own.signature = identity.sign(escrow_signing_text(own));
        row.offer = escrow_envelope_to_json(own).dump();
        save(row);
    }, &error);
    if(error.empty()) try_flush();
    return error;
}

std::string EscrowController::accept(const std::string& ref) {
    if(!available()) return "Escrow is turned off or not supported by this version, so nothing was sent.";
    std::optional<Row> row;
    try {
        row = load(ref);
        if(!row || row->stage != "offered" || row->role == EscrowRole::Buyer) return "There is no escrow offer to accept. It may already be accepted or declined.";
        const std::string reason = refusal(row->terms, row->offer, trusted, limits.policy);
        if(!reason.empty()) return reason;
        if(row->role == EscrowRole::Seller) {
            // The seller may have seen the other one and ship for less than its total
            for(const auto& order : transport.lookup_order(row->terms.order_id)) {
                if(order.customer_id == row->terms.buyer_id && order.seller_id == identity.id() && order.total != row->terms.amount)
                    return "The buyer signed two orders with the same number and different totals. Do not ship. Decline this offer and ask for a new order.";
            }
            row->terms.seller_payout = payout_address(row->terms);
        }
    } catch(const std::exception& e) {
        return e.what();
    }
    if(!acceptable(row->terms, limits.policy)) return BAD_TERMS;
    std::string error;
    transaction([&] {
        row->error.clear();
        row->stage = "waiting";
        EscrowMessage message;
        if(row->role == EscrowRole::Seller) {
            message.type = TYPE_ACCEPT;
            message.payload = nlohmann::json{ {"terms", escrow_terms_to_json(row->terms)}, {"offer", nlohmann::json::parse(row->offer)} }.dump();
            // The arbiter's key is only known from its join, so this first copy uses the user record
            if(row->terms.mode == EscrowMode::TwoOfThree && row->keys.value(row->terms.arbiter_id, "").empty()) {
                Row to_arbiter = *row;
                to_arbiter.keys[row->terms.arbiter_id] = transport.lookup_public_key(row->terms.arbiter_id);
                queue(to_arbiter, message, row->terms.arbiter_id);
            }
            queue(*row, message, row->terms.buyer_id);
        } else {
            message.type = TYPE_JOIN;
            queue(*row, message);
        }
        activate_if_ready(*row);
        save(*row);
    }, &error);
    if(error.empty()) { start_session(ref); try_flush(); }
    return error;
}

std::string EscrowController::decline(const std::string& ref) {
    if(!factory) return "This version of neroshop cannot do escrow, so nothing was sent.";
    std::string error;
    transaction([&] {
        auto row = load(ref);
        if(!row || row->stage != "offered" || row->role == EscrowRole::Buyer) throw std::runtime_error("There is no escrow offer to decline. It may already be accepted or declined.");
        row->stage = "declined";
        EscrowMessage message;
        message.type = TYPE_DECLINE;
        queue(*row, message);
        save(*row);
    }, &error);
    if(error.empty()) try_flush();
    return error;
}

// The first call into a new session; the session ignores a second start
void EscrowController::start_session(const std::string& ref) {
    auto row = load(ref);
    if(!row || row->stage != "active" || row->finished() || !row->blob.empty()) return;
    try {
        drive(ref, [](EscrowSessionPort& s) { return s.start(); });
    } catch(const std::exception& e) {
        sessions.erase(ref_of(row->terms));
        set_error(ref, e.what());
    }
}

std::string EscrowController::act(const std::string& ref, const std::function<std::vector<EscrowMessage>(EscrowSessionPort&)>& action) {
    if(!factory) return "This version of neroshop cannot do escrow, so nothing was sent.";
    try {
        start_session(ref);
        drive(ref, action);
    } catch(const std::exception& e) {
        if(std::string(e.what()) != "wallet_not_available") drop_session(ref); // reload after a failed write
        return e.what();
    }
    try_flush();
    return "";
}

std::string EscrowController::approve_release(const std::string& ref) {
    return act(ref, [](EscrowSessionPort& s) { return s.approve_release(); });
}
std::string EscrowController::request_refund(const std::string& ref) {
    return act(ref, [](EscrowSessionPort& s) { return s.request_refund(); });
}
std::string EscrowController::open_dispute(const std::string& ref) {
    auto record = find(ref);
    if(record && record->terms.mode == EscrowMode::TwoOfTwo) return "2-of-2 has no arbiter, so you cannot open a dispute. Talk to the other side.";
    return act(ref, [](EscrowSessionPort& s) { return s.open_dispute(); });
}
std::string EscrowController::rule_dispute(const std::string& ref, EscrowRole winner) {
    return act(ref, [winner](EscrowSessionPort& s) { return s.rule_dispute(winner); });
}
std::string EscrowController::confirm_ruling(const std::string& ref) {
    return act(ref, [](EscrowSessionPort& s) { return s.confirm_ruling(); });
}
std::string EscrowController::cancel_attempt(const std::string& ref) {
    return act(ref, [](EscrowSessionPort& s) { return s.cancel_attempt(); });
}

std::string EscrowController::backup_seed(const std::string& ref, std::string& seed) {
    if(!factory) return "This version of neroshop cannot do escrow, so nothing was sent.";
    try {
        const auto row = load(ref);
        if(!row || row->stage != "active" || row->finished() || row->blob.empty()) return "There is no escrow wallet to back up for this order right now.";
        seed = session(*row).backup_seed();
        return seed.empty() ? "This escrow wallet has no backup seed. Do not send money to it." : "";
    } catch(const std::exception& e) {
        drop_session(ref);
        return e.what();
    }
}

//-----------------------------------------------------------------------------
// Incoming messages

bool EscrowController::receive_offer(const EscrowEnvelope& e) {
    const EscrowTerms terms = escrow_terms_from_json(nlohmann::json::parse(e.message.payload));
    if(terms.order_id != e.message.order_id || escrow_negotiation_hash(terms) != e.message.terms_hash) return true;
    if(terms.buyer_id != e.message.sender_id || terms.seller_id != identity.id()) return true;
    if(terms.buyer_refund.empty() || !terms.seller_payout.empty() || !acceptable(terms, limits.policy) || !usable_key(e.sender_key)) return true;
    if(load(terms.order_id + "@" + terms.buyer_id)) return true; // the first offer of this buyer wins
    // The offer has to match an order that this buyer signed. Orders of other people with the same id
    // say nothing about it, and the right one may still be on its way.
    const auto orders = transport.lookup_order(terms.order_id);
    if(std::none_of(orders.begin(), orders.end(), [&](const EscrowOrderInfo& order) {
        return order.customer_id == terms.buyer_id && order.seller_id == terms.seller_id && order.total == terms.amount; })) return false;
    if(!enabled || !room_for_offer(terms)) return false;
    Row row;
    row.terms = terms;
    row.role = EscrowRole::Seller;
    row.stage = "offered";
    row.keys[terms.buyer_id] = e.sender_key;
    row.offer = escrow_envelope_to_json(e).dump();
    row.error = refusal(terms, row.offer, trusted, limits.policy);
    save(row);
    return true;
}

bool EscrowController::receive_accept(const EscrowEnvelope& e) {
    const auto payload = nlohmann::json::parse(e.message.payload);
    const EscrowTerms terms = escrow_terms_from_json(payload.at("terms"));
    const EscrowEnvelope offer = escrow_envelope_from_json(payload.at("offer"));
    if(terms.order_id != e.message.order_id || escrow_negotiation_hash(terms) != e.message.terms_hash) return true;
    if(e.message.sender_id != terms.seller_id || terms.seller_payout.empty() || terms.buyer_refund.empty() || !acceptable(terms, limits.policy) || !usable_key(e.sender_key)) return true;
    // The terms must be the buyer's offer with nothing but the seller's payout address filled in
    EscrowTerms proposed = terms;
    proposed.seller_payout.clear();
    if(offer.message.type != TYPE_OFFER || offer.message.sender_id != terms.buyer_id || offer.message.order_id != terms.order_id
        || escrow_negotiation_hash(escrow_terms_from_json(nlohmann::json::parse(offer.message.payload))) != escrow_negotiation_hash(proposed)
        || !identity.verify(escrow_signing_text(offer), terms.buyer_id, offer.signature)) return true;
    auto row = load(terms.order_id + "@" + terms.buyer_id);
    if(!row) {
        if(terms.mode != EscrowMode::TwoOfThree || terms.arbiter_id != identity.id() || !usable_key(offer.sender_key)) return true;
        if(!enabled || !room_for_offer(terms)) return false;
        Row joined;
        joined.terms = terms;
        joined.role = EscrowRole::Arbiter;
        joined.stage = "offered";
        joined.keys[terms.buyer_id] = offer.sender_key;
        joined.keys[terms.seller_id] = e.sender_key;
        joined.offer = escrow_envelope_to_json(offer).dump();
        joined.error = refusal(terms, joined.offer, trusted, limits.policy);
        save(joined);
        return true;
    }
    if(row->role != EscrowRole::Buyer || row->stage == "declined") return true;
    if(!row->terms.seller_payout.empty()) { // already accepted
        if(escrow_negotiation_hash(row->terms) == escrow_negotiation_hash(terms)) return true;
        // Once the session runs there may be money in escrow. An alarm would lock it, so keep the agreed terms.
        if(row->stage == "active") row->warning = "the seller sent different terms later, they are ignored";
        else row->alarm = "the seller sent two different sets of terms";
        save(*row);
        return true;
    }
    if(escrow_negotiation_hash(row->terms) != escrow_negotiation_hash(proposed)) return true;
    row->terms = terms;
    row->keys[terms.seller_id] = e.sender_key;
    row->stage = "waiting";
    activate_if_ready(*row);
    save(*row);
    return true;
}

bool EscrowController::receive_join(const EscrowEnvelope& e) {
    auto row = row_for(e.message);
    if(!row) return true; // only participants join, and they come after the offer and the accept
    if(e.message.sender_id != row->terms.arbiter_id) return true;
    if(row->terms.seller_payout.empty()) return false; // buyer still waits for the seller
    if(e.message.terms_hash != escrow_negotiation_hash(row->terms)) return true;
    if(row->stage != "waiting" || !usable_key(e.sender_key)) return true; // running, or declined for good
    row->keys[row->terms.arbiter_id] = e.sender_key;
    activate_if_ready(*row);
    save(*row);
    return true;
}

// keys.back() is the digest of the whole message, the rest are its DHT keys
bool EscrowController::receive(const EscrowEnvelope& e, const std::vector<std::string>& parts) {
    const std::vector<std::string> keys(parts.begin(), parts.end() - 1);
    const std::string& digest = parts.back();
    const std::string& type = e.message.type;
    // Sent by a newer version of neroshop. Not acknowledged and not marked as read, so that it is still there after an update
    if(e.message.version != escrow_message_version) return false;
    const bool negotiation = type == TYPE_OFFER || type == TYPE_ACCEPT || type == TYPE_JOIN || type == TYPE_DECLINE;
    if(type == TYPE_ACK) {
        execute("UPDATE escrow_outbox SET acked = 1, text = '' WHERE user_id = ?1 AND recipient = ?2 AND digest = ?3;",
            { identity.id(), e.message.sender_id, e.message.payload });
        mark_read(keys);
        return true;
    }
    if(type == "order-shipped-v1" || type == "order-received-v1") {
        if(!direct) return false;
        bool consumed = false;
        // A failed reply or read marker must leave the entire shipment retryable.
        return transaction([&] {
            consumed = !usable_key(e.sender_key) || receive_shipping(e, digest);
            if(consumed) mark_read(keys);
        }) && consumed;
    }
    if(type == "direct-address-v1" || type == "direct-receipt-v1") {
        if(!direct || !receive_direct(e, digest)) return false;
        mark_read(keys);
        return true;
    }
    if(negotiation) {
        bool consumed = false;
        std::string error;
        std::optional<Row> row;
        transaction([&] {
            try {
                if(type == TYPE_OFFER) consumed = receive_offer(e);
                else if(type == TYPE_ACCEPT) consumed = receive_accept(e);
                else if(type == TYPE_JOIN) consumed = receive_join(e);
                else {
                    auto declined = row_for(e.message);
                    consumed = true;
                    if(declined && declined->stage != "active"
                        && e.message.sender_id != declined->terms.buyer_id) { declined->stage = "declined"; save(*declined); }
                }
            } catch(const nlohmann::json::exception&) {
                consumed = true; // malformed payload: drop it for good
            } catch(const std::invalid_argument&) {
                consumed = true;
            }
            if(!consumed) return;
            mark_read(keys);
            row = row_for(e.message);
            if(row) acknowledge(*row, e.message.sender_id, digest);
        }, &error);
        if(!error.empty()) throw std::runtime_error(error);
        if(consumed && row) start_session(ref_of(row->terms));
        return consumed;
    }
    const auto row = row_for(e.message);
    if(!row) { mark_read(keys); return true; } // from a stranger: nobody sends these before the escrow is known here
    const std::string ref = ref_of(row->terms);
    // The network can lose a payout after it was reported. The session decides whether that is true, and keeps
    // a dispute that arrives before the news.
    const std::string news = ".revised";
    const bool reopen = row->done && row->alarm.empty() && row->stage == "active" && (type == "dispute.open"
        || (type.size() > news.size() && type.compare(type.size() - news.size(), news.size(), news) == 0));
    if(row->finished() && !reopen) { // no wallet needed, just stop the sender repeating
        transaction([&] { mark_read(keys); acknowledge(*row, e.message.sender_id, digest); });
        return true;
    }
    if(row->stage != "active") return false;
    start_session(ref);
    // Duplicates, conflicts and wrong terms are the session's job
    drive(ref, [&](EscrowSessionPort& s) { return s.on_message(e.message, e.message.sender_id); }, keys,
        [&] { acknowledge(*load(ref), e.message.sender_id, digest); }, reopen);
    return true;
}

//-----------------------------------------------------------------------------
// Mailbox and poll()

// Downloads what is new in the mailbox. Chunks are stored as they arrive, failures back off.
bool EscrowController::fetch(const std::function<bool()>& interrupted) {
    const std::string user = identity.id();
    std::vector<std::string> fresh, retry;
    for(const auto& key : transport.mailbox_keys(escrow_mailbox(user))) {
        if(!query("SELECT 1 FROM escrow_seen WHERE user_id = ?1 AND dht_key = ?2 UNION ALL "
            "SELECT 1 FROM escrow_chunk WHERE user_id = ?1 AND dht_key = ?2;", { user, key }).empty()) continue;
        const auto found = missing.find(key);
        if(found == missing.end()) fresh.push_back(key);
        else if(found->second.first <= clock()) retry.push_back(key);
    }
    // Anybody can fill the mailbox with keys that lead nowhere and take seconds to fail. The newest
    // come first, so such a pile does not delay what arrives after it
    std::reverse(fresh.begin(), fresh.end());
    fresh.insert(fresh.end(), retry.begin(), retry.end());
    std::set<std::string> wanted(fresh.begin(), fresh.end());
    bool ok = true;
    std::map<std::string, std::string> secrets; // of the known escrows
    if(!fresh.empty()) for(const auto& ref : refs()) {
        try { secrets[ref] = escrow_secret(load(ref)->terms); } catch(const std::exception&) {} // a damaged row
    }
    // Anybody can copy a part of a message, tag included, under any number of other keys. One copy is enough,
    // more would count against the limit of the escrow until the real message has to go
    std::set<std::tuple<std::string, std::string, size_t>> parts; // message, owner, part
    if(!fresh.empty()) for(const auto& row : query("SELECT value, message, owner FROM escrow_chunk WHERE user_id = ?1;", { user })) {
        if(const auto chunk = escrow_chunk(row[0])) parts.emplace(row[1], row[2], chunk->part);
    }
    std::vector<std::array<std::string, 4>> items; // key, value, message, owner
    std::vector<std::string> junk;
    for(const auto& key : fresh) {
        if(!wanted.count(key)) continue; // came with an earlier request
        if(clock() >= deadline || (interrupted && interrupted())) break;
        const std::string value = transport.get(key);
        // The client gives up on a slow request and then gets its reply with the next one. The key is the
        // hash of the value, so a late reply still says what it is.
        const std::string arrived = value.empty() ? "" : transport.key_for(value);
        if(arrived != key) {
            auto& entry = missing[key];
            entry.second = std::min<int64_t>(std::max<int64_t>(entry.second * 2, 2), 3600);
            entry.first = clock() + entry.second;
            ok = false;
        }
        if(!wanted.erase(arrived)) continue; // nothing, or nothing that was asked for in this round
        missing.erase(arrived);
        const auto chunk = escrow_chunk(value);
        std::string owner;
        if(chunk) for(const auto& [ref, secret] : secrets) if(chunk->tag == escrow_tag(secret, chunk->id)) owner = ref;
        if(!chunk || (owner.empty() && chunk->count > limits.offer_chunks)) junk.push_back(arrived);
        // Not junk: if the first copy has to make room, this one may be all that is left on the DHT
        else if(!parts.emplace(chunk->id, owner, chunk->part).second) missing[arrived] = { clock() + limits.later, limits.later };
        else items.push_back({ arrived, value, chunk->id, owner });
    }
    if(!items.empty()) ++moved;
    transaction([&] {
        for(const auto& [key, value, message, owner] : items) execute("INSERT OR IGNORE INTO escrow_chunk(user_id, dht_key, value, message, owner, received) VALUES(?1, ?2, ?3, ?4, ?5, ?6);",
            { user, key, value, message, owner, std::to_string(clock()) });
        mark_read(junk);
    });
    return ok;
}

bool EscrowController::poll(const std::function<bool()>& interrupted) {
    if(!factory && !direct) return true;
    if(direct) {
        if(!read_orders(interrupted)) return false;
        update_shipping();
        have_orders = true;
    }
    const std::string now = std::to_string(clock()), old = std::to_string(clock() - limits.message_ttl);
    renew();
    transaction([&] {
        execute("DELETE FROM escrow_outbox WHERE user_id = ?1 AND expires <= ?2;", { identity.id(), now });
        execute("DELETE FROM escrow_seen WHERE user_id = ?1 AND received < ?2;", { identity.id(), old });
        execute("DELETE FROM escrow_chunk WHERE user_id = ?1 AND received < ?2;", { identity.id(), old });
    });
    deadline = clock() + limits.round_budget;
    bool ok = flush(interrupted);
    deadline = clock() + limits.round_budget; // its own time: slow puts must not keep us from reading what the others sent
    ok = fetch(interrupted) && ok;
    EscrowReassembler reassembler;
    for(const auto& item : query("SELECT dht_key, value FROM escrow_chunk WHERE user_id = ?1;", { identity.id() })) reassembler.add(item[0], item[1]);
    struct Incoming { EscrowEnvelope envelope; std::vector<std::string> keys; };
    std::vector<Incoming> incoming;
    for(const auto& [blob, keys] : reassembler.complete()) {
        try {
            const auto text = escrow_open(identity.private_key(), identity.id(), blob);
            if(!text) { mark_read(keys); continue; }
            EscrowEnvelope e = escrow_envelope_from_json(nlohmann::json::parse(*text));
            // Nothing reaches the session unless the sender's Monero address signed it for us
            if(e.recipient_id != identity.id() || !identity.verify(escrow_signing_text(e), e.message.sender_id, e.signature)) {
                mark_read(keys);
                continue;
            }
            incoming.push_back({ std::move(e), keys });
            incoming.back().keys.push_back(escrow_digest(blob));
        } catch(const std::exception&) {
            mark_read(keys); // malformed
        }
    }
    // Messages can arrive in any order, so go again as long as something was consumed
    bool all = true;
    for(bool progress = true; progress;) {
        progress = false;
        for(auto it = incoming.begin(); it != incoming.end();) {
            if(interrupted && interrupted()) { all = progress = false; break; } // the chunks are stored, so the next poll goes on
            bool consumed = false;
            try {
                consumed = receive(it->envelope, it->keys);
            } catch(const std::exception& e) { // kept, retried on the next poll
                ok = false;
                if(const auto row = row_for(it->envelope.message)) {
                    const auto ref = ref_of(row->terms);
                    const auto current = sessions.find(ref);
                    if(current != sessions.end() && current->second->needs_reload()) sessions.erase(current);
                    set_error(ref, e.what());
                }
            }
            if(!consumed) { ++it; continue; }
            hurry(it->envelope.message.sender_id);
            it = incoming.erase(it);
            progress = true;
        }
    }
    // Everything had its chance, now make room. After an interruption some messages were not even tried
    if(all) transaction([&] {
        std::map<std::string, size_t> waiting;
        size_t total = 0;
        for(auto& [envelope, keys] : incoming) {
            keys.pop_back(); // the digest
            if(row_for(envelope.message)) continue;
            if(++waiting[envelope.message.sender_id] > limits.waiting_per_sender || ++total > limits.waiting) postpone(keys);
        }
        trim("", limits.stranger_chunks);
        for(const auto& row : query("SELECT DISTINCT owner FROM escrow_chunk WHERE user_id = ?1 AND owner != '';", { identity.id() })) trim(row[0], limits.escrow_chunks);
    });
    for(const auto& ref : refs()) {
        if(interrupted && interrupted()) break;
        try {
            auto row = load(ref);
            if(!row || row->stage != "active" || row->finished()) continue;
            if(row->blob.empty()) start_session(ref);
            else {
                drive(ref, [](EscrowSessionPort& s) { return s.poll(); });
                if(sessions.count(ref)) refreshed.insert(ref);
            }
        } catch(const std::exception& e) {
            // A failed save can leave the in-memory session ahead of SQLite.
            const auto current = sessions.find(ref);
            if(current != sessions.end() && current->second->needs_reload()) sessions.erase(current);
            if(!sessions.count(ref)) refreshed.erase(ref);
            ok = false;
            set_error(ref, e.what());
        }
    }
    for(const auto& item : incoming) {
        if(item.envelope.message.version == escrow_message_version) continue;
        const auto row = row_for(item.envelope.message);
        if(row && !row->finished()) set_error(ref_of(row->terms), "another participant uses a newer version of neroshop, update to go on");
    }
    if(direct) update_shipping(); // inbox, acknowledgements and live escrow state
    if(!std::exchange(started, true)) hurry(""); // we were away ourselves, and the acknowledgements from then are read now
    deadline = clock() + limits.round_budget;
    ok = flush(interrupted) && ok;
    deadline = 0;
    return ok;
}

//-----------------------------------------------------------------------------
// Errors and the list for the window

void EscrowController::set_error(const std::string& ref, const std::string& error) {
    const auto name = split(ref);
    if(!name.empty()) execute("UPDATE escrow_session SET error = ?1 WHERE order_id = ?2 AND buyer_id = ?3 AND user_id = ?4 AND error != ?1;", { error, name[0], name[1], identity.id() });
}

void EscrowController::drop_session(const std::string& ref) {
    const auto name = split(ref);
    if(!name.empty()) sessions.erase(ref_of(name[0], name[1]));
}

bool EscrowController::has_ongoing() {
    return !query("SELECT 1 FROM escrow_session WHERE user_id = ?1 AND done = 0 AND alarm = '' AND stage != 'declined' LIMIT 1;", { identity.id() }).empty();
}

std::vector<std::string> EscrowController::refs() {
    std::vector<std::string> all;
    for(const auto& row : query("SELECT order_id, buyer_id FROM escrow_session WHERE user_id = ?1 ORDER BY rowid;", { identity.id() })) all.push_back(ref_of(row[0], row[1]));
    return all;
}

std::optional<EscrowRecord> EscrowController::find(const std::string& ref) {
    auto row = load(ref);
    if(!row) return std::nullopt;
    EscrowRecord record{ row->terms, row->role, row->stage, { row->state, row->address, row->alarm,
        row->warning + (row->warning.empty() || row->notice.empty() ? "" : "; ") + row->notice, row->confirm, row->done, row->phase, {} },
        row->error, row->finished(), ref_of(row->terms), fee_always(row->offer) };
    if(row->stage == "offered" && row->role != EscrowRole::Buyer && available()) {
        // Settings may have changed since the offer arrived. Keep unrelated errors.
        const auto reason = refusal(row->terms, row->offer, trusted, limits.policy);
        if(reason.empty()) record.status.actions.emplace_back("accept");
        if(record.error.empty() || record.error == ARBITER_MISMATCH || record.error == FEE_MISMATCH || record.error == RULE_MISMATCH)
            record.error = reason;
    }
    const auto current = sessions.find(record.ref);
    if(!record.finished && current != sessions.end()) {
        const auto live = current->second->status();
        record.status.actions = live.actions;
        record.status.hint = live.hint;
        record.status.may_ship = live.may_ship && refreshed.count(record.ref) && row->error.empty();
    } else if(record.finished && record.status.phase == "settled" && escrow_text::has_ruling(record.status.state)) {
        record.status.hint = "ruling";
    }
    return record;
}

std::vector<EscrowRecord> EscrowController::list() {
    std::vector<EscrowRecord> records;
    for(const auto& ref : refs()) {
        try {
            records.push_back(*find(ref));
            // The worker publishes a snapshot before its first poll. An old payment or shipping
            // instruction is also unsafe if opening or refreshing the wallet failed.
            auto& r = records.back();
            if(r.stage == "active" && !r.finished && (!sessions.count(ref) || !refreshed.count(ref))) {
                r.status = {};
                r.status.state = "Waiting for the escrow wallet to refresh. Do not pay or ship yet.";
            } else if(r.stage == "active" && !r.finished && !r.error.empty()) {
                // Hide stale payment instructions if the node settings cannot be refreshed.
                r.status.address.clear();
                r.status.hint.clear();
                r.status.state = "Waiting for the escrow wallet to refresh. Do not pay or ship yet.";
            }
        } catch(const std::exception&) { // one damaged row must not hide the others
            EscrowRecord broken;
            broken.terms.order_id = split(ref).at(0);
            broken.ref = ref;
            broken.error = "This escrow record is damaged and cannot be read. Do not pay or ship. Keep your neroshop folder and wallet seeds, and ask for help.";
            records.push_back(broken);
        }
    }
    return records;
}

}
