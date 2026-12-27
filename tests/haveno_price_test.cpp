// Offline tests for haveno.markets. The BTC trades are from a response saved on 2026-12-25.
#include "../src/core/price_api/haveno/haveno.hpp"

#include <nlohmann/json.hpp>
#include <iostream>

#if defined(NEROSHOP_USE_QT)
#include <QCoreApplication>
#include <QNetworkReply>

// Stays pending until the request timer fires, or fails before the wait starts.
class TestReply : public QNetworkReply {
public:
    TestReply() { setOpenMode(QIODevice::ReadOnly); }
    bool read = false;
    void fail(NetworkError error) {
        setError(error, {});
        setFinished(true);
        emit finished();
    }
    void abort() override { fail(OperationCanceledError); }
    qint64 readData(char*, qint64) override { read = true; return -1; }
};
#endif

namespace {
using nlohmann::json;
constexpr std::int64_t now = 1798217040000;
constexpr std::int64_t week = 7LL * 24 * 60 * 60 * 1000;

json trade(double price, double xmr, std::int64_t date = now)
{
    return {{"currency", "USD"}, {"price", price}, {"rel_vol", xmr}, {"date", date}};
}

std::optional<double> usd(const json& trades)
{
    return HavenoApi::parse_trades(trades.dump(), "USD", now);
}
}

int main(int argc, char** argv)
{
#if defined(NEROSHOP_USE_QT)
    QCoreApplication app(argc, argv);
#else
    (void)argc;
    (void)argv;
#endif
    int failures = 0;
    auto check = [&](const char* name, std::optional<double> actual, std::optional<double> expected = std::nullopt) {
        if (actual != expected) {
            std::cerr << "FAIL " << name << ": " << (actual ? std::to_string(*actual) : "no price") << '\n';
            ++failures;
        }
    };

    const std::string btc = R"([
        {"currency":"BTC","price":126.55,"date":1798077015465,"base_vol":0.9136,"rel_vol":0.007219},
        {"currency":"BTC","price":126.22,"date":1798073505564,"base_vol":3.218,"rel_vol":0.0255},
        {"currency":"BTC","price":123.76,"date":1798046751481,"base_vol":22.14,"rel_vol":0.1789}
    ])";
    check("BTC_XMR weights by base_vol", HavenoApi::parse_trades(btc, "BTC", now), 123.76);
    check("stale response", HavenoApi::parse_trades(btc, "BTC", now + week));

    const auto low = trade(390, 1);
    const auto high = trade(410, 1);
    check("median", usd({high, low, trade(400, 1)}), 400);
    check("weighted median", usd({trade(410, 3), low, trade(400, 1)}), 410);
    check("exactly half the volume", usd({trade(400, 0.5), trade(410, 0.6), trade(390, 0.1)}), 400);
    check("odd number of atomic units", usd({low, trade(400, 2), trade(410, 3.000000000001)}), 410);
    check("20% median gap", usd({trade(350, 1), trade(350.15, 1), trade(420.18, 5)}), 420.18);
    check("even split too far apart", usd({trade(100, 1), trade(100, 1), trade(150, 1), trade(150, 1)}));
    check("outlier dominates volume", usd({low, high, trade(4000, 10)}));
    check("too few trades", usd({low, high}));
    check("below 1 XMR", usd({trade(390, 0.4), trade(400, 0.2), trade(410, 0.3)}));
    check("exactly 1 XMR", usd({trade(390, 0.7), trade(400, 0.2), trade(410, 0.1)}), 390);
    check("exactly seven days", usd({low, high, trade(400, 1, now - week)}), 400);
    check("older than seven days", usd({low, high, trade(400, 1, now - week - 1)}));
    check("future trade", usd({low, high, trade(400, 1, now + 1)}));
    check("reciprocal overflow", usd({trade(1e-320, 1), trade(1e-320, 1), trade(1e-320, 1)}));
    check("total volume overflow", usd({trade(390, 1e7), trade(400, 1e7), high}));
    check("volume overflow", usd({trade(390, 1e308), trade(400, 1e308), high}));

    auto bad = trade(400, 1);
    bad["currency"] = "EUR";
    check("wrong currency", usd({low, high, bad}));
    bad.erase("currency");
    check("missing currency", usd({low, high, bad}));
    bad = trade(400, 1);
    bad["price"] = "400";
    check("string price", usd({low, high, bad}));
    check("ignore bad rows", usd({nullptr, 1, bad, trade(0, 1), trade(400, -1), low, high, trade(400, 1)}), 400);
    check("empty market", usd(json::array()));
    check("missing pair", usd({{"status", 404}}));
    check("invalid JSON", HavenoApi::parse_trades("<html>502</html>", "USD", now));
    check("truncated JSON", HavenoApi::parse_trades(btc.substr(0, btc.size() - 1), "BTC", now));
#if defined(NEROSHOP_USE_QT)
    TestReply offline;
    offline.fail(QNetworkReply::HostNotFoundError);
    check("offline", HavenoApi::price_from_reply(&offline, "USD", 1));
    TestReply slow;
    check("timeout", HavenoApi::price_from_reply(&slow, "USD", 1));
    if (offline.read || slow.read) {
        std::cerr << "FAIL read a failed reply\n";
        ++failures;
    }
    if (slow.error() != QNetworkReply::OperationCanceledError) {
        std::cerr << "FAIL request was not aborted\n";
        ++failures;
    }
#endif
    return failures ? 1 : 0;
}
