#include "include/ui/shadowlos/ShadowlosSheet.hpp"

#include <QDialog>
#include <QEvent>
#include <QFrame>
#include <QGuiApplication>
#include <QPushButton>
#include <QScreen>
#include <QTimer>
#include <QVBoxLayout>
#include <QWidget>

namespace Shadowlos::Sheet {

    namespace {

        // The library's tokens (ShadowlosLook.hpp): the card on s1, its boxes and plain buttons
        // on s2, text t1 and t2, the filled button on the accent's fill. A button's border has
        // its fill's colour until the keyboard is on it: the sheet style paints a fill only
        // up to the middle of a round border, so a see-through one would show as a gap.
        const char *kRules = R"(
            QFrame#slSheetCard { background: #121519; border: none; border-radius: 32px; }
            QLabel { background: transparent; color: #8792A1; font-size: 15px; }
            QLabel[slRole="sheetTitle"] { color: #EFF2F5; font-size: 20px; font-weight: 500; }
            QLabel[slRole="sheetText"] { color: #EFF2F5; font-size: 15px; }
            QLabel[slRole="sheetNote"] { color: #8792A1; font-size: 13px; }
            QFrame[slRole="sheetBox"] { background: #1A1E23; border: none; border-radius: 16px; }
            QFrame[slRole="sheetLine"] { background: #2F343D; border: none; }
            QPushButton[slRole="sheetButton"] {
                background: #1A1E23; color: #EFF2F5; border: 2px solid #1A1E23; border-radius: 20px;
                min-height: 52px; max-height: 52px; padding: 0px 14px; font-size: 17px; font-weight: 500;
            }
            QPushButton[slRole="sheetButton"]:hover { background: #23282F; border-color: #23282F; }
            QPushButton[slRole="sheetButton"]:pressed { background: #2F343D; border-color: #2F343D; }
            QPushButton[slRole="sheetButton"]:focus { border-color: #3399FF; }
            QPushButton[slRole="sheetButton"][slAccent="true"] { background: #0080FF; border-color: #0080FF; color: #FFFFFF; }
            QPushButton[slRole="sheetButton"][slAccent="true"]:hover { background: #1A8CFF; border-color: #1A8CFF; }
            QPushButton[slRole="sheetButton"][slAccent="true"]:pressed { background: #0073E6; border-color: #0073E6; }
            QPushButton[slRole="sheetButton"][slAccent="true"]:focus { border-color: #99CCFF; }
        )";

        constexpr int kWidth = 520;
        // A sheet stays this far inside its screen (both sides together).
        constexpr int kScreenGap = 32;

        // The dimmed main window; follows its size.
        class Shade final : public QWidget {
        public:
            explicit Shade(QWidget *window) : QWidget(window) {
                setAttribute(Qt::WA_StyledBackground, true);
                setStyleSheet(QStringLiteral("background: rgba(0, 0, 0, 150);"));
                setGeometry(window->rect());
                window->installEventFilter(this);
                raise();
                show();
            }

        protected:
            bool eventFilter(QObject *watched, QEvent *event) override {
                if (event->type() == QEvent::Resize && watched == parentWidget()) setGeometry(parentWidget()->rect());
                return false;
            }
        };

        // Keeps a sheet as tall as its contents ask for at the card's width, and in its place.
        // The first size is measured before the sheet's rules have given the labels their
        // fonts, and a window's own minimum knows nothing of wrapped text: left alone, the
        // sheet stays too short and squeezes its rows.
        class Fitter final : public QObject {
        public:
            explicit Fitter(QDialog *dialog) : QObject(dialog), m_dialog(dialog) { dialog->installEventFilter(this); }

        protected:
            bool eventFilter(QObject *, QEvent *event) override {
                if ((event->type() == QEvent::LayoutRequest || event->type() == QEvent::Show) && !m_pending) {
                    m_pending = true;
                    QTimer::singleShot(0, this, [this] {
                        m_pending = false;
                        Place(m_dialog);
                    });
                }
                return false;
            }

        private:
            QDialog *m_dialog;
            bool m_pending = false;
        };

    } // namespace

    Qt::WindowFlags Flags() {
        return Qt::Dialog | Qt::FramelessWindowHint;
    }

    QVBoxLayout *Install(QDialog *dialog, const QString &extraRules) {
        dialog->setAttribute(Qt::WA_TranslucentBackground, true);
        dialog->setStyleSheet(QLatin1String(kRules) + extraRules);
        auto *outer = new QVBoxLayout(dialog);
        outer->setContentsMargins(0, 0, 0, 0);
        auto *card = new QFrame(dialog);
        card->setObjectName(QStringLiteral("slSheetCard"));
        card->setFrameShape(QFrame::NoFrame);
        card->setFixedWidth(kWidth);
        // The keyboard starts on the card, not on a button.
        card->setFocusPolicy(Qt::StrongFocus);
        card->setFocus();
        outer->addWidget(card);
        auto *column = new QVBoxLayout(card);
        column->setContentsMargins(24, 24, 24, 24);
        column->setSpacing(16);
        new Fitter(dialog);
        return column;
    }

    QPushButton *MakeButton(const QString &text, bool accent, QWidget *parent) {
        auto *button = new QPushButton(text, parent);
        button->setProperty("slRole", "sheetButton");
        button->setProperty("slAccent", accent);
        button->setCursor(Qt::PointingHandCursor);
        button->setFocusPolicy(Qt::TabFocus);
        button->setAutoDefault(false);
        button->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        return button;
    }

    void Dim(QDialog *dialog) {
        QWidget *window = dialog->parentWidget() != nullptr ? dialog->parentWidget()->window() : nullptr;
        if (window == nullptr || !window->isVisible() || window->isMinimized()) return;
        auto *shade = new Shade(window);
        QObject::connect(dialog, &QObject::destroyed, shade, [shade] { shade->deleteLater(); });
        // A sheet that is closed but not yet deleted (exec() on the stack) dims nothing.
        QObject::connect(dialog, &QDialog::finished, shade, [shade] { shade->hide(); });
    }

    int RoomBelow(const QDialog *dialog, int height) {
        const QWidget *window = dialog->parentWidget() != nullptr ? dialog->parentWidget()->window() : nullptr;
        const QScreen *screen = window != nullptr ? window->screen() : QGuiApplication::primaryScreen();
        return screen != nullptr ? screen->availableGeometry().height() - kScreenGap - height : 0;
    }

    void Place(QDialog *dialog) {
        QWidget *window = dialog->parentWidget() != nullptr ? dialog->parentWidget()->window() : nullptr;
        const QScreen *screen = window != nullptr ? window->screen() : QGuiApplication::primaryScreen();
        if (screen == nullptr) return;
        const QRect area = screen->availableGeometry();
        // The height the card's wrapped texts ask for at its width. Not adjustSize(): that one
        // stops at two thirds of the screen, which a tall sheet on a small screen is over.
        dialog->ensurePolished();
        QSize size = dialog->sizeHint();
        if (QLayout *layout = dialog->layout()) {
            layout->activate();
            size = layout->sizeHint();
            if (layout->hasHeightForWidth()) size.setHeight(layout->totalHeightForWidth(size.width()));
        }
        size = size.boundedTo(area.size() - QSize(kScreenGap, kScreenGap)).expandedTo(dialog->minimumSize());
        if (dialog->size() != size) dialog->resize(size);
        QRect r(QPoint(0, 0), dialog->size());
        r.moveCenter(window != nullptr && window->isVisible() ? window->frameGeometry().center() : area.center());
        r.moveLeft(qBound(area.left(), r.left(), qMax(area.left(), area.right() - r.width())));
        r.moveTop(qBound(area.top(), r.top(), qMax(area.top(), area.bottom() - r.height())));
        dialog->move(r.topLeft());
    }

} // namespace Shadowlos::Sheet
