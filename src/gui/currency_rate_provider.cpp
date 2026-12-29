#include "currency_rate_provider.hpp"
#include "settings_manager.hpp"

#include <cmath>
#include <QDateTime>
#include <QFuture>
#include <QMutexLocker>
#include <QQmlEngine>
#include <QTimer>
#include <QtConcurrent>

#include "../core/price_api/currency_map.hpp"
#include "../core/price_api/currency_converter.hpp"

namespace {
// How long the last good rate is shown when later refreshes fail
constexpr qint64 RATE_LIFETIME_MS = 5 * 60 * 1000;

QHash<QPair<int, int>, double> updateRates(const QList<QPair<int, int>> keys)
{
    QHash<QPair<int, int>, double> newRates;
    for (const auto &key : keys) {
        const auto currencyFrom = static_cast<neroshop::Currency>(key.first);
        const auto currencyTo = static_cast<neroshop::Currency>(key.second);

        newRates[key] = neroshop::Converter::get_price(currencyFrom, currencyTo);
    }
    return newRates;
}
} // namespace

CurrencyExchangeRatesProvider::CurrencyExchangeRatesProvider()
{
    // Initialize mCurrentRates with desired currency pairs:
    QMutexLocker locker(&mRatesMutex);
    mCurrentRates.clear();
    // Example: fill with some desired pairs, like (XMR, USD), (XMR, EUR), etc:

    mCurrentRates.insert(qMakePair(int(neroshop::Currency::XMR), int(neroshop::Currency::USD)), 0.0);
    mCurrentRates.insert(qMakePair(int(neroshop::Currency::XMR), int(neroshop::Currency::EUR)), 0.0);
    // Add other pairs as needed...

    locker.unlock();
    //-----------------------------
    mUpdateTimer.setSingleShot(true);
    connect(&mUpdateTimer, &QTimer::timeout, this, &CurrencyExchangeRatesProvider::startUpdate);
    // Tell the views when a rate runs out, even if a refresh is still waiting for an answer
    mExpiryTimer.setSingleShot(true);
    mExpiryTimer.setTimerType(Qt::PreciseTimer);
    connect(&mExpiryTimer, &QTimer::timeout, this, &CurrencyExchangeRatesProvider::ratesUpdated);
    connect(&neroshop::SettingsManager::instance(), &neroshop::SettingsManager::priceSourceChanged,
            this, [this]() {
                {
                    QMutexLocker locker(&mRatesMutex);
                    for (auto &rate : mCurrentRates) rate = 0.0;
                    mRateTimes.clear();
                }
                if (mUpdateTimer.isActive()) {
                    mUpdateTimer.stop();
                    startUpdate();
                } else {
                    // Discard the current batch even if its finished signal is already queued.
                    mRefreshPending = true;
                }
                emit ratesUpdated();
            });
    connect(&mUpdateFutureWatcher,
            &QFutureWatcher<QHash<QPair<int, int>, double>>::finished,
            this, [this]() {
                if (mRefreshPending) {
                    mRefreshPending = false;
                    startUpdate();
                    return;
                }
                mUpdateTimer.start(3000);
                setRates(mUpdateFutureWatcher.result());
            });

    startUpdate(); // start first update asynchronously
}

CurrencyExchangeRatesProvider::~CurrencyExchangeRatesProvider()
{
    mUpdateFutureWatcher.waitForFinished();
}

QObject *CurrencyExchangeRatesProvider::qmlInstance(QQmlEngine * engine,
                                                    QJSEngine * scriptEngine)
{
    Q_UNUSED(engine)
    Q_UNUSED(scriptEngine)
    CurrencyExchangeRatesProvider *inst = CurrencyExchangeRatesProvider::instance();
    // Tell QML engine not to delete this instance. Qt assumes ownership by default otherwise.
    QQmlEngine::setObjectOwnership(inst, QQmlEngine::CppOwnership);
    return inst;
}

CurrencyExchangeRatesProvider* CurrencyExchangeRatesProvider::instance() {
    static CurrencyExchangeRatesProvider instance;
    return &instance;
}

int CurrencyExchangeRatesProvider::reevaluate() const
{
    // this dummy property is used for dynamic recalculation. Don't delete
    return 42;
}

double CurrencyExchangeRatesProvider::getPrice(const QString &from, const QString &to) const
{
    QMutexLocker locker(&mRatesMutex);
    
    const auto fromIt = neroshop::CurrencyMap.find(from.toUpper().toStdString());
    if (fromIt == neroshop::CurrencyMap.cend()) {
        return 0.0;
    }
    const auto currencyFrom = static_cast<int>(std::get<0>(fromIt->second));

    const auto toIt = neroshop::CurrencyMap.find(to.toUpper().toStdString());
    if (toIt == neroshop::CurrencyMap.cend()) {
        return 0.0;
    }
    const auto currencyTo = static_cast<int>(std::get<0>(toIt->second));

    const auto key = qMakePair(currencyFrom, currencyTo);
    if (!mCurrentRates.contains(key)) {
        mCurrentRates.insert(key, 0.0); // returning 0.0 would make price permanently zero
    }

    // Wall clock, so that time asleep counts too
    const qint64 age = QDateTime::currentMSecsSinceEpoch() - mRateTimes.value(key);
    if (age < 0 || age >= RATE_LIFETIME_MS) {
        return 0.0;
    }

    return mCurrentRates.value(key);
}

void CurrencyExchangeRatesProvider::setRates(const QHash<QPair<int, int>, double> &newRates)
{
    {
        QMutexLocker locker(&mRatesMutex);
        // Keep any pairs requested while this batch was running.
        for (auto it = newRates.cbegin(); it != newRates.cend(); ++it) {
            const double rate = it.value();
            if (rate > 0 && std::isfinite(rate)) { // A failed refresh keeps the last good rate
                mCurrentRates.insert(it.key(), rate);
                mRateTimes.insert(it.key(), QDateTime::currentMSecsSinceEpoch());
                mExpiryTimer.start(RATE_LIFETIME_MS + 1000);
            }
        }
    } // unlock BEFORE signal emitted
    emit ratesUpdated();
}

void CurrencyExchangeRatesProvider::startUpdate()
{
    if (mUpdateFutureWatcher.isRunning())
        return; // avoid overlapping updates
        
    // Very important: copy keys under lock, but pass copies to QtConcurrent
    QList<QPair<int, int>> keys;
    {
        QMutexLocker locker(&mRatesMutex);
        keys = mCurrentRates.keys();
    }
    
    mUpdateFutureWatcher.setFuture(QtConcurrent::run(updateRates, keys));
}
