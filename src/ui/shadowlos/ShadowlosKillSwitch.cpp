#include "include/ui/shadowlos/ShadowlosKillSwitch.hpp"

#include "include/ui/mainwindow.h"

#include "include/database/DatabaseManager.h"
#include "include/database/SettingsRepo.h"
#include "include/global/Configs.hpp"
#include "include/global/Logger.hpp"
#include "include/global/Utils.hpp"
#include "include/ui/shadowlos/ShadowlosJournal.hpp"

#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPointer>
#include <QProcess>
#include <QTimer>

#include <vector>

namespace Shadowlos::KillSwitch {

    namespace {

        // A guard that failed comes back after this; the filters are off meanwhile.
        constexpr int kRespawnMs = 1000;
        // Failing again and again (e.g. the WFP service is broken): back off up to this.
        constexpr int kRespawnMaxMs = 30 * 1000;

        struct Controller {
            QPointer<QProcess> process;
            QByteArray pending; // stdout not yet split into lines
            State state = State::Off;
            int failures = 0;
            bool shuttingDown = false;
            std::vector<std::function<void()>> callbacks;
        };

        Controller &ctl() {
            static Controller c;
            return c;
        }

        Configs::SettingsRepo *settings() { return Configs::dataManager->settingsRepo.get(); }

        void log(const QString &text) {
            const QString line = QStringLiteral("[kill switch] ") + text;
            LOG_INFO(line);
            if (MW_show_log) MW_show_log(line);
        }

        void setState(State next, const QString &detail = {}) {
            auto &c = ctl();
            if (c.state == next) return;
            c.state = next;
            log(StateName(next) + (detail.isEmpty() ? QString() : QStringLiteral(": ") + detail));
            Journal::Event("app", "kill-switch", next == State::Failed ? "fail" : "ok", StateName(next), detail);
            for (const auto &callback : c.callbacks) callback();
        }

        QByteArray guardConfig() {
            auto *s = settings();
            QJsonArray cidrs;
            if (!s->vpn_tun_ipv4_cidr.trimmed().isEmpty()) cidrs << s->vpn_tun_ipv4_cidr.trimmed();
            if (!s->vpn_tun_ipv6_cidr.trimmed().isEmpty()) cidrs << s->vpn_tun_ipv6_cidr.trimmed();
            QJsonObject config{
                // Printers, NAS and the router page keep working; DNS to the LAN stays blocked
                // by the guard itself (a LAN resolver would forward outside the tunnel).
                {"allow_lan", true},
                // genTunName() in generate.cpp: the TUN adapter's name on Windows.
                {"tun_name", QStringLiteral("throne-tun")},
                {"tun_cidrs", cidrs},
                {"extra_paths", QJsonArray()},
            };
            return QJsonDocument(config).toJson(QJsonDocument::Compact) + '\n';
        }

        void spawn();

        void scheduleRespawn() {
            auto &c = ctl();
            if (c.shuttingDown || !Enabled()) return;
            const int delay = std::min(kRespawnMs << std::min(c.failures, 5), kRespawnMaxMs);
            QTimer::singleShot(delay, qApp, [] {
                auto &c = ctl();
                if (!c.process && !c.shuttingDown && Enabled()) spawn();
            });
        }

        void handleLine(const QString &line) {
            if (line == QLatin1String("READY")) {
                ctl().failures = 0;
                setState(State::Armed);
            } else if (line.startsWith(QLatin1String("WARN "))) {
                log(QStringLiteral("warning: ") + line.mid(5));
            } else if (line.startsWith(QLatin1String("ERROR ")) || line.startsWith(QLatin1String("FAIL "))) {
                setState(State::Failed, line);
            } else if (!line.isEmpty()) {
                log(QStringLiteral("guard: ") + line);
            }
        }

        void spawn() {
            auto &c = ctl();
            if (c.process) return;
            if (!Configs::IsAdmin()) {
                setState(State::NoAdmin);
                return;
            }
            auto *p = new QProcess(qApp);
            c.process = p;
            c.pending.clear();
            p->setProcessChannelMode(QProcess::SeparateChannels);
            QObject::connect(p, &QProcess::readyReadStandardOutput, p, [p] {
                auto &c = ctl();
                if (c.process != p) return;
                c.pending += p->readAllStandardOutput();
                int at;
                while ((at = c.pending.indexOf('\n')) >= 0) {
                    const QString line = QString::fromUtf8(c.pending.left(at)).trimmed();
                    c.pending.remove(0, at + 1);
                    handleLine(line);
                }
            });
            QObject::connect(p, &QProcess::readyReadStandardError, p, [p] {
                const QString text = QString::fromUtf8(p->readAllStandardError()).trimmed();
                if (!text.isEmpty()) LOG_INFO(QStringLiteral("[kill switch] guard stderr: ") + text);
            });
            QObject::connect(p, &QProcess::finished, p, [p](int code, QProcess::ExitStatus) {
                auto &c = ctl();
                if (c.process == p) c.process = nullptr;
                p->deleteLater();
                if (c.shuttingDown) return;
                if (!Enabled()) {
                    setState(State::Off);
                    return;
                }
                c.failures++;
                setState(State::Failed, QStringLiteral("guard exited, code %1").arg(code));
                scheduleRespawn();
            });
            QObject::connect(p, &QProcess::errorOccurred, p, [p](QProcess::ProcessError error) {
                if (error != QProcess::FailedToStart) return;
                auto &c = ctl();
                if (c.process == p) c.process = nullptr;
                p->deleteLater();
                c.failures++;
                setState(State::Failed, QStringLiteral("guard did not start: ") + p->errorString());
                scheduleRespawn();
            });
            setState(State::Arming);
            p->start(Configs::FindCoreRealPath(), {QStringLiteral("--guard")});
            // The config line; stdin then stays open for as long as the guard should hold.
            p->write(guardConfig());
        }

        void stop() {
            auto &c = ctl();
            if (QProcess *p = c.process) {
                // Closing stdin is the guard's signal to remove its filters and exit.
                p->closeWriteChannel();
                if (!p->waitForFinished(3000)) p->kill();
            }
        }

    } // namespace

    QString StateName(State state) {
        switch (state) {
            case State::Off: return QStringLiteral("off");
            case State::Arming: return QStringLiteral("arming");
            case State::Armed: return QStringLiteral("armed");
            case State::Failed: return QStringLiteral("failed");
            case State::NoAdmin: return QStringLiteral("no admin");
        }
        return {};
    }

    bool Enabled() { return settings()->shadowlos_kill_switch != 0; }

    State Current() { return ctl().state; }

    void OnChanged(std::function<void()> callback) { ctl().callbacks.push_back(std::move(callback)); }

    void Install() {
        if (Enabled()) spawn();
    }

    bool SetEnabled(bool on) {
        auto *s = settings();
        if (on == Enabled()) return true;
        if (on && !Configs::IsAdmin()) {
            s->shadowlos_kill_switch = 1;
            s->Save();
            // Yes: the app restarts as administrator and arms the guard on start.
            // No: back to off, nothing changes.
            if (auto *window = GetMainWindow()) window->get_elevated_permissions(ExitReason::RestartElevated);
            if (Configs::IsAdmin() || settings()->prepare_exit) return true;
            s->shadowlos_kill_switch = 0;
            s->Save();
            return false;
        }
        s->shadowlos_kill_switch = on ? 1 : 0;
        s->Save();
        log(on ? QStringLiteral("switched on") : QStringLiteral("switched off"));
        if (on) {
            ctl().failures = 0;
            spawn();
        } else {
            stop();
            setState(State::Off);
        }
        // «direct» rules go through the tunnel only while the switch is on (generate.cpp):
        // a running connection takes the new routes now.
        if (s->started_id >= 0) {
            if (auto *window = GetMainWindow()) {
                const int id = s->started_id;
                QTimer::singleShot(0, window, [window, id] { window->profile_start(id); });
            }
        }
        return true;
    }

    void Shutdown() {
        auto &c = ctl();
        c.shuttingDown = true;
        stop();
    }

} // namespace Shadowlos::KillSwitch
