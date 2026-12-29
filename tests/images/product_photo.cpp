// Qt 5.15, QtCore + QtGui. No wallet, display or daemon required.
#include "gui/product_photo.hpp"
#include <QColorSpace>
#include <QCoreApplication>
#include <QTemporaryDir>
#include <cassert>

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    QTemporaryDir dir;
    const QString path = dir.filePath("test.png");
    QImage original(1600, 1600, QImage::Format_RGB32);
    original.fill(Qt::green);
    assert(original.save(path));
    const auto photo = neroshop::photos::prepare(path, 0);
    assert(!photo.isEmpty() && photo["width"].toInt() == 1600);
    const QString key(64, 'a');
    assert(!neroshop::photos::store(dir.path(), "../escape", {photo}));
    original.fill(Qt::blue);
    assert(original.save(path));
    const auto second = neroshop::photos::prepare(path, 1);
    assert(photo["name"] != second["name"]);
    assert(neroshop::photos::store(dir.path(), key, {photo,second}));
    const auto base = dir.filePath(key + "/");
    QImage stored(base + photo["name"].toString());
    assert(stored.pixelColor(10,10) == QColor(Qt::green));
    assert(QImage(base + "thumbnail.jpg").width() == 192);
    QImage large(1601, 1601, QImage::Format_RGB32);
    large.fill(Qt::red);
    assert(large.save(path));
    assert(neroshop::photos::prepare(path, 0).isEmpty());
    assert(original.save(path, "BMP"));
    assert(neroshop::photos::prepare(path, 0).isEmpty());
    assert(original.save(path, "JPEG"));
    assert(!neroshop::photos::prepare(path, 0).isEmpty());
    // EXIF orientation 6 (turn a quarter clockwise): the stored pixels are turned, the tag is gone
    QImage wide(64, 32, QImage::Format_RGB32);
    wide.fill(Qt::red);
    assert(wide.save(path, "JPEG"));
    QFile file(path);
    assert(file.open(QIODevice::ReadOnly));
    QByteArray jpeg = file.readAll();
    file.close();
    const auto exif = QByteArray::fromHex("ffe100224578696600004d4d002a00000008"
                                          "0001011200030000000100060000" "00000000");
    jpeg.insert(2, exif);
    assert(neroshop::photos::write(path, jpeg));
    const auto turned = neroshop::photos::prepare(path, 0);
    assert(turned["width"].toInt() == 32 && turned["height"].toInt() == 64);
    assert(!turned["original"].toByteArray().contains("Exif"));
    // turning must not lose the colour profile, or the colours of a wide gamut photo change
    const QByteArray icc = QColorSpace(QColorSpace::DisplayP3).iccProfile();
    QByteArray app2("ICC_PROFILE\0\1\1", 14);
    app2 += icc;
    const int length = app2.size() + 2;
    app2.prepend(char(length & 0xff)).prepend(char(length >> 8)).prepend(char(0xe2)).prepend(char(0xff));
    jpeg.insert(2, app2);
    assert(neroshop::photos::write(path, jpeg));
    const auto wide_gamut = neroshop::photos::prepare(path, 0);
    const QByteArray kept = wide_gamut["original"].toByteArray();
    assert(wide_gamut["width"].toInt() == 32);
    assert(kept.count("ICC_PROFILE") == 1 && kept.contains(app2));
    assert(QFile::resize(path, 2097153));
    assert(neroshop::photos::prepare(path, 0).isEmpty());
}
