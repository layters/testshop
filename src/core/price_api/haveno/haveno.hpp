#ifndef HAVENO_API_HPP_NEROSHOP
#define HAVENO_API_HPP_NEROSHOP

#include "../price_api.hpp"

#include <cstdint>
#include <string>

#if defined(NEROSHOP_USE_QT)
class QNetworkReply;
#endif

// Prices from trades made on Haveno (RetoSwap), served by https://haveno.markets/api
class HavenoApi : public neroshop::PriceApi
{
public:
    std::optional<double> price(neroshop::Currency from, neroshop::Currency to) const override;

    // The non-XMR currency identifies the pair. Returns USD per XMR for XMR_USD,
    // or XMR per BTC for BTC_XMR, for example.
    static std::optional<double> parse_trades(const std::string& response, const std::string& currency, std::int64_t now_ms);
#if defined(NEROSHOP_USE_QT)
    static std::optional<double> price_from_reply(QNetworkReply* reply, const std::string& currency, int timeout_ms);
#endif
};

#endif // HAVENO_API_HPP_NEROSHOP
