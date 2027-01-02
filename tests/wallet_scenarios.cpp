using namespace neroshop;
static_assert(PICONERO < WOWOSHI);

void Wallet::on_sync_progress(uint64_t,uint64_t,uint64_t,double,const std::string&) { assert(false); }
void Wallet::on_output_received(const monero_output_wallet&) { assert(false); }
void Wallet::on_balances_changed(uint64_t,uint64_t) { assert(false); }
std::string Wallet::get_network_port() const { return "38081"; }

std::vector<QString> messages;
std::vector<bool> connections;
int clears = 0;
int retiring = 0;
void WalletManager::walletAboutToChange() {
    assert(getWallet()->is_opened());
    ++retiring;
}
void WalletManager::walletChanged() {}
void WalletManager::isOpenedChanged() {}
void WalletManager::balanceChanged() {}
void WalletManager::walletError(const QString& s) {
    assert(std::this_thread::get_id() == guiThread);
    messages.push_back(s);
}
void WalletManager::localConnectionFinished(bool ok) { connections.push_back(ok); }
void WalletManager::remoteConnectionFinished(bool ok, const QString&) { connections.push_back(ok); }
int waitingChanges = 0;
void WalletManager::syncWaitingChanged() { ++waitingChanges; }
void WalletManager::paymentPendingChanged() {}
void WalletManager::clearPaymentForm() { ++clears; }
void WalletManager::transfersChanged() {}

double longest = 0, longestGap = 0;
template<class F> void gui(F fn) {
    const auto before = Clock::now();
    fn();
    const double elapsed = std::chrono::duration<double,std::milli>(Clock::now()-before).count();
    longest = std::max(longest,elapsed);
    assert(elapsed < 100);
}
template<class F> void until(F condition, bool pump = true) {
    auto deadline = Clock::now() + 8s;
    while (!condition()) {
        assert(Clock::now() < deadline);
        if (pump) gui(tick);
        std::this_thread::sleep_for(1ms);
    }
}
auto openWallet(WalletManager& m, std::string fault = "") {
    messages.clear();
    connections.clear();
    clears = 0;
    current = std::make_shared<Trace>();
    current->fault = fault;
    gui([&] { assert(m.open("fake","correct") == 0); });
    return current;
}
void finish(WalletManager& m) {
    const int before = retiring;
    const bool wasOpen = m.isOpened();
    gui([&] { m.close(); });
    assert(retiring == before + (wasOpen ? 1 : 0));
    until([&] { return m.drained(); });
    assert(current->destroyed);
}
void online(WalletManager& m) {
    gui([&] { m.nodeConnect("127.0.0.1","38081"); });
    until([&] { return m.isSynced(); });
}
QVariantList recipients(double amount) {
    QVariantList list;
    for (double v : {0.25,amount}) {
        QVariantMap fields;
        fields["address"].text = "recipient";
        fields["amount"].number = v;
        list.append(fields);
    }
    return list;
}
void checkPayment(std::string stage, double amount, int count, std::string expected, bool multi = false) {
    WalletManager m;
    auto t = openWallet(m,stage);
    online(m);
    freed = 0;
    gui([&] {
        if (multi) m.transfer(recipients(amount));
        else m.transfer("address", amount);
    });
    until([&] { return !m.paymentPending(); });
    assert(messages.size() == 1 && messages[0].find(expected) != std::string::npos);
    if (count) {
        assert(clears == 1);
        assert(messages[0].find("Do not send it again") != std::string::npos);
        assert(freed == (amount == 2 ? 2 : 1));
    } else assert(clears == 0);
    assert(t->broadcasts == count);
    if (!std::isfinite(amount) || amount < PICONERO) assert(t->builds == 0);
    finish(m);
}
void connectionsTest() {
    for (bool local : {true,false}) {
        for (std::string fault : {"connect","offline","probe","sync","listen",""}) {
            WalletManager m;
            auto t = openWallet(m,fault);
            if (local) m.daemonConnect("test","example");
            else m.nodeConnect("HtTPs://127.0.0.1","443","test","example");
            until([] { return !connections.empty(); });
            if (fault == "connect" || fault == "offline" || fault == "probe") {
                assert(!connections.front() && messages.empty() && !t->starts);
                assert(t->probes == (fault == "connect" ? 0 : 1));
            } else {
                assert(connections.front());
                if (fault.empty()) {
                    until([&] { return m.isDaemonSynced(); });
                    assert(t->uri == (local ? "http://127.0.0.1:38081" : "https://127.0.0.1:443"));
                    assert(t->user == "test" && t->password == "example");
                    m.nodeConnect("127.0.0.1","38089");
                    until([&] { return m.isSynced(); });
                    assert(t->uri == "http://127.0.0.1:38089" && t->user.empty() && t->anonymous);
                    assert(t->removals == 1);
                } else until([] { return messages.size() == 1; });
            }
            finish(m);
            assert(connections.size() == (fault.empty() ? 2 : 1));
            if (fault == "listen") assert(t->removals == 0);
        }
    }
}

void cancelRetry() {
    WalletManager m;
    auto t = openWallet(m);
    t->offline = true;
    m.nodeConnect("127.0.0.1", "38089");
    until([] { return !connections.empty(); });
    assert(!connections.front());
    const int probes = t->probes;
    gui([&] { m.cancelNodeSync(); });
    t->offline = false;
    const auto deadline = Clock::now() + 5500ms;
    until([&] { return Clock::now() >= deadline; });
    assert(t->probes == probes && connections.size() == 1);
    assert(!m.isConnectedToDaemon() && !m.isSynced() && !m.syncWaiting());
    m.daemonConnect();
    until([&] { return m.isSynced(); });
    assert(t->uri == "http://127.0.0.1:38081");
    finish(m);
}

void retryFirstProbe() {
    WalletManager m;
    auto t = openWallet(m);
    t->offline = true;
    m.nodeConnect("127.0.0.1", "38089", "test", "example");
    until([] { return !connections.empty(); });
    assert(!connections.front() && !m.isConnectedToDaemon());
    t->offline = false;
    until([&] { return m.isSynced(); });
    assert(t->uri == "http://127.0.0.1:38089" && t->user == "test" && t->password == "example");
    assert(connections == std::vector<bool>({false,true}));
    const int before = t->probes;
    until([&] { return t->probes > before; });
    assert(messages.empty() && !t->broadcasts);
    finish(m);
}

void connectionLoss() {
    for (bool throws : {false, true}) {
        WalletManager m;
        auto t = openWallet(m);
        online(m);
        auto refresh = [&] {
            int probes = t->probes;
            t->callback->on_output_spent({});
            until([&] { return t->probes > probes; });
        };
        t->probeError = throws;
        t->offline = true;
        refresh();
        until([&] { return !m.isConnectedToDaemon(); });
        assert(!m.isConnectedToDaemon() && !m.isSynced() && !m.isDaemonSynced());
        assert(messages.size() == 1 && !m.getWallet()->session_synced());
        assert(!m.getWallet()->session_connected());
        // No callback or manual reconnect after the drop.
        t->offline = t->probeError = false;
        until([&] { return m.isSynced(); });
        assert(m.isConnectedToDaemon() && m.isDaemonSynced());
        assert(m.getWallet()->session_connected());
        assert(connections.size() == 1 && messages.size() == 1);
        finish(m);
    }
}

void offlinePage() {
    WalletManager m;
    auto t = openWallet(m, "record");
    t->dropOnHistory = true;
    auto readPage = [&] {
        assert(m.isOpened() && !m.isConnectedToDaemon() && !m.isSynced() && !m.isDaemonSynced());
        assert(m.getTransfers().empty() && m.getSyncHeight() == 0);
        assert(m.getBalanceLocked() == 2 && m.getBalanceUnlocked() == 2);
        assert(m.getPrimaryAddress() == "address" && m.getAddressesAll().size() == 1);
        assert(t->reads == 0);
    };
    readPage();
    t->probeError = true;
    m.nodeConnect("127.0.0.1", "38081");
    until([] { return !connections.empty(); });
    assert(!connections.front());
    readPage();

    t->probeError = t->dropOnHistory = false;
    online(m);
    assert(m.getTransfers().size() == 1);
    t->dropOnHistory = true;
    t->callback->on_output_spent({});
    until([] { return !messages.empty(); });
    assert(!m.isConnectedToDaemon() && !m.isSynced() && !m.isDaemonSynced());
    assert(!m.getWallet()->session_synced());
    assert(m.getTransfers().size() == 1 && m.getBalanceUnlocked() == 2);
    assert(m.signMessage("note") == "signed note");
    m.transfer("recipient", 1);
    assert(messages.back().find("Payment not sent") == 0 && t->broadcasts == 0);
    t->offline = t->dropOnHistory = false;
    online(m);
    assert(m.isConnectedToDaemon() && m.isDaemonSynced() && t->reads == 3);
    finish(m);
}

void incompleteSnapshot() {
    WalletManager m;
    openWallet(m, "missing fields");
    assert(std::isnan(m.getBalanceLocked(0)) && std::isnan(m.getBalanceUnlocked(0, 0)));
    assert(m.getBalanceUnlocked(0) == 2 && m.getBalanceLocked(0, 0) == 2);
    assert(m.getAddressesAll().size() == 1);
    assert(m.getAddressesUsed().empty() && m.getAddressesUnused().empty());
    assert(m.createUniqueSubaddressObject(0).empty() && messages.size() == 1);
    finish(m);
}

void queuedPaymentOnDisconnect() {
    WalletManager m;
    auto t = openWallet(m, "block recheck");
    online(m);
    t->callback->on_output_spent({});
    until([&] { return t->entered.load(); });
    m.transfer("recipient", 1);
    assert(m.paymentPending());
    t->offline = true;
    t->release = true;
    until([&] { return !m.paymentPending(); });
    assert(!t->builds && !t->broadcasts && !clears);
    assert(messages.back().find("Payment not sent") == 0);
    finish(m);
}

void switchDuringSync() {
    WalletManager m;
    auto t = openWallet(m, "block sync");
    m.nodeConnect("first", "38081");
    until([&] { return t->entered.load(); });
    gui([&] { m.nodeConnect("second", "38089"); });
    assert(!m.isConnectedToDaemon() && !m.isSynced());
    t->release = true;
    until([&] { return m.isSynced(); });
    assert(t->uri == "http://second:38089" && t->reads == 1);
    finish(m);
}

int QGuiApplication::exec() {
    exited = false;
    deadline = 0;
    auto flush = [] { if (deferred) std::exchange(deferred, {})(); };
    // Closing the last widget can signal lastWindowClosed while Quick stays open.
    gui(closeDialog);
    flush();
    assert(!deadline && !exited && !current->keysClosed);
    root.deliver(QEvent::WindowStateChange);
    root.visible = false;
    root.deliver(QEvent::Hide);
    gui(closeDialog);
    flush();
    assert(!deadline && !exited && !current->keysClosed);
    root.visible = true;
    gui([&] { root.deliver(QEvent::Close); });
    flush(); // The main window rejected the close.
    assert(!deadline && !exited && !current->keysClosed);
    gui([&] { root.deliver(QEvent::Close); });
    root.visible = false;
    gui(flush);
    assert(current->keysClosed);
    assert(deadline > 0 && deadline <= 2000);
    auto end = Clock::now() + std::chrono::milliseconds(deadline);
    auto previous = Clock::now();
    while (!exited && Clock::now() < end) {
        const auto now = Clock::now();
        longestGap = std::max(longestGap, std::chrono::duration<double,std::milli>(now - previous).count());
        previous = now;
        gui([&] { tick(); drainTick(); });
        std::this_thread::sleep_for(2ms);
    }
    if (!exited) gui(quit);
    return 0;
}

void windowClose() {
    WalletManager m;
    auto t = openWallet(m);
    online(m);
    QGuiApplication app;
    const auto start = Clock::now();
    assert(window(app, &m) == 0);
    assert(exited && m.drained() && t->closed && t->destroyed);
    assert(Clock::now() - start < 1s);
}

void windowTimeout() {
    auto m = std::make_unique<WalletManager>();
    auto t = openWallet(*m, "block relay");
    online(*m);
    m->transfer("recipient",1);
    until([&] { return t->entered.load(); });
    QGuiApplication app;
    const auto start = Clock::now();
    assert(window(app, m.get()) == 0);
    const auto elapsed = Clock::now() - start;
    assert(elapsed >= 1900ms && elapsed < 2500ms);
    assert(exited && !m->drained() && t->stops == 0 && !t->destroyed);
    gui([&] { m.reset(); });
    t->release = true;
    until([&] { return t->destroyed.load(); }, false);
    assert(t->broadcasts == 1 && t->removals == 1);
}

void checkLocal(WalletManager& m, Seller& u) {
    auto& client = *Client::get_main_client();
    client = {};
    client.listing = R"({"metadata":"listing","seller_id":"address","quantity":5})";
    auto listing = nlohmann::json::parse(client.listing);
    listing["signature"] = "signed " + get_signed_text(client.listing);
    client.listing = listing.dump();
    int failures = 0;
    auto check = [&](const char* name, bool ok) {
        if (!ok) { ++failures; std::cerr << "Failed: " << name << std::endl; }
    };
    gui([&] {
        check("sign", m.signMessage("data") == "signed data");
        check("verify", m.verifyMessage("data","signed data") && !m.verifyMessage("bad","signed data"));
        check("password", m.verifyPassword("correct") && !m.verifyPassword("wrong"));
        check("seed", m.getSeed() == "test seed" && m.getSeedList().size() == 2 && m.getSeedLanguage() == "Deutsch");
        check("address", u.get_wallet()->get_primary_address() == "address" && m.getPrimaryAddress() == "address");
        u.send_message("recipient", "note", "public");
        check("message", client.sent == "signed note");
        u.set_stock_quantity("listing", 3);
        listing["quantity"] = 3;
        listing["last_updated"] = "today";
        listing["signature"] = "signed " + get_signed_text(listing.dump());
        check("stock", client.updated == listing.dump());
        check("wallet", u.has_wallet());
        check("balance", m.getBalanceLocked() == 2 && m.getBalanceUnlocked() == 2 &&
              m.getBalanceLocked(0,0) == 2 && m.getBalanceUnlocked(0) == 2);
    });
    assert(!failures);
}

void accessTest() {
    for (std::string job : {"sync", "history", "relay", "poll"}) {
        WalletManager m;
        auto t = openWallet(m, "block " + job);
        Seller u;
        u.set_wallet(m.getWallet());
        auto owner = u.get_wallet()->weak_from_this();
        m.daemonConnect();
        if (job == "relay") {
            until([&] { return m.isSynced(); });
            m.transfer("address", 1);
        }
        until([&] { return t->entered.load(); });
        checkLocal(m, u);
        gui([&] {
            std::string address = "old";
            u.on_order_received(address);
            assert(address.empty());
            assert(m.getWallet()->verify_sender("data", "sender", "signed data"));
            assert(m.getWallet()->verify_spend_key("data", "sender", "signed data"));
            assert(!m.getWallet()->verify_spend_key("data", "sender", "wrong"));
            assert(m.getAddressesUsed().size() == 1 && m.getAddressesAll().front() == "address");
            assert(m.getTransfers().empty() && std::isnan(m.getBalanceUnlocked(5)));
            assert(m.createUniqueSubaddressObject(0).empty());
            assert(messages.back().find("busy") != std::string::npos);
        });
        if (job == "poll") {
            assert(m.isSynced() && u.has_wallet_synced());
            gui([&] { m.transfer("recipient", 1); });
            assert(m.paymentPending() && t->broadcasts == 0);
            messages.clear();
            const auto limit = Clock::now() + 9s;
            while (messages.empty() && Clock::now() < limit) {
                gui(tick);
                std::this_thread::sleep_for(10ms);
            }
            tick();
            assert(messages.empty() && !m.syncWaiting() && waitingChanges == 0);
            assert(m.isSynced() && m.isConnectedToDaemon() && m.paymentPending());
            assert(u.has_wallet_synced() && m.verifyPassword("correct"));
            t->release = true;
            until([&] { return !m.paymentPending(); });
            until([&] { return m.isSynced() && m.isConnectedToDaemon(); });
            assert(t->broadcasts == 1 && clears == 1 && connections.size() == 1);
            finish(m);
            continue;
        }
        auto unavailable = [&] {
            assert(!m.verifyPassword("correct") && !m.verifyMessage("data","signed data"));
            assert(m.getSeed().empty() && m.getSeedList().empty() && m.getPrimaryAddress().empty());
            assert(m.signMessage("data").empty() && !u.has_wallet() && !u.has_wallet_synced());
            assert(!u.get_wallet()->verify_password("correct") && u.get_wallet()->get_seed().empty());
            auto& client = *Client::get_main_client();
            client.updated.clear();
            client.sent.clear();
            u.send_message("recipient", "note", "public");
            u.set_stock_quantity("listing", 4);
            assert(client.sent.empty() && client.updated.empty());
            assert(m.createUniqueSubaddressObject(0).empty() && messages.back() == "Wallet is closed.");
            assert(std::isnan(m.getBalanceLocked(0)) && m.getTransfers().empty());
        };
        gui([&] { m.close(); });
        gui(unavailable);
        assert(t->keysClosed && !t->destroyed);
        t->release = true;
        until([&] { return m.drained(); });
        assert(!owner.expired() && t->destroyed);
        gui(unavailable);
        u.set_wallet(nullptr);
    }
}

void seedLanguages() {
    for (auto pair : {std::pair{"Spanish", "Español"}, {"Japanese", "日本語"},
                      {"Chinese (simplified)", "简体中文 (中国)"}}) {
        WalletManager m;
        current = std::make_shared<Trace>();
        current->requested = pair.first;
        current->language = pair.second;
        assert(!m.createRandomWallet("correct", "correct", "new"));
        // The full wallet reports a native name, even for an English request.
        const auto language = m.getWallet()->get_monero_wallet()->get_seed_language();
        assert(!language.empty() && m.getSeedLanguage() == language);
        finish(m);
    }
}

void keySources() {
    {
        WalletManager m;
        openWallet(m, "accounts");
        assert(m.getBalanceLocked(1) == 1 && m.getBalanceUnlocked(1,0) == 0);
        online(m);
        assert(m.getBalanceUnlocked(1) == 0.5 && m.getBalanceUnlocked(1,0) == 0.5);
        Seller seller;
        seller.set_wallet(m.getWallet());
        std::string address;
        seller.on_order_received(address);
        assert(address == "sub");
        finish(m);
    }
    {
        WalletManager m;
        openWallet(m, "balances");
        assert(std::isnan(m.getBalanceLocked()) && std::isnan(m.getBalanceUnlocked(0)));
        assert(messages.size() == 1 && m.getSeedList().size() == 2);
        finish(m);
    }
    for (std::string source : {"random", "seed", "keys", "independent", "watch", "missing", "bad seed", "incompatible"}) {
        WalletManager m;
        current = std::make_shared<Trace>();
        current->fault = source;
        if (source == "bad seed" || source == "incompatible") {
            assert(m.createRandomWallet("correct","correct","new") != 0 && !m.isOpened());
            continue;
        }
        if (source == "random") assert(!m.createRandomWallet("correct","correct","new"));
        else if (source == "seed") assert(!m.restoreFromSeed("test seed", 0));
        else if (source == "keys" || source == "watch")
            assert(!m.restoreFromKeys("address", "view", source == "watch" ? "" : "spend"));
        else assert(!m.open("fake","correct"));
        bool canSign = source != "watch" && source != "missing";
        assert(m.getPrimaryAddress() == "address" && m.verifyMessage("ok","signed ok"));
        assert(!m.signMessage("data").empty() == canSign);
        assert(m.verifyPassword(source == "seed" || source == "keys" ? "" : "correct") == canSign);
        assert(!m.getSeed().empty() == (canSign && source != "independent"));
        assert(!m.createUniqueSubaddressObject(0).empty());
        assert(m.getAddressesUnused().front() == "sub" && m.getBalanceLocked(0,1) == 0);
        finish(m);
    }
}

void closeRace() {
    WalletManager m;
    auto t = openWallet(m,"block close");
    User u;
    u.set_wallet(m.getWallet());
    auto* w = u.get_wallet();
    std::atomic<bool> running{false};
    std::thread reader([&] {
        running = true;
        for (int i = 0; i < 10000; ++i) {
            w->verify_password("correct");
            w->get_seed();
            w->sign_message("note", monero_message_signature_type::SIGN_WITH_SPEND_KEY);
        }
    });
    until([&] { return running.load(); });
    m.close();
    until([&] { return t->entered.load(); });
    t->release = true;
    until([&] { return m.drained(); });
    reader.join();
    assert(!u.has_wallet() && !w->verify_password("correct"));
}

void cleanupTest() {
    for (std::string fault : {"remove","stop"}) {
        WalletManager m;
        auto t = openWallet(m, fault);
        online(m);
        auto* listener = t->callback;
        m.nodeConnect("other","38089");
        until([&] { return m.isSynced(); });
        assert(t->stops == 3 && t->uri == "http://other:38089");
        assert(messages.size() == 1 && connections.size() == 2);
        m.close();
        until([&] { return m.drained(); });
        assert(t->stops == 6 && messages.size() == 2 && !t->destroyed);
        listener->on_balances_changed(1,1);
    }
}

void cancelSweep() {
    WalletManager m;
    auto t = openWallet(m,"block relay");
    online(m);
    m.transfer("recipient",2);
    until([&] { return t->entered.load(); });
    m.nodeConnect("other","38089");
    t->release = true;
    until([&] { return m.isSynced() && !m.paymentPending(); });
    assert(t->broadcasts == 1 && clears == 1 && messages.size() == 1);
    assert(messages[0].find("may have been sent. Do not send it again") != std::string::npos);
    finish(m);
}

void notificationTest() {
    WalletManager m;
    auto t = openWallet(m);
    online(m);
    monero_output_wallet output;
    output.m_tx = std::make_shared<monero_tx_wallet>();
    output.m_tx->m_is_confirmed.value = true;
    output.m_amount.value = 1250000000000ULL;
    t->callback->on_output_received(output);
    tick();
    assert(toasts.size() == 1 && toasts[0].find("Received +1.250000 XMR") == 0);
    finish(m);
    m.shutdown();
    assert(m.open("fake","correct") == static_cast<int>(WalletError::IsNotOpened));
    assert(m.drained());
}

void lifecycle() {
    for (std::string action : {"switch","close","replace","quit","destroy"}) {
        for (std::string job : {"sync","relay","probe","stop","create"}) {
            auto m = std::make_unique<WalletManager>();
            auto t = openWallet(*m,"block " + job);
            if (job == "relay" || job == "create" || job == "stop") {
                online(*m);
                if (job != "stop") {
                    gui([&] { m->transfer("recipient",1); });
                    until([&] { return t->entered.load(); });
                    gui([&] { m->transfer("recipient",1); });
                }
            } else {
                m->nodeConnect("127.0.0.1","38081");
                until([&] { return t->entered.load(); });
            }
            const bool destroyed = action == "destroy";
            const int before = retiring;
            gui([&] {
                if (action == "switch") m->nodeConnect("127.0.0.1","38089");
                if (action == "close") m->close();
                if (action == "replace") openWallet(*m);
                if (action == "quit") aboutToQuit();
                if (destroyed) m.reset();
            });
            assert(retiring == before + (action == "switch" ? 0 : 1));
            until([&] { return t->entered.load(); }, !destroyed);
            if (job != "stop") assert(t->stops == 0);
            assert(!t->closed && !t->destroyed && t->entered);
            if (action == "switch" && job == "sync") {
                auto deadline = Clock::now() + 250ms;
                while (Clock::now() < deadline) {
                    gui([&] {
                        tick();
                        assert(!m->isSynced() && !m->isConnectedToDaemon());
                        m->getSyncPercentage();
                        m->getTransfers();
                    });
                    std::this_thread::sleep_for(2ms);
                }
                assert(!t->closed && t->probes == 1);
            }
            if (action == "quit") {
                assert(!m->drained());
                m.reset();
            }
            t->release = true;
            if (action == "switch") {
                until([&] { return m->isSynced(); });
                assert(t->uri == "http://127.0.0.1:38089");
                finish(*m);
            } else {
                until([&] { return t->destroyed.load(); }, bool(m));
                if (m) finish(*m);
            }
            assert(t->closed && t->broadcasts == (job == "relay" ? 1 : 0));
            if (m && (job == "relay" || job == "create")) {
                assert(messages.size() == 1);
                assert(messages.front().find(job == "relay" ? "Payment sent" : "Payment not sent") == 0);
            }
        }
    }
}
int main() {
    {
        WalletManager m;
        for (int i=0;i<5;++i) {
            assert(!m.isSynced() && !m.isDaemonSynced() && !m.isConnectedToDaemon());
            m.getTransfers();
            tick();
        }
        assert(messages.empty());
    }
    offlinePage();
    incompleteSnapshot();
    windowClose();
    cancelRetry();
    retryFirstProbe();
    connectionLoss();
    queuedPaymentOnDisconnect();
    switchDuringSync();
    seedLanguages();
    connectionsTest();
    for (double invalid : {0.,-1.,1e-13,std::nan(""),1e100,std::numeric_limits<double>::infinity()}) {
        checkPayment("",invalid,0,"not sent");
        checkPayment("",invalid,0,"not sent",true);
    }
    checkPayment("",PICONERO,1,"Payment sent");
    checkPayment("",1,1,"Payment sent",true);
    checkPayment("create",1,0,"not sent");
    checkPayment("create",1,0,"not sent",true);
    checkPayment("relay",1,1,"may have been sent",true);
    checkPayment("relay",1,1,"may have been sent");
    checkPayment("empty",1,1,"may have been sent");
    checkPayment("sweep",2,0,"not sent");
    checkPayment("nothing",2,0,"not sent");
    checkPayment("relay",2,1,"may have been sent");
    checkPayment("partial",2,2,"may have been sent");
    checkPayment("",2,2,"Payment sent");
    {
        WalletManager m;
        auto t = openWallet(m,"history");
        online(m);
        until([&] { return t->reads > 3; });
        tick();
        assert(messages.size() == 1 && m.getTransfers().empty());
        finish(m);
    }
    {
        WalletManager m;
        openWallet(m,"incomplete");
        online(m);
        assert(messages.size() == 1 && m.getTransfers().empty());
        finish(m);
    }
    {
        WalletManager m;
        auto t = openWallet(m,"close");
        finish(m);
        assert(t->destroyed && messages.size() == 1);
    }
    {
        WalletManager m;
        openWallet(m,"record");
        online(m);
        assert(m.getTransfers().size() == 1 && m.getTransfers()[0].toMap().count("hash"));
        finish(m);
        assert(m.getTransfers().empty());
    }
    accessTest();
    keySources();
    closeRace();
    cleanupTest();
    cancelSweep();
    notificationTest();
    lifecycle();
    windowTimeout();
    std::cout << "Manager, payments, probes and lifecycle passed. Longest GUI call: "
              << std::fixed << std::setprecision(3) << longest << " ms, longest 2 ms heartbeat gap: " << longestGap << " ms\n";
    assert(longestGap < 100 && longestGap >= 2);
}
