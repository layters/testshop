#pragma once

#include <QNetworkProxy>
#include <QObject>
#include <QString>
#include <QTimer>

class QNetworkAccessManager;
class QNetworkReply;

namespace neroshop {

// One request per dialog. A candidate still needs wallet validation and explicit
// confirmation in the original recipient row before it can become an address.
class OpenAliasResolver : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool busy READ busy NOTIFY changed)
    Q_PROPERTY(QString candidate READ candidate NOTIFY changed)
    Q_PROPERTY(QString recipientName READ recipientName NOTIFY changed)
    Q_PROPERTY(QString error READ error NOTIFY changed)
public:
    explicit OpenAliasResolver(QObject* parent = nullptr);
    explicit OpenAliasResolver(QNetworkAccessManager& network, QObject* parent = nullptr);

    bool busy() const { return reply_ != nullptr; }
    QString candidate() const { return candidate_; }
    QString recipientName() const { return recipientName_; }
    Q_INVOKABLE bool isAlias(const QString& alias) const;
    QString error() const { return error_; }
    Q_INVOKABLE void lookup(const QString& alias, const QString& endpoint);
    Q_INVOKABLE void cancel();
    Q_INVOKABLE bool isCurrent(const QString& alias, const QString& endpoint) const;

signals:
    void changed();

private:
    void finish();
    void reset(const QString& error = {});

    QNetworkAccessManager* network_;
    QNetworkReply* reply_ = nullptr;
    QTimer deadline_;
    QNetworkProxy proxy_;
    QString alias_;
    QString endpoint_;
    QString candidate_;
    QString recipientName_;
    QString error_;
};

} // namespace neroshop
