#pragma once

// Connects orders to escrow sessions: negotiates the terms, verifies and routes
// messages, and persists everything before anything is sent. Experimental.

#include "direct_payment.hpp"
#include "escrow_envelope.hpp"
#include "escrow_session.hpp"
#include "escrow_session_port.hpp"

#include <sqlite3.h>

#include <map>
#include <optional>
#include <set>

namespace neroshop {

class EscrowIdentity { // the logged in user
public:
    virtual ~EscrowIdentity() = default;
    virtual std::string id() const = 0; // Monero primary address
    virtual std::string sign(const std::string& text) = 0;
    virtual bool verify(const std::string& text, const std::string& address, const std::string& signature) = 0;
    virtual std::string public_key() const = 0;
    virtual std::string private_key() const = 0;
    virtual std::string payout_address() { return {}; } // for controllers without a DirectWallet
};

struct EscrowOrderInfo { std::string customer_id, seller_id; uint64_t total = 0; }; // piconero

class EscrowTransport { // the DHT
public:
    virtual ~EscrowTransport() = default;
    virtual bool publish(const std::string& value) = 0;
    virtual std::vector<std::string> mailbox_keys(const std::string& mailbox) = 0; // local lookup, no network
    virtual std::string get(const std::string& key) = 0; // network; empty if it could not be read
    virtual std::string key_for(const std::string& value) = 0; // the DHT key publish() uses
    virtual std::vector<EscrowOrderInfo> lookup_order(const std::string& order_id) = 0; // records signed by their customer only
    virtual std::string lookup_public_key(const std::string& user_id) = 0; // empty if unknown
    // Called from stop() only. Wake blocked I/O without destroying the transport.
    virtual void cancel() noexcept {}
    // Signed keys only. nullopt means there is more to look up, empty means the lookup failed.
    virtual std::optional<std::string> lookup_direct_key(const std::string&, const std::function<bool()>&) { return std::string{}; }
    virtual std::string now() = 0;
    virtual std::string expiration() = 0;
};

struct EscrowArbiter { std::string id, fee_address; uint32_t fee_basis_points = 50; };

// An order id is public and anybody can use it again, so an escrow is named by order and buyer.
// `ref` is what the actions below take: the order id for the user's own purchases, "order@buyer"
// for everybody else's. A plain order id also works while only one buyer uses it.
struct EscrowRecord {
    EscrowTerms terms;
    EscrowRole role = EscrowRole::Buyer;
    std::string stage; // offered, waiting, active, declined
    EscrowSessionStatus status;
    std::string error;
    bool finished = false; // declined, stopped or paid out: not polled any more
    std::string ref;
    bool arbiter_fee_always = false; // the rule in the buyer's offer, see EscrowPolicy
};

using EscrowClock = std::function<int64_t()>; // seconds

struct EscrowLimits {
    int64_t round_budget = 20;                       // seconds of network calls per poll()
    int64_t message_ttl = 31 * 24 * 60 * 60;         // local bookkeeping older than this is dropped
    int64_t renew_before = 5 * 24 * 60 * 60;         // not acknowledged and about to expire: sent as a new message
    int renewals = 24;                               // about two years
    int64_t republish = 60, republish_max = 6 * 3600; // until the recipient acknowledges
    // Anybody can write to a mailbox. What does not fit is left on the DHT and tried again after `later`
    size_t stranger_chunks = 2000;                   // stored chunks that belong to no known escrow
    size_t escrow_chunks = 4096;                     // stored chunks of one escrow
    size_t offer_chunks = 16;                        // longest first message of somebody unknown
    size_t waiting = 200, waiting_per_sender = 5;    // offers whose order has not arrived yet
    size_t open_offers = 500, open_per_buyer = 20;   // offers the user has not answered yet
    int64_t later = 6 * 3600;
    EscrowPolicy policy;                             // must be the one of the session factory
};

// Not thread safe: everything belongs to one thread (see EscrowWorker)
class EscrowController {
public:
    EscrowController(sqlite3 * database, EscrowIdentity& identity, EscrowTransport& transport,
        EscrowSessionFactory factory, bool enabled, const EscrowArbiter& trusted_arbiter = {},
        EscrowClock clock = {}, const EscrowLimits& limits = {});

    // Switched on and a session implementation is linked in. Switched off, nothing new can be opened or
    // accepted, but escrows that exist go on: there may be money in them.
    bool available() const;
    using OrderSource = std::function<std::vector<OrderValue>(const std::function<bool()>&)>;
    void set_direct(DirectWallet& wallet, OrderSource source);
    const std::vector<OrderView>& orders() const { return views; }
    bool orders_loaded() const { return !direct || have_orders; }

    // All actions return an empty string on success, otherwise the reason.
    // Offering again with the same terms sends the offer once more.
    std::string offer(const std::string& order_id, uint64_t amount, EscrowMode mode,
        const std::string& seller_id, const EscrowArbiter& arbiter, int64_t created_at); // buyer
    // The content id identifies exactly the card the user clicked.
    std::string mark_as_shipped(const std::string& content_id, const std::string& tracking);
    std::string confirm_received(const std::string& content_id);
    std::string accept(const std::string& ref);  // seller, then arbiter for 2-of-3
    std::string decline(const std::string& ref); // seller or arbiter, before accepting
    std::string approve_release(const std::string& ref);
    std::string request_refund(const std::string& ref);
    std::string open_dispute(const std::string& ref);
    std::string rule_dispute(const std::string& ref, EscrowRole winner); // arbiter
    std::string confirm_ruling(const std::string& ref);
    std::string cancel_attempt(const std::string& ref);
    // Secret: only ever show it to the user. Not stored, not logged.
    std::string backup_seed(const std::string& ref, std::string& seed);
    // Sends what is due and reads new messages. False if the network or a wallet failed.
    bool poll(const std::function<bool()>& interrupted = {});
    // After an action, while this returns true, its messages are only stored. The next start sends them.
    void set_interrupt(std::function<bool()> check) { interrupt = std::move(check); }
    void cancel_network() noexcept { transport.cancel(); }
    bool has_ongoing(); // anything that is still waiting for somebody
    uint64_t activity() const { return moved; } // goes up whenever something new was sent or arrived

    std::vector<EscrowRecord> list();
    std::optional<EscrowRecord> find(const std::string& ref);
private:
    DirectWallet * direct = nullptr;
    OrderSource order_source;
    struct KeyRetry { int64_t after = 0, delay = 15; };
    std::map<std::string, KeyRetry> key_retries;
    std::string resume_sale;
    std::vector<OrderView> views;
    bool have_orders = false;
    bool read_orders(const std::function<bool()>& interrupted);
    std::map<std::string, std::vector<DirectTransfer>> outgoing; // what this wallet sent, by address
    bool outgoing_read = false; // once per round
    void buyer_payment(OrderView& view, const std::string& hash, uint64_t due);
    std::string direct_payout_address();
    void acknowledge_order(const EscrowEnvelope& envelope, const std::string& digest);
    bool receive_direct(const EscrowEnvelope& envelope, const std::string& digest);
    void update_shipping();
    bool receive_shipping(const EscrowEnvelope& envelope, const std::string& digest);
    std::string send_shipping(const std::string& content_id, const std::string* tracking);
    std::string escrow_buyer_key(const std::string& ref);
    void queue_envelope(const std::string& slot, const std::string& key, EscrowEnvelope& envelope, const std::string& secret = "");
    struct Row;
    std::string ref_of(const std::string& order_id, const std::string& buyer_id) const;
    std::string ref_of(const EscrowTerms& terms) const { return ref_of(terms.order_id, terms.buyer_id); }
    std::vector<std::string> split(const std::string& ref); // { order id, buyer id }, empty if unknown or ambiguous
    std::optional<Row> load(const std::string& ref);
    std::optional<Row> row_for(const EscrowMessage& message); // the escrow a participant means
    std::vector<std::string> refs();
    void save(const Row& row);
    std::string payout_address(const EscrowTerms& terms); // this user's own, one per escrow
    void queue(const Row& row, const EscrowMessage& message, const std::string& only_recipient = "");
    void seal(const std::string& slot, const std::string& recipient, const std::string& text, int64_t delay, int renewals);
    void renew();
    void acknowledge(const Row& row, const std::string& sender, const std::string& digest);
    bool flush(const std::function<bool()>& interrupted = {});
    bool fetch(const std::function<bool()>& interrupted);
    void hurry(const std::string& recipient); // empty: everybody
    void try_flush();
    void set_error(const std::string& ref, const std::string& error);
    void drop_session(const std::string& ref); // it is read from the database again when needed
    void mark_read(const std::vector<std::string>& keys); // handled: never read these again
    void postpone(const std::vector<std::string>& keys); // drops them here, reads them again later
    void trim(const std::string& owner, size_t limit); // postpones the oldest messages above the limit
    bool room_for_offer(const EscrowTerms& terms);
    bool receive(const EscrowEnvelope& envelope, const std::vector<std::string>& keys); // false: try again later
    bool receive_offer(const EscrowEnvelope& envelope);
    bool receive_accept(const EscrowEnvelope& envelope);
    bool receive_join(const EscrowEnvelope& envelope);
    EscrowSessionPort& session(const Row& row);
    // Calls into the session outside of any transaction (it stores its own state), then
    // stores the messages it wants to send together with the new status
    void drive(const std::string& ref, const std::function<std::vector<EscrowMessage>(EscrowSessionPort&)>& action,
        const std::vector<std::string>& seen = {}, const std::function<void()>& also = {}, bool reopen = false);
    void activate_if_ready(Row& row); // negotiation is complete once everybody's key is known
    void start_session(const std::string& ref);
    std::string act(const std::string& ref, const std::function<std::vector<EscrowMessage>(EscrowSessionPort&)>& action);
    bool transaction(const std::function<void()>& work, std::string * error = nullptr);
    void execute(const std::string& sql, const std::vector<std::string>& args = {});
    std::vector<std::vector<std::string>> query(const std::string& sql, const std::vector<std::string>& args = {});

    sqlite3 * database;
    EscrowIdentity& identity;
    EscrowTransport& transport;
    EscrowSessionFactory factory;
    bool enabled;
    EscrowArbiter trusted;
    EscrowClock clock;
    EscrowLimits limits;
    int64_t deadline = 0;
    uint64_t moved = 0;
    bool started = false; // polled since the program started
    std::function<bool()> interrupt;
    std::map<std::string, std::pair<int64_t, int64_t>> missing; // key -> (retry at, delay)
    std::map<std::string, std::unique_ptr<EscrowSessionPort>> sessions;
    std::set<std::string> refreshed; // live wallets that have completed a poll since opening
};

// The database holds multisig setup data, so only the owner of the file can read it. Throws
sqlite3 * open_escrow_database(const std::string& path);

// Whether this user has escrows in the database file. Does not create it. True if in doubt.
bool has_stored_escrows(const std::string& path, const std::string& user_id);

}
