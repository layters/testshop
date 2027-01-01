#include "wallet_node_provider.hpp"

#include "../core/wallet/wallet.hpp" // WalletNetworkType, WalletNetworkPortMap
#include <algorithm>
#include "../core/tools/script.hpp"  // neroshop::Script::get_table_string
#include "../core/settings.hpp"      // lua_state

#include <QCoreApplication> // QCoreApplication::aboutToQuit
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMutexLocker>
#include <QUrl>

namespace neroshop {

//-----------------------------------------------------------------------------

WalletNodeProvider::WalletNodeProvider(QObject* parent) : QObject(parent) {
    m_networkManager.setParent(this);
    connect(&m_networkManager, &QNetworkAccessManager::finished,
        this, &WalletNodeProvider::handleNetworkReply);
        
    connect(qApp, &QCoreApplication::aboutToQuit, this, [this]() {
        if (m_updateTimer.isActive()) {
            m_updateTimer.stop();
            disconnect(&m_updateTimer, nullptr, this, nullptr);
        }
    });
}

//-----------------------------------------------------------------------------

void WalletNodeProvider::startUpdates(int updateIntervalMs) {
    setLoadingNodes(true); // start loading
    
    WalletNetworkType networkType = Wallet::get_network_type();
    if(networkType == WalletNetworkType::Mainnet) { // ban nodes only when on mainnet
        fetchBannedNodes(); // once at startup
    }
    
    // Stop timer if its already on and disconnect it from updates
    if (m_updateTimer.isActive()) {
        m_updateTimer.stop();
        disconnect(&m_updateTimer, &QTimer::timeout, this, &WalletNodeProvider::fetchNodes);
    }

    // Periodically update node list
    m_updateTimer.setInterval(updateIntervalMs);
    connect(&m_updateTimer, &QTimer::timeout, this, &WalletNodeProvider::fetchNodes, Qt::QueuedConnection);
    m_updateTimer.start();

    if (networkType != WalletNetworkType::Mainnet) fetchNodes();
}

//-----------------------------------------------------------------------------

void WalletNodeProvider::handleNetworkReply(QNetworkReply* reply) {
    if (!reply) return;
    const QUrl url = reply->request().url();
    if (url.host() == "raw.githubusercontent.com") {
        onBannedNodesReply(reply);
    } else if (url.host() == "monero.fail") {
        onNodesReply(reply);
    } else {
        reply->deleteLater();
    }
}

//-----------------------------------------------------------------------------

WalletNodeProvider* WalletNodeProvider::instance() {
    static WalletNodeProvider inst;
    return &inst;
}

//-----------------------------------------------------------------------------
//-----------------------------------------------------------------------------

void WalletNodeProvider::setCoinName(const QString &coin) {
    QMutexLocker locker(&m_mutex);
    m_coinName = coin.toLower(); // make coin name lowercase
}

//-----------------------------------------------------------------------------

void WalletNodeProvider::setLoadingNodes(bool loading) {
    if (m_loadingNodes != loading) {
        m_loadingNodes = loading;
        emit loadingNodesChanged();
    }
}

//-----------------------------------------------------------------------------
//-----------------------------------------------------------------------------

QVariantList WalletNodeProvider::getNodes() const {
    QMutexLocker locker(&m_mutex);
    return m_nodes;
}

//-----------------------------------------------------------------------------

const QSet<QString>& WalletNodeProvider::getBannedNodes() const {
    QMutexLocker locker(&m_mutex);
    return m_bannedNodes;
}

//-----------------------------------------------------------------------------

QString WalletNodeProvider::getCoinName() const {
    QMutexLocker locker(&m_mutex);
    return m_coinName;
}

//-----------------------------------------------------------------------------
//-----------------------------------------------------------------------------

void WalletNodeProvider::onBannedNodesReply(QNetworkReply* reply) {
        QByteArray data = reply->readAll();
        reply->deleteLater();
        processBannedNodesData(data);
        emit bannedNodesUpdated();
        fetchNodes();
}

void WalletNodeProvider::onNodesReply(QNetworkReply* reply) {
        QByteArray data = reply->error() == QNetworkReply::NoError ? reply->readAll() : QByteArray();
        reply->deleteLater();
        processNodesData(data);
        setLoadingNodes(false); // loading done
        emit nodesUpdated();
}

//-----------------------------------------------------------------------------
    
void WalletNodeProvider::fetchBannedNodes() {
    const QUrl banUrl("https://raw.githubusercontent.com/Boog900/monero-ban-list/refs/heads/main/ban_list.txt");
    m_networkManager.get(QNetworkRequest(banUrl));
}

void WalletNodeProvider::fetchNodes() {
    const QUrl url("https://monero.fail/health.json");
    m_networkManager.get(QNetworkRequest(url));
}

//-----------------------------------------------------------------------------

void WalletNodeProvider::processBannedNodesData(const QByteArray& data) {
    QSet<QString> bannedNodes;
    // Split by lines and insert each trimmed entry
    for (const QByteArray& line : data.split('\n')) {
        QString addr = QString::fromUtf8(line).trimmed();
        // Skip empty or fully commented lines (e.g., lines starting with '#')
        if (addr.isEmpty() || addr.startsWith('#'))
            continue;
        
        // Removing trailing comment portion if any (e.g., after '#')    
        int commentIndex = addr.indexOf('#');
        if (commentIndex != -1)
            addr = addr.left(commentIndex).trimmed();
            
        bannedNodes.insert(addr.toLower());
    }
    
    QMutexLocker locker(&m_mutex);
    m_bannedNodes = std::move(bannedNodes);
}

void WalletNodeProvider::processNodesData(const QByteArray& data) {
    // Invalid JSON yields a null document and the same empty object as a missing directory.
    const auto jsonDoc = QJsonDocument::fromJson(data);
    const auto& networkPorts = WalletNetworkPortMap.at(Wallet::get_network_type());
    // Get banned wallet nodes
    QSet<QString> bannedNodes;
    {
        QMutexLocker locker(&m_mutex);
        bannedNodes = m_bannedNodes;
    } // <--- unlock mutex here
    auto allowed = [&](const QString& address) {
        const QUrl url(address.contains("://") ? address : "http://" + address);
        const auto port = std::to_string(url.port());
        return url.isValid() && !url.host().isEmpty() && url.userInfo().isEmpty() &&
               (url.scheme() == "http" || url.scheme() == "https") &&
               (url.path().isEmpty() || url.path() == "/") && !url.hasQuery() && !url.hasFragment() &&
               std::find(networkPorts.begin(), networkPorts.end(), port) != networkPorts.end() &&
               !bannedNodes.contains(url.host());
    };

    // Get wallet nodes from the JSON
    QJsonObject rootObj = jsonDoc.object(); // {}
    QJsonObject coinObj = rootObj.value(m_coinName).toObject(); // "monero": {}, "wownero": {}
    QJsonObject clearnetObj = coinObj.value("clear").toObject(); // "clear": {}, "onion": {}, "web_compatible": {}
    QList<QVariantMap> nodeList; // intermediate list to hold node info maps
    // Loop through wallet nodes (clearnet)
    foreach(const QString& key, clearnetObj.keys()) {//for (const auto monero_nodes : clearnetObj) {
        QJsonObject nodeJsonObj = clearnetObj.value(key).toObject();//QJsonObject nodeJsonObj = monero_nodes.toObject();
        QVariantMap nodeObj; // Create an object for each row
        if (allowed(key)) {
            nodeObj.insert("address", key);
            nodeObj.insert("available", nodeJsonObj.value("available").toBool());//std::cout << "available: " << nodeJsonObj.value("available").toBool() << "\n";
            nodeObj.insert("datetime_checked", nodeJsonObj.value("datetime_checked").toString());//std::cout << "datetime_checked: " << nodeJsonObj.value("datetime_checked").toString().toStdString() << "\n";
            nodeObj.insert("datetime_entered", nodeJsonObj.value("datetime_entered").toString());//std::cout << "datetime_entered: " << nodeJsonObj.value("datetime_entered").toString().toStdString() << "\n";
            nodeObj.insert("datetime_failed", nodeJsonObj.value("datetime_failed").toString());//std::cout << "datetime_failed: " << nodeJsonObj.value("datetime_failed").toString().toStdString() << "\n";
            nodeObj.insert("last_height", nodeJsonObj.value("last_height").toInt());//std::cout << "last_height: " << nodeJsonObj.value("last_height").toInt() << "\n";
            nodeList.append(nodeObj);
        }
    }
    
    // Sort nodeList by "available" key descending, after finishing the loop
    std::sort(nodeList.begin(), nodeList.end(), [](const QVariantMap &a, const QVariantMap &b) {
        bool aAvailable = a.value("available").toBool();
        bool bAvailable = b.value("available").toBool();
        // Sort available (true) nodes before unavailable (false) nodes
        return aAvailable > bAvailable;
    });
    
    // Now append sorted maps to the QVariantList to return
    QVariantList nodes;
    for (const QVariantMap &node : nodeList) {
        nodes.append(node);
    }
    if (nodes.isEmpty()) {
        const auto table = m_coinName.toStdString() + ".nodes." + Wallet::get_network_type_as_string();
        for (const auto& address : Script::get_table_string(lua_state, table)) {
            const auto text = QString::fromStdString(address);
            if (!allowed(text)) continue;
            QVariantMap node;
            node.insert("address", text);
            node.insert("available", false);
            node.insert("last_height", 0);
            node.insert("fallback", true);
            nodes.append(node);
        }
    }
    
    {
        QMutexLocker locker(&m_mutex);
        m_nodes = std::move(nodes);
    } // <--- unlock mutex here
    
    // nodesUpdated() already emitted in onNodesReply() so don't emit twice
}

//-----------------------------------------------------------------------------
//-----------------------------------------------------------------------------

bool WalletNodeProvider::isLoadingNodes() const { return m_loadingNodes; }

//-----------------------------------------------------------------------------

} // namespace neroshop

