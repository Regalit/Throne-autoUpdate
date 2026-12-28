#include "include/ui/shadowlos/ShadowlosLook.hpp"

#include <QApplication>
#include <QCoreApplication>
#include <QHash>
#include <QImage>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QRegularExpression>
#include <cmath>

// File-local helpers live in a uniquely named namespace: Windows builds are unity builds,
// where an anonymous namespace is shared with the other files of the batch.
namespace Shadowlos::LookImpl {

    QString translate(const char *text, const char *note = nullptr) {
        return QCoreApplication::translate("ShadowlosChrome", text, note);
    }

    // 12.30 -> "12,3", 200.00 -> "200". Latin digits in every language; the separator is a
    // translated string, so it follows the app's language and not the system's.
    QString number(double value, int decimals) {
        QString text = QString::number(value, 'f', decimals);
        if (decimals > 0) {
            while (text.endsWith(QLatin1Char('0'))) text.chop(1);
            if (text.endsWith(QLatin1Char('.'))) text.chop(1);
        }
        return text.replace(QLatin1Char('.'), translate(".", "decimal separator"));
    }

    // Loaded flags by "nl:24:200" (code, box, scale in percent). A null entry: no such flag.
    QHash<QString, QPixmap> &flagCache() {
        static QHash<QString, QPixmap> cache;
        return cache;
    }

    bool isIsoCode(const QString &code) {
        if (code.size() != 2) return false;
        for (const QChar c : code)
            if (c.unicode() < 'a' || c.unicode() > 'z') return false;
        return true;
    }

} // namespace Shadowlos::LookImpl

namespace Shadowlos::Look {

    QIcon padded(const QImage &at1x, const QImage &at2x, int size, int pad) {
        QIcon out;
        int scale = 1;
        for (const QImage &glyph : {at1x, at2x}) {
            if (!glyph.isNull()) {
                QPixmap canvas((size + pad) * scale, size * scale);
                canvas.fill(Qt::transparent);
                QPainter painter(&canvas);
                painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
                painter.drawImage(QRect(0, 0, size * scale, size * scale), glyph);
                painter.end();
                canvas.setDevicePixelRatio(scale);
                out.addPixmap(canvas);
            }
            ++scale;
        }
        return out;
    }

    QIcon icon(const char *name, int size, int pad) {
        const QString base = QStringLiteral(":/shadowlos/icons/") + QLatin1String(name);
        return padded(QImage(base + QStringLiteral(".png")), QImage(base + QStringLiteral("@2x.png")), size, pad);
    }

    QFont font(int px, int weight, bool tabular) {
        // A default font, not a copy of QApplication::font(): the same family, but not marked
        // as chosen, so a widget given this font still follows the application's family.
        QFont f;
        f.setPixelSize(px);
        f.setWeight(static_cast<QFont::Weight>(weight));
#if QT_VERSION >= QT_VERSION_CHECK(6, 7, 0)
        if (tabular) f.setFeature("tnum", 1);
#else
        Q_UNUSED(tabular)
#endif
        return f;
    }

    QPixmap flag(const QString &iso, int size, qreal devicePixelRatio) {
        const QString code = iso.trimmed().toLower();
        if (!LookImpl::isIsoCode(code) || size <= 0) return {};
        const qreal ratio = devicePixelRatio > 0 ? devicePixelRatio : 1.0;
        const QString key = QStringLiteral("%1:%2:%3").arg(code).arg(size).arg(qRound(ratio * 100));
        auto &cache = LookImpl::flagCache();
        if (const auto it = cache.constFind(key); it != cache.constEnd()) return it.value();

        QPixmap pixmap;
        const QImage image(QStringLiteral(":/shadowlos/flags/%1.png").arg(code));
        if (!image.isNull()) {
            const int side = qMax(1, qRound(size * ratio));
            pixmap = QPixmap::fromImage(image.scaled(side, side, Qt::KeepAspectRatio, Qt::SmoothTransformation));
            pixmap.setDevicePixelRatio(ratio);
        }
        cache.insert(key, pixmap);
        return pixmap;
    }

    QString takeFlag(QString *name) {
        if (name == nullptr) return {};
        // A regional indicator is U+1F1E6..U+1F1FF: the surrogates D83C and DDE6..DDFF.
        const auto letterAt = [name](int at) -> int {
            if (at + 1 >= name->size() || name->at(at).unicode() != 0xD83C) return -1;
            const ushort low = name->at(at + 1).unicode();
            return low >= 0xDDE6 && low <= 0xDDFF ? low - 0xDDE6 : -1;
        };
        const int first = letterAt(0), second = letterAt(2);
        if (first < 0 || second < 0) return {};
        const QString code = QString(QChar(ushort('a' + first))) + QChar(ushort('a' + second));
        if (flag(code, 24, 1.0).isNull()) return {};
        *name = name->mid(4).trimmed();
        return code;
    }

    void sizeParts(qint64 bytes, QString *number, QString *unit) {
        static const char *const units[] = {
            QT_TRANSLATE_NOOP("ShadowlosChrome", "B"),  QT_TRANSLATE_NOOP("ShadowlosChrome", "KB"),
            QT_TRANSLATE_NOOP("ShadowlosChrome", "MB"), QT_TRANSLATE_NOOP("ShadowlosChrome", "GB"),
            QT_TRANSLATE_NOOP("ShadowlosChrome", "TB"),
        };
        static const int decimals[] = {0, 1, 1, 2, 2};
        constexpr int last = 4;
        double value = bytes > 0 ? double(bytes) : 0.0;
        int at = 0;
        while (at < last && value >= 1024.0) {
            value /= 1024.0;
            ++at;
        }
        // 1023.97 MB would read "1024 MB": it is 1 GB.
        const double step = std::pow(10.0, decimals[at]);
        if (at < last && std::round(value * step) / step >= 1024.0) {
            value /= 1024.0;
            ++at;
        }
        if (number != nullptr) *number = LookImpl::number(value, decimals[at]);
        if (unit != nullptr) *unit = LookImpl::translate(units[at]);
    }

    QString sizeText(qint64 bytes) {
        QString number, unit;
        sizeParts(bytes, &number, &unit);
        return number + QLatin1Char(' ') + unit;
    }

    QString quotaText(qint64 used, qint64 total, int percent) {
        QString usedNumber, usedUnit;
        sizeParts(used, &usedNumber, &usedUnit);
        if (total <= 0) return usedNumber + QLatin1Char(' ') + usedUnit;
        QString totalNumber, totalUnit;
        sizeParts(total, &totalNumber, &totalUnit);
        // One unit for both reads "5,74 из 200 ГБ".
        const QString left = usedUnit == totalUnit ? usedNumber : usedNumber + QLatin1Char(' ') + usedUnit;
        return LookImpl::translate("%1 of %2 (%3%)").arg(left, totalNumber + QLatin1Char(' ') + totalUnit, QString::number(percent));
    }

    QString rateText(qint64 bytesPerSecond) {
        return LookImpl::translate("%1/s").arg(sizeText(bytesPerSecond));
    }

    bool speedParts(const QString &core, QString *number, QString *unit) {
        static const QRegularExpression shape(QStringLiteral("^\\s*([0-9]+(?:\\.[0-9]+)?)\\s*([KMG])bps\\s*$"));
        const auto match = shape.match(core);
        if (!match.hasMatch()) return false;
        if (number != nullptr) *number = LookImpl::number(match.captured(1).toDouble(), 1);
        if (unit != nullptr) {
            switch (match.captured(2).at(0).unicode()) {
                case 'K': *unit = LookImpl::translate("Kbit/s"); break;
                case 'G': *unit = LookImpl::translate("Gbit/s"); break;
                default: *unit = LookImpl::translate("Mbit/s"); break;
            }
        }
        return true;
    }

    void drawArrow(QPainter *painter, bool up, qreal x, qreal centerY, qreal size, const QColor &color) {
        const qreal k = size / 16.0;
        const qreal top = centerY - size / 2.0;
        const auto at = [&](qreal px, qreal py) { return QPointF(x + px * k, top + py * k); };
        QPainterPath path;
        if (up) {
            path.moveTo(at(8, 13));
            path.lineTo(at(8, 3.5));
            path.moveTo(at(4.2, 7.3));
            path.lineTo(at(8, 3.5));
            path.lineTo(at(11.8, 7.3));
        } else {
            path.moveTo(at(8, 3));
            path.lineTo(at(8, 12.5));
            path.moveTo(at(4.2, 8.7));
            path.lineTo(at(8, 12.5));
            path.lineTo(at(11.8, 8.7));
        }
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing, true);
        painter->setBrush(Qt::NoBrush);
        painter->setPen(QPen(color, 1.6 * k, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter->drawPath(path);
        painter->restore();
    }

    void drawCheck(QPainter *painter, const QRectF &box, qreal size, const QColor &color) {
        const qreal k = size / 16.0;
        const QPointF origin(box.center().x() - size / 2.0, box.center().y() - size / 2.0);
        const auto at = [&](qreal px, qreal py) { return origin + QPointF(px * k, py * k); };
        QPainterPath path;
        path.moveTo(at(3.33, 8.67));
        path.lineTo(at(6.0, 11.33));
        path.lineTo(at(12.67, 4.67));
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing, true);
        painter->setBrush(Qt::NoBrush);
        painter->setPen(QPen(color, 1.33 * k, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter->drawPath(path);
        painter->restore();
    }

} // namespace Shadowlos::Look
