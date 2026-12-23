#include "include/ui/shadowlos/ShadowlosSupportLogs.hpp"

#include "include/global/Logger.hpp"
#include "include/global/ShadowlosBootstrap.hpp"
#include "include/ui/shadowlos/ShadowlosJournal.hpp"

#include <QDateTime>
#include <QDesktopServices>
#include <QDialog>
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
#include <QPlainTextEdit>
#include <QPointer>
#include <QProcess>
#include <QPushButton>
#include <QSaveFile>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QStyle>
#include <QSysInfo>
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
        constexpr int kNoteMax = 500;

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

        QLabel *label(QWidget *parent, const char *role, const QString &text = {}) {
            auto *l = new QLabel(text, parent);
            l->setProperty("slRole", role);
            l->setWordWrap(true);
            return l;
        }

        QPushButton *button(QWidget *parent, const QString &text, bool primary) {
            auto *b = new QPushButton(text, parent);
            b->setMinimumHeight(40);
            b->setCursor(Qt::PointingHandCursor);
            b->setAutoDefault(primary);
            b->setDefault(primary);
            return b;
        }

        QString desktopFileName() {
            return QStringLiteral("shadowlos-logs-%1.txt").arg(QDateTime::currentDateTime().toString(QStringLiteral("ddMM-HHmm")));
        }

        class Dialog : public QDialog {
        public:
            explicit Dialog(QWidget *parent) : QDialog(parent) {
                setObjectName(QStringLiteral("slSupportLogsDialog"));
                setWindowTitle(QStringLiteral("Отправить логи в поддержку"));
                setAttribute(Qt::WA_DeleteOnClose);
                setMinimumWidth(480);
                auto *root = new QVBoxLayout(this);
                root->setContentsMargins(20, 18, 20, 18);
                m_pages = new QStackedWidget(this);
                root->addWidget(m_pages);
                buildAsk();
                buildSent();
                buildFailed();
                m_nam = new QNetworkAccessManager(this);
                m_nam->setProxy(QNetworkProxy::NoProxy);
            }

        private:
            QStackedWidget *m_pages = nullptr;
            QPlainTextEdit *m_note = nullptr;
            QPushButton *m_send = nullptr;
            QLabel *m_busy = nullptr;
            QLabel *m_code = nullptr;
            QLabel *m_failWhy = nullptr;
            QLabel *m_file = nullptr;
            QLabel *m_attachHint = nullptr;
            QPushButton *m_showFile = nullptr;
            QString m_savedPath;
            QNetworkAccessManager *m_nam = nullptr;

            QWidget *page() {
                auto *w = new QWidget(m_pages);
                m_pages->addWidget(w);
                return w;
            }

            void buildAsk() {
                QWidget *w = page();
                auto *l = new QVBoxLayout(w);
                l->setContentsMargins(0, 0, 0, 0);
                l->setSpacing(10);
                l->addWidget(label(w, "improveText", QStringLiteral(
                    "Отправим журнал работы программы в поддержку Shadowlos от вашего имени в Telegram. "
                    "Поддержка посмотрит его и напишет вам.")));
                l->addWidget(label(w, "improveHint", QStringLiteral("Что случилось? (можно не писать)")));
                m_note = new QPlainTextEdit(w);
                m_note->setObjectName(QStringLiteral("slSupportNote"));
                m_note->setPlaceholderText(QStringLiteral("Например: не открывается YouTube через Германию"));
                m_note->setFixedHeight(76);
                m_note->setTabChangesFocus(true);
                l->addWidget(m_note);
                auto *card = new QFrame(w);
                card->setObjectName(QStringLiteral("slCard"));
                auto *cl = new QVBoxLayout(card);
                cl->setContentsMargins(14, 10, 14, 10);
                cl->setSpacing(4);
                cl->addWidget(label(card, "improveCardTitle", QStringLiteral("Что уйдёт")));
                cl->addWidget(label(card, "improveHint", QStringLiteral(
                    "Логи последних запусков и версия программы. Ключи и ссылку подписки удаляем.")));
                l->addWidget(card);
                m_busy = label(w, "improveStatus");
                m_busy->hide();
                l->addWidget(m_busy);
                l->addStretch(1);
                auto *row = new QHBoxLayout();
                row->addStretch(1);
                auto *cancel = button(w, QStringLiteral("Отмена"), false);
                m_send = button(w, QStringLiteral("Отправить"), true);
                cancel->setMinimumWidth(120);
                m_send->setMinimumWidth(180);
                row->addWidget(cancel);
                row->addWidget(m_send);
                l->addLayout(row);
                connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
                connect(m_send, &QPushButton::clicked, this, [this] { send(); });
            }

            void buildSent() {
                QWidget *w = page();
                auto *l = new QVBoxLayout(w);
                l->setContentsMargins(0, 8, 0, 0);
                l->setSpacing(8);
                auto *title = label(w, "improveVerdict", QStringLiteral("Логи отправлены"));
                title->setAlignment(Qt::AlignCenter);
                l->addWidget(title);
                auto *codeHint = label(w, "improveHint", QStringLiteral("Номер обращения"));
                codeHint->setAlignment(Qt::AlignCenter);
                l->addWidget(codeHint);
                m_code = label(w, "improveSwitch");
                m_code->setAlignment(Qt::AlignCenter);
                m_code->setStyleSheet(QStringLiteral("font-size: 26px; font-weight: 700;"));
                m_code->setTextInteractionFlags(Qt::TextSelectableByMouse);
                l->addWidget(m_code);
                auto *text = label(w, "improveText", QStringLiteral(
                    "Бот @shadowlos_bot тоже написал вам в Telegram. Поддержка ответит в переписке с вами."));
                text->setAlignment(Qt::AlignCenter);
                l->addWidget(text);
                l->addStretch(1);
                auto *row = new QHBoxLayout();
                row->addStretch(1);
                auto *done = button(w, QStringLiteral("Готово"), true);
                done->setMinimumWidth(180);
                row->addWidget(done);
                l->addLayout(row);
                connect(done, &QPushButton::clicked, this, &QDialog::accept);
            }

            void buildFailed() {
                QWidget *w = page();
                auto *l = new QVBoxLayout(w);
                l->setContentsMargins(0, 8, 0, 0);
                l->setSpacing(8);
                auto *title = label(w, "improveCardTitle", QStringLiteral("Не получилось отправить"));
                title->setAlignment(Qt::AlignCenter);
                l->addWidget(title);
                m_failWhy = label(w, "improveText");
                l->addWidget(m_failWhy);
                m_file = label(w, "improveSwitch");
                m_file->setTextInteractionFlags(Qt::TextSelectableByMouse);
                l->addWidget(m_file);
                m_attachHint = label(w, "improveHint", QStringLiteral("Откройте чат поддержки и прикрепите этот файл."));
                l->addWidget(m_attachHint);
                l->addStretch(1);
                auto *row = new QHBoxLayout();
                row->addStretch(1);
                auto *show = m_showFile = button(w, QStringLiteral("Показать файл"), false);
                auto *chat = button(w, QStringLiteral("Открыть чат поддержки"), true);
                show->setMinimumWidth(150);
                chat->setMinimumWidth(200);
                row->addWidget(show);
                row->addWidget(chat);
                l->addLayout(row);
                connect(show, &QPushButton::clicked, this, [this] { showFile(); });
                connect(chat, &QPushButton::clicked, this, [] { QDesktopServices::openUrl(QUrl(QLatin1String(SupportChatUrl))); });
            }

            QString note() const { return m_note->toPlainText().trimmed().left(kNoteMax); }

            void send() {
                m_send->setEnabled(false);
                m_note->setEnabled(false);
                m_busy->setText(QStringLiteral("Собираем и отправляем логи…"));
                m_busy->show();
                const QString log = Collect();
                QString token;
                if (!Shadowlos::ApiToken(&token)) {
                    fail(QStringLiteral("Эта программа скачана не из нашего бота, поэтому отправить логи сами мы не можем."), log);
                    return;
                }
                QNetworkRequest request(QUrl(QLatin1String(Shadowlos::ApiBase) + QLatin1String(kPath)));
                request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
                request.setRawHeader("Authorization", "Sl-Sub " + token.toUtf8());
                request.setRawHeader("X-Sl-Install-Id", Shadowlos::InstallId().toUtf8());
                request.setRawHeader("X-Sl-Platform", "windows");
                // The server reads for up to 2 min and sends to Telegram for up to 40 s.
                request.setTransferTimeout(200 * 1000);
                const QJsonObject body{{"app_version", QStringLiteral(NKR_VERSION)}, {"note", note()}, {"log", log}};
                auto *reply = m_nam->post(request, QJsonDocument(body).toJson(QJsonDocument::Compact));
                QPointer<Dialog> self(this);
                connect(reply, &QNetworkReply::finished, this, [self, reply, log] {
                    reply->deleteLater();
                    if (!self) return;
                    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
                    const QByteArray answer = reply->readAll();
                    Shadowlos::Journal::Event("app", "support-logs", status == 200 ? "ok" : "fail",
                                              status ? QStringLiteral("HTTP %1").arg(status) : reply->errorString());
                    if (status == 200) {
                        const QString code = QJsonDocument::fromJson(answer).object().value(QStringLiteral("code")).toString();
                        self->m_code->setText(code.isEmpty() ? QStringLiteral("—") : code);
                        self->m_pages->setCurrentIndex(1);
                        return;
                    }
                    QString why;
                    if (status == 429) why = QStringLiteral("Сегодня логи уже отправлялись несколько раз.");
                    else if (status == 0) why = QStringLiteral("Нет связи с сервером.");
                    else if (status == 401) why = QStringLiteral("Сервер не узнал вашу подписку.");
                    else if (status == 404 || status == 502 || status == 503) why = QStringLiteral("Отправка логов сейчас недоступна.");
                    else why = QStringLiteral("Сервер не принял логи (код %1).").arg(status);
                    self->fail(why, log);
                });
            }

            void fail(const QString &why, const QString &log) {
                // The Desktop, else Documents, else home: the first folder that exists.
                QString dir;
                for (const auto where : {QStandardPaths::DesktopLocation, QStandardPaths::DocumentsLocation}) {
                    const QString d = QStandardPaths::writableLocation(where);
                    if (!d.isEmpty() && QDir(d).exists()) {
                        dir = d;
                        break;
                    }
                }
                if (dir.isEmpty()) dir = QDir::homePath();
                const QString path = QDir(dir).absoluteFilePath(desktopFileName());
                const bool onDesktop = dir == QStandardPaths::writableLocation(QStandardPaths::DesktopLocation);
                QSaveFile f(path);
                bool saved = false;
                if (f.open(QIODevice::WriteOnly)) {
                    QString text = log;
                    if (!note().isEmpty()) text.prepend(QStringLiteral("Что случилось: %1\n\n").arg(note()));
                    f.write(text.toUtf8());
                    saved = f.commit();
                }
                m_savedPath = saved ? path : QString();
                m_failWhy->setText(!saved     ? why + QStringLiteral(" Сохранить файл тоже не удалось. Напишите в чат поддержки.")
                                   : onDesktop ? why + QStringLiteral(" Мы сохранили логи файлом на рабочий стол:")
                                               : why + QStringLiteral(" Мы сохранили логи файлом:"));
                m_file->setText(saved ? (onDesktop ? QFileInfo(path).fileName() : QDir::toNativeSeparators(path)) : QString());
                m_file->setVisible(saved);
                m_attachHint->setVisible(saved);
                m_showFile->setVisible(saved);
                m_pages->setCurrentIndex(2);
            }

            void showFile() {
                if (m_savedPath.isEmpty()) return;
#ifdef Q_OS_WIN
                QProcess::startDetached(QStringLiteral("explorer.exe"), {QStringLiteral("/select,"), QDir::toNativeSeparators(m_savedPath)});
#else
                QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(m_savedPath).absolutePath()));
#endif
            }
        };

        QPointer<Dialog> g_open;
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
        return Shadowlos::Journal::Scrub(out);
    }

    void Show(QWidget *parent) {
        if (g_open) {
            g_open->raise();
            g_open->activateWindow();
            return;
        }
        g_open = new Dialog(parent);
        g_open->show();
    }

} // namespace Shadowlos::SupportLogs
