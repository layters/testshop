#include "openalias_resolver.hpp"
#include "../core/network/openalias.hpp"

#include <QHostAddress>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QUrl>

namespace neroshop {
namespace {
constexpr int maxResponse = 65535;
constexpr int timeoutMs = 15000;

bool permittedProxy(const QNetworkProxy& proxy) {
    return proxy.type() == QNetworkProxy::Socks5Proxy
        && proxy.hostName() == QStringLiteral("127.0.0.1") && proxy.port() != 0
        && proxy.capabilities().testFlag(QNetworkProxy::TunnelingCapability)
        && proxy.capabilities().testFlag(QNetworkProxy::HostNameLookupCapability);
}

bool validResolver(const QUrl& url) {
    // Qt may bypass a proxy for loopback destinations. Only accept an HTTPS
    // service with an ordinary DNS hostname, without credentials or URL templates.
    const QString host = url.host();
    return url.isValid() && url.scheme() == QStringLiteral("https")
        && !url.authority().contains('@') && !url.hasQuery() && !url.hasFragment()
        && url.port(443) > 0 && !url.path().isEmpty()
        && QHostAddress(host).isNull() && !host.endsWith(".localhost", Qt::CaseInsensitive)
        && !host.endsWith(".local", Qt::CaseInsensitive)
        && !host.contains('@') && openalias::normalize(host.toStdString()).has_value();
}
} // namespace

OpenAliasResolver::OpenAliasResolver(QObject* parent)
    : OpenAliasResolver(*new QNetworkAccessManager, parent) {
    network_->setParent(this);
}

OpenAliasResolver::OpenAliasResolver(QNetworkAccessManager& network, QObject* parent)
    : QObject(parent), network_(&network) {
    deadline_.setSingleShot(true);
    connect(&deadline_, &QTimer::timeout, this, [this] {
        reset(tr("The OpenAlias lookup timed out. Check the proxy and network."));
    });
}

void OpenAliasResolver::reset(const QString& error) {
    deadline_.stop();
    if (reply_) {
        auto* old = reply_;
        reply_ = nullptr;
        old->disconnect(this);
        if (!old->isFinished()) old->abort();
        old->deleteLater();
    }
    alias_.clear();
    endpoint_.clear();
    candidate_.clear();
    recipientName_.clear();
    error_ = error;
    emit changed();
}

void OpenAliasResolver::cancel() {
    reset();
}

bool OpenAliasResolver::isAlias(const QString& alias) const {
    return openalias::normalize(alias.toStdString()).has_value();
}

bool OpenAliasResolver::isCurrent(const QString& alias, const QString& endpoint) const {
    const auto active = QNetworkProxy::applicationProxy();
    return !candidate_.isEmpty() && alias == alias_ && endpoint == endpoint_
        && permittedProxy(active) && proxy_ == active;
}

void OpenAliasResolver::lookup(const QString& alias, const QString& endpoint) {
    cancel();
    const auto query = openalias::make_query(alias.toStdString());
    if (!query) return reset(tr("Invalid OpenAlias name."));
    const QUrl url(endpoint, QUrl::StrictMode);
    if (!validResolver(url))
        return reset(tr("Enter the HTTPS URL of a DNS-over-HTTPS resolver."));
    proxy_ = QNetworkProxy::applicationProxy();
    if (!permittedProxy(proxy_))
        return reset(tr("A Tor or I2P SOCKS5 proxy with remote DNS is required."));

    alias_ = alias;
    endpoint_ = endpoint;
    // This manager belongs to the dialog. Never reuse a connection opened
    // before a change of proxy, even when the resolver URL is unchanged.
    network_->clearConnectionCache();
    network_->setProxy(proxy_);
    QNetworkRequest request(url);
    // RFC 8484 expects HTTP/2 and the default resolver refuses HTTP/1.1; Qt 5 has it off.
    request.setAttribute(QNetworkRequest::Http2AllowedAttribute, true);
    request.setRawHeader("Accept", "application/dns-message");
    request.setRawHeader("Content-Type", "application/dns-message");
    request.setRawHeader("Accept-Encoding", "identity");
    // Otherwise Qt adds the system locale.
    request.setRawHeader("Accept-Language", "en-US,en;q=0.9");
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    request.setAttribute(QNetworkRequest::CacheLoadControlAttribute, QNetworkRequest::AlwaysNetwork);
    request.setAttribute(QNetworkRequest::CacheSaveControlAttribute, false);
    request.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
    request.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
    request.setAttribute(QNetworkRequest::AuthenticationReuseAttribute, QNetworkRequest::Manual);

    reply_ = network_->post(request, QByteArray::fromStdString(*query));
    reply_->setReadBufferSize(maxResponse + 1);
    connect(reply_, &QNetworkReply::readyRead, this, [this] {
        if (reply_->bytesAvailable() > maxResponse)
            reset(tr("The resolver response was too large."));
    });
    connect(reply_, &QNetworkReply::finished, this, &OpenAliasResolver::finish);
    deadline_.start(timeoutMs);
    emit changed();
}

void OpenAliasResolver::finish() {
    deadline_.stop();
    auto* reply = reply_;
    reply_ = nullptr;
    reply->disconnect(this);
    reply->deleteLater();

    const auto active = QNetworkProxy::applicationProxy();
    // Codes below 200 are network and proxy failures. Qt 5 reports a refused
    // SOCKS5 port as UnknownNetworkError, not as one of the proxy codes.
    if (reply->error() != QNetworkReply::NoError && reply->error() < QNetworkReply::ContentAccessDenied) {
        return reset(tr("Could not reach the resolver. Check that Tor or I2P is running."));
    }
    if (!permittedProxy(active) || proxy_ != active
        || reply->error() != QNetworkReply::NoError
        || reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() != 200
        || reply->rawHeader("Content-Type").split(';').value(0).trimmed().toLower() != "application/dns-message"
        || reply->bytesAvailable() > maxResponse) {
        return reset(tr("OpenAlias lookup failed. Check the proxy and resolver."));
    }
    const auto answer = openalias::parse_response(alias_.toStdString(), reply->read(maxResponse + 1).toStdString());
    switch (answer.error) {
    case openalias::Error::NameNotFound:
        return reset(tr("This OpenAlias name does not exist."));
    case openalias::Error::NoAddress:
        return reset(tr("No Monero address was found for this name."));
    case openalias::Error::Dnssec:
        return reset(tr("The resolver did not confirm DNSSEC validation."));
    case openalias::Error::ResolverFailure:
        return reset(tr("The DNS resolver could not complete the lookup."));
    case openalias::Error::InvalidResponse:
        return reset(tr("The OpenAlias response is malformed or ambiguous."));
    case openalias::Error::None:
        break;
    }
    const auto name = QString::fromStdString(answer.name);
    if (name.toStdString() != answer.name || name.contains(QRegularExpression(
            QStringLiteral("[\\p{Cc}\\p{Cf}\\p{Zl}\\p{Zp}]"))))
        return reset(tr("The OpenAlias recipient name is invalid."));
    recipientName_ = name;
    candidate_ = QString::fromStdString(answer.address);
    emit changed();
}

} // namespace neroshop
