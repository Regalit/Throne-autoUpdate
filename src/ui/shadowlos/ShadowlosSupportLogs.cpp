#include "include/ui/shadowlos/ShadowlosSupportLogs.hpp"

#include "include/global/Logger.hpp"
#include "include/global/ShadowlosBootstrap.hpp"
#include "include/ui/shadowlos/ShadowlosJournal.hpp"

#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFrame>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPointer>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSysInfo>
#include <QTimer>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>

#include "NkrVersion.h"

namespace Shadowlos::SupportLogs {

    namespace {
        constexpr auto kPath = "/api/mobile/support-logs";
        // About 1 MB in all: people press this on bad links (the server takes 2 MB).
        constexpr qint64 kCurrentTail = 700 * 1024;
        constexpr qint64 kPreviousTail = 150 * 1024;
        constexpr qint64 kCrashedTail = 150 * 1024;

        QString tailOf(const QString &path, qint64 max) {
            QFile f(path);
            if (path.isEmpty() || !f.open(QIODevice::ReadOnly)) return {};
            const qint64 size = f.size();
            if (size > max) f.seek(size - max);
            QString text = QString::fromUtf8(f.readAll());
            // A cut start begins mid-line: drop that partial line.
            if (size > max) {
                const qsizetype nl = text.indexOf(u'\n');
                if (nl >= 0) text = text.mid(nl + 1);
                text.prepend(QStringLiteral("[... начало обрезано ...]\n"));
            }
            return text;
        }

        QString newestCrashedLog(const QString &dir) {
            const QFileInfoList list = QDir(dir).entryInfoList({QStringLiteral("crashed-*.log")}, QDir::Files, QDir::Time);
            return list.isEmpty() ? QString() : list.first().absoluteFilePath();
        }

        // A log that could not go out waits here and is sent again by itself (Ivan 23.12: no
        // extra steps for the person). One at a time, the newest press wins; dropped after
        // kPendingDays.
        constexpr qint64 kPendingDays = 3;
        constexpr int kRetryMs = 5 * 60 * 1000;

        QString pendingPath() { return QDir(Logging::LogDir()).absoluteFilePath(QStringLiteral("support-pending.json")); }

        void savePending(const QString &log) {
            QSaveFile f(pendingPath());
            if (!f.open(QIODevice::WriteOnly)) return;
            f.write(QJsonDocument(QJsonObject{{"at", QDateTime::currentSecsSinceEpoch()}, {"log", log}}).toJson(QJsonDocument::Compact));
            f.commit();
        }

        bool loadPending(QString *log) {
            QFile f(pendingPath());
            if (!f.open(QIODevice::ReadOnly)) return false;
            const QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
            f.close();
            const qint64 at = o.value(QStringLiteral("at")).toInteger();
            if (QDateTime::currentSecsSinceEpoch() - at > kPendingDays * 86400 || o.value(QStringLiteral("log")).toString().isEmpty()) {
                QFile::remove(pendingPath());
                return false;
            }
            *log = o.value(QStringLiteral("log")).toString();
            return true;
        }

        // The result popup (mockup-logs-v2.png): a card in the top right corner of the logs
        // area when it is on screen, else of the window. Success closes itself.
        class Toast : public QFrame {
        public:
            Toast(QWidget *window, QWidget *anchor, bool ok, const QString &title, const QString &text, bool chatLink)
                : QFrame(window) {
                setObjectName(QStringLiteral("slSupportToast"));
                setStyleSheet(QStringLiteral(
                    "#slSupportToast { background: #1A1E23; border: 1px solid #2D3239; border-radius: 10px; }"
                    "#slSupportToast QLabel { background: transparent; }"
                    "#slSupportToast QLabel#t { color: #E8EAED; font-size: 14px; font-weight: 600; }"
                    "#slSupportToast QLabel#s { color: #969CA4; font-size: 12px; }"
                    "#slSupportToast QLabel#s a { color: #3399FF; }"
                    "#slSupportToast QToolButton { color: #969CA4; border: none; background: transparent; font-size: 16px; }"));
                auto *row = new QHBoxLayout(this);
                row->setContentsMargins(14, 12, 10, 12);
                row->setSpacing(12);
                auto *badge = new QLabel(this);
                badge->setFixedSize(28, 28);
                badge->setAlignment(Qt::AlignCenter);
                badge->setText(ok ? QStringLiteral("✓") : QStringLiteral("!"));
                badge->setStyleSheet(QStringLiteral("background: %1; color: white; border-radius: 14px; font-size: 15px; font-weight: 700;")
                                         .arg(ok ? QStringLiteral("#4CAF50") : QStringLiteral("#E5534B")));
                row->addWidget(badge, 0, Qt::AlignTop);
                auto *col = new QVBoxLayout();
                col->setSpacing(3);
                auto *t = new QLabel(title, this);
                t->setObjectName(QStringLiteral("t"));
                col->addWidget(t);
                QString body = text.toHtmlEscaped();
                const bool noBody = body.isEmpty() && !chatLink;
                if (chatLink) body += QStringLiteral("<br><a href=\"chat\">Открыть чат поддержки</a>");
                auto *sub = new QLabel(body, this);
                sub->setObjectName(QStringLiteral("s"));
                sub->setTextFormat(Qt::RichText);
                sub->setTextInteractionFlags(Qt::LinksAccessibleByMouse);
                connect(sub, &QLabel::linkActivated, this, [](const QString &) {
                    QDesktopServices::openUrl(QUrl(QLatin1String(SupportChatUrl)));
                });
                sub->setVisible(!noBody);
                col->addWidget(sub);
                row->addLayout(col, 1);
                auto *close = new QToolButton(this);
                close->setText(QStringLiteral("×"));
                close->setCursor(Qt::PointingHandCursor);
                connect(close, &QToolButton::clicked, this, &QWidget::deleteLater);
                row->addWidget(close, 0, Qt::AlignTop);
                setAttribute(Qt::WA_DeleteOnClose);
                adjustSize();
                setFixedWidth(qMax(380, sizeHint().width()));
                adjustSize();
                const bool anchored = anchor != nullptr && anchor->isVisible();
                const QRect area = anchored ? QRect(anchor->mapTo(window, QPoint(0, 0)), anchor->size()) : window->rect();
                move(area.right() - width() - 12, area.top() + (anchored ? 8 : 60));
                raise();
                show();
                if (ok) QTimer::singleShot(8000, this, &QWidget::deleteLater);
            }
        };

        QPointer<Toast> g_toast;
        bool g_busy = false;

        void toast(QWidget *window, QWidget *anchor, bool ok, const QString &title, const QString &text, bool chatLink = false) {
            if (g_toast) g_toast->deleteLater();
            g_toast = new Toast(window, anchor, ok, title, text, chatLink);
        }

        QNetworkAccessManager *nam(QObject *owner) {
            static QPointer<QNetworkAccessManager> n;
            if (!n) {
                n = new QNetworkAccessManager(owner);
                n->setProxy(QNetworkProxy::NoProxy);
            }
            return n;
        }
    } // namespace

    QString Collect() {
        const QString dir = Logging::LogDir();
        QString header;
        header += QStringLiteral("Shadowlos для Windows %1\n").arg(QStringLiteral(NKR_VERSION));
#if SHADOWLOS_DEV
        header += QStringLiteral("Код журнала: %1\n").arg(Journal::JournalCode());
        // With «Улучшение обхода» on only: where the user is, as geo last saw it. Geo asks only
        // off the tunnel (an answer that went through it is dropped), so via_vpn is always 0.
        if (Journal::ConsentOn()) {
            const QJsonObject geo = Journal::LatestGeo();
            const auto val = [&geo](const char *key) {
                const QString v = geo.value(QLatin1String(key)).toVariant().toString();
                return v.isEmpty() ? QStringLiteral("нет") : QString(v).replace(u';', u',');
            };
            header += QStringLiteral("Сеть: регион=%1; страна=%2; провайдер=%3; сеть=%4; via_vpn=0\n")
                          .arg(val("region"), val("country"), val("org"), val("net_type"));
        }
#endif
        header += QStringLiteral("Система: %1 (%2)\n").arg(QSysInfo::prettyProductName(), QSysInfo::currentCpuArchitecture());
        header += QStringLiteral("Время: %1\n").arg(QDateTime::currentDateTime().toString(Qt::ISODate));
        header += QStringLiteral("Прошлый запуск завершился аварийно: %1\n")
                      .arg(Logging::PreviousSessionCrashed() ? QStringLiteral("да") : QStringLiteral("нет"));
        const QStringList dumps = QDir(Logging::CrashDir()).entryList(QDir::Files, QDir::Time);
        header += QStringLiteral("Файлов падений: %1\n").arg(dumps.size());

        QString out = header;
        const auto part = [&out](const QString &title, const QString &text) {
            if (text.trimmed().isEmpty()) return;
            out += QStringLiteral("\n===== %1 =====\n").arg(title);
            out += text;
            if (!out.endsWith(u'\n')) out += u'\n';
        };
        part(QStringLiteral("этот запуск (throne.log)"), tailOf(QDir(dir).absoluteFilePath(QStringLiteral("throne.log")), kCurrentTail));
        part(QStringLiteral("более ранняя часть этого запуска (throne.log.1)"), tailOf(QDir(dir).absoluteFilePath(QStringLiteral("throne.log.1")), kPreviousTail));
        const QString crashed = newestCrashedLog(dir);
        if (!crashed.isEmpty()) part(QStringLiteral("последний аварийный запуск (%1)").arg(QFileInfo(crashed).fileName()), tailOf(crashed, kCrashedTail));
        QString clean = Shadowlos::Journal::Scrub(out);
        // The computer and account names, wherever they stand (Scrub only takes \Users\<name>\).
        static const QRegularExpression home(QStringLiteral(R"((/home/)[^/\s"'<>]+)"));
        clean.replace(home, QStringLiteral("\\1<user>"));
        for (const auto &[name, mark] : {std::pair{QSysInfo::machineHostName(), QStringLiteral("<pc>")},
                                         std::pair{qEnvironmentVariable("COMPUTERNAME"), QStringLiteral("<pc>")},
                                         std::pair{qEnvironmentVariable("USERNAME"), QStringLiteral("<user>")},
                                         std::pair{qEnvironmentVariable("USER"), QStringLiteral("<user>")}}) {
            // Short or generic names ("User", "Admin") would hit ordinary words and the
            // marks themselves; the \Users\<name>\ folder is masked by Scrub anyway.
            static const QStringList generic = {QStringLiteral("user"), QStringLiteral("users"), QStringLiteral("admin"),
                                                QStringLiteral("administrator"), QStringLiteral("owner"), QStringLiteral("guest"),
                                                QStringLiteral("desktop"), QStringLiteral("laptop"), QStringLiteral("home"),
                                                QStringLiteral("root"), QStringLiteral("pc"), QStringLiteral("пользователь")};
            const QString n = name.trimmed();
            if (n.size() < 3 || generic.contains(n.toLower())) continue;
            const QRegularExpression word(QStringLiteral("(?<![\\w])%1(?![\\w])").arg(QRegularExpression::escape(n)),
                                          QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption);
            clean.replace(word, mark);
        }
        return clean;
    }

    bool Busy() { return g_busy; }

    namespace {
        // One POST; [done] gets the HTTP status (0: no answer, -1: no subscription in this app).
        // Not an HTTP code: a 429 that asks to wait a minute, not a day.
        constexpr int kTooOften = 1429;
        constexpr int kShortRetryAfter = 3600;

        void post(QObject *owner, const QString &log, std::function<void(int status)> done) {
            QString token;
            if (!Shadowlos::ApiToken(&token)) {
                done(-1);
                return;
            }
            QNetworkRequest request(QUrl(QLatin1String(Shadowlos::ApiBase) + QLatin1String(kPath)));
            request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
            request.setRawHeader("Authorization", "Sl-Sub " + token.toUtf8());
            request.setRawHeader("X-Sl-Install-Id", Shadowlos::InstallId().toUtf8());
            request.setRawHeader("X-Sl-Platform", "windows");
            // The server reads for up to 2 min and sends to Telegram for up to 40 s.
            request.setTransferTimeout(200 * 1000);
            // As the journal upload: Qt's HTTP/2 broke a send now and then («HTTP/2 protocol error»).
            request.setAttribute(QNetworkRequest::Http2AllowedAttribute, false);
            const QJsonObject body{{"app_version", QStringLiteral(NKR_VERSION)}, {"log", log}};
            auto *reply = nam(owner)->post(request, QJsonDocument(body).toJson(QJsonDocument::Compact));
            QObject::connect(reply, &QNetworkReply::finished, owner, [reply, done] {
                reply->deleteLater();
                int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
                // Two kinds of 429: the day's limit (Retry-After until UTC midnight) and the
                // request rate (Retry-After 60). Only the second is worth trying again.
                if (status == 429) {
                    bool ok = false;
                    const int after = reply->rawHeader("Retry-After").trimmed().toInt(&ok);
                    if (ok && after <= kShortRetryAfter) status = kTooOften;
                }
                Shadowlos::Journal::Event("app", "support-logs", status == 200 ? "ok" : "fail",
                                          status ? QStringLiteral("HTTP %1").arg(status == kTooOften ? 429 : status) : reply->errorString());
                done(status);
            });
        }

        void retryPending(QObject *owner) {
            QString log;
            if (g_busy || !loadPending(&log)) return;
            g_busy = true;
            post(owner, log, [](int status) {
                g_busy = false;
                // Taken, or refused for good (a bad packet, no subscription, today's limit): stop trying.
                if (status == 200 || status == 400 || status == 401 || status == 413 || status == 429 || status == -1) QFile::remove(pendingPath());
            });
        }
    } // namespace

    void Install(QWidget *window) {
        auto *timer = new QTimer(window);
        timer->setInterval(kRetryMs);
        QObject::connect(timer, &QTimer::timeout, window, [window] { retryPending(window); });
        timer->start();
        QTimer::singleShot(60 * 1000, window, [window] { retryPending(window); });
    }

    void Send(QWidget *window, QWidget *anchor, std::function<void()> done) {
        if (g_busy || window == nullptr) return;
        g_busy = true;
        const QString log = Collect();
        QPointer<QWidget> w(window), a(anchor);
        post(window, log, [log, w, a, done](int status) {
            g_busy = false;
            if (done) done();
            if (status == 200) {
                QFile::remove(pendingPath());
                if (w) toast(w, a, true, QStringLiteral("Логи отправлены в поддержку"), QString());
                return;
            }
            if (status == -1) {
                // No subscription: nothing to send with. The only case with a step for the person.
                if (w) toast(w, a, false, QStringLiteral("Логи не отправлены"),
                             QStringLiteral("Программа скачана не из нашего бота."), true);
                return;
            }
            if (status == 429) {
                // Today's limit: not kept for later, or the resend would get round it.
                if (w) toast(w, a, false, QStringLiteral("Логи не отправлены: сегодня уже отправляли несколько раз"),
                             QStringLiteral("Попробуйте завтра."));
                return;
            }
            savePending(log);
            QString why = QStringLiteral("нет связи");
            if (status == kTooOften) why = QStringLiteral("слишком часто");
            else if (status != 0) why = QStringLiteral("сервер недоступен");
            if (w) toast(w, a, false, QStringLiteral("Логи не отправлены: %1").arg(why),
                         QStringLiteral("Отправим сами, когда получится."));
        });
    }

} // namespace Shadowlos::SupportLogs
