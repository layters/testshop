#pragma once

#include "image_loader.hpp"
#include <QQuickImageProvider>
#include <QThreadPool>
#include <memory>

class ImageProvider : public QQuickAsyncImageProvider {
public:
    explicit ImageProvider(const QString& name, const QString& datastore = {});
    ~ImageProvider() override;
    QQuickImageResponse* requestImageResponse(const QString& id, const QSize& requestedSize) override;

private:
    const QString mName;
    std::shared_ptr<ImageLoader> mLoader;
    QThreadPool mPool;
};
