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
#include <QProcess>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>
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

        QString desktopFileName() {
            return QStringLiteral("shadowlos-logs-%1.txt").arg(QDateTime::currentDateTime().toString(QStringLiteral("ddMM-HHmm")));
        }

        // Saved for the user to attach by hand: the Desktop, else Documents, else home.
        QString saveFallback(const QString &log, bool *onDesktop) {
            QString dir;
            for (const auto where : {QStandardPaths::DesktopLocation, QStandardPaths::DocumentsLocation}) {
                const QString d = QStandardPaths::writableLocation(where);
                if (!d.isEmpty() && QDir(d).exists()) {
                    dir = d;
                    break;
                }
            }
            if (dir.isEmpty()) dir = QDir::homePath();
            *onDesktop = dir == QStandardPaths::writableLocation(QStandardPaths::DesktopLocation);
            const QString path = QDir(dir).absoluteFilePath(desktopFileName());
            QSaveFile f(path);
            if (!f.open(QIODevice::WriteOnly)) return {};
            f.write(log.toUtf8());
            return f.commit() ? path : QString();
        }

        void showFile(const QString &path) {
#ifdef Q_OS_WIN
            QProcess::startDetached(QStringLiteral("explorer.exe"), {QStringLiteral("/select,"), QDir::toNativeSeparators(path)});
#else
            QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(path).absolutePath()));
#endif
        }

        // The result popup (mockup-logs-v2.png): a card in the top right corner of the logs
        // area when it is on screen, else of the window. Success closes itself.
        class Toast : public QFrame {
        public:
            Toast(QWidget *window, QWidget *anchor, bool ok, const QString &title, const QString &text, const QString &file)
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
                if (!ok) {
                    QStringList links;
                    if (!file.isEmpty()) links << QStringLiteral("<a href=\"file\">Показать файл</a>");
                    links << QStringLiteral("<a href=\"chat\">Открыть чат поддержки</a>");
                    body += QStringLiteral("<br>") + links.join(QStringLiteral("&nbsp;&nbsp;&nbsp;&nbsp;"));
                }
                auto *sub = new QLabel(body, this);
                sub->setObjectName(QStringLiteral("s"));
                sub->setTextFormat(Qt::RichText);
                sub->setTextInteractionFlags(Qt::LinksAccessibleByMouse);
                connect(sub, &QLabel::linkActivated, this, [file](const QString &link) {
                    if (link == QLatin1String("file")) showFile(file);
                    else QDesktopServices::openUrl(QUrl(QLatin1String(SupportChatUrl)));
                });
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

        void toast(QWidget *window, QWidget *anchor, bool ok, const QString &title, const QString &text, const QString &file = {}) {
            if (g_toast) g_toast->deleteLater();
            g_toast = new Toast(window, anchor, ok, title, text, file);
        }

        void failed(QWidget *window, QWidget *anchor, const QString &why, const QString &log) {
            bool onDesktop = false;
            const QString path = saveFallback(log, &onDesktop);
            const QString where = path.isEmpty() ? QStringLiteral("Сохранить файл не удалось, напишите в чат поддержки.")
                                  : onDesktop    ? QStringLiteral("Файл сохранён на рабочий стол.")
                                                 : QStringLiteral("Файл сохранён: %1").arg(QDir::toNativeSeparators(path));
            toast(window, anchor, false, QStringLiteral("Логи не отправлены: %1").arg(why), where, path);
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
            // Names this short would hit ordinary words.
            if (name.trimmed().size() >= 3) clean.replace(name, mark, Qt::CaseInsensitive);
        }
        return clean;
    }

    bool Busy() { return g_busy; }

    void Send(QWidget *window, QWidget *anchor, std::function<void()> done) {
        if (g_busy || window == nullptr) return;
        g_busy = true;
        const QString log = Collect();
        QString token;
        if (!Shadowlos::ApiToken(&token)) {
            g_busy = false;
            failed(window, anchor, QStringLiteral("программа скачана не из нашего бота"), log);
            if (done) done();
            return;
        }
        QNetworkRequest request(QUrl(QLatin1String(Shadowlos::ApiBase) + QLatin1String(kPath)));
        request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
        request.setRawHeader("Authorization", "Sl-Sub " + token.toUtf8());
        request.setRawHeader("X-Sl-Install-Id", Shadowlos::InstallId().toUtf8());
        request.setRawHeader("X-Sl-Platform", "windows");
        // The server reads for up to 2 min and sends to Telegram for up to 40 s.
        request.setTransferTimeout(200 * 1000);
        const QJsonObject body{{"app_version", QStringLiteral(NKR_VERSION)}, {"log", log}};
        auto *reply = nam(window)->post(request, QJsonDocument(body).toJson(QJsonDocument::Compact));
        QPointer<QWidget> w(window), a(anchor);
        QObject::connect(reply, &QNetworkReply::finished, window, [reply, log, w, a, done] {
            reply->deleteLater();
            g_busy = false;
            const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            Shadowlos::Journal::Event("app", "support-logs", status == 200 ? "ok" : "fail",
                                      status ? QStringLiteral("HTTP %1").arg(status) : reply->errorString());
            if (done) done();
            if (!w) return;
            if (status == 200) {
                const QString code = QJsonDocument::fromJson(reply->readAll()).object().value(QStringLiteral("code")).toString();
                toast(w, a, true, QStringLiteral("Логи отправлены в поддержку"),
                      code.isEmpty() ? QStringLiteral("Поддержка напишет вам в Telegram.")
                                     : QStringLiteral("Номер %1. Поддержка напишет вам в Telegram.").arg(code));
                return;
            }
            QString why;
            if (status == 0) why = QStringLiteral("нет связи");
            else if (status == 429) why = QStringLiteral("сегодня уже отправляли несколько раз");
            else if (status == 401) why = QStringLiteral("сервер не узнал подписку");
            else if (status == 404 || status == 502 || status == 503) why = QStringLiteral("отправка сейчас недоступна");
            else why = QStringLiteral("ошибка сервера %1").arg(status);
            failed(w, a, why, log);
        });
    }

} // namespace Shadowlos::SupportLogs
