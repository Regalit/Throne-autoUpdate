#include "include/ui/shadowlos/ShadowlosJournal.hpp"

#include "include/database/DatabaseManager.h"
#include "include/database/SettingsRepo.h"
#include "include/global/Logger.hpp"
#include "include/ui/shadowlos/ShadowlosChrome.hpp"
#include "include/ui/shadowlos/ShadowlosLook.hpp"
#include "include/ui/shadowlos/ShadowlosSheet.hpp"

#include <QAction>
#include <QDialog>
#include <QEvent>
#include <QFile>
#include <QFrame>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QPointer>
#include <QPushButton>
#include <QRegularExpression>
#include <QScreen>
#include <QScrollArea>
#include <QStyle>
#include <QTextBrowser>
#include <QTimer>
#include <QVBoxLayout>
#include <QWidget>

// The first-launch consent window (lead 0545Z, 0550Z, 0555Z; text: team/mockups/consent/
// consent-text.html, word for word). Both builds.
//
// When: only in Обычный or Продвинутый, never in Минимальный; once per app version until the
// user says «Да» (then never again). «Нет» is asked again after an update, once. The window is
// modal and has no other way out: Esc and Alt+F4 do nothing, a button must be pressed (an app
// quit with it open is no answer, asked again at the next launch). «Да» looks primary but is not
// the default button, focus starts on nothing, and both buttons ignore input for the first
// second, so no key or click meant for something else can answer it.
// The answer sets the «Улучшение обхода» switch; turning the switch on later counts as «Да».
// Until a «Да», ConsentOn() is false: nothing is collected or sent. While the window is open,
// geo and the census may look (ConsentPreview) so it can show what the user gets; that sends
// nothing to our telemetry.
namespace Shadowlos::Journal {

    namespace {

        // ── the rules (pure) ─────────────────────────────────────────────────

        constexpr int kNever = 0, kYes = 1, kNo = 2;

        // Whether to show the window now.
        bool shouldAsk(int consent, const QString &answeredVersion, const QString &version, bool fullView, bool askedThisRun) {
            return fullView && !askedThisRun && consent != kYes && answeredVersion != version;
        }

        // What counts as consent for collecting and sending (ShadowlosTelemetry.cpp ConsentOn).
        bool consentCounts(int consent, int switchOn) {
            return consent == kYes && switchOn != 0;
        }

        struct Stored {
            int consent = kNever;
            int switchOn = 0;
            QString version;
        };

        void answer(Stored &s, bool yes, const QString &version) {
            s.consent = yes ? kYes : kNo;
            s.switchOn = yes ? 1 : 0;
            s.version = version;
        }

        // The switch turned on in the bottom bar (or Продвинутый's toggle): «Да» from now on.
        void switchedOn(Stored &s) {
            s.switchOn = 1;
            s.consent = kYes;
        }

        // ── the window ───────────────────────────────────────────────────────

        // The window is the design library's sheet (ShadowlosSheet.cpp); these are the parts
        // only it has, in the library's tokens.
        const char *kSheet = R"(
            QLabel[slRole="name"] { color: #EFF2F5; font-size: 15px; }
            QLabel[slRole="value"] { color: #8792A1; font-size: 15px; }
            QLabel#slConsentDot { border-radius: 3px; background: transparent; }
            QLabel#slConsentDot[slLevel="ok"] { background: #66D68B; }
            QLabel#slConsentDot[slLevel="warn"] { background: #FFCD57; }
            QLabel#slConsentDot[slLevel="bad"] { background: #FF6B72; }
            QPushButton#slConsentPolicy { color: #8792A1; font-size: 13px; border: none; background: transparent; padding: 0; text-decoration: underline; }
            QPushButton#slConsentPolicy:hover, QPushButton#slConsentPolicy:focus { color: #EFF2F5; }
            QScrollArea#slConsentBoxArea, QScrollArea#slConsentBoxArea > QWidget > QWidget { background: transparent; border: none; }
        )";

        // consent-text.html, the box under «Какие данные мы собираем».
        QString boxHtml() {
            const QString li = QStringLiteral("<li style=\"margin-bottom:6px\"><span style=\"color:#EFF2F5\">%1</span>%2</li>");
            const auto ex = [](const char *text) {
                return QStringLiteral("<br><span style=\"color:#8792A1;font-size:12px\">") + QString::fromUtf8(text) + QStringLiteral("</span>");
            };
            const QString ul = QStringLiteral("<ul style=\"margin:0 0 6px 0;-qt-list-indent:1\">");
            const QString h3 = QStringLiteral("<p style=\"color:#EFF2F5;font-weight:500;margin:4px 0\">%1</p>");
            QString html = QStringLiteral("<div style=\"font-size:13px;color:#EFF2F5\">");
            html += h3.arg(QStringLiteral("Что отправляется и зачем")) + ul;
            html += li.arg(QStringLiteral("Сервисы из списка режима «Удобный» (сайты и приложения), которые у вас не открылись."),
                           ex("Проверяем, не блокирует ли их само включение VPN, и настраиваем по ним режим «Удобный»."));
            html += li.arg(QStringLiteral("Регион, провайдер, тип сети и тип блокировок в вашей сети."),
                           ex("Блокировки отличаются по регионам и провайдерам, так мы подстраиваем обход под ваш регион."));
            html += li.arg(QStringLiteral("Ошибки приложения: сбои и неудачные подключения."),
                           ex("Находим, что мешает подключению, и улучшаем приложение."));
            html += QStringLiteral("</ul>") + h3.arg(QStringLiteral("Что не отправляется")) + ul;
            html += QStringLiteral("<li style=\"margin-bottom:6px\">Ваш IP‑адрес</li>");
            html += QStringLiteral("<li style=\"margin-bottom:6px\">Какими сайтами и приложениями вы пользуетесь и что в них делаете</li>");
            html += QStringLiteral("<li style=\"margin-bottom:6px\">Имя, контакты, переписка и другие личные данные") +
                    ex("У нас и так нет к этому доступа: всё зашифровано. Пишем на всякий случай, чтобы вы не волновались.") +
                    QStringLiteral("</li></ul>");
            html += QStringLiteral("<p style=\"color:#8792A1;font-size:12px;margin:0\">Данные отправляются анонимно, раз в день.</p></div>");
            return html;
        }

        // ── the privacy policy ───────────────────────────────────────────────

        // The bundled text (res/shadowlos/privacy-policy-ru.md); "" if missing.
        QString policyText() {
            QFile f(QStringLiteral(":/shadowlos/privacy-policy-ru.md"));
            if (!f.open(QIODevice::ReadOnly)) return {};
            return QString::fromUtf8(f.readAll());
        }

        // The policy's markdown as simple rich text: "#", "##", "- " lists, **bold**, paragraphs.
        QString policyHtml(const QString &markdown) {
            static const QRegularExpression bold(QStringLiteral("\\*\\*(.+?)\\*\\*"));
            const auto inlineHtml = [](const QString &text) {
                QString t = text.toHtmlEscaped();
                t.replace(bold, QStringLiteral("<span style=\"color:#EFF2F5;font-weight:500\">\\1</span>"));
                return t;
            };
            QString html = QStringLiteral("<div style=\"font-size:14px;color:#8792A1\">");
            bool inList = false;
            const auto closeList = [&html, &inList] {
                if (inList) html += QStringLiteral("</ul>");
                inList = false;
            };
            for (QString line : markdown.split(QLatin1Char('\n'))) {
                line = line.trimmed();
                if (line.isEmpty()) {
                    closeList();
                } else if (line.startsWith(QLatin1String("## "))) {
                    closeList();
                    html += QStringLiteral("<p style=\"color:#EFF2F5;font-size:15px;font-weight:500;margin:16px 0 6px 0\">%1</p>")
                                .arg(inlineHtml(line.mid(3)));
                } else if (line.startsWith(QLatin1String("# "))) {
                    closeList();
                    html += QStringLiteral("<p style=\"color:#EFF2F5;font-size:20px;font-weight:500;margin:0 0 10px 0\">%1</p>")
                                .arg(inlineHtml(line.mid(2)));
                } else if (line.startsWith(QLatin1String("- "))) {
                    if (!inList) html += QStringLiteral("<ul style=\"margin:0 0 8px 0;-qt-list-indent:1\">");
                    inList = true;
                    html += QStringLiteral("<li style=\"margin-bottom:4px\">%1</li>").arg(inlineHtml(line.mid(2)));
                } else {
                    closeList();
                    html += QStringLiteral("<p style=\"margin:0 0 8px 0\">%1</p>").arg(inlineHtml(line));
                }
            }
            closeList();
            return html + QStringLiteral("</div>");
        }

        const char *kPolicySheet = R"(
            QFrame#slPolicyCard { background: #121519; border: 1px solid #2F343D; border-radius: 32px; }
            QTextBrowser#slPolicyText { background: transparent; border: none; color: #8792A1; }
            QPushButton#slPolicyClose { border: none; border-radius: 16px; padding: 12px 28px; font-weight: 500; font-size: 15px; background: #1A1E23; color: #EFF2F5; }
            QPushButton#slPolicyClose:hover { background: #23282F; }
            QPushButton#slPolicyClose:pressed { background: #2F343D; }
        )";

        // Read-only and scrollable; «Закрыть» (or Esc) closes it. Window-modal over its parent.
        class PolicyDialog : public QDialog {
        public:
            explicit PolicyDialog(QWidget *parent) : QDialog(parent, Qt::Dialog | Qt::FramelessWindowHint) {
                setAttribute(Qt::WA_TranslucentBackground, true);
                setAttribute(Qt::WA_DeleteOnClose, true);
                setWindowModality(Qt::WindowModal);
                setWindowTitle(QStringLiteral("Политика конфиденциальности"));
                setStyleSheet(QLatin1String(kPolicySheet));
                auto *outer = new QVBoxLayout(this);
                outer->setContentsMargins(0, 0, 0, 0);
                auto *card = new QFrame(this);
                card->setObjectName(QStringLiteral("slPolicyCard"));
                outer->addWidget(card);
                auto *v = new QVBoxLayout(card);
                v->setContentsMargins(24, 24, 16, 20);
                v->setSpacing(12);
                auto *text = new QTextBrowser(card);
                text->setObjectName(QStringLiteral("slPolicyText"));
                text->setAccessibleName(windowTitle());
                text->setOpenLinks(false);
                text->setOpenExternalLinks(false);
                text->setFrameShape(QFrame::NoFrame);
                text->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
                text->setHtml(policyHtml(policyText()));
                v->addWidget(text, 1);
                auto *close = new QPushButton(QStringLiteral("Закрыть"), card);
                close->setObjectName(QStringLiteral("slPolicyClose"));
                close->setCursor(Qt::PointingHandCursor);
                close->setDefault(false);
                close->setAutoDefault(false);
                auto *row = new QHBoxLayout();
                row->setContentsMargins(0, 0, 8, 0);
                row->addStretch(1);
                row->addWidget(close);
                v->addLayout(row);
                connect(close, &QPushButton::clicked, this, &QDialog::reject);
            }

            // 560x600 at most, centred over the parent's window, kept on its screen.
            void place() {
                QWidget *w = parentWidget() != nullptr ? parentWidget()->window() : nullptr;
                const QScreen *screen = w != nullptr ? w->screen() : QGuiApplication::primaryScreen();
                const QRect area = screen != nullptr ? screen->availableGeometry() : QRect(0, 0, 1280, 800);
                QRect r(0, 0, qMin(560, area.width() - 32), qMin(600, area.height() - 32));
                r.moveCenter(w != nullptr ? w->frameGeometry().center() : area.center());
                r.moveLeft(qBound(area.left(), r.left(), qMax(area.left(), area.right() - r.width())));
                r.moveTop(qBound(area.top(), r.top(), qMax(area.top(), area.bottom() - r.height())));
                setGeometry(r);
            }
        };

        // «Какие данные мы собираем»: the library's text link with its chevron, down while the
        // list is closed and up while it is open.
        class MoreLink final : public QPushButton {
        public:
            explicit MoreLink(QWidget *parent) : QPushButton(parent) {
                setText(QStringLiteral("Какие данные мы собираем"));
                setAccessibleName(text());
                setCursor(Qt::PointingHandCursor);
                setAutoDefault(false);
                setFlat(true);
                setFocusPolicy(Qt::TabFocus);
                setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
            }

            void setOpen(bool open) {
                m_open = open;
                update();
            }

            QSize sizeHint() const override {
                const QFontMetrics fm(Shadowlos::Look::font(15, 500));
                return {fm.horizontalAdvance(text()) + kGap + kChevron, qMax(20, fm.height())};
            }

            QSize minimumSizeHint() const override { return sizeHint(); }

        protected:
            void paintEvent(QPaintEvent *) override {
                namespace L = Shadowlos::Look;
                QPainter p(this);
                p.setRenderHint(QPainter::Antialiasing, true);
                const QFont font = L::font(15, 500);
                const QColor color = L::color(L::Accent);
                p.setFont(font);
                p.setPen(color);
                const int textWidth = QFontMetrics(font).horizontalAdvance(text());
                p.drawText(QRect(0, 0, textWidth, height()), Qt::AlignLeft | Qt::AlignVCenter | Qt::TextSingleLine, text());
                if (hasFocus() || underMouse()) {
                    const int y = (height() + QFontMetrics(font).ascent()) / 2 + 1;
                    p.setPen(QPen(color, 1));
                    p.drawLine(QPointF(0, y + 0.5), QPointF(textWidth, y + 0.5));
                }
                // The library's chevron_right_16 turned down (up while open): a 16-unit box.
                const QRectF box(textWidth + kGap, (height() - kChevron) / 2.0, kChevron, kChevron);
                QPainterPath chevron;
                if (m_open) {
                    chevron.moveTo(box.left() + 2.83, box.top() + 9.92);
                    chevron.lineTo(box.left() + 8, box.top() + 4.75);
                    chevron.lineTo(box.left() + 13.17, box.top() + 9.92);
                } else {
                    chevron.moveTo(box.left() + 2.83, box.top() + 6.08);
                    chevron.lineTo(box.left() + 8, box.top() + 11.25);
                    chevron.lineTo(box.left() + 13.17, box.top() + 6.08);
                }
                p.setPen(QPen(color, 1.66, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
                p.setBrush(Qt::NoBrush);
                p.drawPath(chevron);
            }

            void enterEvent(QEnterEvent *event) override {
                QPushButton::enterEvent(event);
                update();
            }

            void leaveEvent(QEvent *event) override {
                QPushButton::leaveEvent(event);
                update();
            }

        private:
            static constexpr int kGap = 4, kChevron = 16;
            bool m_open = false;
        };

        class ConsentDialog : public QDialog {
        public:
            ConsentDialog(QWidget *window, std::function<void(bool yes)> answered)
                : QDialog(window, Shadowlos::Sheet::Flags()), answered_(std::move(answered)) {
                setAttribute(Qt::WA_DeleteOnClose, true);
                setWindowModality(Qt::WindowModal);
                setWindowTitle(QStringLiteral("Помогите улучшить обход блокировок"));
                // The library's sheet: the title, the lead, what the user gets, the list of what
                // is sent, the two buttons and the notes, 16 px apart.
                auto *v = Shadowlos::Sheet::Install(this, QLatin1String(kSheet));
                QWidget *card = v->parentWidget();

                auto *title = new QLabel(QStringLiteral("Помогите улучшить обход блокировок"), card);
                title->setObjectName(QStringLiteral("slConsentTitle"));
                title->setProperty("slRole", "sheetTitle");
                v->addWidget(title);
                auto *lead = new QLabel(QStringLiteral("Разрешите отправлять анонимные данные о сервисах, которые у вас не открываются, и об ошибках. "
                                                       "По ним мы настраиваем режим «Удобный» и улучшаем обход для вашего региона."), card);
                lead->setWordWrap(true);
                v->addWidget(lead);

                // «Взамен вы увидите в приложении»: three rows, a hairline between them.
                auto *gets = new QFrame(card);
                gets->setObjectName(QStringLiteral("slConsentGets"));
                gets->setProperty("slRole", "sheetBox");
                auto *g = new QVBoxLayout(gets);
                g->setContentsMargins(16, 12, 16, 0);
                g->setSpacing(0);
                auto *getsTitle = new QLabel(QStringLiteral("Взамен вы увидите в приложении:"), gets);
                getsTitle->setObjectName(QStringLiteral("slConsentGetsTitle"));
                getsTitle->setProperty("slRole", "sheetNote");
                g->addWidget(getsTitle);
                const auto row = [gets, g](const QString &name, QLabel **value, QLabel **dot) {
                    // A hairline above every row but the first (the caption is the layout's first item).
                    if (g->count() > 1) {
                        auto *hairline = new QFrame(gets);
                        hairline->setProperty("slRole", "sheetLine");
                        hairline->setFixedHeight(1);
                        g->addWidget(hairline);
                    }
                    auto *line = new QHBoxLayout();
                    line->setContentsMargins(0, 12, 0, 12);
                    line->setSpacing(0);
                    auto *n = new QLabel(name, gets);
                    n->setProperty("slRole", "name");
                    line->addWidget(n);
                    line->addSpacing(12);
                    line->addStretch(1);
                    if (dot != nullptr) {
                        *dot = new QLabel(gets);
                        (*dot)->setObjectName(QStringLiteral("slConsentDot"));
                        (*dot)->setFixedSize(6, 6);
                        (*dot)->hide();
                        line->addWidget(*dot, 0, Qt::AlignVCenter);
                        line->addSpacing(8);
                    }
                    *value = new QLabel(gets);
                    (*value)->setProperty("slRole", "value");
                    line->addWidget(*value);
                    g->addLayout(line);
                };
                row(QStringLiteral("Регион"), &region_, nullptr);
                row(QStringLiteral("Провайдер"), &provider_, nullptr);
                row(QStringLiteral("Блокировки в вашей сети"), &blocking_, &dot_);
                v->addWidget(gets);

                more_ = new MoreLink(card);
                more_->setObjectName(QStringLiteral("slConsentMore"));
                v->addWidget(more_, 0, Qt::AlignLeft);
                box_ = new QFrame(card);
                box_->setObjectName(QStringLiteral("slConsentBox"));
                box_->setProperty("slRole", "sheetBox");
                auto *b = new QVBoxLayout(box_);
                b->setContentsMargins(16, 12, kBoxRight, 12);
                // In an area of its own: on a small screen the list scrolls, the buttons stay.
                boxText_ = new QLabel(boxHtml());
                boxText_->setTextFormat(Qt::RichText);
                boxText_->setWordWrap(true);
                boxText_->setAlignment(Qt::AlignLeft | Qt::AlignTop);
                boxText_->setContentsMargins(0, 0, 12, 0);
                boxArea_ = new QScrollArea(box_);
                boxArea_->setObjectName(QStringLiteral("slConsentBoxArea"));
                boxArea_->setFrameShape(QFrame::NoFrame);
                boxArea_->setWidgetResizable(true);
                boxArea_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
                boxArea_->setWidget(boxText_);
                b->addWidget(boxArea_);
                box_->hide();
                v->addWidget(box_);
                setMore(false);
                connect(more_, &QPushButton::clicked, this, [this] { setMore(box_->isHidden()); });

                v->addSpacing(8);
                auto *buttons = new QHBoxLayout();
                buttons->setSpacing(8);
                auto *no = Shadowlos::Sheet::MakeButton(QStringLiteral("Нет"), false, card);
                no->setObjectName(QStringLiteral("slConsentNo"));
                // Primary in look only: never the default, so Enter answers nothing.
                auto *yes = Shadowlos::Sheet::MakeButton(QStringLiteral("Да, разрешить"), true, card);
                yes->setObjectName(QStringLiteral("slConsentYes"));
                yes->setDefault(false);
                buttons->addWidget(no, 1);
                buttons->addWidget(yes, 1);
                v->addLayout(buttons);
                auto *notes = new QVBoxLayout();
                notes->setSpacing(4);
                auto *note = new QLabel(QStringLiteral("Можно изменить позже в «Улучшение обхода»"), card);
                note->setObjectName(QStringLiteral("slConsentNote"));
                note->setProperty("slRole", "sheetNote");
                note->setAlignment(Qt::AlignHCenter);
                notes->addWidget(note);
                // The policy: opens on top and answers nothing (not one of the guarded buttons).
                auto *policy = new QPushButton(QStringLiteral("Политика конфиденциальности"), card);
                policy->setObjectName(QStringLiteral("slConsentPolicy"));
                policy->setCursor(Qt::PointingHandCursor);
                policy->setDefault(false);
                policy->setAutoDefault(false);
                policy->setFocusPolicy(Qt::TabFocus);
                notes->addWidget(policy, 0, Qt::AlignHCenter);
                v->addLayout(notes);
                connect(policy, &QPushButton::clicked, this, [this] { ShowPrivacyPolicy(this); });
                connect(no, &QPushButton::clicked, this, [this] { finish(false); });
                connect(yes, &QPushButton::clicked, this, [this] { finish(true); });
                // Nothing answers in the first second (a click or key meant for the window below).
                buttons_ = {no, yes};
                for (QPushButton *b : buttons_) b->setAttribute(Qt::WA_TransparentForMouseEvents, true);
                no->installEventFilter(this);
                yes->installEventFilter(this);
                QTimer::singleShot(1000, this, [this] {
                    armed_ = true;
                    for (QPushButton *b : buttons_) b->setAttribute(Qt::WA_TransparentForMouseEvents, false);
                });

                refresh();
                auto *timer = new QTimer(this);
                timer->setInterval(1000);
                connect(timer, &QTimer::timeout, this, [this] { refresh(); });
                timer->start();
            }

            // Centred over the main window, kept on its screen.
            void place() { Shadowlos::Sheet::Place(this); }

            // Esc and Alt+F4 are no way out: a button must be pressed.
            void reject() override {}

        protected:
            bool eventFilter(QObject *obj, QEvent *event) override {
                // A key on a button in the first second answers nothing.
                if (!armed_ && (event->type() == QEvent::KeyPress || event->type() == QEvent::KeyRelease)) return true;
                return QDialog::eventFilter(obj, event);
            }

        private:
            void setMore(bool open) {
                more_->setOpen(open);
                if (open) {
                    // As tall as the list at the box's width, or as the screen leaves room for.
                    boxText_->ensurePolished();
                    const int closed = layout()->totalHeightForWidth(layout()->sizeHint().width());
                    // The card's 16 px before the box and the box's own 12 px above and below.
                    const int room = Shadowlos::Sheet::RoomBelow(this, closed) - 16 - 2 * 12;
                    // QLabel::heightForWidth takes the label's width, its own margins included.
                    const int width = 520 - 2 * 24 - 16 - kBoxRight;
                    const int needed = boxText_->heightForWidth(width) + 2;
                    const bool scrolls = needed > room;
                    boxArea_->setVerticalScrollBarPolicy(scrolls ? Qt::ScrollBarAlwaysOn : Qt::ScrollBarAlwaysOff);
                    boxArea_->setFixedHeight(scrolls ? qMax(room, 120) : needed);
                }
                box_->setVisible(open);
                place();
            }

            // The list's right margin is small: the scroll bar, when there is one, stands there.
            static constexpr int kBoxRight = 4;

            // What the user gets, from what geo and the census know now.
            void refresh() {
                const QString unknown = QStringLiteral("определяем…");
                const QString region = GeoRegion(), provider = GeoProvider();
                region_->setText(region.isEmpty() ? unknown : region);
                provider_->setText(provider.isEmpty() ? unknown : provider);
                QString level;
                const QString verdict = CensusVerdictNow(&level);
                blocking_->setText(verdict.isEmpty() ? unknown : verdict);
                dot_->setVisible(!verdict.isEmpty());
                if (dot_->property("slLevel").toString() != level) {
                    dot_->setProperty("slLevel", level);
                    dot_->style()->unpolish(dot_);
                    dot_->style()->polish(dot_);
                }
            }

            void finish(bool yes) {
                const auto done = std::move(answered_);
                answered_ = nullptr;
                if (done) done(yes);
                accept();
            }

            std::function<void(bool)> answered_;
            QLabel *region_ = nullptr, *provider_ = nullptr, *blocking_ = nullptr, *dot_ = nullptr;
            MoreLink *more_ = nullptr;
            QFrame *box_ = nullptr;
            QScrollArea *boxArea_ = nullptr;
            QLabel *boxText_ = nullptr;
            QList<QPushButton *> buttons_;
            bool armed_ = false;
        };

        // ── state (UI thread) ────────────────────────────────────────────────

        struct State {
            QPointer<QWidget> window;
            QPointer<QAction> consent;
            QPointer<ConsentDialog> dialog;
            QPointer<QTimer> waitShown;
            bool fullView = false;
            bool askedThisRun = false;
        };

        State &st() {
            static State s;
            return s;
        }

        Configs::SettingsRepo *settings() {
            return Configs::dataManager->settingsRepo.get();
        }

        bool demoConsent() {
            return Shadowlos::Chrome::UiDemo().split(QLatin1Char(',')).contains(QStringLiteral("consent"));
        }

        bool askNow() {
            // Dev: never asked, on by default (ShadowlosTelemetry.cpp Install, Ivan 27.12). The
            // dev screenshots show the window with the «consent» token (never set in prod).
            if (SHADOWLOS_DEV) return !st().askedThisRun && st().fullView && demoConsent();
            const auto *set = settings();
            return shouldAsk(set->shadowlos_consent, set->shadowlos_consent_version, QStringLiteral(NKR_VERSION), st().fullView,
                             st().askedThisRun);
        }

        bool windowShown() {
            QWidget *w = st().window;
            return w != nullptr && w->isVisible() && !w->isMinimized();
        }

        void show() {
            auto &s = st();
            if (s.dialog || !askNow() || !windowShown()) return;
            s.askedThisRun = true;
            QWidget *w = s.window;
            auto *dialog = new ConsentDialog(w, [](bool yes) {
                auto *set = settings();
                Stored stored{set->shadowlos_consent, set->shadowlos_send_journal, set->shadowlos_consent_version};
                answer(stored, yes, QStringLiteral(NKR_VERSION));
                set->shadowlos_consent = stored.consent;
                set->shadowlos_consent_version = stored.version;
                if (!yes) set->shadowlos_send_journal = 0;
                set->Save();
                LOG_INFO(QStringLiteral("[consent] answered %1 for %2").arg(yes ? "yes" : "no", QStringLiteral(NKR_VERSION)));
                // The switch follows (its handler saves the switch and starts the summary).
                if (QAction *a = st().consent) a->setChecked(yes);
            });
            Shadowlos::Sheet::Dim(dialog);
            s.dialog = dialog;
            LOG_INFO(QStringLiteral("[consent] window shown"));
            dialog->place();
            // Never take the keyboard from another app: an Enter typed there must not land on
            // «Да, разрешить» (the default button). It gets focus when the user comes to it.
            if (QGuiApplication::applicationState() != Qt::ApplicationActive) dialog->setAttribute(Qt::WA_ShowWithoutActivating, true);
            dialog->show();
            // Whereami now, so the IP and region rows fill in while the user reads.
            GeoKick();
        }

        // The main window may be minimized or in the tray at start: wait until it is on screen.
        void showWhenShown() {
            auto &s = st();
            if (windowShown()) {
                QTimer::singleShot(700, s.window, [] { show(); });
                return;
            }
            if (s.waitShown) return;
            auto *timer = new QTimer(s.window);
            timer->setInterval(1000);
            QObject::connect(timer, &QTimer::timeout, timer, [timer] {
                if (!askNow()) {
                    timer->deleteLater();
                    return;
                }
                if (!windowShown()) return;
                timer->deleteLater();
                QTimer::singleShot(700, st().window, [] { show(); });
            });
            timer->start();
            s.waitShown = timer;
        }

    } // namespace

    void InstallConsent(QWidget *window, QAction *consent) {
        st().window = window;
        st().consent = consent;
    }

    void ConsentViewChanged(bool fullView) {
        st().fullView = fullView;
        if (st().window && askNow()) showWhenShown();
    }

    bool ConsentPreview() {
        return !st().dialog.isNull();
    }

    void ShowPrivacyPolicy(QWidget *parent) {
        auto *dialog = new PolicyDialog(parent);
        dialog->place();
        // Like the consent window: never take the keyboard from another app.
        if (QGuiApplication::applicationState() != Qt::ApplicationActive) dialog->setAttribute(Qt::WA_ShowWithoutActivating, true);
        dialog->show();
        LOG_INFO(QStringLiteral("[consent] privacy policy shown"));
    }

    QString ConsentSelfTest() {
        QStringList bad;
        const auto expect = [&bad](const char *name, bool ok) {
            if (!ok) bad << QString::fromLatin1(name);
        };
        const QString v14 = QStringLiteral("1.0.14"), v15 = QStringLiteral("1.0.15");
        // Never in Минимальный; once on the first Обычный/Продвинутый.
        expect("never in Минимальный", !shouldAsk(kNever, {}, v14, false, false));
        expect("first Обычный/Продвинутый asks", shouldAsk(kNever, {}, v14, true, false));
        expect("once per run", !shouldAsk(kNever, {}, v14, true, true));
        expect("an app quit with it open (no answer): asked at the next launch", shouldAsk(kNever, {}, v14, true, false));
        // «Да» is never asked again, not even after an update.
        Stored s;
        answer(s, true, v14);
        expect("«Да» stored", s.consent == kYes && s.switchOn == 1 && s.version == v14);
        expect("«Да» not asked again", !shouldAsk(s.consent, s.version, v14, true, false));
        expect("«Да» not asked after an update", !shouldAsk(s.consent, s.version, v15, true, false));
        // «Нет»: asked again on a new version, once per version.
        Stored n;
        answer(n, false, v14);
        expect("«Нет» stored, switch off", n.consent == kNo && n.switchOn == 0 && n.version == v14);
        expect("«Нет» not asked again in the same version", !shouldAsk(n.consent, n.version, v14, true, false));
        expect("«Нет» asked on a new version", shouldAsk(n.consent, n.version, v15, true, false));
        expect("«Нет» on a new version: never in Минимальный", !shouldAsk(n.consent, n.version, v15, false, false));
        answer(n, false, v15);
        expect("«Нет» asked only once per version", !shouldAsk(n.consent, n.version, v15, true, false));
        // The switch turned on since «Нет» is «Да».
        switchedOn(n);
        expect("switch on after «Нет» is «Да»", n.consent == kYes && !shouldAsk(n.consent, n.version, QStringLiteral("1.0.16"), true, false));
        // Nothing collected or sent before an answer or after «Нет».
        expect("nothing before an answer, even with the old switch default on", !consentCounts(kNever, 1));
        expect("nothing after «Нет»", !consentCounts(kNo, 0) && !consentCounts(kNo, 1));
        expect("«Да» with the switch on counts", consentCounts(kYes, 1));
        expect("«Да», then the switch off: nothing", !consentCounts(kYes, 0));
        // The privacy policy is bundled and renders as headings, lists and bold.
        const QString policy = policyText();
        expect("privacy policy bundled", policy.startsWith(QStringLiteral("# Политика конфиденциальности")));
        const QString html = policyHtml(policy);
        expect("privacy policy renders", html.contains(QStringLiteral("<li")) && !html.contains(QStringLiteral("**")) &&
                                             !html.contains(QStringLiteral("## ")));
        return bad.join(QStringLiteral("; "));
    }

} // namespace Shadowlos::Journal
