// Link the real settings, rate provider and checkout converter with offline quotes.
#include "../src/gui/currency_rate_provider.hpp"
#include "../src/gui/settings_manager.hpp"
#include "../src/core/price_api/currency_converter.hpp"
#include "../src/core/price_api/coincodex/coincodex.hpp"
#include "../src/core/price_api/coingecko/coingecko.hpp"
#include "../src/core/price_api/coinmarketcap/coinmarketcap.hpp"
#include "../src/core/price_api/cointelegraph/cointelegraph.hpp"
#include "../src/core/price_api/cryptorank/cryptorank.hpp"
#include "../src/core/price_api/cryptowatch/cryptowatch.hpp"
#include "../src/core/price_api/fawazahmed0/fawazahmed0.hpp"
#include "../src/core/price_api/haveno/haveno.hpp"
#include "../src/core/price_api/kraken/kraken.hpp"

#include <QCoreApplication>
#include <QEventLoop>
#include <QStandardPaths>
#include <iostream>

using neroshop::Converter;
using neroshop::Currency;

namespace neroshop {
bool create_json() { return true; }
std::string load_json() { return "{}"; }
void modify_json(const std::string&) {}
}

std::optional<double> CoinMarketCapApi::price(Currency, Currency to) const {
    if (to == Currency::USD) return 300.0;
    if (to == Currency::EUR) return 250.0;
    return std::nullopt;
}

// The last source in the original list still gets priority in Automatic.
std::optional<double> KrakenApi::price(Currency, Currency to) const {
    if (to == Currency::GBP) return 200.0;
    return std::nullopt;
}

std::optional<double> HavenoApi::price(Currency, Currency to) const {
    if (to == Currency::USD || to == Currency::GBP) return 400.0;
    return std::nullopt;
}

#define NO_QUOTE(api) std::optional<double> api::price(Currency, Currency) const { return std::nullopt; }
NO_QUOTE(CoinGeckoApi)
NO_QUOTE(CryptoWatchApi)
NO_QUOTE(CoinTelegraphApi)
NO_QUOTE(CryptoRankApi)
NO_QUOTE(CoinCodexApi)
NO_QUOTE(Fawazahmed0CurrencyApi)
#undef NO_QUOTE

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    QStandardPaths::setTestModeEnabled(true);
    auto& settings = neroshop::SettingsManager::instance();
    settings.setString("price_source", "Automatic");
    CurrencyExchangeRatesProvider rates;

    auto check = [&](const char* source, double usd, double total, double gbpTotal) {
        settings.setString("price_source", source);
        // Checkout must switch even before the GUI's background refresh finishes.
        const double order = Converter::convert_to_xmr(1200, "USD");
        const double pounds = Converter::convert_to_xmr(400, "GBP");
        QEventLoop loop;
        QObject::connect(&rates, &CurrencyExchangeRatesProvider::ratesUpdated, &loop, &QEventLoop::quit);
        QTimer::singleShot(2000, &loop, &QEventLoop::quit);
        loop.exec();
        if (rates.getPrice("XMR", "USD") != usd || order != total || pounds != gbpTotal ||
            rates.getPrice("XMR", "EUR") != 250 || Converter::convert_to_xmr(1000, "EUR") != 4) {
            std::cerr << "FAIL display or checkout using " << source << '\n';
            return false;
        }
        return true;
    };

    if (!check("Automatic", 300, 4, 2)) return 1;
    if (!check("Haveno", 400, 3, 1)) return 1;
    return check("Automatic", 300, 4, 2) ? 0 : 1;
}
