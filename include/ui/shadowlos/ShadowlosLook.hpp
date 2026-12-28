#pragma once

#include <QColor>
#include <QFont>
#include <QIcon>
#include <QPixmap>
#include <QString>

class QPainter;
class QRectF;

// The design library's tokens (shadowlos-ui, the Android app's kit) and the few drawing
// helpers every themed piece shares. The sheet (res/shadowlos/shadowlos.qss) uses the same
// values; a colour changed here changes there too.
namespace Shadowlos::Look {
    inline constexpr QRgb Bg = 0x0A0B0D;       // window
    inline constexpr QRgb S1 = 0x121519;       // cards
    inline constexpr QRgb S2 = 0x1A1E23;       // controls on a card
    inline constexpr QRgb S3 = 0x23282F;       // a selected control, a selected row
    inline constexpr QRgb Line = 0x23282F;     // separators
    inline constexpr QRgb Line2 = 0x2F343D;    // outlines, the scroll thumb
    inline constexpr QRgb T1 = 0xEFF2F5;       // text
    inline constexpr QRgb T2 = 0x8792A1;       // secondary text
    inline constexpr QRgb T3 = 0x687382;       // the switch's off track
    inline constexpr QRgb Disabled = 0x4B535D; // disabled glyphs, a dot with no data
    inline constexpr QRgb Accent = 0x3399FF;
    inline constexpr QRgb Fill = 0x0080FF;     // filled controls: a switch that is on, the main button
    inline constexpr QRgb Tint = 0x061F37;     // the running row
    inline constexpr QRgb Green = 0x66D68B;
    inline constexpr QRgb Green5 = 0x35B660;
    inline constexpr QRgb Yellow = 0xFFCD57;
    inline constexpr QRgb Red = 0xFF6B72;
    inline constexpr QRgb Red5 = 0xEC3C45;

    inline QColor color(QRgb rgb) { return QColor::fromRgb(rgb); }

    // The application font (PT Root UI while the theme is on) at a pixel size and weight.
    // tabular: digits of one width, where the build's Qt can ask the font for them.
    QFont font(int px, int weight = 400, bool tabular = false);

    // A glyph of the theme (res/shadowlos/icons/<name>.png and @2x), `size` px, at the left of a
    // canvas `pad` px wider than it: the stock styles start a button's text 2 to 4 px after
    // its icon, the design 6 or 8. A button shows it with an icon size of (size + pad, size).
    QIcon icon(const char *name, int size, int pad = 0);
    // The same canvas for a glyph the caller drew, at 1x and at 2x.
    QIcon padded(const QImage &at1x, const QImage &at2x, int size, int pad);

    // A flag of the library by ISO 3166 code, drawn into a size x size box; null when there
    // is none.
    QPixmap flag(const QString &iso, int size, qreal devicePixelRatio);

    // A name that opens with an emoji flag (two regional indicators) the library has: takes
    // the flag and the space after it off the name and returns its ISO code. Else empty, and
    // the name stays as it is.
    QString takeFlag(QString *name);

    // "128,4 МБ", "1,86 ГБ": binary units, the locale's decimal separator, no trailing zeros.
    QString sizeText(qint64 bytes);
    // The same value in two parts, for a caller that writes the unit once.
    void sizeParts(qint64 bytes, QString *number, QString *unit);
    // "5,74 из 200 ГБ (2%)"; "5,74 ГБ" alone when there is no limit.
    QString quotaText(qint64 used, qint64 total, int percent);
    // "1,2 МБ/с".
    QString rateText(qint64 bytesPerSecond);
    // The core's "74.08Mbps": "74,1" and "Мбит/с". False when the text is not a speed.
    bool speedParts(const QString &core, QString *number, QString *unit);

    // The library's small stroke arrows (16-unit box), up or down, `size` px, its left edge at x.
    void drawArrow(QPainter *painter, bool up, qreal x, qreal centerY, qreal size, const QColor &color);
    // The library's check mark (16-unit box) centred in `box`.
    void drawCheck(QPainter *painter, const QRectF &box, qreal size, const QColor &color);
}
