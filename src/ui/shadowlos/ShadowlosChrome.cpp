#include "include/ui/shadowlos/ShadowlosChrome.hpp"
#include "include/ui/shadowlos/ShadowlosUpdater.hpp"
#include "include/ui/shadowlos/ShadowlosErrorText.hpp"
#include "include/ui/shadowlos/ShadowlosFitScreen.hpp"
#include "include/ui/shadowlos/ShadowlosJournal.hpp"
#include "include/ui/shadowlos/ShadowlosKillSwitch.hpp"
#include "include/ui/shadowlos/ShadowlosSupportLogs.hpp"
#include "include/ui/shadowlos/ShadowlosRouting.hpp"
#include "include/ui/shadowlos/ShadowlosLook.hpp"
#include "include/ui/shadowlos/ShadowlosTable.hpp"
#include "include/global/ShadowlosBootstrap.hpp"

// Brings in ui_mainwindow.h, i.e. the full Ui::MainWindow. Only when MW_INTERFACE is unset,
// which is why CMake keeps this file out of unity batches.
#include "include/ui/mainwindow.h"
#include "NkrVersion.h"

#include "include/database/DatabaseManager.h"
#include "include/database/GroupsRepo.h"
#include "include/database/ProfilesRepo.h"
#include "include/database/RoutesRepo.h"
#include "include/global/Utils.hpp"
#include "include/database/SettingsRepo.h"
#include "include/ui/setting/ThemeManager.hpp"
#include "include/ui/utils/DataViewHtmlGenerator.h"
#include "include/ui/utils/ProfilesTableModel.h"
#include "include/ui/widget/StartStopButton.hpp"
#include "3rdparty/qv2ray/v2/ui/LogHighlighter.hpp"

#include <QAbstractButton>
#include <QAbstractItemModel>
#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QCoreApplication>
#include <QDebug>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QEvent>
#include <QFont>
#include <QFontDatabase>
#include <QFrame>
#include <QKeyEvent>
#include <QRegularExpression>
#include <QGraphicsOpacityEffect>
#include <QGridLayout>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QIcon>
#include <QLabel>
#include <QConicalGradient>
#include <QLinearGradient>
#include <QMainWindow>
#include <QMenu>
#include <QImageReader>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QRadialGradient>
#include <QTransform>
#include <QPointer>
#include <QProgressBar>
#include <QScreen>
#include <QScrollBar>
#include <QSplitter>
#include <QStyle>
#include <QStyledItemDelegate>
#include <QTabWidget>
#include <QTableView>
#include <QTextBrowser>
#include <QHash>
#include <QTimer>
#include <algorithm>
#include <QToolButton>
#include <QToolTip>
#include <QMessageBox>
#include <QWidgetAction>
#include <QVBoxLayout>
#include <QVariantAnimation>
#include <QEasingCurve>
#ifdef Q_OS_WIN
#include <QLibrary>
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
#include <QStyleHints>
#endif
#endif

// Everything file-local lives in this uniquely named namespace: Windows builds are unity
// builds, where an anonymous namespace is shared with whichever .cpp files land in the same batch.
namespace Shadowlos::ChromeImpl {

    QColor hex(QRgb rgb) {
        return QColor::fromRgb(rgb);
    }

    QString translate(const char *text) {
        return QCoreApplication::translate("ShadowlosChrome", text);
    }

    // Sheet rules keyed on slRole or an objectName only reach a widget the style has
    // already polished once it is polished again.
    void repolish(QWidget *widget) {
        widget->style()->unpolish(widget);
        widget->style()->polish(widget);
        widget->update();
    }

    QIcon icon(const char *name) {
        return QIcon(QStringLiteral(":/shadowlos/icons/%1.png").arg(QLatin1String(name)));
    }

    // Dev screenshots: SHADOWLOS_UI_DEMO is a comma list (on|busy|off, minimal|normal|advanced,
    // min|max, menu|tip). Always false in prod, where UiDemo() is empty.
    bool demoHas(const char *token) {
        const QString demo = Shadowlos::Chrome::UiDemo();
        return !demo.isEmpty() && demo.split(QLatin1Char(',')).contains(QLatin1String(token));
    }

    // Dev screenshots: the first err-* token (err-port, err-admin, err-vpn, err-cache, ...).
    QString demoErrToken() {
        for (const QString &token : Shadowlos::Chrome::UiDemo().split(QLatin1Char(','))) {
            if (token.startsWith(QLatin1String("err-"))) return token;
        }
        return {};
    }

    // ------------------------------------------------------------ title bars

#ifdef Q_OS_WIN
    // Recolours the native caption to the theme's black. Resolved at runtime so the build
    // needs neither <windows.h> (unity builds) nor an extra link to dwmapi; on Windows
    // older than 11 build 22000 the colour attributes are simply rejected.
    void applyCaption(QWidget *window) {
        using SetWindowAttribute = long(__stdcall *)(void *, unsigned long, const void *, unsigned long);
        static const auto setAttribute = reinterpret_cast<SetWindowAttribute>(
            QLibrary::resolve(QStringLiteral("dwmapi"), "DwmSetWindowAttribute"));
        if (setAttribute == nullptr || window == nullptr || !window->testAttribute(Qt::WA_WState_Created)) return;
        const Qt::WindowType type = window->windowType();
        if (type != Qt::Window && type != Qt::Dialog) return;

        constexpr unsigned long kUseImmersiveDarkMode = 20;
        constexpr unsigned long kBorderColor = 34;
        constexpr unsigned long kCaptionColor = 35;
        constexpr unsigned long kTextColor = 36;
        constexpr unsigned long kColorDefault = 0xFFFFFFFFul;

        const bool active = Shadowlos::Chrome::ThemeActive();
        int dark = active ? 1 : 0;
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
        if (!active) dark = QGuiApplication::styleHints()->colorScheme() == Qt::ColorScheme::Dark ? 1 : 0;
#endif
        // COLORREF is 0x00BBGGRR.
        const unsigned long caption = active ? 0x000D0B0Aul : kColorDefault; // #0A0B0D
        const unsigned long text = active ? 0x00FFFFFFul : kColorDefault;
        const unsigned long border = active ? 0x00231E1Aul : kColorDefault;  // #1A1E23

        void *hwnd = reinterpret_cast<void *>(window->winId());
        setAttribute(hwnd, kUseImmersiveDarkMode, &dark, sizeof(dark));
        setAttribute(hwnd, kCaptionColor, &caption, sizeof(caption));
        setAttribute(hwnd, kTextColor, &text, sizeof(text));
        setAttribute(hwnd, kBorderColor, &border, sizeof(border));
    }
#else
    void applyCaption(QWidget *) {}
#endif

    void applyCaptionToVisibleWindows() {
        for (QWidget *w : QApplication::topLevelWidgets()) {
            if (w->isVisible()) applyCaption(w);
        }
    }

    // Application-wide: rounded menus need a translucent window, and every new window or
    // dialog needs its caption recoloured.
    class AppFilter final : public QObject {
    public:
        using QObject::QObject;

    protected:
        bool eventFilter(QObject *watched, QEvent *event) override {
            switch (event->type()) {
                case QEvent::Polish:
                    // A QMenu is polished while sizing itself, before its native window exists;
                    // translucency can only be requested before that.
                    if (auto *menu = qobject_cast<QMenu *>(watched);
                        menu != nullptr && !menu->testAttribute(Qt::WA_WState_Created) &&
                        Shadowlos::Chrome::ThemeActive()) {
                        menu->setAttribute(Qt::WA_TranslucentBackground, true);
                    }
                    break;
                case QEvent::Show:
                    if (auto *w = qobject_cast<QWidget *>(watched); w != nullptr && w->isWindow()) {
                        Shadowlos::FitScreen::BeforeShow(w);
                        applyCaption(w);
                    }
                    break;
                default:
                    break;
            }
            return false;
        }
    };

    // ---------------------------------------------------------- power button

    // The status card found a problem (the last connect failed): the power button wears the
    // library's error ring until the next try.
    bool &connectProblem() {
        static bool problem = false;
        return problem;
    }

    // The library's PowerButton (drawn there at 136 px): a dark disc with a hairline ring and a
    // grey glyph while off, an accent ring and a blue face while connected, a red ring after a
    // failed connect, a comet on the ring while connecting. Takes over StartStopButton's
    // painting only; state, tooltips and animations stay the base class's.
    class PowerButton final : public StartStopButton {
    public:
        explicit PowerButton(QWidget *parent) : StartStopButton(parent) {
            setAttribute(Qt::WA_Hover, true);
            setFixedSize(104, 104);
            m_tintAnim = new QVariantAnimation(this);
            m_tintAnim->setDuration(600);
            m_tintAnim->setEasingCurve(QEasingCurve::InOutSine);
            QObject::connect(m_tintAnim, &QVariantAnimation::valueChanged, this, [this](const QVariant &v) {
                m_tint = v.toReal();
                update();
            });
        }

        QSize sizeHint() const override { return size(); }

    protected:
        void enterEvent(QEnterEvent *event) override {
            StartStopButton::enterEvent(event);
            update();
        }

        void leaveEvent(QEvent *event) override {
            StartStopButton::leaveEvent(event);
            update();
        }

        void paintEvent(QPaintEvent *) override {
            namespace L = Shadowlos::Look;
            QPainter p(this);
            p.setRenderHint(QPainter::Antialiasing, true);

            State st = state();
            if (demoHas("on")) st = State::Running;
            else if (demoHas("busy")) st = State::Connecting;
            else if (demoHas("off")) st = State::Idle;
            const bool running = st == State::Running;
            const bool connecting = st == State::Connecting;
            const bool busy = connecting || st == State::Disconnecting;
            const bool disabled = st == State::Disabled;
            const bool failed = st == State::Idle && connectProblem();
            const bool hovered = underMouse() && isEnabled();

            // 0 = the dark face (off), 1 = the blue one (connected); the two cross-fade.
            const qreal target = running ? 1.0 : 0.0;
            if (target != m_tintTarget) {
                const bool first = m_tintTarget < 0;
                m_tintTarget = target;
                m_tintAnim->stop();
                if (first) {
                    m_tint = target;
                } else {
                    m_tintAnim->setStartValue(m_tint);
                    m_tintAnim->setEndValue(target);
                    m_tintAnim->start();
                }
            }
            const qreal t = m_tint;

            const qreal side = qMin(width(), height());
            const qreal k = side / 136.0;
            const QPointF c = QRectF(rect()).center();
            const qreal scale = 1.0 - 0.05 * press();
            p.translate(c);
            p.scale(scale, scale);
            p.translate(-c);
            p.setOpacity(dim());

            // The disc under everything.
            const QRectF outer(c.x() - side / 2, c.y() - side / 2, side, side);
            QLinearGradient disc(outer.topLeft(), outer.bottomLeft());
            disc.setColorAt(0, L::color(L::S2));
            disc.setColorAt(1, L::color(L::S1));
            p.setPen(Qt::NoPen);
            p.setBrush(disc);
            p.drawEllipse(outer);

            // The ring on its edge.
            p.setBrush(Qt::NoBrush);
            if (failed) {
                p.setPen(QPen(L::color(L::Red5), qMax(1.5, 2 * k)));
                p.drawEllipse(c, 67 * k, 67 * k);
            } else {
                if (t < 1.0) {
                    QColor hair(Qt::white);
                    hair.setAlphaF((hovered && !disabled ? 0.16 : 0.08) * (1.0 - t));
                    p.setPen(QPen(hair, qMax(1.0, k)));
                    p.drawEllipse(c, 67.5 * k, 67.5 * k);
                }
                if (t > 0.0) {
                    QLinearGradient ring(outer.topLeft(), outer.bottomLeft());
                    QColor top = L::color(L::Accent), bottom = L::color(L::Accent);
                    top.setAlphaF(0.6 * t);
                    bottom.setAlphaF(0.12 * t);
                    ring.setColorAt(0, top);
                    ring.setColorAt(1, bottom);
                    p.setPen(QPen(QBrush(ring), qMax(1.5, 2 * k)));
                    p.drawEllipse(c, 67 * k, 67 * k);
                }
            }

            // The face, 8 units in.
            const qreal inset = 8 * k;
            const QRectF face = outer.adjusted(inset, inset, -inset, -inset);
            p.setPen(Qt::NoPen);
            if (t > 0.0) {
                // The blue face's glow (the library's shadow: 8 down, 20 soft), kept on the disc.
                p.save();
                QPainterPath discPath;
                discPath.addEllipse(outer);
                p.setClipPath(discPath, Qt::IntersectClip);
                const qreal radius = face.width() / 2 + 14 * k;
                QRadialGradient glow(c + QPointF(0, 8 * k), radius);
                QColor lit = L::color(L::Fill), clear = L::color(L::Fill);
                lit.setAlphaF(0.35 * t);
                clear.setAlphaF(0.0);
                glow.setColorAt(0, lit);
                glow.setColorAt((face.width() / 2 - 6 * k) / radius, lit);
                glow.setColorAt(1, clear);
                p.setBrush(glow);
                p.drawEllipse(c + QPointF(0, 8 * k), radius, radius);
                p.restore();
            }
            if (connecting) {
                p.setBrush(L::color(L::S1));
            } else {
                QLinearGradient dark(face.topLeft(), face.bottomRight());
                dark.setColorAt(0, L::color(L::Bg));
                dark.setColorAt(1, L::color(L::S1));
                p.setBrush(dark);
            }
            p.drawEllipse(face);
            if (t > 0.0) {
                QLinearGradient blue(face.topLeft(), face.bottomRight());
                blue.setColorAt(0, hex(0x80BFFF));
                blue.setColorAt(1, L::color(L::Fill));
                p.save();
                p.setOpacity(p.opacity() * t);
                p.setBrush(blue);
                p.drawEllipse(face);
                p.restore();
            }

            if (busy) {
                // A comet on the ring: an accent head running clockwise, its tail fading out behind.
                constexpr qreal kSpan = 130.0;
                const qreal head = -spin() - kSpan; // the arc's clockwise end leads
                const QColor accent = L::color(L::Accent);
                QColor clear = accent;
                clear.setAlphaF(0.0);
                QConicalGradient comet(c, head);
                for (int i = 0; i <= 8; ++i) {
                    const qreal f = i / 8.0;
                    QColor stop = accent;
                    stop.setAlphaF(1.0 - f);
                    comet.setColorAt(f * kSpan / 360.0, stop);
                }
                comet.setColorAt(0.97, clear);
                comet.setColorAt(1.0, accent); // the head's round cap
                QPen arc(QBrush(comet), qMax(1.5, 2 * k));
                arc.setCapStyle(Qt::RoundCap);
                p.setPen(arc);
                p.setBrush(Qt::NoBrush);
                p.drawArc(QRectF(c.x() - 67 * k, c.y() - 67 * k, 134 * k, 134 * k), static_cast<int>(-spin() * 16),
                          static_cast<int>(-kSpan * 16));
            }

            // The library's power glyph (48 of the 136): an open ring and a bar through its gap.
            const QColor off = L::color(disabled ? L::Disabled : L::T2);
            const QColor glyph = QColor::fromRgbF(off.redF() + (1.0 - off.redF()) * t, off.greenF() + (1.0 - off.greenF()) * t,
                                                  off.blueF() + (1.0 - off.blueF()) * t);
            QPen pen(glyph, 6.4 * k);
            pen.setCapStyle(Qt::RoundCap);
            p.setPen(pen);
            p.setBrush(Qt::NoBrush);
            const qreal r = 16.25 * k;
            p.drawArc(QRectF(c.x() - r, c.y() - r, 2 * r, 2 * r), 136 * 16, 268 * 16);
            p.drawLine(QPointF(c.x(), c.y() - 16.25 * k), QPointF(c.x(), c.y() - 6.2 * k));
        }

    private:
        QVariantAnimation *m_tintAnim = nullptr;
        qreal m_tint = 0.0;
        qreal m_tintTarget = -1.0;
    };

    // --------------------------------------------------------------- toggles

    // Keeps a toggle's label in step with its switch: a click on the text flips it, and
    // hiding the switch (System DNS is hidden unless enabled in settings) hides the row.
    class ToggleLink final : public QObject {
    public:
        ToggleLink(QCheckBox *box, QWidget *row, QLabel *label) : QObject(box), m_box(box), m_row(row), m_label(label) {
            box->installEventFilter(this);
            label->installEventFilter(this);
        }

    protected:
        bool eventFilter(QObject *watched, QEvent *event) override {
            if (m_box.isNull() || m_row.isNull() || m_label.isNull()) return false;
            if (watched == m_label.data() && event->type() == QEvent::MouseButtonRelease) {
                const auto *mouse = static_cast<QMouseEvent *>(event);
                if (mouse->button() == Qt::LeftButton && m_box->isEnabled()) m_box->click();
            } else if (watched == m_box.data()) {
                switch (event->type()) {
                    case QEvent::HideToParent: m_row->hide(); break;
                    case QEvent::ShowToParent: m_row->show(); break;
                    case QEvent::EnabledChange: m_label->setEnabled(m_box->isEnabled()); break;
                    default: break;
                }
            }
            return false;
        }

    private:
        QPointer<QCheckBox> m_box;
        QPointer<QWidget> m_row;
        QPointer<QLabel> m_label;
    };

    // A toggle name with a bracketed part: Продвинутый shows it as a smaller grey second line
    // (rich text, so its size is set here; without the brackets, a capital first); Обычный shows
    // the name alone on one line and moves the bracketed part into the tooltip (slCompact).
    void setToggleText(QLabel *label) {
        const QString sub = label->property("slSub").toString();
        if (sub.isEmpty()) return;
        const QString main = label->property("slMain").toString();
        const QString tip = label->property("slTip").toString();
        if (label->property("slCompact").toBool()) {
            if (label->text() != main.toHtmlEscaped()) label->setText(main.toHtmlEscaped());
            const QString line = main + QLatin1Char(' ') + sub;
            label->setToolTip(tip.isEmpty() || tip == line ? line : line + QLatin1Char('\n') + tip);
            return;
        }
        QString second = sub.startsWith(QLatin1Char('(')) && sub.endsWith(QLatin1Char(')')) ? sub.mid(1, sub.size() - 2) : sub;
        if (!second.isEmpty()) second[0] = second.at(0).toUpper();
        label->setText(QStringLiteral("%1<br><span style=\"color:#8792A1; font-size:12px; font-weight:400\">%2</span>")
                           .arg(main.toHtmlEscaped(), second.toHtmlEscaped()));
        label->setToolTip(tip);
    }

    QWidget *makeToggleRow(QWidget *parent, QCheckBox *box) {
        auto *row = new QWidget(parent);
        row->setObjectName(box->objectName() + QStringLiteral("_row"));
        row->setMinimumWidth(180);
        auto *layout = new QHBoxLayout(row);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(20);

        // A long name puts its bracketed part on a second, smaller grey line:
        // "Только браузеры" over "(системный прокси)", so the card stays narrow.
        const QString text = box->text();
        const int bracket = text.indexOf(QStringLiteral(" ("));
        auto *label = new QLabel(row);
        label->setToolTip(box->toolTip());
        label->setProperty("slTip", box->toolTip());
        if (bracket > 0 && text.endsWith(QLatin1Char(')'))) {
            label->setTextFormat(Qt::RichText);
            label->setProperty("slMain", text.left(bracket));
            label->setProperty("slSub", text.mid(bracket + 1));
            setToggleText(label);
        } else {
            label->setText(text);
        }
        label->setProperty("slRole", "toggleLabel");
        label->setCursor(Qt::PointingHandCursor);
        // Never clip the mode names: the layout asks the label for its width each time, so
        // it follows the font the sheet and the system settle on (a width fixed here goes
        // stale when that font is wider, and the switch then covers the text).
        label->setSizePolicy(QSizePolicy::Minimum, QSizePolicy::Preferred);

        box->setText(QString());
        box->setProperty("slRole", "toggle");
        box->setCursor(Qt::PointingHandCursor);

        layout->addWidget(label);
        layout->addStretch(1);
        layout->addWidget(box);
        new ToggleLink(box, row, label);
        repolish(box);
        return row;
    }

    // ----------------------------------------------------------------- cards

    QFrame *makeCard(QWidget *parent, const char *name) {
        auto *card = new QFrame(parent);
        card->setObjectName(QLatin1String(name));
        card->setFrameShape(QFrame::NoFrame);
        return card;
    }

    // A quick action as an icon alone: a 44 px circle.
    constexpr int kCompactPillWidth = 44;
    constexpr int kPillHeight = 44;
    // The power card: the 104 px button (112 px in Минимальный) centred in it.
    constexpr int kPowerCardWidth = 136;
    constexpr int kPowerCardWidthMini = 144;
    // The top row: as tall as the power card; taller for Продвинутый's three two-line toggles.
    constexpr int kTopRowHeight = 136;
    constexpr int kTopRowHeightTall = 148;

    // The pills' glyphs stand on a canvas wider than themselves (Look::icon): the style centres
    // a tool button's icon in a box 4 px wider than it and starts the text there, 2 px after
    // the icon; the design wants 8 px (6 on the little pills).
    constexpr int kPillGlyph = 20, kPillGlyphPad = 6;
    constexpr int kLittleGlyph = 16, kLittleGlyphPad = 4;

    // little: the 32 px pills of the menu bar and the log's corner (16 px glyph); else a quick
    // action (20 px glyph, 44 px high).
    void stylePill(QToolButton *button, const char *iconName, bool little = false) {
        const int glyph = little ? kLittleGlyph : kPillGlyph;
        const int pad = little ? kLittleGlyphPad : kPillGlyphPad;
        button->setStyleSheet(QString()); // drops the .ui's per-button sheet
        button->setProperty("slRole", "pill");
        button->setProperty("slSmall", little);
        if (iconName != nullptr) button->setIcon(Shadowlos::Look::icon(iconName, glyph, pad));
        button->setIconSize(QSize(glyph + pad, glyph));
        // A quick action starts as its icon alone: the window's first size is checked against
        // the row as it stands, and the labelled row is wider than a small window. WideWatch
        // gives the labels once the window turns out wide enough.
        button->setToolButtonStyle(little ? Qt::ToolButtonTextBesideIcon : Qt::ToolButtonIconOnly);
        button->setCursor(Qt::PointingHandCursor);
        if (little) {
            button->setFixedHeight(32);
            button->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
        } else {
            // May be squeezed to its icon; WideWatch then drops the label.
            button->setFixedHeight(kPillHeight);
            button->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
            button->setMinimumWidth(kCompactPillWidth);
        }
        if (button->toolTip().isEmpty()) button->setToolTip(button->text());
        repolish(button);
    }

    QToolButton *makePill(QWidget *parent, const char *name, const QString &text, const char *iconName, bool little = false) {
        auto *button = new QToolButton(parent);
        button->setObjectName(QLatin1String(name));
        button->setText(text);
        stylePill(button, iconName, little);
        return button;
    }

    // The quick actions' hover text: the name and one line on what it does.
    void setPillTip(QToolButton *button, const QString &name, const QString &line) {
        button->setToolTip(QStringLiteral("<b>%1</b><br>%2").arg(name.toHtmlEscaped(), line.toHtmlEscaped()));
        button->setAccessibleName(name);
    }

    // A pill that fires an existing menu action, so it shares that action's handler and enabled state.
    QToolButton *makeActionPill(QWidget *parent, const char *name, const QString &text, const char *iconName,
                                QAction *action) {
        auto *button = makePill(parent, name, text, iconName);
        button->setEnabled(action->isEnabled());
        QObject::connect(button, &QToolButton::clicked, action, &QAction::trigger);
        QObject::connect(action, &QAction::enabledChanged, button, &QWidget::setEnabled);
        return button;
    }

    // ----------------------------------------------------------------- font

    // The family PT Root UI registered under, e.g. "PT Root UI VF"; empty until loaded.
    QString &themeFontFamily() {
        static QString family;
        return family;
    }

    // Puts PT Root UI first in the application font's families while the theme is on, and
    // takes it off again otherwise. setFamilies keeps the old list as the fallback.
    void syncThemeFont() {
        const QString family = themeFontFamily();
        if (family.isEmpty()) return;

        QFont font = QApplication::font();
        QStringList families = font.families();
        if (families.isEmpty()) families << font.family();
        const bool active = Shadowlos::Chrome::ThemeActive();
        const bool present = families.first() == family;
        if (active == present) return;

        if (active) {
            // A family chosen in Basic Settings outranks the theme's.
            if (Configs::dataManager != nullptr && Configs::dataManager->settingsRepo &&
                !Configs::dataManager->settingsRepo->font.isEmpty()) {
                return;
            }
            families.prepend(family);
        } else {
            families.removeAll(family);
        }
        font.setFamilies(families);
        QApplication::setFont(font);
    }

    // ------------------------------------------------------- corner labels
    // The version (bottom bar, left) and, at the status card title's right end, how long the
    // running profile has been connected. One 1 s timer, running only while connected.
    struct Corner {
        QPointer<QLabel> version;
        QPointer<QLabel> stopwatch;
        QPointer<QTimer> timer;
        QElapsedTimer since;
    };

    Corner &corner() {
        static Corner c;
        return c;
    }

    // True while the main window is hidden (tray) or minimized: nothing needs repainting then.
    // Unset before Install (the self-test's throwaway card), so it never gates that.
    std::function<bool()> &uiHidden() {
        static std::function<bool()> hidden;
        return hidden;
    }

    bool hiddenNow() {
        return uiHidden() && uiHidden()();
    }

    void tickStopwatch() {
        Corner &c = corner();
        if (c.stopwatch == nullptr || !c.since.isValid() || hiddenNow()) return;
        c.stopwatch->setText(Shadowlos::Chrome::StopwatchText(c.since.elapsed() / 1000));
    }

    QLabel *makeCornerLabel(QWidget *parent, const QString &name) {
        auto *label = new QLabel(parent);
        label->setObjectName(name);
        label->setProperty("slRole", "corner");
        label->setAttribute(Qt::WA_TransparentForMouseEvents);
        label->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Preferred);
        return label;
    }

    // The two labels and the timer, owned by `owner` (the status card).
    Corner &makeCorners(QWidget *owner) {
        Corner &c = corner();
        c.since.invalidate();
        c.version = makeCornerLabel(owner, QStringLiteral("slCornerVersion"));
        c.version->setText(QStringLiteral(NKR_VERSION));
        c.stopwatch = makeCornerLabel(owner, QStringLiteral("slCornerStopwatch"));
        c.stopwatch->setVisible(false);
        c.timer = new QTimer(owner);
        c.timer->setInterval(1000);
        QObject::connect(c.timer, &QTimer::timeout, owner, [] { tickStopwatch(); });
        return c;
    }

    // ---------------------------------------------------------- status card

    // A one-line label that elides instead of widening the window. Its minimum width is that of
    // floorText, the longest usual sentence, so those are never cut off; only longer ones
    // (server names) elide.
    class ElideLabel final : public QLabel {
    public:
        ElideLabel(QWidget *parent, const char *role, const QString &floorText = {})
            : QLabel(parent), m_floor(floorText) {
            setProperty("slRole", role);
            setTextFormat(Qt::PlainText);
            // Preferred, not Ignored: an ignored policy also drops minimumSizeHint().
            setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
        }

        void setFullText(const QString &text) {
            if (text == m_full) return;
            m_full = text;
            setToolTip(fontMetrics().horizontalAdvance(text) > width() ? text : QString());
            fit();
            updateGeometry();
            elide();
        }

        QSize sizeHint() const override {
            ensurePolished();
            return {fontMetrics().horizontalAdvance(m_full) + 4, fontMetrics().height() + 2};
        }

        QSize minimumSizeHint() const override {
            ensurePolished();
            // The floor alone, not the text shown: the window's minimum is set once per view,
            // so it must not depend on what the card happens to say.
            const int floor = m_floor.isEmpty() || m_snug ? 0 : fontMetrics().horizontalAdvance(m_floor) + 4;
            return {floor, fontMetrics().height() + 2};
        }

        // Snug: never wider than its text and free to shrink to nothing, for a label that has
        // neighbours on its line (the connected server's name before its latency).
        void setSnug(bool snug) {
            if (snug == m_snug) return;
            m_snug = snug;
            fit();
            updateGeometry();
        }

    protected:
        void resizeEvent(QResizeEvent *event) override {
            QLabel::resizeEvent(event);
            elide();
        }

        void changeEvent(QEvent *event) override {
            QLabel::changeEvent(event);
            if (event->type() == QEvent::FontChange || event->type() == QEvent::StyleChange) {
                fit();
                updateGeometry();
                elide();
            }
        }

    private:
        void elide() {
            const QString shown = fontMetrics().elidedText(m_full, Qt::ElideRight, qMax(0, width()));
            if (shown != text()) QLabel::setText(shown);
            setToolTip(shown != m_full ? m_full : QString());
        }

        void fit() {
            ensurePolished();
            setMaximumWidth(m_snug ? fontMetrics().horizontalAdvance(m_full) + 1 : QWIDGETSIZE_MAX);
        }

        QString m_full;
        QString m_floor;
        bool m_snug = false;
    };

    // The status card's problem line: never cut with «…». A short form fits one line; a longer
    // one wraps to the next. Its tooltip carries the full sentence.
    class WrapLabel final : public QLabel {
    public:
        WrapLabel(QWidget *parent, const char *role) : QLabel(parent) {
            setProperty("slRole", role);
            setTextFormat(Qt::PlainText);
            setWordWrap(true);
            setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Minimum);
        }

        void setFullText(const QString &text, const QString &tip = {}) {
            if (text != this->text()) setText(text);
            if (tip != toolTip()) setToolTip(tip);
        }

        // Any width: the line wraps instead of widening the card or the window.
        QSize minimumSizeHint() const override { return {0, QLabel::minimumSizeHint().height()}; }
    };

    // What the data view shows, in plain words: a busy panel (a test or a download) with its
    // progress, the restart notice, and a note (VPN endpoint, auto selector).
    struct DataPanel {
        bool busy = false;
        QString title;
        QString detail;
        qint64 done = 0;
        qint64 total = 0; // 0: no bar, -1: a bar without an end
        bool restart = false;
        QStringList reasons;
        QString note;
        bool noteProblem = false;
    };

    QString ofText(qint64 done, qint64 total) {
        return translate("%1 of %2").arg(done).arg(total);
    }

    DataViewHtmlGenerator *&generator() {
        static DataViewHtmlGenerator *g = nullptr;
        return g;
    }

} // namespace Shadowlos::ChromeImpl

// The friend DataViewHtmlGenerator names: reads its panels under its own lock.
struct ShadowlosDataViewPeek {
    static Shadowlos::ChromeImpl::DataPanel read(DataViewHtmlGenerator &g) {
        using namespace Shadowlos::ChromeImpl;
        DataPanel p;
        QMutexLocker lock(&g.mu_);
        const qint64 progress = g.testProgress.load();
        if (g.speedtest_.visible) {
            const auto &t = g.speedtest_;
            p.busy = true;
            QStringList parts;
            if (t.totalProfiles > 1) parts << ofText(progress, t.totalProfiles);
            if (t.kind == DataViewHtmlGenerator::SpeedtestPanelState::Kind::Country) {
                p.title = translate("Finding server countries");
            } else {
                p.title = translate("Measuring speed");
                if (!t.profileName.isEmpty()) parts << t.profileName;
                if (!t.dlSpeed.isEmpty()) parts << QStringLiteral("↓ %1  ↑ %2").arg(t.dlSpeed, t.ulSpeed);
            }
            p.detail = parts.join(QStringLiteral(" · "));
            p.done = progress;
            p.total = t.totalProfiles > 1 ? t.totalProfiles : -1;
        } else if (g.latencyTest_.visible) {
            const auto &t = g.latencyTest_;
            p.busy = true;
            p.title = translate("Checking servers");
            const bool url = t.kind == DataViewHtmlGenerator::LatencyTestPanelState::Kind::Url;
            p.detail = t.totalProfiles > 1
                           ? (url ? translate("Measuring latency: %1") : translate("Checking addresses: %1"))
                                 .arg(ofText(progress, t.totalProfiles))
                           : (url ? translate("Measuring latency") : translate("Checking addresses"));
            p.done = progress;
            p.total = t.totalProfiles > 1 ? t.totalProfiles : -1;
        } else if (g.download_.visible) {
            const auto &r = g.download_.report;
            p.busy = true;
            p.title = translate("Downloading");
            p.detail = r.totalSize > 0 ? QStringLiteral("%1 · %2 / %3").arg(r.fileName, ReadableSize(r.downloadedSize), ReadableSize(r.totalSize))
                                       : r.fileName;
            p.done = r.downloadedSize;
            p.total = r.totalSize > 0 ? r.totalSize : -1;
        }
        if (g.pendingRestart_.visible) {
            p.restart = true;
            p.reasons = g.pendingRestart_.reasons;
        }
        if (g.vpnEndpoint_.visible) {
            p.note = g.vpnEndpoint_.summary;
            if (!g.vpnEndpoint_.detail.isEmpty()) p.note += QStringLiteral(" · ") + g.vpnEndpoint_.detail;
            p.noteProblem = g.vpnEndpoint_.problem;
        } else if (g.autoSelector_.visible) {
            p.note = g.autoSelector_.summary;
        }
        return p;
    }
};

namespace Shadowlos::ChromeImpl {

    // ---------------------------------------------------------------- mascot

    // The deer of the Android app (0.69.0, the design library's variant 3) at the status card's
    // right edge. Two strips of frames (res/shadowlos/mascot/webp_to_sheet.py), 12 fps:
    // stand.png: frame 0 is the standing pose, frames 1-3 take it into run frame 0;
    // run.png: the run, 20 frames (two strides).
    //
    // Off: the standing pose, still. Connecting or connected: stand frames 1-3, then the run in a
    // loop. Off again: the stride is never cut: the deer runs on to the next run frame closest
    // to the standing pose (kStops), plays stand frames 3-1 back and rests. A change in the middle
    // of a transition turns it around from the same frame. Error (the last connect failed): the
    // standing pose tinted red, shading kept. A 2px ground line under it fades out at both ends,
    // blue, or red on error.
    //
    // A frame is counted only while the deer moves and the window is on screen; a still deer costs
    // no timer. Frames are scaled once to the area's device pixels.
    class Mascot final : public QWidget {
    public:
        enum class Mood { Idle, Active, Error };

        explicit Mascot(QWidget *parent) : QWidget(parent) {
            setObjectName(QStringLiteral("slMascot"));
            setAttribute(Qt::WA_TransparentForMouseEvents);
            m_stand = split(QStringLiteral(":/shadowlos/mascot/stand.png"));
            m_run = split(QStringLiteral(":/shadowlos/mascot/run.png"));
            if (m_stand.isEmpty() || m_run.isEmpty()) {
                qWarning().noquote() << "[mascot] cannot load the deer; image formats:"
                                     << QImageReader::supportedImageFormats().join(' ');
            }
            m_timer = new QTimer(this);
            m_timer->setTimerType(Qt::PreciseTimer);
            m_timer->setInterval(1000 / kFps);
            QObject::connect(m_timer, &QTimer::timeout, this, [this] {
                step();
                update();
                if (m_phase == Phase::Rest) m_timer->stop();
            });
        }

        // The area is the card's height tall; the deer's frames are 7:5.
        void setSide(int side) {
            const QSize want(side * 7 / 5, side);
            if (size() == want) return;
            setFixedSize(want);
            m_cache.clear();
            update();
        }

        // mood: what the VPN does. shown: the window is on screen.
        void sync(Mood mood, bool shown) {
            if (m_stand.isEmpty() || m_run.isEmpty()) return;
            const bool moodChanged = mood != m_mood;
            m_mood = mood;
            if (wantRun() && m_phase == Phase::Rest) {
                m_phase = Phase::Rising;
                m_index = 0;
            }
            if (m_phase == Phase::Rest || !shown) m_timer->stop();
            else if (!m_timer->isActive()) m_timer->start();
            if (moodChanged) update();
        }

        // The deer is not at rest (rising, running, running on to a stop or settling).
        bool running() const { return m_phase != Phase::Rest; }

    protected:
        void paintEvent(QPaintEvent *) override {
            QPainter p(this);
            p.setRenderHint(QPainter::Antialiasing);
            const bool red = m_mood == Mood::Error && m_phase == Phase::Rest;
            // The ground: 2px, 3px above the bottom, faded to nothing at both ends.
            const QColor ground = red ? QColor(0xEC, 0x3C, 0x45) : QColor(0x33, 0x99, 0xFF);
            QLinearGradient g(0, 0, width(), 0);
            QColor clear = ground;
            clear.setAlpha(0);
            g.setColorAt(0, clear);
            g.setColorAt(0.5, ground);
            g.setColorAt(1, clear);
            const int groundY = height() - 4;
            p.fillRect(QRect(0, groundY, width(), 2), g);

            const QPixmap px = frame(m_phase == Phase::Running, m_index, red);
            if (px.isNull()) return;
            const QSizeF shown = QSizeF(px.size()) / px.devicePixelRatio();
            // Standing on the ground line, centred.
            p.drawPixmap(QPointF((width() - shown.width()) / 2, groundY + 1 - shown.height()), px);
        }

    private:
        enum class Phase { Rest, Rising, Running, Settling };
        static constexpr int kFps = 12;
        static constexpr int kStops[] = {0, 10};

        static QList<QImage> split(const QString &path) {
            QList<QImage> out;
            const QImage strip(path);
            if (strip.isNull()) return out;
            const int w = strip.height() * 7 / 5;
            for (int x = 0; x + w <= strip.width(); x += w) out.append(strip.copy(x, 0, w, strip.height()));
            return out;
        }

        // The red deer: grey by luminance, times Red/500, brightened 1.8x (the Android matrix).
        static QImage tinted(const QImage &src) {
            QImage img = src.convertToFormat(QImage::Format_ARGB32);
            for (int y = 0; y < img.height(); ++y) {
                auto *line = reinterpret_cast<QRgb *>(img.scanLine(y));
                for (int x = 0; x < img.width(); ++x) {
                    const QRgb c = line[x];
                    const double r = qRed(c), gr = qGreen(c), b = qBlue(c);
                    line[x] = qRgba(qMin(255, int(0.3542 * r + 1.1914 * gr + 0.1203 * b)),
                                    qMin(255, int(0.0900 * r + 0.3029 * gr + 0.0306 * b)),
                                    qMin(255, int(0.1035 * r + 0.3483 * gr + 0.0352 * b)), qAlpha(c));
                }
            }
            return img;
        }

        QPixmap frame(bool run, int index, bool red) {
            const QList<QImage> &set = run ? m_run : m_stand;
            if (set.isEmpty()) return {};
            index %= set.size();
            const qreal dpr = devicePixelRatioF();
            const QSize px = (QSizeF(size().width(), size().height() - 3) * dpr).toSize();
            if (m_cacheFor != px) {
                m_cache.clear();
                m_cacheFor = px;
            }
            const int key = (red ? 1000 : 0) + (run ? 100 : 0) + index;
            if (const auto it = m_cache.constFind(key); it != m_cache.cend()) return it.value();
            QImage img = set.at(index).scaled(px, Qt::KeepAspectRatio, Qt::SmoothTransformation);
            if (red) img = tinted(img);
            QPixmap out = QPixmap::fromImage(img);
            out.setDevicePixelRatio(dpr);
            m_cache.insert(key, out);
            return out;
        }

        bool wantRun() const { return m_mood == Mood::Active; }

        // One frame on.
        void step() {
            const int last = int(m_stand.size()) - 1;
            switch (m_phase) {
                case Phase::Rising:
                    if (!wantRun()) {
                        m_phase = Phase::Settling;
                        --m_index;
                    } else if (++m_index > last) {
                        m_phase = Phase::Running;
                        m_index = 0;
                    }
                    break;
                case Phase::Settling:
                    if (wantRun()) {
                        m_phase = Phase::Rising;
                        if (++m_index > last) {
                            m_phase = Phase::Running;
                            m_index = 0;
                        }
                    } else {
                        --m_index;
                    }
                    break;
                case Phase::Running:
                    m_index = (m_index + 1) % int(m_run.size());
                    if (!wantRun() && std::find(std::begin(kStops), std::end(kStops), m_index) != std::end(kStops)) {
                        m_phase = Phase::Settling;
                        m_index = last;
                    }
                    break;
                case Phase::Rest:
                    break;
            }
            if (m_phase == Phase::Settling && m_index <= 0) {
                m_phase = Phase::Rest;
                m_index = 0;
            }
        }

        QList<QImage> m_stand, m_run;
        QTimer *m_timer = nullptr;
        Mood m_mood = Mood::Idle;
        Phase m_phase = Phase::Rest;
        int m_index = 0;
        QHash<int, QPixmap> m_cache;
        QSize m_cacheFor;
    };

    // The status card: the status in big type and one line under it («<server> · <ping> ms»
    // while connected), the restart notice when settings changed, a problem note (VPN endpoint),
    // a thin progress bar while busy, and the running deer at the right edge. Replaces
    // upstream's data view text.
    class StatusCard final : public QFrame {
    public:
        StatusCard(QWidget *parent, Ui::MainWindow *ui) : QFrame(parent), m_ui(ui) {
            setObjectName(QStringLiteral("slStatusPanel"));
            setFrameShape(QFrame::NoFrame);
            auto *row = new QHBoxLayout(this);
            row->setContentsMargins(28, 0, 16, 0);
            row->setSpacing(16);
            m_row = row;

            auto *text = new QVBoxLayout();
            text->setSpacing(4);
            text->addStretch(1);
            auto *titleRow = new QHBoxLayout();
            titleRow->setSpacing(12);
            m_title = new ElideLabel(this, "statusTitle", translate("Checking servers"));
            titleRow->addWidget(m_title, 1);
            m_titleRow = titleRow;
            text->addLayout(titleRow);
            // The line under the title. While connected: the server's flag, its name and its
            // latency.
            // 8 px after the flag and before the latency: 6 px here, 2 px in the flag's box, and
            // about as much around the name's text.
            auto *detailRow = new QHBoxLayout();
            detailRow->setSpacing(6);
            m_flag = new QLabel(this);
            m_flag->setFixedSize(22, 20);
            m_flag->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
            m_flag->hide();
            detailRow->addWidget(m_flag);
            m_detail = new ElideLabel(this, "statusDetail", translate("Add a config or select one server"));
            detailRow->addWidget(m_detail);
            m_ping = new QLabel(this);
            m_ping->setProperty("slRole", "statusDetail");
            m_ping->hide();
            detailRow->addWidget(m_ping);
            detailRow->addStretch(1);
            text->addLayout(detailRow);
            // The problem line: the library's warning sign, then the sentence.
            auto *extraRow = new QHBoxLayout();
            extraRow->setSpacing(6);
            m_warn = new QLabel(this);
            m_warn->setFixedSize(16, 18);
            m_warn->setAlignment(Qt::AlignCenter);
            {
                const qreal ratio = qMax<qreal>(2.0, devicePixelRatioF());
                const int side = qRound(16 * ratio);
                QPixmap sign = QPixmap(QStringLiteral(":/shadowlos/icons/warning@2x.png"))
                                   .scaled(side, side, Qt::KeepAspectRatio, Qt::SmoothTransformation);
                sign.setDevicePixelRatio(ratio);
                m_warn->setPixmap(sign);
            }
            m_warn->hide();
            extraRow->addWidget(m_warn, 0, Qt::AlignTop);
            m_extra = new WrapLabel(this, "statusError");
            m_extra->hide();
            extraRow->addWidget(m_extra, 1);
            text->addLayout(extraRow);
            m_action = new QLabel(this);
            m_action->setProperty("slRole", "statusAction");
            m_action->setTextFormat(Qt::RichText);
            m_action->setTextInteractionFlags(Qt::LinksAccessibleByMouse | Qt::LinksAccessibleByKeyboard);
            m_action->hide();
            // The restart notice's links go where upstream's data view sent them.
            QObject::connect(m_action, &QLabel::linkActivated, this, [ui](const QString &link) {
                emit ui->data_view->anchorClicked(QUrl(link));
            });
            text->addWidget(m_action);
            m_progress = new QProgressBar(this);
            m_progress->setObjectName(QStringLiteral("slStatusProgress"));
            m_progress->setTextVisible(false);
            m_progress->setRange(0, 1000);
            m_progress->setFixedHeight(10);
            m_progress->setMaximumWidth(360);
            m_progress->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
            m_progress->hide();
            // As wide as the text column, but never past 360 px; the rest stays empty.
            auto *progressRow = new QHBoxLayout();
            progressRow->setSpacing(0);
            progressRow->addWidget(m_progress, 100);
            progressRow->addStretch(1);
            m_progressGap = new QSpacerItem(0, 0, QSizePolicy::Minimum, QSizePolicy::Fixed);
            text->addItem(m_progressGap);
            text->addLayout(progressRow);
            text->addStretch(1);
            row->addLayout(text, 1);

            m_mascot = new Mascot(this);
            row->addWidget(m_mascot, 0, Qt::AlignVCenter | Qt::AlignRight);
            setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
            applySizes();

            m_timer = new QTimer(this);
            m_timer->setInterval(500);
            QObject::connect(m_timer, &QTimer::timeout, this, [this] {
                syncMascot();
                if (!hiddenNow()) refresh();
            });
            m_timer->start();

            // A click on the status or its detail tests the running server, as upstream's
            // status label did (MainWindow's event filter on label_running, url_test_current).
            m_title->installEventFilter(this);
            m_detail->installEventFilter(this);
            // The deer pauses at once when the window is minimized or hidden, and runs on when
            // it comes back.
            if (QWidget *top = parent->window()) top->installEventFilter(this);
        }

        // The connect stopwatch (the corner label) at the title row's right end, on the title's
        // baseline.
        void setStopwatch(QLabel *stopwatch) {
            m_stopwatch = stopwatch;
            m_titleRow->addWidget(stopwatch, 0, Qt::AlignBottom);
            alignStopwatch();
        }

        bool wide() const { return m_wide; }

        // While wide (bigger text), the card's minimum stays the narrow one: the bigger fonts
        // must never set the window's minimum width.
        QSize minimumSizeHint() const override {
            const QSize hint = QFrame::minimumSizeHint();
            if (!m_wide) {
                m_narrowMinWidth = hint.width();
                return hint;
            }
            return {m_narrowMinWidth > 0 ? std::min(m_narrowMinWidth, hint.width()) : hint.width(), hint.height()};
        }

        void setWide(bool wide) {
            if (wide == m_wide) return;
            if (wide) m_narrowMinWidth = QFrame::minimumSizeHint().width();
            m_wide = wide;
            setProperty("slWide", wide);
            for (QWidget *w : {static_cast<QWidget *>(this), static_cast<QWidget *>(m_title), static_cast<QWidget *>(m_detail),
                               static_cast<QWidget *>(m_extra)}) {
                repolish(w);
            }
            applySizes();
            refresh();
        }

        void setMinimal(bool minimal) {
            m_minimal = minimal;
            setProperty("slMini", minimal);
            m_row->setContentsMargins(minimal ? 24 : 28, 0, 16, 0);
            for (QWidget *w : {static_cast<QWidget *>(this), static_cast<QWidget *>(m_title), static_cast<QWidget *>(m_detail),
                               static_cast<QWidget *>(m_extra)}) {
                repolish(w);
            }
            applySizes();
            refresh();
        }

        // Продвинутый: its toggles card is taller (three two-line rows), so is the deer.
        void setTall(bool tall) {
            m_tall = tall;
            applySizes();
        }

        void refresh() {
            const DataPanel p = generator() != nullptr ? ShadowlosDataViewPeek::read(*generator()) : DataPanel{};
            auto *power = static_cast<StartStopButton *>(m_ui->toolButton_startstop);
            const auto st = power->state();
            const auto *settings = Configs::dataManager->settingsRepo.get();
            QString title, detail, extra, extraTip;
            bool problem = false;
            qint64 done = 0, total = 0;

            // While connected: the server's country and its latency, shown beside the name.
            QString flagIso, ping;
            bool connected = false;

            std::shared_ptr<Configs::Profile> profile;
            if (st == StartStopButton::State::Running && settings->started_id >= 0)
                profile = Configs::dataManager->profilesRepo->GetProfile(settings->started_id);

            switch (st) {
                case StartStopButton::State::Disabled:
                    // Nothing to start: an empty group, a fresh install, or several rows selected.
                    title = translate("No server");
                    detail = translate("Add a config or select one server");
                    break;
                case StartStopButton::State::Connecting:
                    title = translate("Connecting");
                    detail = translate("Connecting to the server");
                    total = -1;
                    break;
                case StartStopButton::State::Disconnecting:
                    title = translate("Disconnecting");
                    detail.clear();
                    total = -1;
                    break;
                case StartStopButton::State::Running: {
                    title = translate("Connected");
                    connected = true;
                    if (profile && profile->outbound) {
                        detail = profile->outbound->DisplayName();
                        flagIso = Shadowlos::Look::takeFlag(&detail);
                        if (flagIso.isEmpty()) flagIso = profile->test_country;
                    }
                    if (profile && profile->latency > 0) ping = translate("%1 ms").arg(profile->latency);
                    break;
                }
                default:
                    title = translate("Disconnected");
                    detail = translate("Press the button to connect");
                    // The last connect failed: its sentence on the problem line until the next try.
                    extra = Shadowlos::ErrorText::ConnectErrorLine();
                    extraTip = Shadowlos::ErrorText::ConnectErrorTooltip();
                    problem = !extra.isEmpty();
                    break;
            }
            if (p.busy) {
                // Connecting and connected keep their title; the test is the detail.
                if (st != StartStopButton::State::Connecting && st != StartStopButton::State::Running) title = p.title;
                detail = p.detail;
                flagIso.clear();
                ping.clear();
                done = p.done;
                total = p.total;
                // A test or a subscription update: the card shows only that, not the last failure.
                extra.clear();
                extraTip.clear();
                problem = false;
            }
            // Only a problem gets a line of its own (the VPN endpoint cannot be reached).
            if (!p.note.isEmpty() && p.noteProblem) {
                extra = p.note;
                problem = true;
            }
            // «Не пускать без VPN»: say why there is no internet, or that the protection is not on.
            if (KillSwitch::Enabled() && !p.busy) {
                const auto ks = KillSwitch::Current();
                if (ks == KillSwitch::State::Armed && st != StartStopButton::State::Running) {
                    extra = QStringLiteral("Интернет заблокирован, чтобы не раскрыть ваш адрес. Включите VPN или выключите «Не пускать без VPN»");
                    problem = true;
                } else if (ks == KillSwitch::State::Failed) {
                    extra = QStringLiteral("«Не пускать без VPN» не включился, пробуем ещё раз");
                    problem = true;
                } else if (ks == KillSwitch::State::NoAdmin) {
                    extra = QStringLiteral("«Не пускать без VPN» работает только при запуске от имени администратора");
                    problem = true;
                }
            }
            // A click-to-test of the running server: upstream writes «Проверка» and then «Результат
            // теста: N ms» on label_running for a few seconds; the detail line shows it.
            const QString running = m_ui->label_running->text();
            if (st == StartStopButton::State::Running && isCurrentTest(running)) {
                static const QRegularExpression ms(QStringLiteral("(\\d+) ms$"));
                detail = QString(running).replace(ms, translate("%1 ms").arg(QStringLiteral("\\1")));
                flagIso.clear();
                ping.clear();
            }
            // Select mode (pick a profile for a chain): upstream's prompt, as it was.
            if (running.endsWith(QStringLiteral(" *"))) {
                title = running;
                detail = m_ui->label_running->toolTip();
                flagIso.clear();
                ping.clear();
                connected = false;
            }
            const auto cursor = st == StartStopButton::State::Running ? Qt::PointingHandCursor : Qt::ArrowCursor;
            if (m_title->cursor().shape() != cursor) {
                m_title->setCursor(cursor);
                m_detail->setCursor(cursor);
            }

            bool restart = p.restart;
            if (demoHas("on")) {
                title = translate("Connected");
                connected = true;
                detail = QStringLiteral("Нидерланды 1.1");
                flagIso = QStringLiteral("nl");
                ping = translate("%1 ms").arg(84);
                extra.clear();
                total = 0;
                restart = false;
                problem = false;
                const Corner &c = corner();
                if (c.stopwatch) {
                    c.stopwatch->setText(Shadowlos::Chrome::StopwatchText(6));
                    c.stopwatch->setVisible(true);
                }
            } else if (demoHas("busy")) {
                title = translate("Connecting");
                connected = false;
                detail = translate("Checking servers: %1").arg(ofText(19, 22));
                flagIso.clear();
                ping.clear();
                extra.clear();
                done = 19;
                total = 22;
                restart = false;
                problem = false;
            } else if (demoHas("off")) {
                title = translate("Disconnected");
                connected = false;
                detail = translate("Press the button to connect");
                flagIso.clear();
                ping.clear();
                extra.clear();
                total = 0;
                restart = false;
                problem = false;
            }

            m_title->setFullText(title);
            alignStopwatch();
            if (m_title->property("slOn").toBool() != connected) {
                m_title->setProperty("slOn", connected);
                repolish(m_title);
            }
            // The server's name is the line's main word: lighter than the other details.
            const bool named = connected && !detail.isEmpty();
            if (m_detail->property("slName").toBool() != named) {
                m_detail->setProperty("slName", named);
                repolish(m_detail);
            }
            m_detail->setSnug(named);
            m_detail->setFullText(detail);
            m_detail->setVisible(!detail.isEmpty());
            if (flagIso != m_flagIso) {
                m_flagIso = flagIso;
                m_flag->setPixmap(Shadowlos::Look::flag(flagIso, 20, qMax<qreal>(2.0, devicePixelRatioF())));
            }
            m_flag->setVisible(named && !m_flag->pixmap().isNull());
            const QString pingText = ping.isEmpty() ? QString() : QStringLiteral("· ") + ping;
            if (m_ping->text() != pingText) m_ping->setText(pingText);
            m_ping->setVisible(named && !pingText.isEmpty());
            m_extra->setFullText(extra, extraTip);
            const bool extraShown = !extra.isEmpty() && !m_minimal;
            m_extra->setVisible(extraShown);
            m_warn->setVisible(extraShown);
            m_problem = problem;
            // The power button wears the error ring while the last connect's failure is shown.
            const bool failed = problem && st == StartStopButton::State::Idle;
            if (connectProblem() != failed) {
                connectProblem() = failed;
                power->update();
            }

            if (restart) {
                const QString text = QStringLiteral("%1. <a href=\"%2\">%3</a> &nbsp;·&nbsp; <a href=\"%4\">%5</a>")
                                         .arg(translate("Settings changed").toHtmlEscaped(),
                                              QLatin1String(DataViewHtmlGenerator::RestartActionUrl),
                                              translate("Restart").toHtmlEscaped(),
                                              QLatin1String(DataViewHtmlGenerator::DismissRestartActionUrl),
                                              translate("Not now").toHtmlEscaped());
                if (m_action->text() != text) m_action->setText(text);
                m_action->setToolTip(p.reasons.join(QStringLiteral(", ")));
            }
            m_action->setVisible(restart);

            // 6 px between the text and the bar (the column's own gap is 4).
            const int gap = total == 0 ? 0 : 2;
            if (m_progressGap->sizeHint().height() != gap) {
                m_progressGap->changeSize(0, gap, QSizePolicy::Minimum, QSizePolicy::Fixed);
                m_progressGap->invalidate();
            }
            if (total == 0) {
                m_progress->hide();
            } else {
                if (total < 0) {
                    if (m_progress->maximum() != 0) m_progress->setRange(0, 0);
                } else {
                    if (m_progress->maximum() != 1000) m_progress->setRange(0, 1000);
                    m_progress->setValue(static_cast<int>(std::clamp<qint64>(done * 1000 / total, 0, 1000)));
                }
                m_progress->show();
            }
            syncMascot();
        }

    protected:
        bool eventFilter(QObject *watched, QEvent *event) override {
            if (watched == window() && watched != this) {
                switch (event->type()) {
                    case QEvent::WindowStateChange:
                    case QEvent::Show:
                    case QEvent::Hide:
                        QTimer::singleShot(0, this, [this] { syncMascot(); });
                        break;
                    default:
                        break;
                }
                return false;
            }
            if ((watched == m_title || watched == m_detail) && event->type() == QEvent::MouseButtonPress) {
                // Upstream's filter tests only on a left press while a profile runs.
                if (QWidget *window = m_ui->label_running->window())
                    return static_cast<QObject *>(window)->eventFilter(m_ui->label_running, event);
            }
            return QFrame::eventFilter(watched, event);
        }

    private:
        static bool isCurrentTest(const QString &text) {
            const QString testing = QCoreApplication::translate("MainWindow", "Testing");
            const QString result = QCoreApplication::translate("MainWindow", "Test Result");
            return text == testing || text.startsWith(result + QStringLiteral(": "));
        }

        // The deer runs while the VPN is connecting or connected and the window is on screen.
        void syncMascot() {
            auto *power = static_cast<StartStopButton *>(m_ui->toolButton_startstop);
            if (power == nullptr) return;
            const auto st = power->state();
            bool running = st == StartStopButton::State::Connecting || st == StartStopButton::State::Running;
            if (demoHas("on") || demoHas("busy")) running = true;
            else if (demoHas("off")) running = false;
            const auto mood = running ? Mascot::Mood::Active : m_problem ? Mascot::Mood::Error : Mascot::Mood::Idle;
            const bool wasRunning = m_mascot->running();
            m_mascot->sync(mood, !hiddenNow());
            if (wasRunning != m_mascot->running())
                qDebug().noquote() << "[mascot]" << (m_mascot->running() ? "running" : "still");
        }

        void applySizes() {
            // The deer stands 16 px inside the card: 104 px in the 136 px row, 112 px in
            // Продвинутый's taller one (three two-line toggles).
            m_mascot->setSide(m_tall ? 112 : 104);
            m_title->setMinimumWidth(0);
            alignStopwatch();
        }

        // The stopwatch's smaller text on the baseline of the title's: both stand on the row's
        // bottom, the stopwatch lifted by the difference of the two descents (the title's label
        // is 2 px taller than its font, the text in its middle).
        void alignStopwatch() {
            if (m_stopwatch.isNull()) return;
            m_title->ensurePolished();
            m_stopwatch->ensurePolished();
            const int lift = m_title->fontMetrics().descent() + 1 - m_stopwatch->fontMetrics().descent();
            const QMargins margins(0, 0, 0, qMax(0, lift));
            if (m_stopwatch->contentsMargins() != margins) m_stopwatch->setContentsMargins(margins);
        }

        Ui::MainWindow *m_ui;
        QHBoxLayout *m_row = nullptr;
        QHBoxLayout *m_titleRow = nullptr;
        ElideLabel *m_title = nullptr;
        QLabel *m_flag = nullptr;
        QString m_flagIso;
        ElideLabel *m_detail = nullptr;
        QLabel *m_ping = nullptr;
        QPointer<QLabel> m_stopwatch;
        QLabel *m_warn = nullptr;
        WrapLabel *m_extra = nullptr;
        QSpacerItem *m_progressGap = nullptr;
        QLabel *m_action = nullptr;
        QProgressBar *m_progress = nullptr;
        Mascot *m_mascot = nullptr;
        bool m_problem = false;
        QTimer *m_timer = nullptr;
        mutable int m_narrowMinWidth = 0;
        bool m_wide = false;
        bool m_minimal = false;
        bool m_tall = false;
    };

    // ---------------------------------------------------------------- views

    enum class View { Minimal = 0, Normal = 1, Advanced = 2 };

    QString viewName(View v) {
        switch (v) {
            case View::Minimal: return translate("Minimal");
            case View::Advanced: return translate("Advanced");
            default: return translate("Normal");
        }
    }

    QString viewLine(View v) {
        switch (v) {
            case View::Minimal: return translate("button and status only");
            case View::Advanced: return translate("all Throne settings");
            default: return translate("servers and the main settings");
        }
    }

    // The saved view; before 1.0.13 only shadowlos_simple_view existed (on = Обычный).
    View savedView() {
        const auto *settings = Configs::dataManager->settingsRepo.get();
        if (settings->shadowlos_view >= 0 && settings->shadowlos_view <= 2) return static_cast<View>(settings->shadowlos_view);
        return settings->shadowlos_simple_view != 0 ? View::Normal : View::Advanced;
    }

    // One entry of the «Вид» list: the name over a short line. A click picks it.
    class ViewItem final : public QFrame {
    public:
        ViewItem(QWidget *parent, View view, std::function<void(View)> pick)
            : QFrame(parent), m_view(view), m_pick(std::move(pick)) {
            setObjectName(QStringLiteral("slViewItem"));
            setAttribute(Qt::WA_Hover, true);
            setCursor(Qt::PointingHandCursor);
            // The list is 248 px wide: 1 px of border, 5 of padding and 1 of margin on each side.
            setMinimumWidth(248 - 2 * 7);
            auto *layout = new QVBoxLayout(this);
            // 16 px check at the right of the current one, 12 px from the edge and the text.
            layout->setContentsMargins(13, 9, 41, 9);
            layout->setSpacing(0);
            auto *name = new QLabel(viewName(view), this);
            name->setProperty("slRole", "viewItemName");
            auto *line = new QLabel(viewLine(view), this);
            line->setProperty("slRole", "viewItemLine");
            layout->addWidget(name);
            layout->addWidget(line);
            setAccessibleName(viewName(view));
            // The menu moves focus to the item under its arrow keys; Enter or Space picks it.
            setFocusPolicy(Qt::StrongFocus);
        }

        View view() const { return m_view; }

        // The menu closes first: picking Минимальный resizes the window under it.
        void choose() {
            if (auto *menu = qobject_cast<QMenu *>(parentWidget())) menu->close();
            const auto pick = m_pick;
            const View v = m_view;
            QTimer::singleShot(0, qApp, [pick, v] { pick(v); });
        }

    protected:
        void paintEvent(QPaintEvent *event) override {
            QFrame::paintEvent(event);
            if (!property("slCurrent").toBool()) return;
            QPainter p(this);
            Shadowlos::Look::drawCheck(&p, QRectF(width() - 12 - 16, (height() - 16) / 2.0, 16, 16), 16,
                                       Shadowlos::Look::color(Shadowlos::Look::Accent));
        }

        void mouseReleaseEvent(QMouseEvent *event) override {
            if (event->button() == Qt::LeftButton && rect().contains(event->position().toPoint())) choose();
            QFrame::mouseReleaseEvent(event);
        }

        void keyPressEvent(QKeyEvent *event) override {
            switch (event->key()) {
                case Qt::Key_Return:
                case Qt::Key_Enter:
                case Qt::Key_Space:
                    choose();
                    event->accept();
                    return;
                default:
                    QFrame::keyPressEvent(event);
            }
        }

    private:
        View m_view;
        std::function<void(View)> m_pick;
    };

    // The main window's parts that the views show and hide.
    struct Shell {
        QPointer<QMainWindow> window;
        Ui::MainWindow *ui = nullptr;
        QPointer<QWidget> central, menuCard, actionsCard, modesCard, powerCard, bottomBar, filler, speedSep;
        // Минимальный: «Вид: Минимальный · Обычный · Продвинутый» under the cards.
        QPointer<QWidget> viewLine;
        QList<QPointer<QToolButton>> viewWords;
        // Dev builds: «Улучшение обхода [switch]» in the bottom bar and what follows it
        // (Обычный), the toggle row in the toggles card (Продвинутый).
        QPointer<QWidget> improveSep, improveLabel, improveSwitch, improveHint, badgeSep, badge, improveRow, killRow;
        QPointer<QToolButton> viewButton;
        QPointer<StatusCard> status;
        QList<QPointer<ViewItem>> items;
        QList<QPointer<QToolButton>> pills;
        QList<QPointer<QLabel>> toggleLabels;
        QList<QPointer<QWidget>> toggleRows;
        QPointer<QVBoxLayout> togglesLayout;
        QSize designMin;
        bool applied = false;
        View view = View::Normal;
    };

    Shell &shell() {
        static Shell s;
        return s;
    }

    // A view's name in Минимальный's line, the library's small text tab: grey, the current one
    // light over a 2 px accent line as wide as the word. Painted here while the theme is on (a
    // tool button's own width is wider than its text); another theme gets the stock button.
    class ViewWord final : public QToolButton {
    public:
        explicit ViewWord(QWidget *parent) : QToolButton(parent) {
            setAttribute(Qt::WA_Hover, true);
            setAutoRaise(true);
            setCursor(Qt::PointingHandCursor);
            setToolButtonStyle(Qt::ToolButtonTextOnly);
            setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
        }

        QSize sizeHint() const override {
            if (!Shadowlos::Chrome::ThemeActive()) return QToolButton::sizeHint();
            const QFontMetrics fm(Shadowlos::Look::font(13, 500));
            return {fm.horizontalAdvance(text()), kTop + kLine + kGap + kMark + kBottom};
        }

        QSize minimumSizeHint() const override { return sizeHint(); }

    protected:
        void paintEvent(QPaintEvent *event) override {
            if (!Shadowlos::Chrome::ThemeActive()) {
                QToolButton::paintEvent(event);
                return;
            }
            namespace L = Shadowlos::Look;
            const bool current = property("slCurrent").toBool();
            QPainter p(this);
            p.setFont(L::font(13, 500));
            p.setPen(L::color(current || underMouse() ? L::T1 : L::T2));
            p.drawText(QRect(0, kTop, width(), kLine), Qt::AlignLeft | Qt::AlignVCenter | Qt::TextSingleLine, text());
            if (current) {
                p.setRenderHint(QPainter::Antialiasing, true);
                p.setPen(Qt::NoPen);
                p.setBrush(L::color(L::Accent));
                p.drawRoundedRect(QRectF(0, kTop + kLine + kGap, width(), kMark), 1, 1);
            }
        }

    private:
        // 4 px, the 18 px line, 4 px, the 2 px mark, 3 px.
        static constexpr int kTop = 4, kLine = 18, kGap = 4, kMark = 2, kBottom = 3;
    };

    // Минимальный's view line: the three names, the current one marked; a click on a name
    // switches at once (no list).
    QWidget *makeViewLine(QWidget *parent, std::function<void(View)> pick) {
        Shell &s = shell();
        auto *line = new QWidget(parent);
        line->setObjectName(QStringLiteral("slViewLine"));
        line->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
        auto *layout = new QHBoxLayout(line);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(16);
        layout->addStretch(1);
        auto *title = new QLabel(translate("View: %1").arg(QString()).trimmed(), line);
        title->setProperty("slRole", "viewLineText");
        layout->addWidget(title);
        for (View v : {View::Minimal, View::Normal, View::Advanced}) {
            auto *word = new ViewWord(line);
            word->setObjectName(QStringLiteral("slViewWord%1").arg(static_cast<int>(v)));
            word->setProperty("slRole", "viewWord");
            word->setText(viewName(v));
            word->setToolTip(viewLine(v));
            word->setAccessibleName(viewName(v));
            // Later: the window resizes under the word that was pressed.
            QObject::connect(word, &QToolButton::clicked, line, [pick, v] {
                QTimer::singleShot(0, qApp, [pick, v] { pick(v); });
            });
            repolish(word);
            layout->addWidget(word);
            s.viewWords << word;
        }
        layout->addStretch(1);
        return line;
    }

    // The bottom bar's «Улучшение обхода» switch: small, a muted blue when on. A plain button
    // (not checkable) whose click flips the setting, so UI Automation can invoke it; it paints
    // the setting's state.
    class QuietSwitch final : public QAbstractButton {
    public:
        explicit QuietSwitch(QWidget *parent) : QAbstractButton(parent) {
            setCursor(Qt::PointingHandCursor);
            setFixedSize(36, 20);
            setFocusPolicy(Qt::TabFocus);
        }

        void setOn(bool on) {
            if (on == m_on) return;
            m_on = on;
            setAccessibleDescription(on ? QStringLiteral("включено") : QStringLiteral("выключено"));
            update();
        }

        QSize sizeHint() const override { return {36, 20}; }

    protected:
        // The library's small Switch: 36x20, a 16 px white knob, blue when on.
        void paintEvent(QPaintEvent *) override {
            namespace L = Shadowlos::Look;
            QPainter p(this);
            p.setRenderHint(QPainter::Antialiasing, true);
            const QRectF track(rect());
            QColor fill = L::color(m_on ? L::Fill : L::T3);
            if (underMouse()) fill = fill.lighter(112);
            p.setPen(Qt::NoPen);
            p.setBrush(fill);
            p.drawRoundedRect(track, track.height() / 2, track.height() / 2);
            const qreal d = track.height() - 4;
            const qreal x = m_on ? track.right() - 2 - d : track.left() + 2;
            p.setBrush(QColor(Qt::white));
            p.drawEllipse(QRectF(x, track.top() + 2, d, d));
        }

        void enterEvent(QEnterEvent *event) override {
            QAbstractButton::enterEvent(event);
            update();
        }

        void leaveEvent(QEvent *event) override {
            QAbstractButton::leaveEvent(event);
            update();
        }

    private:
        bool m_on = false;
    };

    // The bottom bar's left part for the view and the improve setting. Обычный:
    // «Улучшение обхода [switch]», then the blocking badge and region when it is on, or a grey
    // hint when it is off. Продвинутый: the same. The same in prod and dev builds.
    void syncImprove() {
        Shell &s = shell();
        bool on = false;
        if (QAction *consent = Shadowlos::Journal::ConsentAction()) on = consent->isChecked();
        if (auto *sw = dynamic_cast<QuietSwitch *>(s.improveSwitch.data())) sw->setOn(on);
        const bool normal = s.view == View::Normal;
        const bool advanced = s.view == View::Advanced;
        const auto show = [](QWidget *w, bool visible) {
            if (w != nullptr && w->isVisibleTo(w->parentWidget()) != visible) w->setVisible(visible);
        };
        // Ivan 2026-11-13: Продвинутый has the switch in the bottom bar too, as Обычный.
        const bool bar = normal || advanced;
        const bool hasSwitch = s.improveSwitch != nullptr;
        show(s.improveSep, hasSwitch && bar);
        show(s.improveLabel, hasSwitch && bar);
        show(s.improveSwitch, hasSwitch && bar);
        show(s.improveHint, hasSwitch && bar && !on);
        show(s.badgeSep, hasSwitch && bar && on);
        show(s.badge, s.badge != nullptr && on && bar);
        show(s.improveRow, false);
        // «Не пускать без VPN» only in Продвинутый (Ivan 2026-12-21); the protection itself keeps
        // working in every view once it is on.
        show(s.killRow, advanced);
    }


    // «Вид: Обычный» in the menu bar, a pill: the word «Вид:» grey, the view's name light, the
    // library's chevron after it. Painted here (two colours in one button) while the theme is
    // on; another theme gets the stock button.
    class ViewPill final : public QToolButton {
    public:
        explicit ViewPill(QWidget *parent) : QToolButton(parent) {
            setAttribute(Qt::WA_Hover, true);
            setToolButtonStyle(Qt::ToolButtonTextOnly);
            setCursor(Qt::PointingHandCursor);
            setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
            QObject::connect(this, &QToolButton::clicked, this, [this] { openList(); });
        }

        // The list is opened here, not by the tool button (setMenu): its right edge on the
        // pill's, 6 px under it, as designed; the stock popup hangs from the left edge.
        void setList(QMenu *list) {
            m_list = list;
            QObject::connect(list, &QMenu::aboutToShow, this, [this] { update(); });
            QObject::connect(list, &QMenu::aboutToHide, this, [this] {
                m_closed.start();
                update();
            });
        }

        QMenu *list() const { return m_list; }

        QPoint listPlace() const {
            return mapToGlobal(QPoint(width() - (m_list.isNull() ? 0 : m_list->sizeHint().width()), height() + 6));
        }

        void openList() {
            if (m_list.isNull() || m_list->isVisible()) return;
            // The press that closed the open list reaches the pill too: it must not reopen it.
            if (m_closed.isValid() && m_closed.elapsed() < 250) return;
            m_list->popup(listPlace());
        }

        void setView(const QString &name) {
            m_label = translate("View: %1").arg(QString()).trimmed();
            m_name = name;
            setText(translate("View: %1").arg(name));
            updateGeometry();
            update();
        }

        QSize sizeHint() const override {
            if (!Shadowlos::Chrome::ThemeActive()) return QToolButton::sizeHint();
            const QFontMetrics fm(Shadowlos::Look::font(13, 500));
            return {kLeft + fm.horizontalAdvance(m_label) + kGap + fm.horizontalAdvance(m_name) + kGap + kChevron + kRight, 32};
        }

        QSize minimumSizeHint() const override { return sizeHint(); }

    protected:
        void paintEvent(QPaintEvent *event) override {
            if (!Shadowlos::Chrome::ThemeActive()) {
                QToolButton::paintEvent(event);
                return;
            }
            namespace L = Shadowlos::Look;
            QPainter p(this);
            p.setRenderHint(QPainter::Antialiasing, true);
            const bool open = isDown() || (!m_list.isNull() && m_list->isVisible());
            p.setPen(Qt::NoPen);
            p.setBrush(L::color(open || underMouse() ? L::S3 : L::S2));
            p.drawRoundedRect(QRectF(rect()), height() / 2.0, height() / 2.0);

            const QFont font = L::font(13, 500);
            const QFontMetrics fm(font);
            p.setFont(font);
            int x = kLeft;
            const QRect line(0, 0, width(), height());
            p.setPen(L::color(L::T2));
            p.drawText(line.adjusted(x, 0, 0, 0), Qt::AlignLeft | Qt::AlignVCenter | Qt::TextSingleLine, m_label);
            x += fm.horizontalAdvance(m_label) + kGap;
            p.setPen(L::color(L::T1));
            p.drawText(line.adjusted(x, 0, 0, 0), Qt::AlignLeft | Qt::AlignVCenter | Qt::TextSingleLine, m_name);
            x += fm.horizontalAdvance(m_name) + kGap;
            ChromeImpl::icon("chevron-down").paint(&p, QRect(x, (height() - kChevron) / 2, kChevron, kChevron));
        }

    private:
        static constexpr int kLeft = 14, kRight = 10, kGap = 6, kChevron = 14;
        QString m_label, m_name;
        QPointer<QMenu> m_list;
        QElapsedTimer m_closed;
    };

    QToolButton *makeViewButton(QWidget *parent, const char *name, QMenu *menu) {
        auto *button = new ViewPill(parent);
        button->setObjectName(QLatin1String(name));
        button->setProperty("slRole", "viewPill");
        button->setList(menu);
        repolish(button);
        return button;
    }

    // ------------------------------------------------------------ wide window

    // The quick actions are icons only (the name and what they do stay in the tooltip) unless
    // the window is really wide (from about 1500 logical px and only when the labelled row fits);
    // then they get their labels. Going back waits 16 px below where it switched (no flapping
    // at the edge).
    //
    // Labels and wide fonts never set the window's minimum width: the minimum is measured only
    // in the narrow layout and kept while wide, so a wide window still shrinks back to the same
    // minimum as 1.0.12-dev.
    class WideWatch final : public QObject {
    public:
        explicit WideWatch(QWidget *central) : QObject(central), m_central(central) {
            central->installEventFilter(this);
            // MainWindow::applyTopBarMetrics sets its own minimum on a font or style change
            // (the content's, which is the labelled row while wide); ours is set again after it.
            if (QWidget *window = central->window(); window != central) window->installEventFilter(this);
        }

        bool isWide() const { return !m_central.isNull() && m_central->property("slWide").toBool(); }

        void relayout() {
            Shell &s = shell();
            if (m_central.isNull() || s.status.isNull()) return;
            if (s.view == View::Minimal) {
                setWide(false);
                return;
            }
            const bool was = isWide();
            if (!was) {
                // Measured while narrow: what the labelled row would need with the wide fonts.
                int labelled = 0;
                for (const auto &pill : s.pills) {
                    if (!pill.isNull()) labelled = std::max(labelled, wideLabelledWidth(pill.data()));
                }
                int needed = kRowGaps + kActionsFrame + 2 * labelled + std::max(kStatusWideMin, s.status->minimumSizeHint().width());
                for (QWidget *card : {s.powerCard.data(), s.modesCard.data()}) {
                    // The power card's width is fixed, wider than its button's hint.
                    if (card != nullptr && !card->isHidden())
                        needed += card->sizeHint().expandedTo(card->minimumSize()).boundedTo(card->maximumSize()).width();
                }
                m_needed = std::max(needed, kReallyWide);
            } else {
                // While wide, what the wide cards really ask for; kept until the view changes.
                int needed = kRowGaps + std::max(kStatusWideMin, s.status->minimumSizeHint().width());
                for (QWidget *card : {s.powerCard.data(), s.actionsCard.data(), s.modesCard.data()}) {
                    if (card != nullptr && !card->isHidden())
                        needed += card->sizeHint().expandedTo(card->minimumSize()).boundedTo(card->maximumSize()).width();
                }
                m_neededWide = std::max(m_neededWide, needed);
            }
            const int need = std::max(m_needed, m_neededWide);
            const int width = m_central->width();
            setWide(was ? width >= need : width >= need + kHysteresis);
        }

        // Back to the narrow layout and a fresh measure (a view switch).
        void reset() {
            m_neededWide = 0;
            setWide(false);
        }

        // The window's minimum follows what the shown parts need (a view switch, a font change),
        // never below the .ui's floor outside the minimal view; while wide, the narrow layout's.
        void updateMinimum() {
            Shell &s = shell();
            if (s.window.isNull()) return;
            QSize hint = s.window->minimumSizeHint();
            if (!isWide()) m_narrowMinWidth = hint.width();
            else if (m_narrowMinWidth > 0) hint.setWidth(m_narrowMinWidth);
            const QSize floor = s.view == View::Minimal ? QSize(0, 0) : s.designMin.expandedTo(QSize(kMinClientWidth, 0));
            const QSize min(qMax(floor.width(), hint.width()), qMax(floor.height(), hint.height()));
            if (s.window->minimumSize() != min) {
                qDebug().noquote() << "[layout] minimum" << min << "content" << hint
                                   << "frame +" << (s.window->frameGeometry().width() - s.window->width());
                s.window->setMinimumSize(min);
                if (s.window->width() < min.width() || s.window->height() < min.height())
                    s.window->resize(s.window->size().expandedTo(min));
            }
        }

    protected:
        bool eventFilter(QObject *watched, QEvent *event) override {
            if (m_central.isNull()) return false;
            if (watched == m_central->window() && watched != m_central.data()) {
                if (event->type() == QEvent::FontChange || event->type() == QEvent::StyleChange) scheduleMinimum();
                return false;
            }
            if (watched != m_central.data()) return false;
            if (event->type() == QEvent::Resize) relayout();
            if (event->type() == QEvent::LayoutRequest) scheduleMinimum();
            return false;
        }

        void scheduleMinimum() {
            if (!m_minPending) {
                m_minPending = true;
                QTimer::singleShot(0, this, [this] {
                    m_minPending = false;
                    updateMinimum();
                });
            }
        }

    private:
        void setWide(bool wide) {
            Shell &s = shell();
            if (isWide() != wide) {
                // The top row's text grows with the window (shadowlos.qss, [slWide="true"]).
                m_central->setProperty("slWide", wide);
                for (const auto &pill : s.pills) {
                    if (!pill.isNull()) repolish(pill);
                }
                qDebug().noquote() << "[layout]" << (wide ? "wide: quick actions with labels" : "narrow: quick actions as icons")
                                   << "at" << m_central->width();
            }
            const auto style = wide ? Qt::ToolButtonTextBesideIcon : Qt::ToolButtonIconOnly;
            for (const auto &pill : s.pills) {
                if (!pill.isNull() && pill->toolButtonStyle() != style) pill->setToolButtonStyle(style);
            }
            // With labels the two columns are equally wide, as wide as the longest label.
            if (auto *grid = s.actionsCard.isNull() ? nullptr : qobject_cast<QGridLayout *>(s.actionsCard->layout())) {
                int column = 0;
                if (wide) {
                    for (const auto &pill : s.pills) {
                        if (!pill.isNull()) column = std::max(column, pill->sizeHint().width());
                    }
                }
                grid->setColumnMinimumWidth(0, column);
                grid->setColumnMinimumWidth(1, column);
            }
            if (s.status) s.status->setWide(wide);
        }

        // The narrowest window outside Минимальный, as 1.0.12-dev: its content was this wide
        // (outer 1884 px at 175%, 1618 at 150%, 1087 at 100%). The v3 cards alone fit in less.
        static constexpr int kMinClientWidth = 1063;
        // Only a window this wide (logical px) gets the labels: Ivan's 1333 px window keeps icons.
        static constexpr int kReallyWide = 1500;
        static constexpr int kHysteresis = 16;
        static constexpr int kStatusWideMin = 560; // the status text and the deer
        // Root margins and the gaps between the row's four cards; the quick actions card's
        // side margins and the gap between its two columns.
        static constexpr int kRowGaps = 24 + 3 * 8;
        static constexpr int kActionsFrame = 32 + 8;
        static constexpr int kWidePillFontPx = 16;
        bool m_minPending = false;
        int m_needed = 0;
        int m_neededWide = 0;
        int m_narrowMinWidth = 0;

        // A labelled pill as designed (16px medium text): 14 px, the 20 px icon, 8 px, the text,
        // 18 px; and a little spare for the style's rounding.
        static int wideLabelledWidth(const QToolButton *pill) {
            const QFontMetrics fm(Shadowlos::Look::font(kWidePillFontPx, 500));
            return 14 + 20 + 8 + fm.horizontalAdvance(pill->text()) + 18 + 3;
        }

        QPointer<QWidget> m_central;
    };

    QPointer<WideWatch> &wideWatch() {
        static QPointer<WideWatch> w;
        return w;
    }

    // ------------------------------------------------------------------- log

    // The log's colours while the theme is on. The lines themselves are grey (the sheet);
    // hosts and addresses are the library's yellow, an error level is a red tag, a warning
    // yellow, debug lines quieter. Upstream's highlighter keeps its own rules for other themes.
    class LogHighlighter final : public Qv2ray::ui::SyntaxHighlighter {
    public:
        explicit LogHighlighter(QTextDocument *document) : Qv2ray::ui::SyntaxHighlighter(true, document) {
            namespace L = Shadowlos::Look;
            const auto text = [](QRgb rgb, bool bold = false) {
                QTextCharFormat format;
                format.setForeground(L::color(rgb));
                if (bold) format.setFontWeight(QFont::Bold);
                return format;
            };
            QTextCharFormat tag;
            tag.setBackground(L::color(L::Red5));
            tag.setForeground(QColor(Qt::white));
            tag.setFontWeight(QFont::Bold);

            add(QStringLiteral("\\bD[Ee][Bb][Uu][Gg]\\b"), text(L::T3));
            add(QStringLiteral("\\bW[Aa][Rr][Nn](?:[Ii][Nn][Gg])?\\b"), text(L::Yellow, true));
            add(QStringLiteral("\\b(?:ERROR|FATAL|PANIC)\\b"), tag);
            add(QStringLiteral("\\b(?:error|rejected)\\b"), text(L::Red));
            add(QStringLiteral("\\baccepted\\b"), text(L::Green));
            add(QStringLiteral("\\b(?:tcp|udp):"), text(L::Accent));
            // An address or a host with its port.
            add(QStringLiteral("\\b(?:\\d{1,3}\\.){3}\\d{1,3}(?::\\d{1,5})?\\b"), text(L::Yellow));
            add(QStringLiteral("\\[[0-9a-fA-F:.]+\\](?::\\d{1,5})?"), text(L::Yellow));
            add(QStringLiteral("\\b(?:[a-zA-Z0-9](?:[a-zA-Z0-9-]{0,61}[a-zA-Z0-9])?\\.)+[a-zA-Z]{2,}:\\d{1,5}\\b"), text(L::Yellow));
        }

    protected:
        void highlightBlock(const QString &text) override {
            for (const Rule &rule : m_rules) {
                auto matches = rule.pattern.globalMatch(text);
                while (matches.hasNext()) {
                    const auto match = matches.next();
                    setFormat(match.capturedStart(), match.capturedLength(), rule.format);
                }
            }
            setCurrentBlockState(0);
        }

    private:
        struct Rule {
            QRegularExpression pattern;
            QTextCharFormat format;
        };

        void add(const QString &pattern, const QTextCharFormat &format) { m_rules.append({QRegularExpression(pattern), format}); }

        QList<Rule> m_rules;
    };

} // namespace Shadowlos::ChromeImpl

namespace Shadowlos::Chrome {

    bool IsThemeName(const QString &theme) {
        return theme.trimmed().compare(QLatin1String(ThemeName), Qt::CaseInsensitive) == 0;
    }

    bool ThemeActive() {
        return IsThemeName(themeManager()->current_theme);
    }

    void ApplyThemeFont(bool active) {
        static bool attempted = false;
        if (active && !attempted) {
            attempted = true;
            const int id = QFontDatabase::addApplicationFont(QStringLiteral(":/shadowlos/fonts/PTRootUI-VF.ttf"));
            if (id >= 0) ChromeImpl::themeFontFamily() = QFontDatabase::applicationFontFamilies(id).value(0);
            if (ChromeImpl::themeFontFamily().isEmpty()) qWarning() << "[Shadowlos] could not load PT Root UI";
        }
        // Deferred, and it reads the installed theme when it runs. The first call comes from
        // MainWindow's constructor before setupUi(): an app font change there would reach
        // MainWindow::changeEvent, which touches ui widgets that do not exist yet.
        static bool pending = false;
        if (pending) return;
        pending = true;
        QTimer::singleShot(0, qApp, [] {
            pending = false;
            ChromeImpl::syncThemeFont();
        });
    }

    QString StopwatchText(qint64 seconds) {
        if (seconds < 0) seconds = 0;
        const qint64 h = seconds / 3600, m = seconds / 60 % 60, s = seconds % 60;
        const auto two = [](qint64 n) { return QStringLiteral("%1").arg(n, 2, 10, QLatin1Char('0')); };
        if (h > 0) return QStringLiteral("%1:%2:%3").arg(h).arg(two(m), two(s));
        return QStringLiteral("%1:%2").arg(two(m), two(s));
    }

    void ConnectStopwatch(bool connected) {
        using namespace Shadowlos::ChromeImpl;
        Corner &c = corner();
        if (c.stopwatch == nullptr || c.timer == nullptr) return;
        if (connected) {
            c.since.start();
            tickStopwatch();
            c.stopwatch->setVisible(true);
            c.timer->start();
        } else {
            c.timer->stop();
            c.since.invalidate();
            c.stopwatch->clear();
            c.stopwatch->setVisible(false);
        }
        qDebug().noquote() << "[corner] stopwatch" << (connected ? "started" : "reset");
    }

    QString StopwatchSelfTest() {
        using namespace Shadowlos::ChromeImpl;
        QStringList problems;
        const auto expect = [&](const QString &what, const QString &got, const QString &want) {
            if (got != want) problems << QStringLiteral("%1: got '%2', want '%3'").arg(what, got, want);
        };
        const struct { qint64 secs; const char *want; } cases[] = {
            {-5, "00:00"}, {0, "00:00"}, {9, "00:09"}, {61, "01:01"}, {3599, "59:59"},
            {3600, "1:00:00"}, {3661, "1:01:01"}, {36000 + 59, "10:00:59"},
        };
        for (const auto &c : cases) expect(QStringLiteral("text %1").arg(c.secs), StopwatchText(c.secs), QString::fromLatin1(c.want));

        // The timer on a throwaway card: hidden until connected, counts each second, resets on stop.
        // The real window's corners are put back afterwards, should it already exist.
        const Corner saved = corner();
        QWidget card;
        Corner &c = makeCorners(&card);
        expect(QStringLiteral("version"), c.version->text(), QStringLiteral(NKR_VERSION));
        const auto state = [&] {
            return QStringLiteral("%1/%2/%3").arg(c.stopwatch->isVisibleTo(&card) ? "shown" : "hidden",
                                                   c.timer->isActive() ? "ticking" : "idle", c.stopwatch->text());
        };
        expect(QStringLiteral("before connect"), state(), QStringLiteral("hidden/idle/"));
        ConnectStopwatch(true);
        expect(QStringLiteral("on connect"), state(), QStringLiteral("shown/ticking/00:00"));
        QEventLoop loop;
        QTimer::singleShot(2300, &loop, &QEventLoop::quit);
        loop.exec();
        // A busy machine (right after a build) may run the loop late: 00:03 is fine too.
        if (const QString got = state(); got != QStringLiteral("shown/ticking/00:03"))
            expect(QStringLiteral("after 2.3 s"), got, QStringLiteral("shown/ticking/00:02"));
        ConnectStopwatch(false);
        expect(QStringLiteral("on stop"), state(), QStringLiteral("hidden/idle/"));
        ConnectStopwatch(true);
        expect(QStringLiteral("reconnect"), state(), QStringLiteral("shown/ticking/00:00"));
        ConnectStopwatch(false);
        corner() = saved;
        return problems.join(QStringLiteral("; "));
    }

    QString UiDemo() {
#if SHADOWLOS_DEV
        static const QString demo = qEnvironmentVariable("SHADOWLOS_UI_DEMO").trimmed().toLower();
        return demo;
#else
        return {};
#endif
    }

    void DataViewChanged(DataViewHtmlGenerator *generator) {
        ChromeImpl::generator() = generator;
        if (auto &status = ChromeImpl::shell().status; status && !ChromeImpl::hiddenNow()) status->refresh();
    }

    QString StatusLine(const QString &text) {
        QString line = text;
        line.replace(QLatin1Char('\n'), QStringLiteral("  |  "));
        return line;
    }

    Qv2ray::ui::SyntaxHighlighter *MakeLogHighlighter(QTextDocument *document) {
        return new ChromeImpl::LogHighlighter(document);
    }

    QString SpeedLine(const QString &text) {
        if (!ThemeActive()) return StatusLine(text);
        // Upstream's «Прокси: 1.20 KiB↑ 18.40 MiB↓»; no figures before the first reading.
        static const QRegularExpression figures(QStringLiteral("([0-9.]+) ?([KMGT]?)i?B↑\\s*([0-9.]+) ?([KMGT]?)i?B↓"));
        const auto bytes = [](const QString &number, const QString &unit) {
            double value = number.toDouble();
            for (int i = QStringLiteral("KMGT").indexOf(unit); i >= 0; --i) value *= 1024.0;
            return static_cast<qint64>(value);
        };
        const auto arrow = [](const char *name) {
            return QStringLiteral("<img src=\":/shadowlos/icons/%1@2x.png\" width=\"12\" height=\"12\" style=\"vertical-align: middle\">")
                .arg(QLatin1String(name));
        };
        QStringList parts;
        for (const QString &line : text.split(QLatin1Char('\n'))) {
            const int colon = line.indexOf(QLatin1Char(':'));
            const QString name = (colon < 0 ? line : line.left(colon)).trimmed();
            if (name.isEmpty()) continue;
            qint64 up = 0, down = 0;
            if (const auto m = figures.match(line); m.hasMatch()) {
                up = bytes(m.captured(1), m.captured(2));
                down = bytes(m.captured(3), m.captured(4));
            }
            parts << QStringLiteral("<span style=\"color:#EFF2F5\">%1</span>&nbsp;%2&nbsp;%3&nbsp;%4&nbsp;%5")
                         .arg(name.toHtmlEscaped(), arrow("arrow-up"), Shadowlos::Look::rateText(up).toHtmlEscaped(), arrow("arrow-down"),
                              Shadowlos::Look::rateText(down).toHtmlEscaped());
        }
        return parts.join(QStringLiteral("&nbsp;&nbsp;&nbsp;&nbsp;"));
    }

    // ----------------------------------------------------------- simple view

    // Обычный (the default) lists only what a user picks a server by: name, test result and
    // traffic, in big rows, without the logs/connections panel. Продвинутый is upstream's full
    // view with dense rows. Минимальный has no list at all.
    bool simpleViewOn() {
        return ChromeImpl::shell().view != ChromeImpl::View::Advanced;
    }

    // Upstream keeps the columns Interactive and re-applies the widths it saved for the group
    // (any resize is saved), so the widths are set here on every refit and that is what gets
    // saved and re-applied. Test result and traffic fit their contents. In the full view the
    // name column takes the rest of the row. In the simple view the name column fits the
    // names too, so the three columns sit together on the left, and traffic, the last one,
    // takes what is left. In the full view, a column that was hidden when the widths were
    // saved comes back at a usable width.
    void fitColumns(Ui::MainWindow *ui) {
        auto *table = ui->profilesTableView;
        // The theme's list has the design's own widths; what follows fits upstream's painting.
        if (Shadowlos::Table::FitColumns(table)) return;
        auto *header = table->horizontalHeader();
        auto *view = static_cast<QAbstractItemView *>(table);
        const bool simple = simpleViewOn();
        const int padding = simple ? 48 : 0;
        const auto fit = [&](int col) {
            return std::max(header->sectionSizeHint(col), view->sizeHintForColumn(col)) + padding;
        };
        const auto setWidth = [&](int col, int width) {
            if (header->sectionSize(col) == width) return;
            header->setSectionResizeMode(col, QHeaderView::Interactive);
            header->resizeSection(col, width);
        };
        if (!simple) {
            for (int col : {ProfilesTableModel::ColType, ProfilesTableModel::ColAddress})
                if (header->sectionSize(col) < 40) header->resizeSection(col, 140);
        }
        const int viewport = table->viewport()->width();
        // Test result and traffic need less air than the name to read well in a narrow window.
        const int test = fit(ProfilesTableModel::ColTestResult) - padding / 2;
        int traffic = fit(ProfilesTableModel::ColTraffic) - padding / 2;
        // The service columns hold one dot each: as wide as their title, all the same. Their
        // spare room goes first when the window is narrow, so traffic still fits and the list
        // does not scroll sideways (Ivan 2026-11-13).
        // The title's own width plus the sheet's section padding (24 + 12 in the simple view)
        // and some air (the drawn title runs a little wider than these metrics),
        // which sectionSizeHint does not count, so a narrow column never clips its title.
        QFont titleFont = header->font();
        if (simple) titleFont.setPixelSize(13); // the sheet's simple-view header size
        const QFontMetrics titleMetrics(titleFont);
        int title = 0;
        for (int col = ProfilesTableModel::ColServiceFirst; col <= ProfilesTableModel::ColServiceLast; ++col)
            title = std::max({title, header->sectionSizeHint(col),
                              titleMetrics.horizontalAdvance(Configs::kCheckServices.value(col - ProfilesTableModel::ColServiceFirst)) +
                                  (simple ? 44 : 16)});
        const int serviceCount = ProfilesTableModel::ColServiceLast - ProfilesTableModel::ColServiceFirst + 1;
        int fixed = test + traffic;
        if (simple) {
            fixed += 170; // the name column's least width below
        } else {
            fixed += 160;
            for (int col = 0; col < header->count(); ++col)
                if (col < ProfilesTableModel::ColServiceFirst && col != ProfilesTableModel::ColName &&
                    col != ProfilesTableModel::ColTestResult && col != ProfilesTableModel::ColTraffic &&
                    !header->isSectionHidden(col))
                    fixed += header->sectionSize(col);
        }
        // Ivan 2026-11-13: the app columns sit close together; the room left goes to traffic.
        const int roomy = title + (simple ? 8 : 4);
        const int service = std::clamp((viewport - fixed) / serviceCount, title, roomy);
        int services = 0;
        for (int col = ProfilesTableModel::ColServiceFirst; col <= ProfilesTableModel::ColServiceLast; ++col) {
            setWidth(col, service);
            services += service;
        }
        int others = 0;
        for (int col = 0; col < header->count(); ++col)
            if (col != ProfilesTableModel::ColName && col != ProfilesTableModel::ColTestResult &&
                col != ProfilesTableModel::ColTraffic && !header->isSectionHidden(col))
                others += header->sectionSize(col);
        int name;
        if (simple) {
            name = std::clamp(fit(ProfilesTableModel::ColName), 170,
                              std::max(170, viewport - test - services - traffic));
            traffic = std::max(traffic, viewport - name - test - services);
        } else {
            name = std::max(160, viewport - others - test - traffic);
        }
        setWidth(ProfilesTableModel::ColTestResult, test);
        setWidth(ProfilesTableModel::ColTraffic, traffic);
        setWidth(ProfilesTableModel::ColName, name);
        // Last guard: fonts and scaling differ between PCs (Ivan's 15.6" Windows laptop still had
        // a sideways scroll in 1.0.23-dev), so if the row is still wider than the list, the app
        // columns shrink further (down to their bare title), then the name.
        int over = header->length() - viewport;
        if (over > 0) {
            int bare = 0;
            for (int col = ProfilesTableModel::ColServiceFirst; col <= ProfilesTableModel::ColServiceLast; ++col)
                bare = std::max(bare, titleMetrics.horizontalAdvance(Configs::kCheckServices.value(col - ProfilesTableModel::ColServiceFirst)) +
                                          (simple ? 30 : 8));
            const int narrower = std::max(bare, service - (over + serviceCount - 1) / serviceCount);
            for (int col = ProfilesTableModel::ColServiceFirst; col <= ProfilesTableModel::ColServiceLast; ++col)
                setWidth(col, narrower);
            over = header->length() - viewport;
        }
        if (over > 0) setWidth(ProfilesTableModel::ColName, std::max(120, header->sectionSize(ProfilesTableModel::ColName) - over));
    }

    void applySimpleView(Ui::MainWindow *ui) {
        using namespace Shadowlos::ChromeImpl;
        const bool simple = simpleViewOn();
        auto *table = ui->profilesTableView;
        for (int col : {ProfilesTableModel::ColType, ProfilesTableModel::ColAddress})
            table->setColumnHidden(col, simple);
        table->setProperty("slSimple", simple);
        // The theme's own rows, header and scroll bar, or upstream's painting under another theme.
        Shadowlos::Table::Apply(table, simple);
        repolish(table);
        repolish(table->horizontalHeader());
        // Column titles over their values: the simple view's last column is wide.
        table->horizontalHeader()->setDefaultAlignment(simple ? Qt::AlignLeft | Qt::AlignVCenter : Qt::AlignCenter);
        table->verticalHeader()->setDefaultSectionSize(simple ? 64 : 28);
        // The logs/connections panel: only in Продвинутый.
        if (QWidget *panel = ui->splitter->widget(1)) panel->setVisible(!simple);
        fitColumns(ui);
    }

    // Refits after the table resizes or upstream re-lays its columns out (it does that on a
    // zero timer after each refresh, so ours runs a little later).
    class ColumnFitter final : public QObject {
    public:
        explicit ColumnFitter(Ui::MainWindow *ui) : QObject(ui->profilesTableView), m_ui(ui) {
            ui->profilesTableView->viewport()->installEventFilter(this);
            m_timer.setSingleShot(true);
            m_timer.setInterval(50);
            QObject::connect(&m_timer, &QTimer::timeout, this, [this] { fitColumns(m_ui); });
            auto *model = ui->profilesTableView->model();
            if (model == nullptr) return;
            QObject::connect(model, &QAbstractItemModel::modelReset, this, [this] { m_timer.start(); });
            QObject::connect(model, &QAbstractItemModel::layoutChanged, this, [this] { m_timer.start(); });
            QObject::connect(model, &QAbstractItemModel::rowsInserted, this, [this] { m_timer.start(); });
        }

    protected:
        bool eventFilter(QObject *, QEvent *event) override {
            if (event->type() == QEvent::Resize) m_timer.start();
            return false;
        }

    private:
        Ui::MainWindow *m_ui;
        QTimer m_timer;
    };

    // A full view's size when none is saved (a first start, or the full view opened for the
    // first time from Минимальный): the size the design is drawn at, within the screen's work
    // area. Without it the window stayed at whatever MainWindow's constructor needed for the
    // .ui's row, a size that moved with every change of the look.
    constexpr QSize kDefaultFullSize{1525, 874};

    QSize defaultFullSize(const QMainWindow *window) {
        QSize size = kDefaultFullSize;
        if (const QScreen *screen = window->screen()) {
            // The frame is known once the window has been shown; before that, room for a
            // usual one (ShadowlosFitScreen allows the same).
            QSize frame = window->frameGeometry().size() - window->size();
            if (!window->isVisible()) frame = frame.expandedTo(QSize(16, 48));
            size = size.boundedTo(screen->availableGeometry().size() - frame);
        }
        return size.expandedTo(window->minimumSize());
    }

    // Keeps the window's frame inside its screen's work area: smaller if it has to be (never
    // below the minimum), then moved back in.
    void keepOnScreen(QMainWindow *window) {
        if (window->isMaximized() || window->isFullScreen() || window->screen() == nullptr) return;
        const QRect area = window->screen()->availableGeometry();
        QRect frame = window->frameGeometry();
        const QSize extra = frame.size() - window->size();
        const QSize fit = (area.size() - extra).boundedTo(window->size()).expandedTo(window->minimumSize());
        if (fit != window->size()) window->resize(fit);
        frame = window->frameGeometry();
        QPoint at = frame.topLeft();
        at.setX(std::clamp(at.x(), area.left(), std::max(area.left(), area.right() - frame.width() + 1)));
        at.setY(std::clamp(at.y(), area.top(), std::max(area.top(), area.bottom() - frame.height() + 1)));
        if (at != frame.topLeft()) window->move(at);
    }

    // The full view's saved geometry, kept on screen; the default size when there is none.
    void restoreFullGeometry(QMainWindow *window) {
        const QByteArray saved = QByteArray::fromBase64(Configs::dataManager->settingsRepo->shadowlos_full_geometry.toLatin1());
        if (saved.isEmpty() || !window->restoreGeometry(saved)) window->resize(defaultFullSize(window));
        keepOnScreen(window);
    }

    // Shows one of the three views. save: remember it (a pick from the «Вид» list); the
    // dev screenshot switch does not.
    void applyView(ChromeImpl::View view, bool save) {
        using namespace Shadowlos::ChromeImpl;
        Shell &s = shell();
        QMainWindow *window = s.window;
        Ui::MainWindow *ui = s.ui;
        if (window == nullptr || ui == nullptr) return;
        const bool first = !s.applied;
        const View before = s.view;
        s.applied = true;
        s.view = view;
        if (save) {
            auto *settings = Configs::dataManager->settingsRepo.get();
            settings->shadowlos_view = static_cast<int>(view);
            settings->shadowlos_simple_view = view == View::Advanced ? 0 : 1; // for an older build
            settings->Save();
        }
        const bool mini = view == View::Minimal;
        auto *settings = Configs::dataManager->settingsRepo.get();
        // Leaving a full view: its geometry (size, place, maximized) comes back when the minimal
        // view is left, also after a restart in the minimal view.
        if (mini && !first && before != View::Minimal) {
            settings->shadowlos_full_geometry = QString::fromLatin1(window->saveGeometry().toBase64());
            settings->Save();
        }
        window->setProperty("slCompactWindow", mini);

        for (QWidget *w : {s.menuCard.data(), s.actionsCard.data(), s.modesCard.data(), s.bottomBar.data(),
                           static_cast<QWidget *>(ui->splitter)}) {
            if (w != nullptr) w->setVisible(!mini);
        }
        if (s.filler) s.filler->setVisible(mini);
        if (s.viewLine) s.viewLine->setVisible(mini);
        ui->toolButton_startstop->setFixedSize(mini ? 112 : 104, mini ? 112 : 104);
        if (s.powerCard) {
            s.powerCard->setFixedWidth(mini ? kPowerCardWidthMini : kPowerCardWidth);
            // The whole top row is as tall as this card.
            s.powerCard->setFixedHeight(view == View::Advanced ? kTopRowHeightTall : kTopRowHeight);
        }
        if (auto *pill = dynamic_cast<ViewPill *>(s.viewButton.data())) pill->setView(viewName(view));
        for (const auto &item : s.items) {
            if (item.isNull()) continue;
            item->setProperty("slCurrent", item->view() == view);
            repolish(item);
        }
        for (int i = 0; i < s.viewWords.size(); ++i) {
            if (s.viewWords[i].isNull()) continue;
            s.viewWords[i]->setProperty("slCurrent", i == static_cast<int>(view));
            repolish(s.viewWords[i]);
        }
        // Обычный: the toggles on one line each. Продвинутый: two-line toggles.
        // «Улучшение обхода» is in the bottom bar in both.
        for (const auto &toggle : s.toggleLabels) {
            if (toggle.isNull()) continue;
            toggle->setProperty("slCompact", view != View::Advanced);
            setToggleText(toggle);
        }
        // 40 px rows 12 px apart; Продвинутый's two-line rows are 38 px, 6 px apart.
        for (const auto &row : s.toggleRows) {
            if (!row.isNull()) row->setFixedHeight(view == View::Advanced ? 38 : 40);
        }
        if (s.togglesLayout) s.togglesLayout->setSpacing(view == View::Advanced ? 6 : 12);
        syncImprove();
        // The consent window, once, in Обычный or Продвинутый only.
        Shadowlos::Journal::ConsentViewChanged(view != View::Minimal);
        // Traffic speed only in Продвинутый.
        // As wide as a usual reading, so the bar does not move while the figures change.
        ui->label_speed->ensurePolished();
        {
            const QString shown = ui->label_speed->text();
            ui->label_speed->setMinimumWidth(0);
            ui->label_speed->setText(SpeedLine(QObject::tr("Proxy: %1\nDirect: %2")
                                                   .arg(QStringLiteral("999.90 KiB↑ 999.90 KiB↓"), QStringLiteral("99.90 KiB↑ 99.90 KiB↓"))));
            const int usual = ui->label_speed->sizeHint().width();
            ui->label_speed->setText(shown);
            ui->label_speed->setMinimumWidth(usual);
        }
        ui->label_speed->setVisible(view == View::Advanced);
        if (s.speedSep) s.speedSep->setVisible(view == View::Advanced);
        // Narrow first: the minimum below is measured in the narrow layout of this view.
        if (auto w = wideWatch()) w->reset();
        if (s.status) {
            s.status->setMinimal(mini);
            s.status->setTall(view == View::Advanced);
        }
        applySimpleView(ui);

        // The window: the minimal view as small as it can be; a full view gets its size back.
        // The cards settle first: a pill that lost its label tells its card with a posted
        // event, and the minimum below must not be measured from the labelled row.
        QCoreApplication::sendPostedEvents(nullptr, QEvent::LayoutRequest);
        if (s.central && s.central->layout()) s.central->layout()->activate();
        if (window->layout()) window->layout()->activate();
        if (mini) {
            if (window->isMaximized() || window->isFullScreen()) window->showNormal();
            window->setMinimumSize(0, 0);
            const QSize hint = window->minimumSizeHint();
            window->setMinimumSize(hint);
            window->resize(hint.expandedTo(QSize(560, 0)));
        } else {
            if (auto w = wideWatch()) w->updateMinimum();
            // Back from the minimal view, or the last run ended in it.
            if ((!first && before == View::Minimal) || (first && window->width() < 700)) restoreFullGeometry(window);
        }
        if (auto w = wideWatch()) w->relayout();
        qDebug().noquote() << "[view]" << viewName(view);
    }

    // Dev screenshots: shows the «Вид» list or a quick action's tooltip once the window is on
    // screen (the test restores it without activating it). Both as tool windows that take
    // neither focus nor the mouse.
    void installDemoPopups(QMainWindow *window, Ui::MainWindow *ui) {
        using namespace Shadowlos::ChromeImpl;
        const QString errToken = demoErrToken();
        if (!demoHas("menu") && !demoHas("tip") && errToken.isEmpty()) return;
        auto *poll = new QTimer(window);
        poll->setInterval(300);
        QObject::connect(poll, &QTimer::timeout, window, [window, ui, poll, errToken] {
            if (!window->isVisible() || window->isMinimized()) return;
            poll->stop();
            QTimer::singleShot(1200, window, [window, ui, errToken] {
                Shell &s = shell();
                if (auto *pill = dynamic_cast<ViewPill *>(s.viewButton.data());
                    demoHas("menu") && pill != nullptr && pill->list() != nullptr && s.view != View::Minimal) {
                    QMenu *menu = pill->list();
                    menu->setWindowFlags(Qt::ToolTip | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint);
                    menu->setAttribute(Qt::WA_TranslucentBackground, true);
                    menu->move(pill->listPlace());
                    menu->show();
                }
                if (demoHas("tip")) {
                    for (const auto &pill : s.pills) {
                        if (pill.isNull() || pill->objectName() != QLatin1String("slSpeedtest")) continue;
                        QToolTip::showText(pill->mapToGlobal(QPoint(0, pill->height() + 6)), pill->toolTip(), pill, {}, 20000);
                    }
                }
                // A failed connect as the user sees it: the box (shown without taking focus)
                // and the status card's line.
                if (const QString raw = Shadowlos::ErrorText::DemoRaw(errToken); !raw.isEmpty()) {
                    Shadowlos::ErrorText::SetConnectError(raw);
                    QDialog *box = Shadowlos::ErrorText::MakeBox(Shadowlos::ErrorText::ConnectTitle(),
                                                                 Shadowlos::ErrorText::Sentence(raw, Shadowlos::ErrorText::ConnectFallback()),
                                                                 raw, {}, window);
                    box->setAttribute(Qt::WA_ShowWithoutActivating, true);
                    box->setAttribute(Qt::WA_DeleteOnClose, true);
                    box->show();
                }
                Q_UNUSED(ui)
            });
        });
        poll->start();
    }

    // The small pills' glyphs: the library's 16 px strokes in the accent, drawn here at 1x and
    // 2x and put on the pills' wider canvas.
    enum class Glyph { Pause, Play, Send };

    QIcon strokeGlyph(Glyph glyph) {
        const auto draw = [glyph](int scale) {
            QImage image(16 * scale, 16 * scale, QImage::Format_ARGB32_Premultiplied);
            image.fill(Qt::transparent);
            QPainter painter(&image);
            painter.setRenderHint(QPainter::Antialiasing);
            painter.scale(scale, scale);
            const QColor accent = Shadowlos::Look::color(Shadowlos::Look::Accent);
            painter.setPen(QPen(accent, 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            painter.setBrush(Qt::NoBrush);
            switch (glyph) {
                case Glyph::Pause:
                    painter.drawLine(QPointF(5.2, 3.5), QPointF(5.2, 12.5));
                    painter.drawLine(QPointF(10.8, 3.5), QPointF(10.8, 12.5));
                    break;
                case Glyph::Play:
                    painter.setBrush(accent);
                    painter.drawPolygon(QPolygonF({QPointF(5.5, 3.8), QPointF(12.2, 8), QPointF(5.5, 12.2)}));
                    break;
                case Glyph::Send:
                    Shadowlos::Look::drawArrow(&painter, true, 0, 8, 16, accent);
                    break;
            }
            painter.end();
            return image;
        };
        return Shadowlos::Look::padded(draw(1), draw(2), Shadowlos::ChromeImpl::kLittleGlyph, Shadowlos::ChromeImpl::kLittleGlyphPad);
    }

    // Pause / resume for the log, in the corner of the Logs / Apps tabs while Logs is open.
    // Paused, new lines still arrive but the view holds still (MainWindow::flush_log_batch
    // reads slLogPaused); resuming jumps to the newest line.
    void installLogPause(Ui::MainWindow *ui) {
        using namespace Shadowlos::ChromeImpl;
        auto *tabs = ui->stats_widget;
        auto *log = ui->masterLogBrowser;
        auto *button = new QToolButton(tabs);
        button->setObjectName(QStringLiteral("slLogPause"));
        stylePill(button, nullptr, true);
        const auto sync = [button, log] {
            const bool paused = log->property("slLogPaused").toBool();
            button->setText(paused ? translate("Resume log") : translate("Pause log"));
            button->setIcon(strokeGlyph(paused ? Glyph::Play : Glyph::Pause));
            button->setToolTip(button->text());
        };
        sync();
        // «Отправить в поддержку» left of it (ShadowlosSupportLogs.cpp, mockup-logs-v2.png).
        auto *corner = new QWidget(tabs);
        auto *cornerRow = new QHBoxLayout(corner);
        cornerRow->setContentsMargins(0, 0, 0, 0);
        cornerRow->setSpacing(8);
        auto *send = new QToolButton(corner);
        send->setObjectName(QStringLiteral("slLogSupport"));
        send->setText(QStringLiteral("Отправить в поддержку"));
        stylePill(send, nullptr, true);
        send->setIcon(strokeGlyph(Glyph::Send));
        QObject::connect(send, &QToolButton::clicked, send, [send, log] {
            send->setEnabled(false);
            send->setText(QStringLiteral("Отправляем…"));
            QPointer<QToolButton> b(send);
            Shadowlos::SupportLogs::Send(send->window(), log, [b] {
                if (!b) return;
                b->setEnabled(true);
                b->setText(QStringLiteral("Отправить в поддержку"));
            });
        });
        button->setParent(corner);
        cornerRow->addWidget(send);
        cornerRow->addWidget(button);
        tabs->setCornerWidget(corner, Qt::TopRightCorner);
        corner->show();
        button->show();
        QObject::connect(button, &QToolButton::clicked, button, [log, sync] {
            const bool paused = !log->property("slLogPaused").toBool();
            log->setProperty("slLogPaused", paused);
            sync();
            if (!paused) log->verticalScrollBar()->setValue(log->verticalScrollBar()->maximum());
        });
        const auto showForLog = [tabs, log, corner](int index) {
            QWidget *page = tabs->widget(index);
            corner->setVisible(page != nullptr && page->isAncestorOf(log));
        };
        QObject::connect(tabs, &QTabWidget::currentChanged, corner, showForLog);
        showForLog(tabs->currentIndex());
    }

    // Until any server in the list has a check result, a pale hint over the empty app columns
    // says how to get one, with the «Замерить отклик» button's own icon (Ivan 2026-11-13,
    // mockup svetofor-empty-hint-mockup-v2.png). It takes no clicks and hides itself once a
    // result is there (results are kept across restarts, Profile.cpp server-checks.json).
    void installCheckHint(Ui::MainWindow *ui) {
        auto *table = ui->profilesTableView;
        auto *viewport = table->viewport();
        auto *hint = new QLabel(viewport);
        hint->setObjectName(QStringLiteral("slCheckHint"));
        hint->setAttribute(Qt::WA_TransparentForMouseEvents);
        hint->setAlignment(Qt::AlignCenter);
        hint->setWordWrap(true);
        hint->setTextFormat(Qt::RichText);
        auto *fade = new QGraphicsOpacityEffect(hint);
        fade->setOpacity(0.55);
        hint->setGraphicsEffect(fade);
        hint->hide();
        const auto sync = [table, viewport, hint] {
            auto *model = table->model();
            const int rows = model == nullptr ? 0 : model->rowCount();
            bool checked = false;
            for (int row = 0; row < rows && row < 500 && !checked; ++row)
                checked = !model->index(row, ProfilesTableModel::ColTestResult).data().toString().isEmpty();
            const int left = table->columnViewportPosition(ProfilesTableModel::ColServiceFirst);
            const int right = table->columnViewportPosition(ProfilesTableModel::ColServiceLast) +
                              table->columnWidth(ProfilesTableModel::ColServiceLast);
            const bool show = rows > 0 && !checked && table->isVisible() && left >= 0 && right - left > 160;
            if (!show) {
                if (hint->isVisible()) hint->hide();
                return;
            }
            const bool simple = table->property("slSimple").toBool();
            const int px = simple ? 15 : 12;
            const int icon = simple ? 16 : 13;
            const QString text = QStringLiteral(
                "<span style=\"color:#8792A1; font-size:%1px;\">Чтобы узнать, какие приложения открываются "
                "через каждый сервер,<br>нажмите кнопку&nbsp;<img src=\":/shadowlos/icons/latency@2x.png\" "
                "width=\"%2\" height=\"%2\" style=\"vertical-align:middle\">&nbsp;Замерить отклик</span>")
                .arg(px).arg(icon);
            if (hint->text() != text) hint->setText(text);
            int bottom = table->rowViewportPosition(rows - 1) + table->rowHeight(rows - 1);
            bottom = std::min(std::max(bottom, 0), viewport->height());
            const QRect area(left, 0, right - left, std::max(bottom, hint->sizeHint().height()));
            if (hint->geometry() != area) hint->setGeometry(area);
            if (!hint->isVisible()) hint->show();
        };
        auto *timer = new QTimer(hint);
        timer->setInterval(400);
        QObject::connect(timer, &QTimer::timeout, hint, sync);
        timer->start();
    }

    // Measures latency once at startup, as the "Measure latency" pill would, as soon as the
    // core is up and the current group has servers (on a first run the subscription has to
    // arrive first). Gives up after two minutes.
    void installStartupLatencyTest(QMainWindow *window, Ui::MainWindow *ui) {
        auto *timer = new QTimer(window);
        timer->setInterval(1000);
        auto tries = std::make_shared<int>(0);
        QObject::connect(timer, &QTimer::timeout, window, [timer, ui, tries] {
            if (++*tries > 120) {
                timer->deleteLater();
                return;
            }
            if (!Configs::dataManager->settingsRepo->core_running) return;
            auto group = Configs::dataManager->groupsRepo->CurrentGroup();
            if (group == nullptr || group->Profiles().isEmpty()) return;
            if (!ui->actionUrl_Test_Group->isEnabled()) return;
            timer->stop();
            timer->deleteLater();
            // A moment for the core to finish starting before it is asked to dial out.
            QTimer::singleShot(1500, ui->actionUrl_Test_Group, &QAction::trigger);
        });
        timer->start();
    }

    void Install(QMainWindow *window, Ui::MainWindow *ui) {
        using namespace Shadowlos::ChromeImpl;

        static bool appFilterInstalled = false;
        if (!appFilterInstalled) {
            appFilterInstalled = true;
            qApp->installEventFilter(new AppFilter(qApp));
        }

        Shell &s = shell();
        s.window = window;
        s.ui = ui;
        uiHidden() = [] {
            QMainWindow *w = shell().window;
            return w == nullptr || !w->isVisible() || w->isMinimized();
        };
        s.designMin = window->minimumSize(); // the .ui's; MainWindow reads it later the same way
        s.view = savedView();
        if (Configs::dataManager->settingsRepo->shadowlos_view < 0) {
            Configs::dataManager->settingsRepo->shadowlos_view = static_cast<int>(s.view);
            Configs::dataManager->settingsRepo->Save();
        }

        auto *central = new QWidget(window);
        central->setObjectName(QStringLiteral("slCentral"));
        s.central = central;
        auto *root = new QVBoxLayout(central);
        root->setContentsMargins(12, 12, 12, 12);
        root->setSpacing(8);

        // The «Вид» list of the menu bar's button (Минимальный has its own line of names).
        auto *viewMenu = new QMenu(central);
        viewMenu->setObjectName(QStringLiteral("slViewMenu"));
        for (View v : {View::Minimal, View::Normal, View::Advanced}) {
            auto *action = new QWidgetAction(viewMenu);
            auto *item = new ViewItem(viewMenu, v, [](View picked) { applyView(picked, true); });
            action->setDefaultWidget(item);
            // Enter on the highlighted entry when the item itself does not have focus.
            QObject::connect(action, &QAction::triggered, item, [item] { item->choose(); });
            viewMenu->addAction(action);
            s.items << item;
        }

        // Menu bar: Программа / Настройки / Группы / Маршруты / Утилиты on the left; «Вид» and
        // «Обновить» on the right, the updater's status line just left of them.
        auto *menuCard = makeCard(central, "slMenuCard");
        s.menuCard = menuCard;
        menuCard->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
        menuCard->setFixedHeight(44);
        auto *menuRow = new QHBoxLayout(menuCard);
        menuRow->setContentsMargins(6, 0, 6, 0);
        menuRow->setSpacing(4);
        for (QToolButton *button : {ui->toolButton_program, ui->toolButton_preferences, ui->toolButton_testing,
                                    ui->toolButton_routing, ui->toolButton_tools}) {
            ui->horizontalLayout_2->removeWidget(button);
            button->setStyleSheet(QString());
            button->setIcon(QIcon());
            button->setToolButtonStyle(Qt::ToolButtonTextOnly);
            button->setProperty("slRole", "menu");
            button->setCursor(Qt::PointingHandCursor);
            repolish(button);
            menuRow->addWidget(button);
        }
        menuRow->addStretch(1);
        auto *appUpdate = makePill(menuCard, "slAppUpdate", translate("Update app"), "update", true);
        // «Обновить»: always pressable, filled with the accent while a verified update is ready,
        // its outcome on a status line that takes only free room (ShadowlosUpdater), else hangs
        // under it.
        menuRow->addWidget(Shadowlos::Updater::Install(window, appUpdate));
        s.viewButton = makeViewButton(menuCard, "slViewButton", viewMenu);
        menuRow->addSpacing(4);
        menuRow->addWidget(s.viewButton);
        menuRow->addSpacing(4);
        menuRow->addWidget(appUpdate);
        root->addWidget(menuCard);
        // Read by MainWindow::applyTopBarMetrics: the design sizes these to their labels.
        window->setProperty("slVariableWidthMenus", true);

        auto *actionsRow = new QHBoxLayout();
        actionsRow->setSpacing(8);

        // Power card: the button alone, centred both ways, in a card of fixed width (set per
        // view). The new button replaces uic's StartStopButton before anything connects to it;
        // MainWindow only ever reaches it through ui->toolButton_startstop.
        auto *powerCard = makeCard(central, "slCard");
        s.powerCard = powerCard;
        powerCard->setFixedWidth(kPowerCardWidth);
        powerCard->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Preferred);
        powerCard->setFixedHeight(kTopRowHeight);
        auto *powerLayout = new QGridLayout(powerCard);
        powerLayout->setContentsMargins(0, 0, 0, 0);
        auto *power = new PowerButton(powerCard);
        power->setObjectName(QStringLiteral("toolButton_startstop"));
        powerLayout->addWidget(power, 0, 0, Qt::AlignCenter);
        if (StartStopButton *old = ui->toolButton_startstop) {
            ui->horizontalLayout_2->removeWidget(old);
            delete old;
        }
        ui->toolButton_startstop = power;
        actionsRow->addWidget(powerCard);

        // Quick actions: always a 2x2 grid, as small as its icons; labels only in a really wide
        // window (WideWatch).
        auto *actionsCard = makeCard(central, "slCard");
        s.actionsCard = actionsCard;
        actionsCard->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Preferred);
        auto *actionsLayout = new QGridLayout(actionsCard);
        actionsLayout->setContentsMargins(16, 0, 16, 0);
        actionsLayout->setSpacing(8);
        // The two rows of pills in the card's middle.
        actionsLayout->setRowStretch(0, 1);
        actionsLayout->setRowStretch(3, 1);

        auto *add = makePill(actionsCard, "slAddConfig", translate("Add config"), "add-config");
        add->setPopupMode(QToolButton::InstantPopup);
        auto *addMenu = new QMenu(add);
        addMenu->addAction(ui->menu_add_from_clipboard);
        addMenu->addAction(ui->menu_add_from_input);
        addMenu->addAction(ui->actionAdd_profile_from_File);
        addMenu->addAction(ui->menu_scan_qr);
        add->setMenu(addMenu);
        setPillTip(add, add->text(), translate("Adds a server from the clipboard, a link, a file or a QR code."));

        ui->horizontalLayout_2->removeWidget(ui->toolButton_update_subs);
        stylePill(ui->toolButton_update_subs, "refresh");
        setPillTip(ui->toolButton_update_subs, ui->toolButton_update_subs->text(),
                   translate("Downloads the latest server list from your subscription."));

        auto *speedtest = makeActionPill(actionsCard, "slSpeedtest", translate("Measure speed"), "chart",
                                         ui->actionSpeedtest_Group);
        setPillTip(speedtest, speedtest->text(), translate("Checks the speed of every server in the list. Takes up to a minute."));
        auto *latency = makeActionPill(actionsCard, "slLatency", translate("Measure latency"), "latency",
                                       ui->actionUrl_Test_Group);
        setPillTip(latency, latency->text(), translate("Checks which servers answer and how fast."));
        actionsLayout->addWidget(add, 1, 0);
        actionsLayout->addWidget(ui->toolButton_update_subs, 1, 1);
        actionsLayout->addWidget(speedtest, 2, 0);
        actionsLayout->addWidget(latency, 2, 1);
        for (QToolButton *pill : {add, ui->toolButton_update_subs, speedtest, latency}) {
            pill->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
            s.pills << pill;
        }
        actionsRow->addWidget(actionsCard);

        // Debug is rarely used, so it lives in the Tools menu instead of the row.
        ui->horizontalLayout_2->removeWidget(ui->toolButton_debug);
        ui->toolButton_debug->hide();
        auto *debugAction = new QAction(ui->toolButton_debug->text(), ui->menuTools);
        QObject::connect(debugAction, &QAction::triggered, ui->toolButton_debug, &QToolButton::click);
        ui->menuTools->addSeparator();
        ui->menuTools->addAction(debugAction);
        // The «Улучшение обхода» consent, geo, the census and the daily summary (both builds);
        // dev builds also put the error journal's consent action under it.
        Shadowlos::Journal::Install(window, ui->menuTools, ui->checkBox_VPN, ui->checkBox_SystemProxy);
        // Dev builds: «Улучшение обхода блокировок» at the end of Утилиты (the menu bar is
        // there in Обычный and Продвинутый). Nothing in prod.
        Shadowlos::Journal::InstallImprovePage(window, ui->menuTools);
        // «Политика конфиденциальности» in Программа, above Перезапуск/Выход (both builds).
        auto *policyAction = new QAction(QStringLiteral("Политика конфиденциальности"), ui->menu_program);
        QObject::connect(policyAction, &QAction::triggered, window, [window] { Shadowlos::Journal::ShowPrivacyPolicy(window); });
        auto *supportAction = new QAction(QStringLiteral("Отправить логи в поддержку"), ui->menu_program);
        QObject::connect(supportAction, &QAction::triggered, window, [window, ui] {
            Shadowlos::SupportLogs::Send(window, ui->masterLogBrowser);
        });
        ui->menu_program->insertAction(ui->actionRestart_Proxy, supportAction);
        Shadowlos::SupportLogs::Install(window);
        ui->menu_program->insertAction(ui->actionRestart_Proxy, policyAction);
        ui->menu_program->insertSeparator(ui->actionRestart_Proxy);

        // Toggles card: «Все приложения» and «Только браузеры» (and System DNS when enabled in
        // settings). Продвинутый also has the consent as «Улучшение обхода»;
        // Обычный has it in the bottom bar.
        auto *modesCard = makeCard(central, "slCard");
        s.modesCard = modesCard;
        modesCard->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Preferred);
        auto *modesLayout = new QHBoxLayout(modesCard);
        modesLayout->setContentsMargins(20, 0, 16, 0);
        modesLayout->setSpacing(16);
        auto *toggles = new QVBoxLayout();
        toggles->setSpacing(12);
        s.togglesLayout = toggles;
        toggles->addStretch(1);
        for (QCheckBox *box : {ui->checkBox_VPN, ui->checkBox_SystemProxy, ui->system_dns}) {
            ui->verticalLayout_4->removeWidget(box);
            QWidget *row = makeToggleRow(modesCard, box);
            s.toggleRows << row;
            toggles->addWidget(row);
        }
        {
            // «Не пускать без VPN»: the kill switch (ShadowlosKillSwitch.cpp).
            auto *box = new QCheckBox(QStringLiteral("Не пускать без VPN (интернет только через VPN)"), modesCard);
            box->setObjectName(QStringLiteral("slKillSwitch"));
            box->setToolTip(QStringLiteral("Интернет только через VPN. Если VPN отключится, интернет пропадёт, "
                                           "чтобы не раскрыть ваш адрес. Нужен запуск от имени администратора."));
            box->setChecked(KillSwitch::Enabled());
            // clicked, not toggled: setChecked from the code below must not ask again.
            QObject::connect(box, &QCheckBox::clicked, box, [box](bool on) {
                const bool ok = KillSwitch::SetEnabled(on);
                if (box->isChecked() != (ok ? on : !on)) box->setChecked(ok ? on : !on);
            });
            KillSwitch::OnChanged([box = QPointer<QCheckBox>(box)] {
                if (box && box->isChecked() != KillSwitch::Enabled()) box->setChecked(KillSwitch::Enabled());
            });
            s.killRow = makeToggleRow(modesCard, box);
            s.killRow->hide();
            s.toggleRows << s.killRow;
            toggles->addWidget(s.killRow);
            KillSwitch::Install();
        }
        if (QAction *consent = Shadowlos::Journal::ConsentAction()) {
            auto *box = new QCheckBox(QStringLiteral("Улучшение обхода (отправлять отчёты о блокировках)"), modesCard);
            box->setObjectName(QStringLiteral("slImproveToggle"));
            box->setToolTip(consent->text());
            box->setChecked(consent->isChecked());
            QObject::connect(box, &QCheckBox::toggled, consent, [consent](bool on) {
                if (consent->isChecked() != on) consent->setChecked(on);
            });
            QObject::connect(consent, &QAction::toggled, box, [box](bool on) {
                if (box->isChecked() != on) box->setChecked(on);
            });
            s.improveRow = makeToggleRow(modesCard, box);
            s.toggleRows << s.improveRow;
            toggles->addWidget(s.improveRow);
        }
        toggles->addStretch(1);
        modesLayout->addLayout(toggles);
        for (QLabel *label : modesCard->findChildren<QLabel *>()) {
            if (label->property("slRole").toString() == QLatin1String("toggleLabel")) s.toggleLabels << label;
        }
        actionsRow->addWidget(modesCard);

        // Status card, in place of upstream's data view text. The data view stays (hidden): its
        // links and setHtml calls keep working, and the card reads the same panels.
        ui->horizontalLayout_2->removeWidget(ui->data_view);
        ui->data_view->setParent(central);
        ui->data_view->hide();
        auto *status = new StatusCard(central, ui);
        s.status = status;
        actionsRow->addWidget(status, 1);
        root->addLayout(actionsRow);

        // Минимальный: «Вид: Минимальный · Обычный · Продвинутый», centred under the cards.
        s.viewLine = makeViewLine(central, [](View picked) { applyView(picked, true); });
        s.viewLine->hide();
        root->addWidget(s.viewLine);

        // Profile tabs over the Logs / Connections / Graph tabs, as before.
        ui->verticalLayout_3->removeWidget(ui->splitter);
        root->addWidget(ui->splitter, 1);
        // Takes the splitter's room in the minimal view, so the row keeps its height.
        auto *filler = new QWidget(central);
        filler->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Expanding);
        filler->hide();
        s.filler = filler;
        root->addWidget(filler, 1);

        // Bottom bar, left: the version, «Улучшение обхода [switch]» and, while it
        // is on, the blocking badge and region · provider · network (or a hint while it is off).
        // Right: the routing switch and, in Продвинутый, the traffic speed.
        auto *bottomBar = makeCard(central, "slBottomBar");
        s.bottomBar = bottomBar;
        bottomBar->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
        bottomBar->setFixedHeight(48);
        auto *barLayout = new QHBoxLayout(bottomBar);
        barLayout->setContentsMargins(16, 0, 6, 0);
        barLayout->setSpacing(12);
        const auto separator = [bottomBar] {
            auto *line = new QFrame(bottomBar);
            line->setObjectName(QStringLiteral("slSep"));
            line->setFixedSize(1, 20);
            return line;
        };
        Corner &corners = makeCorners(status);
        // Digits of one width, so the seconds do not move the minutes.
        corners.stopwatch->setFont(Shadowlos::Look::font(13, 400, true));
        status->setStopwatch(corners.stopwatch);
        barLayout->addWidget(corners.version);
        s.improveSep = separator();
        s.improveSep->hide();
        barLayout->addWidget(s.improveSep);
        if (QAction *consent = Shadowlos::Journal::ConsentAction()) {
            // The same setting as Продвинутый's toggle (and, in dev, the journal consent in Утилиты).
            auto *label = new QLabel(QStringLiteral("Улучшение обхода"), bottomBar);
            label->setObjectName(QStringLiteral("slImproveLabel"));
            label->setProperty("slRole", "improveLabel");
            label->setToolTip(consent->text());
            label->hide();
            auto *sw = new QuietSwitch(bottomBar);
            sw->setObjectName(QStringLiteral("slImproveSwitch"));
            sw->setAccessibleName(QStringLiteral("Улучшение обхода"));
            sw->setToolTip(consent->text());
            sw->hide();
            QObject::connect(sw, &QAbstractButton::clicked, consent, [consent] { consent->setChecked(!consent->isChecked()); });
            auto *hint = new ElideLabel(bottomBar, "improveHint");
            hint->setObjectName(QStringLiteral("slImproveHint"));
            hint->setFullText(QStringLiteral("Включите, чтобы видеть тип блокировок и ваш регион"));
            // Never wider than its text, and the first to get room (the stretch after it takes
            // what is left): it is cut only when the bar is really short.
            hint->setSnug(true);
            hint->hide();
            QObject::connect(consent, &QAction::toggled, bottomBar, [] { syncImprove(); });
            barLayout->addWidget(label);
            barLayout->addWidget(sw, 0, Qt::AlignVCenter);
            barLayout->addWidget(hint, 100);
            s.improveLabel = label;
            s.improveSwitch = sw;
            s.improveHint = hint;
            s.badgeSep = separator();
            s.badgeSep->hide();
            barLayout->addWidget(s.badgeSep);
        }
        if (QWidget *badge = Shadowlos::Journal::MakeBlockingBadge(bottomBar)) {
            badge->hide();
            barLayout->addWidget(badge, 0, Qt::AlignVCenter);
            s.badge = badge;
        }
        barLayout->addStretch(1);
        barLayout->addWidget(Shadowlos::Routing::MakeSwitch(bottomBar));
        s.speedSep = separator();
        barLayout->addWidget(s.speedSep);
        // The status labels: running and inbound stay (hidden) for upstream's code; the speed
        // shows in Продвинутый.
        for (QLabel *label : {ui->label_running, ui->label_inbound, ui->label_speed}) {
            ui->horizontalLayout->removeWidget(label);
            label->setProperty("slRole", "status");
            label->setWordWrap(false);
            repolish(label);
        }
        ui->label_running->setParent(central);
        ui->label_running->hide();
        ui->label_inbound->setParent(central);
        ui->label_inbound->hide();
        // As wide as a typical reading, so the window does not grow while the numbers change.
        ui->label_speed->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
        ui->label_speed->setContentsMargins(0, 0, 10, 0);
        barLayout->addWidget(ui->label_speed);
        root->addWidget(bottomBar);

        wideWatch() = new WideWatch(central);

        // Every widget uic made has been moved into `central`; this deletes the empty old
        // container and its layouts, so drop the pointers to them.
        window->setCentralWidget(central);
        ui->centralwidget = central;
        ui->verticalLayout_3 = nullptr;
        ui->horizontalLayout_2 = nullptr;
        ui->verticalLayout_4 = nullptr;
        ui->horizontalLayout = nullptr;
        ui->verticalSpacer_modes_top = nullptr;
        ui->verticalSpacer_modes_bottom = nullptr;

        Shadowlos::Table::Install(ui->profilesTableView);

        QObject::connect(themeManager(), &ThemeManager::themeChanged, window, [ui] {
            applyCaptionToVisibleWindows();
            // The list changes painter with the theme.
            if (shell().applied) applySimpleView(ui);
        });

        // After MainWindow's constructor, which sets these up later than this runs (and
        // restores the saved window size).
        QTimer::singleShot(0, window, [window, ui] {
            // MainWindow sizes the start button to the menu buttons' height; the views size it.
            ui->toolButton_program->removeEventFilter(window);

            if (auto *filter = qobject_cast<QToolButton *>(ui->tabWidget->cornerWidget(Qt::TopRightCorner))) {
                filter->setObjectName(QStringLiteral("slFilterButton"));
                filter->setIcon(icon("filter"));
                filter->setIconSize(QSize(18, 18));
                filter->setCursor(Qt::PointingHandCursor);
                repolish(filter);
                // The tab widget gives its corner the button's size hint, which the sheet makes
                // 36 px (#slFilterButton); it placed the corner at the stock size: place it again.
                QCoreApplication::postEvent(ui->tabWidget, new QEvent(QEvent::LayoutRequest));
            }

            Shadowlos::ImportStaticProfilesIfEmpty();
            new ColumnFitter(ui);
            // Dev screenshots may ask for a view without saving it.
            View view = shell().view;
            if (demoHas("minimal")) view = View::Minimal;
            else if (demoHas("normal")) view = View::Normal;
            else if (demoHas("advanced")) view = View::Advanced;
            applyView(view, false);
            // The saved size once more: MainWindow restored it against the minimum of the row as
            // the .ui lays it out (every part shown), which is wider than a full view's own.
            if (view != View::Minimal && !window->isMaximized() && !window->isFullScreen()) {
                const auto *settings = Configs::dataManager->settingsRepo.get();
                const QStringList saved = settings->mw_size.split(QLatin1Char('x'));
                const QSize want = saved.size() == 2 ? QSize(saved[0].toInt(), saved[1].toInt()) : QSize();
                // A size saved in Минимальный is not a full view's (applyView restored that one).
                if (want.width() >= 700 && want.height() > 0 && want.width() < window->width()) {
                    window->resize(want.expandedTo(window->minimumSize()));
                } else if (settings->mw_size.isEmpty() && settings->mainWindowGeometry.isEmpty()) {
                    // A first start: nothing is saved yet. The place stays the system's unless
                    // the window would hang off the screen (a window not shown yet, started in
                    // the tray, has no place to keep).
                    window->resize(defaultFullSize(window));
                    if (window->isVisible()) keepOnScreen(window);
                    qDebug().noquote() << "[layout] first start:" << window->size();
                }
            }
            // Until the user moves the handle, the list gets three parts of the height and the
            // logs two, as designed (equal halves left the list six rows at the default size).
            // The splitter keeps the shares while the lower pane is hidden (Обычный) and saves
            // them on exit, so they also hold when Продвинутый is opened later.
            if (Configs::dataManager->settingsRepo->splitter_state.isEmpty()) ui->splitter->setSizes({300, 200});
            installStartupLatencyTest(window, ui);
            installCheckHint(ui);
            installLogPause(ui);
            if (demoHas("max")) {
                // The primary screen's whole work area, once the test has put the window on screen
                // (moving a minimized window to another screen spoils its restore).
                auto *poll = new QTimer(window);
                poll->setInterval(200);
                QObject::connect(poll, &QTimer::timeout, window, [window, poll] {
                    if (!window->isVisible() || window->isMinimized()) return;
                    poll->stop();
                    poll->deleteLater();
                    QScreen *screen = QGuiApplication::primaryScreen();
                    if (screen == nullptr) return;
                    const QRect frame = window->frameGeometry(), inner = window->geometry();
                    const QMargins edge(inner.left() - frame.left(), inner.top() - frame.top(),
                                        frame.right() - inner.right(), frame.bottom() - inner.bottom());
                    window->setGeometry(screen->availableGeometry().marginsRemoved(edge));
                });
                poll->start();
            } else if (demoHas("min")) {
                QTimer::singleShot(800, window, [window] { window->resize(window->minimumSize()); });
            }
            installDemoPopups(window, ui);

            applyCaptionToVisibleWindows();
        });
    }

} // namespace Shadowlos::Chrome
