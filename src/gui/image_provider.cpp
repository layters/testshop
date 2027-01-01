#include "image_provider.hpp"
#include "../core/market/image_timeouts.hpp"

#include <QTimer>
#include <exception>

namespace {
class LoadResponse final : public QQuickImageResponse {
public:
    LoadResponse(const std::shared_ptr<ImageLoader>& loader, const QSize& size)
        : loader(loader), size(size)
    {
        // Outer limit includes the wait for a free gallery worker.
        auto* deadline = new QTimer(this);
        deadline->setSingleShot(true);
        deadline->setTimerType(Qt::PreciseTimer);
        connect(deadline, &QTimer::timeout, this, &LoadResponse::cancel);
        deadline->start(neroshop::images::viewer_timeout);
    }

    void cancel() override
    {
        cancelled = true;
        if (auto live = loader.lock()) live->cancel(cancelled);
    }

    void start(ImageLoader& source, QThreadPool& pool, const QString& provider, const QString& id)
    {
        try {
            ImageLoader::Remote missing;
            auto local = cancelled ? QImage{} : source.load(provider, id, &missing);
            if (missing.key.empty()) return finish(source, local);
            // Qt owns this response until finished(). Only the last viewer cancels the download.
            source.fetch(missing, cancelled, [this, &pool, &source, path = missing.thumbnail](QImage result) {
                pool.start([this, &source, path, result] {
                    finish(source, result, path);
                });
            });
        } catch (const std::exception&) {
            finish(source, {});
        }
    }

    QQuickTextureFactory* textureFactory() const override
    {
        return image.isNull() ? nullptr : QQuickTextureFactory::textureFactoryForImage(image);
    }

    QString errorString() const override
    {
        return image.isNull() ? QStringLiteral("Image unavailable") : QString();
    }

private:
    void finish(ImageLoader& source, QImage result, const QString& path = {})
    {
        try {
            if (result.isNull() && !path.isEmpty()) result = source.thumbnail(path);
            if (!result.isNull() && !size.isEmpty() &&
                (size.width() < result.width() || size.height() < result.height()))
                result = result.scaled(size, Qt::KeepAspectRatio, Qt::SmoothTransformation);
            image = std::move(result);
        } catch (const std::exception&) {
            image = {};
        }
        emit finished();
    }

    const std::weak_ptr<ImageLoader> loader;
    const QSize size;
    QImage image;
    std::atomic<bool> cancelled{false};
};
}

ImageProvider::ImageProvider(const QString& name, const QString& datastore)
    : mName(name), mLoader(std::make_shared<ImageLoader>(datastore, name == "listing"))
{
    mPool.setMaxThreadCount(neroshop::images::network_workers);
}

ImageProvider::~ImageProvider()
{
    // Detach all waiters before draining the pool. Late replies cannot queue more work.
    mLoader->stop();
    mPool.waitForDone();
}

QQuickImageResponse* ImageProvider::requestImageResponse(const QString& id, const QSize& requestedSize)
{
    auto* response = new LoadResponse(mLoader, requestedSize);
    mPool.start([this, response, id] { response->start(*mLoader, mPool, mName, id); });
    return response;
}
