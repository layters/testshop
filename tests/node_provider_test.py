"""Run the provider's reply and filtering methods against in-memory Qt stand-ins."""
from pathlib import Path
from tempfile import TemporaryDirectory
import os
import subprocess

source = (Path(__file__).resolve().parents[1] / 'src/gui/wallet_node_provider.cpp').read_text()


def method(name):
    begin = source.index('void WalletNodeProvider::' + name + '(')
    return source[begin:source.index('\n}', begin) + 2]


code = r'''
#include <algorithm>
#include <cassert>
#include <iostream>
#include <map>
#include <set>
#include <string>
#include <vector>
#define emit
#define foreach(item, items) for (item : items)
struct QString : std::string {
    using std::string::string;
    QString(const std::string& s) : std::string(s) {}
    bool isEmpty() const { return empty(); }
    bool contains(const char* s) const { return find(s) != npos; }
    std::string toStdString() const { return *this; }
    static QString fromStdString(std::string s) { return s; }
};
QString operator+(const char* a, const QString& b) { return std::string(a).append(b); }
struct QUrl {
    QString text, authority;
    explicit QUrl(QString s) : text(s) {
        auto i = s.find("://") + 3;
        authority = s.substr(i,s.find_first_of("/?#",i)-i);
    }
    bool isValid() const { return text.contains("://"); }
    QString scheme() const { return text.substr(0,text.find(':')); }
    QString userInfo() const {
        auto at = authority.rfind('@');
        return at == QString::npos ? QString{} : QString(authority.substr(0,at));
    }
    QString host() const {
        auto hostPort = authority.substr(authority.rfind('@')+1);
        auto end = hostPort.find(']');
        if (end != QString::npos) return hostPort.substr(1,end-1);
        return hostPort.substr(0,hostPort.find(':'));
    }
    QString path() const {
        auto start = text.find('/',text.find("://")+3);
        return start == QString::npos ? QString{} : QString(text.substr(start));
    }
    bool hasQuery() const { return text.contains("?"); }
    bool hasFragment() const { return text.contains("#"); }
    int port() const {
        auto colon = authority.rfind(':');
        if (colon == QString::npos) return -1;
        auto number = authority.substr(colon+1);
        if (number.empty() || number.size()>5 || number.find_first_not_of("0123456789")!=QString::npos) return -1;
        return std::stoi(number);
    }
};
struct Value {
    QString text;
    int number = 0;
    Value() = default;
    Value(int i): number(i) {}
    Value(QString s): text(s) {}
    bool toBool() const { return number; }
    int toInt() const { return number; }
    QString toString() const { return text; }
};
struct QVariantMap : std::map<QString,Value> {
    void insert(QString k,Value v) { (*this)[k] = v; }
    Value value(QString k) const { return at(k); }
};
template<class T> struct QList : std::vector<T> {
    void append(T t) { this->push_back(t); }
    bool isEmpty() const { return this->empty(); }
};
using QVariantList = QList<QVariantMap>;
template<class T> struct QSet : std::set<T> {
    bool contains(const T& t) const { return this->count(t); }
};
struct QMutexLocker { explicit QMutexLocker(int*) {} };
using QByteArray = std::vector<QString>;
struct QJsonObject {
    QByteArray entries;
    QString field;
    bool online = true;
    QJsonObject value(QString k) const { return {entries,k,online && !k.contains("offline")}; }
    QJsonObject toObject() const { return *this; }
    bool isEmpty() const { return entries.empty(); }
    QByteArray keys() const { return entries; }
    bool toBool() const { return online; }
    QString toString() const { return ""; }
    int toInt() const { return 42; }
};
struct QJsonDocument {
    QJsonObject root;
    static QJsonDocument fromJson(QByteArray d) {
        if (d == QByteArray{"empty"}) d.clear();
        return {{d,{}}};
    }
    QJsonObject object() const { return root; }
};
struct QNetworkReply {
    enum { NoError, Failed };
    int status;
    QByteArray bytes;
    bool deleted = false;
    QString source = "https://monero.fail/health.json";
    const QNetworkReply& request() const { return *this; }
    QUrl url() const { return QUrl(source); }
    int error() const { return status; }
    QByteArray readAll() const { return bytes; }
    void deleteLater() { deleted = true; }
};
enum class WalletNetworkType { Stagenet };
std::map<WalletNetworkType,std::vector<std::string>> WalletNetworkPortMap{
    {WalletNetworkType::Stagenet,{"38081","38089"}}};
struct Wallet {
    static WalletNetworkType get_network_type() { return WalletNetworkType::Stagenet; }
    static std::string get_network_type_as_string() { return "stagenet"; }
};
int lua_state;
struct Script {
    static std::vector<std::string> get_table_string(int, std::string path) {
        assert(path == "monero.nodes.stagenet");
        return {"127.0.0.1:38081"};
    }
};
struct WalletNodeProvider {
    QString m_coinName = "monero";
    int m_mutex, updates = 0;
    QVariantList m_nodes;
    QSet<QString> m_bannedNodes;
    int requests = 0;
    void fetchNodes() { ++requests; }
    void bannedNodesUpdated() {}
    void processBannedNodesData(QByteArray data) { m_bannedNodes.insert(data.begin(),data.end()); }
    void handleNetworkReply(QNetworkReply*);
    void onBannedNodesReply(QNetworkReply*);
    void onNodesReply(QNetworkReply*);
    void processNodesData(const QByteArray&);
    void setLoadingNodes(bool b) { assert(!b); }
    void nodesUpdated() { ++updates; }
};
''' + method('handleNetworkReply') + '\n' + method('onBannedNodesReply') + '\n' + method('onNodesReply') + '\n' + method('processNodesData') + r'''
int main() {
    WalletNodeProvider p;
    const QString live = "https://localhost:38081";
    auto check = [&](int error, QByteArray data, bool fallback) {
        QNetworkReply reply{error,data};
        int prev = p.updates;
        p.handleNetworkReply(&reply);
        assert(reply.deleted && p.updates == prev+1 && p.m_nodes.size() == 1);
        auto& row = p.m_nodes.front();
        assert(row.value("address").text == (fallback ? QString("127.0.0.1:38081") : live));
        assert(row.value("available").toBool() == !fallback);
        assert(row.value("last_height").number == (fallback ? 0 : 42));
        if (fallback) assert(row.count("fallback") && row.value("fallback").toBool());
    };
    check(0,{live},false);
    check(1,{live},true);
    check(0,{},true);
    check(0,{"empty"},true);
    check(0,{"http://localhost:18081"},true);
    check(0,{"http://38081.localhost:18081"},true);
    assert(QUrl("https://alice:secret@localhost:38081/").userInfo() == "alice:secret");
    assert(QUrl("https://alice@localhost:38081").userInfo() == "alice");
    assert(QUrl("https://localhost:38081/#a@b").userInfo().isEmpty());
    check(0,{"https://u:p@localhost:38081"},true);
    check(0,{"http://localhost:38081/path","http://localhost:38081?q"},true);
    check(0,{"ftp://localhost:38081","no-port"},true);
    for (auto rows : {QByteArray{"offline:38081",live},QByteArray{live,"offline:38081"}}) {
        p.processNodesData(rows);
        assert(p.m_nodes.size() == 2);
        assert(p.m_nodes[0].value("address").text == live);
        assert(!p.m_nodes[1].value("available").toBool());
    }
    QNetworkReply ban{0,{"localhost"}};
    ban.source = "https://raw.githubusercontent.com/Boog900/monero-ban-list/refs/heads/main/ban_list.txt";
    p.handleNetworkReply(&ban);
    assert(ban.deleted && p.requests == 1);
    check(0,{live},true);
    p.m_bannedNodes.insert("127.0.0.1");
    p.processNodesData({live});
    assert(p.m_nodes.empty());
    p.processNodesData({});
    assert(p.m_nodes.empty());
    std::cout << "Reply routing, login, port, online order and both ban filters passed\n";
}
'''
with TemporaryDirectory() as tmp:
    exe = Path(tmp) / 'provider'
    subprocess.run(['perl', '-e', 'alarm 90; exec @ARGV', '--', 'c++', '-std=c++17',
                    *os.getenv('CXXFLAGS', '').split(), '-x', 'c++', '-', '-o', exe],
                   input=code, text=True, check=True)
    subprocess.run(['perl', '-e', 'alarm 5; exec @ARGV', '--', exe], check=True, timeout=5)
