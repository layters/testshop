#include <algorithm>
#include <atomic>
#include <cassert>
#include <chrono>
#include <cmath>
#include <functional>
#include <iomanip>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <sstream>
#include <thread>
#include <vector>

using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;
const auto guiThread = std::this_thread::get_id();
std::function<void()> tick, aboutToQuit = [] {}, closeDialog = [] {}, deferred, drainTick;
int deadline = 0;
bool exited = false;

#define Q_OBJECT
#define Q_INVOKABLE
#define Q_PROPERTY(...)
#define slots
#define signals public
#define emit
struct QString : std::string {
    using std::string::string;
    bool isEmpty() const { return empty(); }
    std::vector<QString> split(char delimiter) const {
        std::istringstream in(*this);
        std::vector<QString> words;
        std::string word;
        while (std::getline(in, word, delimiter)) words.emplace_back(word);
        return words;
    }
    QString arg(QString v) const { auto s = *this; s.replace(s.find("%1"),2,v); return s; }
    static QString number(double d, char, int) { return std::to_string(d); }
    QString(std::string s) : std::string(std::move(s)) {}
    static QString fromStdString(std::string s) { return s; }
    std::string toStdString() const { return *this; }
};
struct QStringList : std::vector<QString> {
    QStringList(std::vector<QString> v = {}) : std::vector<QString>(std::move(v)) {}
    void append(QString v) { push_back(v); }
};
struct QVariant;
struct QVariantMap : std::map<QString,QVariant> {
    template<class T> void insert(QString, T);
};
struct QVariant {
    QString text;
    double number = 0;
    std::shared_ptr<QVariantMap> fields;
    QVariantMap toMap() const { return *fields; }
    QString toString() const { return text; }
    double toDouble() const { return number; }
};
template<class T> void QVariantMap::insert(QString k,T) { (*this)[k] = {}; }
using qulonglong = unsigned long long;
struct QVariantList : std::vector<QVariant> {
    void append(QVariantMap m) { push_back({{},0,std::make_shared<QVariantMap>(m)}); }
};
struct QCoreApplication {
    static QCoreApplication* instance() { return nullptr; }
    void aboutToQuit() {}
    static void quit() { ::aboutToQuit(); exited = true; }
};
struct QEvent {
    enum Type { Close, Hide, WindowStateChange };
    Type kind;
    Type type() const { return kind; }
};
struct QGuiApplication;
struct QTimer;
struct QObject {
    std::unique_ptr<QTimer> child;
    QObject(QObject* = nullptr) {}
    virtual ~QObject() = default;
    virtual bool eventFilter(QObject*, QEvent*) { return false; }
    static QString tr(const char* s) { return s; }
    template<class Source, class Signal, class T, class F>
    static void connect(Source* source, Signal, T* target, F fn) {
        if constexpr (std::is_same_v<Source,QGuiApplication>) closeDialog = fn;
        else if constexpr (std::is_base_of_v<QTimer,Source> && std::is_invocable_v<F>) {
            source->callback = fn;
            if constexpr (std::is_same_v<Source,QTimer>) drainTick = fn;
        } else {
            auto call = [target,fn] { std::invoke(fn, target); };
            if constexpr (std::is_same_v<Source,QTimer>) tick = call;
            else aboutToQuit = call;
        }
    }
};
struct QWindow : QObject {
    bool visible = true;
    bool isVisible() const { return visible; }
    QObject* filter = nullptr;
    void installEventFilter(QObject* object) { filter = object; }
    void deliver(QEvent::Type type) {
        QEvent event{type};
        if (filter) assert(!filter->eventFilter(this, &event));
    }
};
template<class T> T qobject_cast(QWindow* window) { return window; }
struct QGuiApplication : QCoreApplication {
    QWindow root;
    void setQuitOnLastWindowClosed(bool autoQuit) { assert(!autoQuit); }
    void lastWindowClosed() {}
    int exec();
};
struct QTimer : QObject {
    explicit QTimer(QObject* parent = nullptr) { if (parent) parent->child.reset(this); }
    static void singleShot(int ms, QGuiApplication*, void (*fn)()) {
        assert(fn == &QCoreApplication::quit);
        deadline = ms;
    }
    std::function<void()> callback;
    bool active = false, once = false;
    void setSingleShot(bool value) { once = value; }
    bool isActive() const { return active; }
    void start(int ms) {
        if (once) {
            assert(ms == 0);
            deferred = callback;
        } else {
            assert(ms == 40);
            active = true;
        }
    }
    void timeout() {}
};

namespace neroshop {
std::vector<QString> toasts;
struct NotificationManager {
    static NotificationManager* instance() { static NotificationManager n; return &n; }
    void showToast(QString s) { toasts.push_back(s); }
};
void log_error(std::string) {}
std::string load_json() { return ""; }
namespace string_tools {
bool contains(const std::string& s, const std::string& t) { return s.find(t) != s.npos; }
std::string precision(double, int) { return ""; }
std::string url_decode(std::string s) { return s; }
}
}
namespace boost { constexpr auto none = std::nullopt; }
template<class T> struct Field {
    T value{};
    bool present = true;
    Field& operator=(T v) { value = v; return *this; }
    operator bool() const { return present; }
    T get() const { assert(present); return value; }
};
struct monero_tx_wallet;
struct monero_output_wallet {
    std::shared_ptr<monero_tx_wallet> m_tx;
    Field<uint64_t> m_amount;
};
struct monero_wallet_listener {
    virtual void on_sync_progress(uint64_t,uint64_t,uint64_t,double,const std::string&) {}
    virtual void on_balances_changed(uint64_t,uint64_t) {}
    virtual void on_output_received(const monero_output_wallet&) {}
    virtual void on_output_spent(const monero_output_wallet&) {}
};
enum class monero_message_signature_type { SIGN_WITH_SPEND_KEY };
struct monero_transfer_query {};
struct monero_destination { monero_destination(std::string, uint64_t n) { assert(n); } };
struct monero_tx_wallet {
    Field<bool> m_is_locked, m_is_confirmed;
    Field<std::string> m_hash;
    Field<uint64_t> m_fee;
};
struct monero_transfer {
    struct Field { int get() { return 1; } operator bool() const { return true; } } m_amount, m_account_index;
    Field is_incoming() { return {}; }
    Field is_outgoing() { return {}; }
    std::shared_ptr<monero_tx_wallet> m_tx;
};
struct monero_tx_config {
    int m_account_index;
    std::string m_address, m_note, m_recipient_name;
    std::optional<uint64_t> m_amount;
    bool m_relay = true;
    std::vector<std::shared_ptr<monero_destination>> m_destinations;
};
std::atomic<int> freed{0};
struct monero_utils {
    static bool is_valid_address(std::string a, int) { return !a.empty(); }
    static void free(std::shared_ptr<monero_tx_wallet>) { ++freed; }
};
struct Trace {
    std::string fault;
    std::string requested = "Deutsch", language = "Deutsch";
    std::atomic<bool> offline{false}, probeError{false}, dropOnHistory{false};
    monero_wallet_listener* callback = nullptr;
    int state = 0; // Stand in for mutable backend data. Deliberately not atomic.
    void touch() { ++state; }
    std::atomic<bool> keysClosed{false}, entered{false}, release{false}, closed{false}, destroyed{false};
    std::atomic<int> stops{0}, probes{0}, starts{0}, broadcasts{0}, builds{0}, removals{0}, reads{0};
    std::string uri, user, password;
    bool anonymous = false;
    void stage(std::string name) {
        assert(std::this_thread::get_id() != guiThread);
        if (fault == name) throw 42;
        if (fault == "block " + name && !entered.exchange(true)) {
            while (!release) {
                touch();
                std::this_thread::sleep_for(1ms);
            }
        }
    }
};
std::shared_ptr<Trace> current;
namespace rapidjson {
struct Value {
    bool IsObject() const { return true; }
    bool HasMember(const char*) const { return true; }
    bool IsString() const { return true; }
    const Value& operator[](const char*) const { return *this; }
    const char* GetString() const { return current->requested.c_str(); }
    void Parse(const char*) {}
    bool HasParseError() const { return false; }
};
using Document = Value;
}
namespace monero {
using monero_network_type = int;
struct monero_wallet_config {
    int m_network_type = -1;
    unsigned m_restore_height = 0;
    Field<std::string> m_password;
    std::string m_path, m_seed, m_language, m_primary_address, m_private_view_key, m_private_spend_key;
};
struct Verification {
    bool m_is_good;
    bool m_is_old = false;
    int m_version = 2;
    monero_message_signature_type m_signature_type = monero_message_signature_type::SIGN_WITH_SPEND_KEY;
};
struct monero_wallet_keys {
    monero_wallet_config config;
    std::shared_ptr<Trace> trace = current;
    ~monero_wallet_keys() { trace->keysClosed = true; }
    static monero_wallet_keys* create_wallet_from_keys(const monero_wallet_config& c) {
        assert(c.m_network_type == 2 && c.m_primary_address == "address" && c.m_private_view_key == "view");
        assert(c.m_private_spend_key.empty() || c.m_private_spend_key == "spend");
        assert(c.m_path.empty() && c.m_password.get().empty());
        return new monero_wallet_keys{c};
    }
    bool is_view_only() const { return config.m_private_spend_key.empty(); }
    int get_network_type() const { return config.m_network_type; }
    std::string get_primary_address() const { return config.m_primary_address; }
    std::string get_seed_language() const {
        if (is_view_only()) throw std::runtime_error("Watch only");
        return config.m_language;
    }
    std::string get_seed() const { return get_seed_language() == trace->language ? "test seed" : "other words"; }
    std::string sign_message(std::string s, monero_message_signature_type mode, unsigned a, unsigned i) const {
        assert(!is_view_only() && mode == monero_message_signature_type::SIGN_WITH_SPEND_KEY && !a && !i);
        return "signed " + s;
    }
    Verification verify_message(std::string s, std::string address, std::string signature) const {
        return {(address == "address" || address == "sender") && signature == "signed " + s};
    }
};
struct monero_subaddress {
    Field<int> m_account_index, m_index, m_num_unspent_outputs, m_num_blocks_to_unlock;
    Field<uint64_t> m_balance, m_unlocked_balance;
    Field<bool> m_is_used;
    struct Address {
        std::string value;
        operator bool() const { return !value.empty(); }
        std::string get() const { return value; }
    } m_address, m_label;
};
struct monero_rpc_connection {
    std::string uri, user, password;
    bool anonymous = false;
    explicit monero_rpc_connection(std::string a) : uri(a), anonymous(true) {}
    monero_rpc_connection(std::string a, std::string u, std::string p) : uri(a), user(u), password(p) {}
};
struct monero_account {
    Field<uint64_t> m_balance, m_unlocked_balance;
    std::vector<monero_subaddress> m_subaddresses;
};
struct monero_wallet_full {
    static bool wallet_exists(const std::string& path) { return path == "fake"; }
    static monero_wallet_full* open_wallet(std::string, std::string, int network) {
        assert(network == 2);
        return new monero_wallet_full;
    }
    static monero_wallet_full* create_wallet(const monero_wallet_config& c, std::nullptr_t) {
        assert(c.m_network_type == 2);
        if (c.m_seed.empty() && c.m_primary_address.empty()) assert(c.m_language == current->requested);
        return new monero_wallet_full;
    }
    bool is_view_only() const { return trace->fault == "watch"; }
    std::string get_private_view_key() const { return "view"; }
    std::string get_private_spend_key() const {
        assert(!is_view_only());
        return trace->fault == "missing" ? "" : "spend";
    }
    std::string get_seed_language() const { assert(!is_view_only()); return trace->language; }
    unsigned count = 1;
    std::vector<monero_account> get_accounts(bool include, const std::string& tag) {
        assert(include && tag.empty());
        if (trace->fault == "balances") throw 1;
        trace->touch();
        monero_account a;
        a.m_balance.value = a.m_unlocked_balance.value = 2000000000000ULL;
        a.m_subaddresses.resize(count);
        auto& first = a.m_subaddresses.front();
        first.m_address.value = "address";
        first.m_is_used.value = true;
        first.m_balance = first.m_unlocked_balance = a.m_balance;
        if (count > 1) a.m_subaddresses.back().m_address.value = "sub";
        if (trace->fault == "missing fields") {
            a.m_balance.present = first.m_unlocked_balance.present = false;
            first.m_is_used.present = false;
            a.m_subaddresses.emplace_back();
        }
        if (trace->fault == "accounts") {
            auto b = a;
            b.m_balance.value = 1000000000000ULL;
            b.m_unlocked_balance.value = listener ? 500000000000ULL : 0;
            b.m_subaddresses[0].m_balance = b.m_balance;
            b.m_subaddresses[0].m_unlocked_balance = b.m_unlocked_balance;
            return {a,b};
        }
        return {a};
    }
    std::shared_ptr<Trace> trace = current;
    monero_wallet_listener* listener = nullptr;
    int get_network_type() { return 2; }
    uint64_t get_unlocked_balance(unsigned = 0, unsigned = 0) { trace->touch(); return 2000000000000ULL; }
    uint64_t get_balance(unsigned = 0, unsigned = 0) { trace->touch(); return 2000000000000ULL; }
    std::string get_primary_address() { trace->touch(); return "address"; }
    std::string get_seed() {
        trace->touch();
        if (trace->fault == "independent") throw std::runtime_error("Non-deterministic");
        return trace->fault == "bad seed" ? "" : "test seed";
    }
    std::string sign_message(std::string s,monero_message_signature_type,int,int) {
        trace->touch();
        return "signed " + s;
    }
    struct Verification { bool m_is_good; };
    Verification verify_message(std::string s, std::string address, std::string signature) {
        trace->touch();
        return {trace->fault != "incompatible" && address == "address" && signature == "signed " + s};
    }
    monero_subaddress create_subaddress(unsigned, std::string) {
        trace->touch();
        monero_subaddress result;
        result.m_address.value = "sub";
        result.m_index.value = count++;
        if (trace->fault == "missing fields") result.m_is_used.present = false;
        return result;
    }
    bool is_synced() { trace->stage("check"); return true; }
    auto create_tx(const monero_tx_config& c) {
        assert(!c.m_relay);
        ++trace->builds;
        trace->stage("create");
        return std::make_shared<monero_tx_wallet>();
    }
    std::string relay_tx(monero_tx_wallet&) {
        int n = ++trace->broadcasts;
        trace->stage("relay");
        if (n == 2 && trace->fault == "partial") throw 1;
        return trace->fault == "empty" ? "" : "hash";
    }
    std::vector<std::shared_ptr<monero_tx_wallet>> sweep_unlocked(const monero_tx_config& c) {
        assert(!c.m_relay && !c.m_amount);
        ++trace->builds;
        trace->stage("sweep");
        if (trace->fault == "nothing") return {};
        return {std::make_shared<monero_tx_wallet>(), std::make_shared<monero_tx_wallet>()};
    }
    void set_daemon_connection(std::shared_ptr<monero_rpc_connection> c) {
        trace->stage("connect");
        trace->uri = c->uri;
        trace->user = c->user;
        trace->password = c->password;
        trace->anonymous = c->anonymous;
    }
    bool is_connected_to_daemon() {
        ++trace->probes;
        trace->stage("probe");
        if (trace->reads > 0) trace->stage("recheck");
        if (trace->probeError) throw 42;
        return !trace->offline && trace->fault != "offline";
    }
    bool is_daemon_synced() { return true; }
    uint64_t get_height() { return 1; }
    uint64_t get_daemon_height() { return 4; }
    int get_restore_height() { return 0; }
    void sync(int, monero_wallet_listener& l) {
        trace->stage(trace->fault == "block poll" && trace->reads > 0 ? "poll" : "sync");
        l.on_sync_progress(3, 0, 3, 1, "ready");
    }
    void sync() {
        assert(listener);
        sync(0, *listener);
    }
    void start_syncing(int) { ++trace->starts; trace->stage("start"); }
    void stop_syncing() { ++trace->stops; trace->stage("stop"); }
    void add_listener(monero_wallet_listener& l) { trace->stage("listen"); assert(!listener); trace->callback = listener = &l; }
    void remove_listener(monero_wallet_listener& l) {
        assert(listener == &l);
        ++trace->removals;
        trace->stage("remove");
        trace->callback = listener = nullptr;
    }
    std::vector<std::shared_ptr<monero_transfer>> get_transfers(monero_transfer_query) {
        trace->touch();
        ++trace->reads;
        if (trace->dropOnHistory) {
            trace->offline = true;
            throw std::runtime_error("no connection to daemon");
        }
        if (trace->fault == "history" && trace->reads <= 3) listener->on_output_spent({});
        trace->stage("history");
        if (trace->fault == "record") {
            auto row = std::make_shared<monero_transfer>();
            row->m_tx = std::make_shared<monero_tx_wallet>();
            return {row};
        }
        if (trace->fault == "incomplete") return {std::make_shared<monero_transfer>()};
        return {};
    }
    ~monero_wallet_full() { assert(!listener); trace->destroyed = true; }
    void close(bool) {
        assert(!listener);
        trace->stage("close");
        trace->closed = true;
    }
};
}
using monero::monero_wallet_full;
using monero::monero_subaddress;
