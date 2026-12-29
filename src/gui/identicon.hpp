#ifndef IDENTICON_HPP_NEROSHOP
#define IDENTICON_HPP_NEROSHOP

#include <QImage>
#include <QQuickImageProvider>
#include <QString>

#include <cmath>
#include <cstdint>

namespace neroshop {

// Draws the same picture as DiceBear's "identicon" style (6.x), without asking their server.
// The style itself is CC0 1.0: https://www.dicebear.com/licenses/
inline QImage make_identicon(const QString& seed, int size = 160) {
    // Bit n is column n. The rows are mirrored, so each value reads the same both ways.
    static constexpr int rows[] = { 0b10001, 0b11011, 0b10101, 0b01110, 0b11111, 0b01010, 0b00100 };
    static constexpr QRgb colors[] = {
        0xffe53935, 0xffffb300, 0xff1e88e5, 0xff546e7a, 0xff6d4c41, 0xff00acc1, 0xfff4511e,
        0xff5e35b1, 0xff43a047, 0xff757575, 0xff3949ab, 0xff039be5, 0xff7cb342, 0xffc0ca33,
        0xfffb8c00, 0xffd81b60, 0xff8e24aa, 0xff00897b, 0xfffdd835,
    };

    std::uint32_t state = 0;
    const auto next = [&state] {
        state ^= state << 13;
        const std::uint32_t sign = state & 0x80000000u ? 0xffff8000u : 0u;
        state ^= (state >> 17) | sign; // their shift keeps the sign
        state ^= state << 5;
        return state;
    };
    for (const QChar c : seed) {
        state = (state << 5) - state + c.unicode();
        next();
    }
    if (state == 0) state = 1;

    const auto pick = [&next](int count) {
        const double value = static_cast<double>(next() ^ 0x80000000u); // signed, moved up to start at 0
        return static_cast<int>(std::floor(value / 4294967295.0 * count));
    };

    int picked[5];
    for (int& row : picked) row = pick(7);
    const int color = pick(19);

    QImage image(5, 5, QImage::Format_ARGB32);
    image.fill(Qt::transparent);
    for (int y = 0; y < 5; ++y) {
        if (picked[y] > 6 || color > 18) continue; // the very last value of the range picks nothing
        for (int x = 0; x < 5; ++x) {
            if (rows[picked[y]] & (1 << x)) image.setPixel(x, y, colors[color]);
        }
    }
    return image.scaled(size, size, Qt::IgnoreAspectRatio, Qt::FastTransformation);
}

// image://identicon/<user id>
class IdenticonProvider : public QQuickImageProvider {
public:
    IdenticonProvider() : QQuickImageProvider(QQuickImageProvider::Image) {}

    QImage requestImage(const QString& id, QSize* size, const QSize&) override {
        const QImage image = make_identicon(id);
        if (size) *size = image.size();
        return image;
    }
};

}

#endif
