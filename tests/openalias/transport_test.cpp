// In-process SOCKS5 and HTTPS doubles. Capture the exact proxy, hostname,
// request and body at createRequest, before Qt can open a socket.
// Build and run with the commands in dialog_test.cpp.
#include "gui/openalias_resolver.hpp"
#include "core/network/openalias.hpp"

#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QtTest>
#include <cstring>

namespace {
const QString alias = QStringLiteral("donate@example.org");
const QString endpoint = QStringLiteral("https://resolver.example/dns-query");
const QString address(95, QLatin1Char('4')); // syntax fixture, not a wallet address

QNetworkProxy socks(quint16 port = 19052) {
    return QNetworkProxy(QNetworkProxy::Socks5Proxy, "127.0.0.1", port);
}

QByteArray answer() {
    const auto query = neroshop::openalias::make_query(alias.toStdString());
    QByteArray packet = QByteArray::fromStdString(query.value());
    // ID 0, QR/RD/RA/AD, one question and one TXT answer.
    packet.replace(0, 12, QByteArray::fromHex("000081a00001000100000000"));
    packet.truncate(packet.indexOf('\0', 12) + 5);
    const QByteArray txt = "oa1:xmr recipient_address=" + address.toLatin1() + "; recipient_name=Alice;";
    return packet + QByteArray::fromHex("c00c001000010000003c00")
           + char(txt.size() + 1) + char(txt.size()) + txt;
}

class Reply : public QNetworkReply {
public:
    explicit Reply(const QNetworkRequest& request, QObject* parent) : QNetworkReply(parent) {
        setRequest(request);
        setUrl(request.url());
        setOpenMode(ReadOnly | Unbuffered);
    }

    void complete(QByteArray body, int status = 200, QByteArray type = "application/dns-message") {
        setAttribute(QNetworkRequest::HttpStatusCodeAttribute, status);
        setRawHeader("Content-Type", type);
        body_ = body;
        emit readyRead();
        setFinished(true);
        emit finished();
    }

    void proxyFailure() {
        setError(ProxyConnectionRefusedError, "no listener");
        complete(answer());
    }

    // What Qt 5 reports when nothing listens on the SOCKS5 port.
    void refusedProxy() {
        setError(UnknownNetworkError, "Connection to proxy refused");
        setFinished(true);
        emit finished();
    }

    void tlsFailure() {
        setError(SslHandshakeFailedError, "certificate rejected");
        complete(answer());
    }

    void abort() override {
        aborted = true;
        setError(OperationCanceledError, "cancelled");
        emit finished();
    }

    qint64 bytesAvailable() const override { return body_.size(); }
    bool aborted = false;

protected:
    qint64 readData(char* dest, qint64 limit) override {
        if (body_.isEmpty()) return -1;
        int count = int(qMin<qint64>(limit, body_.size()));
        std::memcpy(dest, body_.constData(), count);
        body_.remove(0, count);
        return count;
    }

private:
    QByteArray body_;
};

class Network : public QNetworkAccessManager {
public:
    Reply* last = nullptr;
    Operation operation = UnknownOperation;
    QNetworkRequest request;
    QByteArray data;

protected:
    QNetworkReply* createRequest(Operation op, const QNetworkRequest& req, QIODevice* body) override {
        operation = op;
        request = req;
        if (body) data = body->readAll();
        last = new Reply(req, this);
        return last;
    }
};
}

class TransportTest : public QObject {
    Q_OBJECT
private slots:
    void init() { QNetworkProxy::setApplicationProxy(socks()); }
    void cleanup() { QNetworkProxy::setApplicationProxy(QNetworkProxy(QNetworkProxy::NoProxy)); }

    void noFallback() {
        Network network;
        neroshop::OpenAliasResolver resolver(network);
        QNetworkProxy noLookup = socks();
        noLookup.setCapabilities(QNetworkProxy::TunnelingCapability);
        for (const auto& proxy : {QNetworkProxy(QNetworkProxy::NoProxy), socks(0), noLookup,
                                  QNetworkProxy(QNetworkProxy::HttpProxy, "127.0.0.1", 3128),
                                  QNetworkProxy(QNetworkProxy::Socks5Proxy, "proxy.example", 9050)}) {
            QNetworkProxy::setApplicationProxy(proxy);
            resolver.lookup(alias, endpoint);
            QVERIFY(!network.last);
            QVERIFY(!resolver.error().isEmpty());
            QVERIFY(!resolver.busy());
        }
    }

    void rejectBadInputsBeforePosting() {
        Network network;
        neroshop::OpenAliasResolver resolver(network);
        for (const char* url : {"", "http://resolver.example/dns-query", "https://user@resolver.example/dns",
                               "https://localhost/dns", "https://127.0.0.1/dns", "https://[::1]/dns",
                               "https://resolver.example:0/dns", "https://resolver.example/dns?foo",
                               "https://resolver.example/dns#bar", "https://a.localhost/dns"}) {
            resolver.lookup(alias, url);
            QVERIFY(!network.last);
            QVERIFY(!resolver.error().isEmpty());
        }
        resolver.lookup("donate@@example.org", endpoint);
        QVERIFY(!network.last);
    }

    void postOnlyViaSelectedProxy() {
        Network network;
        neroshop::OpenAliasResolver resolver(network);
        resolver.lookup(alias, endpoint);
        QVERIFY(resolver.busy());
        QVERIFY(network.proxy() == socks());
        QCOMPARE(network.operation, QNetworkAccessManager::PostOperation);
        QCOMPARE(network.request.url(), QUrl(endpoint));
        QCOMPARE(network.request.rawHeader("Content-Type"), QByteArray("application/dns-message"));
        // Quad9 answers HTTP/1.1 with "505 HTTP Version Not Supported".
        QVERIFY(network.request.attribute(QNetworkRequest::Http2AllowedAttribute).toBool());
        // Qt would otherwise send the system locale to the resolver.
        QCOMPARE(network.request.rawHeader("Accept-Language"), QByteArray("en-US,en;q=0.9"));
        QCOMPARE(network.request.attribute(QNetworkRequest::RedirectPolicyAttribute).toInt(),
                 int(QNetworkRequest::ManualRedirectPolicy));
        QCOMPARE(network.request.attribute(QNetworkRequest::CookieSaveControlAttribute).toInt(),
                 int(QNetworkRequest::Manual));
        QCOMPARE(network.data, QByteArray::fromStdString(neroshop::openalias::make_query(alias.toStdString()).value()));
        network.last->complete(answer());
        QVERIFY(!resolver.busy());
        QCOMPARE(resolver.candidate(), address);
        QCOMPARE(resolver.recipientName(), QStringLiteral("Alice"));
        QVERIFY(resolver.isCurrent(alias, endpoint));
        QVERIFY(!resolver.isCurrent("other@example.org", endpoint));
        QVERIFY(!resolver.isCurrent(alias, "https://other.example/dns-query"));
        QNetworkProxy::setApplicationProxy(socks(19053));
        QVERIFY(!resolver.isCurrent(alias, endpoint));
    }

    void proxyModes() {
        Network network;
        neroshop::OpenAliasResolver resolver(network);
        for (auto port : {9052, 4447, 19123}) {
            QNetworkProxy::setApplicationProxy(socks(port));
            resolver.lookup(alias, endpoint);
            QVERIFY(resolver.busy());
            QVERIFY(network.proxy() == socks(port));
            QVERIFY(network.proxy().capabilities().testFlag(QNetworkProxy::HostNameLookupCapability));
            QCOMPARE(network.request.url().host(), QStringLiteral("resolver.example"));
            network.last->complete(answer());
            QVERIFY(resolver.isCurrent(alias, endpoint));
            resolver.cancel();
            QVERIFY(resolver.recipientName().isEmpty());
        }
    }

    void dnsErrors() {
        Network network;
        neroshop::OpenAliasResolver resolver(network);
        auto negative = QByteArray::fromStdString(neroshop::openalias::make_query(alias.toStdString()).value());
        negative[2] = char(0x81);
        negative[3] = char(0x83);
        resolver.lookup(alias, endpoint);
        network.last->complete(negative);
        QVERIFY(resolver.error().contains("does not exist"));
        negative[3] = char(0xa0);
        resolver.lookup(alias, endpoint);
        network.last->complete(negative);
        QVERIFY(resolver.error().contains("No Monero address"));
        auto unsignedReply = answer();
        unsignedReply[3] = char(0x80);
        resolver.lookup(alias, endpoint);
        network.last->complete(unsignedReply);
        QVERIFY(resolver.error().contains("DNSSEC"));
        QVERIFY(resolver.candidate().isEmpty());
    }

    void staleResults() {
        Network network;
        neroshop::OpenAliasResolver resolver(network);
        resolver.lookup(alias, endpoint);
        auto old = network.last;
        resolver.lookup(alias, endpoint);
        QVERIFY(old->aborted);
        old->complete(answer());
        QVERIFY(resolver.busy());
        QVERIFY(resolver.candidate().isEmpty());
        QNetworkProxy::setApplicationProxy(socks(19053));
        network.last->complete(answer());
        QVERIFY(!resolver.busy());
        QVERIFY(resolver.candidate().isEmpty());
        resolver.lookup(alias, endpoint);
        QVERIFY(network.proxy() == socks(19053));
        resolver.cancel();
        QVERIFY(network.last->aborted);
        network.last->complete(answer());
        QVERIFY(resolver.candidate().isEmpty());
    }

    void rejectBadResponses() {
        Network network;
        neroshop::OpenAliasResolver resolver(network);
        auto rejected = [&] {
            QVERIFY(!resolver.busy());
            QVERIFY(resolver.candidate().isEmpty());
            QVERIFY(!resolver.error().isEmpty());
            QVERIFY(!resolver.error().contains(alias));
        };
        resolver.lookup(alias, endpoint);
        network.last->proxyFailure();
        rejected();
        QVERIFY(resolver.error().contains("Tor or I2P is running"));
        resolver.lookup(alias, endpoint);
        network.last->refusedProxy();
        rejected();
        QVERIFY(resolver.error().contains("Tor or I2P is running"));
        resolver.lookup(alias, endpoint);
        network.last->tlsFailure();
        rejected();
        resolver.lookup(alias, endpoint);
        network.last->complete(answer(), 200, QByteArray());
        rejected();
        resolver.lookup(alias, endpoint);
        network.last->complete(answer(), 302);
        rejected();
        resolver.lookup(alias, endpoint);
        network.last->complete(answer(), 200, "text/html");
        rejected();
        resolver.lookup(alias, endpoint);
        network.last->complete(QByteArray(65536, 'x'));
        rejected();
        resolver.lookup(alias, endpoint);
        network.last->complete("bad packet");
        rejected();
    }
};

QTEST_GUILESS_MAIN(TransportTest)
#include "transport_test.moc"
