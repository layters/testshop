#include "haveno.hpp"

#if defined(NEROSHOP_USE_QT)
#include <QEventLoop>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QString>
#include <QTimer>
#include <QUrl>
#endif

#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <map>
#include <mutex>
#include <vector>

#include "../currency_map.hpp"

namespace {
constexpr std::int64_t MAX_TRADE_AGE_MS = 7LL * 24 * 60 * 60 * 1000;
constexpr std::size_t MIN_TRADES = 3;
constexpr std::uint64_t ONE_XMR = 1'000'000'000'000;
constexpr auto MAX_VOLUME = std::numeric_limits<std::uint64_t>::max();
// Allow one rounding step for quotes exactly 20% apart.
constexpr double MAX_MEDIAN_GAP = 1.2 + std::numeric_limits<double>::epsilon();

bool is_coin(const std::string& currency)
{
    return currency == "BTC" || currency == "ETH" || currency == "LTC" || currency == "WOW";
}

#if defined(NEROSHOP_USE_QT)
struct CachedPrice {
    std::chrono::steady_clock::time_point expires;
    std::optional<double> price;
};

// The GUI refreshes every three seconds. Cache misses too, e.g. unsupported pairs.
std::mutex cache_mutex;
std::map<std::string, CachedPrice> cache;

std::optional<double> pair_price(const std::string& pair, const std::string& currency)
{
    using namespace std::chrono;
    {
        std::lock_guard<std::mutex> lock(cache_mutex);
        const auto it = cache.find(pair);
        if (it != cache.end() && steady_clock::now() < it->second.expires)
            return it->second.price;
    }

    const auto url = QStringLiteral("https://haveno.markets/api/v1/trades/%1?limit=100").arg(QString::fromStdString(pair));
    QNetworkAccessManager manager;
    auto reply = manager.get(QNetworkRequest(QUrl(url)));
    const auto price = HavenoApi::price_from_reply(reply, currency, 10000);

    std::lock_guard<std::mutex> lock(cache_mutex);
    auto& entry = cache[pair];
    // A concurrent request may already have supplied a quote while we waited.
    if (!entry.price || entry.expires <= steady_clock::now())
        entry = {steady_clock::now() + (price ? minutes(5) : minutes(1)), price};
    return entry.price;
}
#endif
} // namespace

std::optional<double> HavenoApi::parse_trades(const std::string& response, const std::string& currency, std::int64_t now_ms)
{
    const auto trades = nlohmann::json::parse(response, nullptr, false);
    if (!trades.is_array()) { // invalid json or {"status":404,"message":"Pair doesn't exist."}
        return std::nullopt;
    }

    const char* volume_key = is_coin(currency) ? "base_vol" : "rel_vol"; // whichever one is in XMR
    // Count atomic units so decimal rounding can't change which trade reaches half.
    std::vector<std::pair<double, std::uint64_t>> recent;
    std::uint64_t total_volume = 0;
    for (const auto& trade : trades) {
        const auto unit = trade.find("currency");
        if (unit == trade.end() || *unit != currency) continue;
        const auto price = trade.find("price");
        const auto volume = trade.find(volume_key);
        const auto date = trade.find("date");
        if (price == trade.end() || !price->is_number()) continue;
        if (volume == trade.end() || !volume->is_number()) continue;
        if (date == trade.end() || !date->is_number_integer()) continue;

        const double price_value = price->get<double>();
        const double units = std::round(volume->get<double>() * ONE_XMR);
        const double age_ms = static_cast<double>(now_ms) - date->get<double>();
        if (!std::isnormal(price_value) || price_value < 0.0) continue;
        if (age_ms > MAX_TRADE_AGE_MS || age_ms < 0) continue;
        if (units < 1 || units >= static_cast<double>(MAX_VOLUME)) continue;

        const auto amount = static_cast<std::uint64_t>(units);
        if (amount > MAX_VOLUME - total_volume) return std::nullopt;
        recent.emplace_back(price_value, amount);
        total_volume += amount;
    }
    if (recent.size() < MIN_TRADES || total_volume < ONE_XMR) {
        return std::nullopt;
    }

    std::sort(recent.begin(), recent.end());
    const double lower = recent[(recent.size() - 1) / 2].first;
    const double upper = recent[recent.size() / 2].first;
    const double median = lower + (upper - lower) / 2;
    std::uint64_t cumulative = 0;
    for (const auto& [price, volume] : recent) {
        cumulative += volume;
        if (cumulative < total_volume - cumulative) continue;

        // Reject a quote skewed by a single large trade or many tiny ones.
        if (std::max(median, price) / std::min(median, price) > MAX_MEDIAN_GAP) {
            return std::nullopt;
        }
        return price;
    }
    return std::nullopt;
}

#if defined(NEROSHOP_USE_QT)
std::optional<double> HavenoApi::price_from_reply(QNetworkReply* reply, const std::string& currency, int timeout_ms)
{
    if (!reply->isFinished()) {
        QEventLoop loop;
        QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
        QTimer::singleShot(timeout_ms, reply, &QNetworkReply::abort);
        loop.exec();
    }
    if (!reply->isFinished() || reply->error() != QNetworkReply::NoError)
        return std::nullopt;

    using namespace std::chrono;
    const auto now = duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
    return parse_trades(reply->readAll().toStdString(), currency, now);
}
#endif

std::optional<double> HavenoApi::price(neroshop::Currency from, neroshop::Currency to) const
{
#if defined(NEROSHOP_USE_QT)
    const bool from_xmr = from == neroshop::Currency::XMR;
    if (from_xmr == (to == neroshop::Currency::XMR))
        return std::nullopt; // Exactly one side of the pair must be XMR.

    const auto other = from_xmr ? to : from;
    for (const auto& [code, info] : neroshop::CurrencyMap) {
        if (std::get<0>(info) != other) continue;

        // XMR_USD quotes USD per XMR, but BTC_XMR quotes XMR per BTC.
        const bool coin = is_coin(code);
        const auto price = pair_price(coin ? code + "_XMR" : "XMR_" + code, code);
        if (!price) return std::nullopt;
        return from_xmr == coin ? 1.0 / *price : *price;
    }
#else
    (void)from;
    (void)to;
#endif
    return std::nullopt;
}
