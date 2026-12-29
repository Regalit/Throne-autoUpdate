// Dev only: the diagnostic run for support cases (Ivan 27.12). A tester who complains gets the
// dev build; its journal then says what the machine, the network and each server look like,
// so a case can be read without asking the person anything. Lines go into the ordinary journal
// (layer "diag", key=value in "d", scrubbed like every line) and leave with its upload, which
// is kicked right after each run instead of waiting for the 3-minute timer.
//
// Nothing runs on its own (Ivan 27.12: no schedules, nothing in the background): every run
// starts from the user's «Вкл», the first one of a UTC day or of a new version, or a connect
// that failed, or a new network while the user's VPN is on.
//
//   diag/env      the first «Вкл» of a day / version (reason=first|version|day), a failed connect
//   diag/speed    path=direct off the tunnel: at «Вкл» in proxy mode, in TUN mode after a failed
//                 connect or the user's disconnect; path=vpn 30 s after the connect came up.
//                 Both with cpu_pct (system, ours), loss_pct (10 pings), wifi_signal
//   diag/event    sleep, resume, net_change, core_exit
//   diag/sites    with path=vpn: a few services through the tunnel, status and time only
//   diag/compare  with path=vpn: the same server's variants in the subscription (sing-box and
//                 Xray, the V2Ray core) through the core's speed test, 3 MB / 5 s each
//   diag/servers  the latest latency of every server of the subscription
//   diag/traffic  once a minute while connected
//   diag/fail     every connect that did not come up: server, protocol, transport, class
//   diag/run      the end of each run: what was done and how long it took
//
// No addresses, links, keys or visited sites: only our own labels, numbers and server names.

#include "include/ui/shadowlos/ShadowlosJournal.hpp"

#if SHADOWLOS_DEV

#include "include/api/RPC.h"
#include <QRandomGenerator>
#include <QJsonArray>
#include "include/ui/mainwindow.h"
#include "include/configs/common/Outbound.h"
#include "include/configs/generate.h"
#include "include/global/Utils.hpp"
#include "include/database/DatabaseManager.h"
#include "include/database/GroupsRepo.h"
#include "include/database/ProfilesRepo.h"
#include "include/database/RoutesRepo.h"
#include "include/database/SettingsRepo.h"
#include "include/database/entities/Group.h"
#include "include/database/entities/Profile.h"
#include "include/database/entities/RouteProfile.h"
#include "include/global/Logger.hpp"
#include "include/global/ShadowlosBootstrap.hpp"

#include <QAction>
#include <QAbstractNativeEventFilter>
#include <QClipboard>
#include <QHostInfo>
#include <QProcess>
#include <QRegularExpression>
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QTcpServer>
#include <QCryptographicHash>
#include <QDateTime>
#include <QElapsedTimer>
#include <QGuiApplication>
#include <QMenu>
#include <QMutex>
#include <QMutexLocker>
#include <QNetworkAccessManager>
#include <QNetworkInterface>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPointer>
#include <QSettings>
#include <QSysInfo>
#include <QThread>
#include <QTimer>
#include <QUrl>
#include <QWidget>

#include <atomic>
#include <memory>

#ifdef Q_OS_WIN
#include <winsock2.h>
#include <windows.h>
#include <iphlpapi.h>
#include <icmpapi.h>
#include <shlobj.h>
#endif

namespace Shadowlos::Journal {

    namespace {

        // Our own server main, never the CDN: the APK, read only up to the cap.
        constexpr auto kSpeedUrl = "https://master.shadowlos.xyz/api/mobile/app/download";
        constexpr qint64 kSpeedBytes = 10 * 1000 * 1000;
        constexpr qint64 kSpeedBytesCdn = 1000 * 1000; // CDN and БС servers are paid traffic
        constexpr int kSpeedMs = 5000;
        constexpr int kSiteMs = 8000;
        constexpr int kAfterConnectMs = 30 * 1000;
        constexpr int kTrafficEveryMs = 60 * 1000;
        constexpr int kServersMax = 60;
        // Upload and the core's compare download go to Cloudflare's speed test through the tunnel:
        // our server has no receiver, and an exact size keeps each pass small.
        constexpr auto kUploadUrl = "https://speed.cloudflare.com/__up";
        constexpr qint64 kUploadBytes = 8 * 1000 * 1000; // a ceiling: the send stops at kSpeedMs
        constexpr qint64 kUploadBytesCdn = 1000 * 1000;
        // The core's compare download reads our own APK (kSpeedUrl) through each variant for
        // kCompareMs, whatever the line: 1.0.48-dev showed cachefly's 10mb.test is a 24-byte page
        // and its 1mb.test answered the core with 11 bytes.
        constexpr int kCompareMs = 6000;
        constexpr int kCompareMax = 3;

        struct Site {
            const char *key;
            const char *url;
        };
        // yt, ig, tg, gosuslugi (goes the way the user's routes send it), ya.
        constexpr Site kSites[] = {
            {"yt", "https://www.youtube.com/generate_204"},
            {"ig", "https://www.instagram.com/"},
            {"tg", "https://web.telegram.org/"},
            {"gosuslugi", "https://www.gosuslugi.ru/"},
            {"ya", "https://ya.ru/"},
        };

        // Per-second traffic from the stats thread; read and reset by the minute timer.
        struct Traffic {
            std::atomic<qint64> up{0}, down{0}, peakDown{0};
            std::atomic<int> idleSecs{0}, maxIdle{0};
            std::atomic<int> coreErr{0}, dnsFail{0}, connects{0};
        };

        Traffic &traffic() {
            static Traffic t;
            return t;
        }

        struct State {
            QPointer<QWidget> window;
            QPointer<QNetworkAccessManager> nam;
            QPointer<QTimer> minute;
            QMutex mutex; // profile: set on a worker thread
            std::shared_ptr<Configs::Profile> profile;
            QString lastVpnDay;     // UTC day of the last path=vpn run
            QByteArray lastVpnNet;  // network key of the last path=vpn run
            QByteArray lastDirectNet;
            bool directBusy = false, vpnBusy = false;
        };

        State &st() {
            static State s;
            return s;
        }

        Configs::SettingsRepo *settings() {
            return Configs::dataManager->settingsRepo.get();
        }

        QString q(QString v) {
            v.replace(u'"', u'\'');
            v = v.simplified();
            return v.contains(u' ') || v.isEmpty() ? u'"' + v + u'"' : v;
        }

        QString today() {
            return QDateTime::currentDateTimeUtc().date().toString(Qt::ISODate);
        }

        bool tunMode() {
            return settings()->spmode_vpn;
        }

        QString modeWord() {
            if (settings()->spmode_vpn) return QStringLiteral("tun");
            if (settings()->spmode_system_proxy) return QStringLiteral("proxy");
            return QStringLiteral("off");
        }

        std::shared_ptr<Configs::Group> managedGroup() {
            for (const int id : Configs::dataManager->groupsRepo->GetGroupsTabOrder()) {
                auto g = Configs::dataManager->groupsRepo->GetGroup(id);
                if (g && g->url.contains(QStringLiteral("user_id_hash="))) return g;
            }
            return nullptr;
        }

        bool isCdn(const std::shared_ptr<Configs::Profile> &p) {
            if (!p || !p->outbound) return false;
            const QString n = p->outbound->name;
            return n.contains(QStringLiteral("БС")) || n.contains(QStringLiteral("CDN"), Qt::CaseInsensitive);
        }

        QString serverFields(const std::shared_ptr<Configs::Profile> &p) {
            if (!p || !p->outbound) return QStringLiteral("label=\"\"");
            const auto sec = p->outbound->GetSecurity();
            return QStringLiteral("label=%1 proto=%2 transport=%3 security=%4 cdn=%5")
                .arg(q(p->outbound->name), q(p->type), q(sec.transport.isEmpty() ? QStringLiteral("tcp") : sec.transport),
                     q(sec.label.isEmpty() ? QStringLiteral("none") : sec.label))
                .arg(isCdn(p) ? 1 : 0);
        }

        std::shared_ptr<Configs::Profile> currentProfile() {
            QMutexLocker lock(&st().mutex);
            return st().profile;
        }

        // ── env ──────────────────────────────────────────────────────────────

        QString otherVpnAdapters() {
            static const char *kinds[][2] = {
                {"wireguard", "WireGuard"}, {"amnezia", "AmneziaWG"}, {"openvpn", "OpenVPN"}, {"tap-windows", "OpenVPN TAP"},
                {"outline", "Outline"}, {"warp", "Cloudflare WARP"}, {"cloudflare", "Cloudflare WARP"},
                {"zerotier", "ZeroTier"}, {"hamachi", "Hamachi"}, {"radmin", "Radmin VPN"}, {"tailscale", "Tailscale"},
                {"kaspersky", "Kaspersky VPN"}, {"proton", "ProtonVPN"}, {"nord", "NordVPN"}, {"hiddify", "Hiddify"},
                {"v2ray", "v2ray"}, {"sing-box", "sing-box"}, {"wintun", "Wintun"},
            };
            QStringList found;
            for (const auto &iface : QNetworkInterface::allInterfaces()) {
                const QString name = (iface.humanReadableName() + u' ' + iface.name()).toLower();
                if (name.contains(QStringLiteral("throne"))) continue; // ours
                for (const auto &k : kinds) {
                    if (name.contains(QLatin1String(k[0]))) {
                        const QString label = QString::fromUtf8(k[1]);
                        if (!found.contains(label)) found << label;
                        break;
                    }
                }
            }
            return found.join(u',');
        }

        // The system proxy as the app found it at start: 0 off, 1 ours (left from a run that
        // did not clean up), 2 someone else's. Read once in DiagInstall; nothing is sent then.
        int sysProxyAtStart = -1;

        int systemProxyState() {
#ifdef Q_OS_WIN
            QSettings inet(QStringLiteral("HKEY_CURRENT_USER\\Software\\Microsoft\\Windows\\CurrentVersion\\Internet Settings"),
                           QSettings::NativeFormat);
            if (inet.value(QStringLiteral("ProxyEnable")).toInt() == 0) return 0;
            return inet.value(QStringLiteral("ProxyServer")).toString().contains(QStringLiteral(":%1").arg(settings()->inbound_socks_port)) ? 1 : 2;
#else
            return 0;
#endif
        }

        bool otherSystemProxy() {
#ifdef Q_OS_WIN
            QSettings inet(QStringLiteral("HKEY_CURRENT_USER\\Software\\Microsoft\\Windows\\CurrentVersion\\Internet Settings"),
                           QSettings::NativeFormat);
            if (inet.value(QStringLiteral("ProxyEnable")).toInt() == 0) return false;
            const QString server = inet.value(QStringLiteral("ProxyServer")).toString();
            return !server.contains(QStringLiteral(":%1").arg(settings()->inbound_socks_port));
#else
            return false;
#endif
        }

        QString memory() {
#ifdef Q_OS_WIN
            MEMORYSTATUSEX m{};
            m.dwLength = sizeof(m);
            if (GlobalMemoryStatusEx(&m)) {
                return QStringLiteral("ram_gb=%1 ram_free_gb=%2")
                    .arg(double(m.ullTotalPhys) / 1e9, 0, 'f', 1)
                    .arg(double(m.ullAvailPhys) / 1e9, 0, 'f', 1);
            }
#endif
            return QStringLiteral("ram_gb=0 ram_free_gb=0");
        }

        bool isAdmin() {
#ifdef Q_OS_WIN
            return IsUserAnAdmin();
#else
            return false;
#endif
        }

        QString subscriptionFields() {
            const auto g = managedGroup();
            if (!g) return QStringLiteral("sub=none");
            QString plan;
            // Our announcement: a «Текущий план» heading, then the plan.
            const QStringList lines = g->sub_info.announce.split(u'\n', Qt::SkipEmptyParts);
            for (int i = 0; i < lines.size(); ++i) {
                if (lines[i].contains(QStringLiteral("план"), Qt::CaseInsensitive) && i + 1 < lines.size()) {
                    plan = lines[i + 1].trimmed();
                    break;
                }
            }
            const auto &info = g->sub_info;
            QString left = QStringLiteral("-1");
            if (info.valid && info.total > 0) left = QString::number(double(info.total - info.upload - info.download) / 1e9, 'f', 2);
            const qint64 age = g->sub_last_update > 0 ? (QDateTime::currentSecsSinceEpoch() - g->sub_last_update) / 60 : -1;
            return QStringLiteral("plan=%1 traffic_left_gb=%2 expire_days=%3 sub_age_min=%4 servers=%5")
                .arg(q(plan.left(40)), left)
                .arg(info.expire > 0 ? (info.expire - QDateTime::currentSecsSinceEpoch()) / 86400 : -1)
                .arg(age)
                .arg(g->Profiles().size());
        }

        // Where the app runs from and whether its parts are there (complaints: «не запускается»,
        // «сломалось после обновления»): a temp folder or an archive view, the core's size and
        // date, Wintun, and whether something else holds our local port while we are off.
        QString installFields(bool tunnelUp) {
            const QString dir = QCoreApplication::applicationDirPath();
            const QString low = dir.toLower();
            const bool tempDir = low.contains(QStringLiteral("/temp/")) || low.contains(QStringLiteral("/tmp/")) ||
                                 low.contains(QStringLiteral(".zip")) || low.contains(QStringLiteral("/appdata/local/temp"));
            const QFileInfo core(QDir(dir).filePath(QStringLiteral("ThroneCore.exe")));
            // Our TUN adapter (Wintun is inside the core): only known while TUN is up.
            const int wintun = tunMode() && tunnelUp ? (TunAdapterUp() ? 1 : 0) : -1;
            QString port = QStringLiteral("unknown");
            if (!tunnelUp && !settings()->spmode_system_proxy) {
                QTcpServer probe;
                port = probe.listen(QHostAddress(settings()->inbound_address), quint16(settings()->inbound_socks_port)) ? QStringLiteral("0")
                                                                                                                           : QStringLiteral("1");
                probe.close();
            }
            return QStringLiteral("launch_dir_ok=%1 core_size=%2 core_date=%3 wintun_ok=%4 port_busy=%5")
                .arg(tempDir ? 0 : 1)
                .arg(core.exists() ? core.size() : -1)
                .arg(core.exists() ? core.lastModified().toUTC().toString(QStringLiteral("yyyyMMdd")) : QStringLiteral("none"))
                .arg(wintun)
                .arg(port);
        }

        void writeEnv(const QString &reason) {
            auto *s = settings();
            QString netType;
            CurrentNetworkKey(&netType);
            if (netType.isEmpty()) netType = LatestGeo().value(QStringLiteral("net_type")).toString();
            QString route;
            if (auto r = Configs::dataManager->routesRepo->GetRouteProfile(s->current_route_id)) route = r->name;
            const QString d =
                QStringLiteral("reason=%1 code=%2 os=%3 build=%4 arch=%5 cpu=%6 %7 net=%8 mode=%9")
                    .arg(reason, JournalCode(), q(QSysInfo::prettyProductName()), q(QSysInfo::kernelVersion()),
                         QSysInfo::currentCpuArchitecture())
                    .arg(QThread::idealThreadCount())
                    .arg(memory(), q(netType.isEmpty() ? QStringLiteral("unknown") : netType), modeWord()) +
                QStringLiteral(" tun_stack=%1 mtu=%2 ipv6=%3 dns_remote=%4 dns_direct=%5 kill_switch=%6 route_profile=%7 admin=%8")
                    .arg(q(s->vpn_implementation))
                    .arg(s->vpn_mtu)
                    .arg(s->vpn_ipv6 ? 1 : 0)
                    .arg(q(s->remote_dns.contains(QStringLiteral("://")) ? QUrl(s->remote_dns).scheme() : s->remote_dns.left(20)),
                         q(s->direct_dns.contains(QStringLiteral("://")) ? QUrl(s->direct_dns).scheme() : s->direct_dns.left(20)))
                    .arg(s->shadowlos_kill_switch ? 1 : 0)
                    .arg(q(route), QString::number(isAdmin() ? 1 : 0)) +
                QStringLiteral(" other_vpn=%1 sys_proxy_other=%2 sys_proxy_start=%3 ").arg(q(otherVpnAdapters())).arg(otherSystemProxy() ? 1 : 0).arg(sysProxyAtStart) +
                installFields(TunnelActive()) + u' ' +
                subscriptionFields();
            Event("diag", "env", "ok", d);
        }

        // ── speed and sites ──────────────────────────────────────────────────

        struct Measure {
            qint64 bytes = 0;
            qint64 headersMs = -1, firstByteMs = -1, totalMs = 0;
            int status = 0;
            QString err;
        };

        void autoCheck(const Measure &m); // the automatic pick's look, below

        // ── per-network memory, collection only (Ivan 29.12: nothing decides on it yet) ──

        // The last direct speed per network key, from the direct looks the run already takes.
        // Kept on disk for 7 days per network (a TUN user gets a direct look rarely).
        constexpr qint64 kDirectKeepSecs = 7 * 24 * 60 * 60;

        QString directPath() {
            return Configs::GetBasePath() + QStringLiteral("/shadowlos-net-direct.json");
        }

        QHash<QByteArray, QPair<double, qint64>> &directMbps() {
            static QHash<QByteArray, QPair<double, qint64>> h;
            static bool loaded = false;
            if (!loaded) {
                loaded = true;
                QFile f(directPath());
                const qint64 now = QDateTime::currentSecsSinceEpoch();
                if (f.open(QIODevice::ReadOnly)) {
                    const auto o = QJsonDocument::fromJson(f.readAll()).object();
                    for (auto it = o.begin(); it != o.end(); ++it) {
                        const auto a = it.value().toArray();
                        if (a.size() == 2 && now - a[1].toInteger() < kDirectKeepSecs)
                            h.insert(QByteArray::fromHex(it.key().toLatin1()), {a[0].toDouble(), a[1].toInteger()});
                    }
                }
            }
            return h;
        }

        double directMbpsFor(const QByteArray &key) {
            const auto v = directMbps().value(key, {-1.0, 0});
            return QDateTime::currentSecsSinceEpoch() - v.second < kDirectKeepSecs ? v.first : -1.0;
        }

        double measureMbps(const Measure &m) {
            const double secs = m.firstByteMs >= 0 ? double(qMax<qint64>(1, m.totalMs - m.firstByteMs)) / 1000.0 : 0;
            return secs > 0 ? double(m.bytes) * 8.0 / 1e6 / secs : 0;
        }

        void noteDirect(const Measure &m) {
            if (m.bytes <= 0 || !ConsentOn()) return;
            const qint64 now = QDateTime::currentSecsSinceEpoch();
            directMbps().insert(CurrentNetworkKey(), {measureMbps(m), now});
            QJsonObject o;
            for (auto it = directMbps().cbegin(); it != directMbps().cend(); ++it)
                if (now - it.value().second < kDirectKeepSecs) o.insert(QString::fromLatin1(it.key().toHex()), QJsonArray{it.value().first, it.value().second});
            QFile f(directPath());
            if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) f.write(QJsonDocument(o).toJson(QJsonDocument::Compact));
        }

        QString netId() {
            return QString::fromLatin1(CurrentNetworkKey().toHex().left(12));
        }

        QString serverFields(const std::shared_ptr<Configs::Profile> &p);

        // diag/netmem: how a server did on this network. net_id is a short piece of the hashed
        // network key (two Wi-Fi networks differ by the gateway); no name, no address. Ivan's
        // «bad» line: under a third of the direct speed, and 5 Mbit/s is the floor.
        void netMemLine(const QString &source, const std::shared_ptr<Configs::Profile> &p, const Measure *m, const QString &up = {}) {
            QString type;
            const QByteArray key = CurrentNetworkKey(&type);
            const double direct = directMbpsFor(key);
            QString verdict = up.isEmpty() ? QStringLiteral("fail") : QStringLiteral("up"), speed = QStringLiteral("mbps=-1");
            if (m) {
                const double mbps = measureMbps(*m);
                speed = QStringLiteral("mbps=%1").arg(mbps, 0, 'f', 2);
                if (m->bytes > 0) verdict = mbps < qMax(5.0, direct > 0 ? direct / 3.0 : 0.0) ? QStringLiteral("slow") : QStringLiteral("good");
            }
            Event("diag", "netmem", verdict == QStringLiteral("fail") ? "fail" : "ok",
                  QStringLiteral("net_id=%1 net_type=%2 source=%3 verdict=%4 %5 direct_mbps=%6 ")
                          .arg(QString::fromLatin1(key.toHex().left(12)), type.isEmpty() ? QStringLiteral("none") : type, source, verdict, speed)
                          .arg(direct, 0, 'f', 2) +
                      serverFields(p) + QStringLiteral(" latency_ms=%1").arg(p ? p->latency : -1) + up);
        }

        // Reads url until cap bytes or kSpeedMs; done runs once on the UI thread.
        void download(const QNetworkProxy &proxy, qint64 cap, std::function<void(const Measure &)> done) {
            auto *nam = st().nam.data();
            if (!nam) return;
            nam->setProxy(proxy);
            QNetworkRequest req{QUrl(QString::fromLatin1(kSpeedUrl))};
            req.setAttribute(QNetworkRequest::CacheLoadControlAttribute, QNetworkRequest::AlwaysNetwork);
            req.setRawHeader("Range", QByteArray("bytes=0-") + QByteArray::number(cap - 1));
            req.setTransferTimeout(kSpeedMs + 5000);
            auto *reply = nam->get(req);
            auto m = std::make_shared<Measure>();
            auto clock = std::make_shared<QElapsedTimer>();
            clock->start();
            auto finished = std::make_shared<bool>(false);
            const auto finish = [reply, m, clock, finished, done](const QString &err) {
                if (*finished) return;
                *finished = true;
                m->totalMs = clock->elapsed();
                if (m->err.isEmpty()) m->err = err;
                m->status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
                reply->disconnect();
                reply->abort();
                reply->deleteLater();
                done(*m);
            };
            QObject::connect(reply, &QNetworkReply::metaDataChanged, reply, [m, clock] {
                if (m->headersMs < 0) m->headersMs = clock->elapsed();
            });
            QObject::connect(reply, &QIODevice::readyRead, reply, [reply, m, clock, cap, finish] {
                if (m->firstByteMs < 0) m->firstByteMs = clock->elapsed();
                m->bytes += reply->readAll().size();
                if (m->bytes >= cap) finish({});
            });
            QObject::connect(reply, &QNetworkReply::finished, reply, [reply, finish] {
                finish(reply->error() == QNetworkReply::NoError || reply->error() == QNetworkReply::OperationCanceledError
                           ? QString()
                           : reply->errorString().left(120));
            });
            QTimer::singleShot(kSpeedMs, reply, [finish] { finish({}); });
        }

        QString measureFields(const Measure &m) {
            const double secs = m.firstByteMs >= 0 ? double(qMax<qint64>(1, m.totalMs - m.firstByteMs)) / 1000.0 : 0;
            const double mbps = secs > 0 ? double(m.bytes) * 8.0 / 1e6 / secs : 0;
            return QStringLiteral("target=main status=%1 bytes=%2 mbps=%3 latency_ms=%4 ttfb_ms=%5")
                .arg(m.status)
                .arg(m.bytes)
                .arg(mbps, 0, 'f', 2)
                .arg(m.headersMs)
                .arg(m.firstByteMs);
        }

        // CPU use over a measurement: the whole system and our two processes (GUI and core
        // count as one: the core is a child, so only the GUI is read; the system share covers it).
        struct CpuClock {
#ifdef Q_OS_WIN
            ULONGLONG idle = 0, kernel = 0, user = 0, ourK = 0, ourU = 0;
#endif
            qint64 wallMs = 0;
        };

#ifdef Q_OS_WIN
        ULONGLONG ft(const FILETIME &f) {
            return (ULONGLONG(f.dwHighDateTime) << 32) | f.dwLowDateTime;
        }
#endif

        CpuClock cpuNow() {
            CpuClock c;
            c.wallMs = QDateTime::currentMSecsSinceEpoch();
#ifdef Q_OS_WIN
            FILETIME i, k, u, cr, ex, ok, ou;
            if (GetSystemTimes(&i, &k, &u)) {
                c.idle = ft(i);
                c.kernel = ft(k);
                c.user = ft(u);
            }
            if (GetProcessTimes(GetCurrentProcess(), &cr, &ex, &ok, &ou)) {
                c.ourK = ft(ok);
                c.ourU = ft(ou);
            }
#endif
            return c;
        }

        QString cpuFields(const CpuClock &a, const CpuClock &b) {
#ifdef Q_OS_WIN
            const double total = double((b.kernel - a.kernel) + (b.user - a.user));
            if (total <= 0) return QStringLiteral("cpu_pct=-1 cpu_ours_pct=-1");
            const double busy = total - double(b.idle - a.idle);
            const double ours = double((b.ourK - a.ourK) + (b.ourU - a.ourU));
            return QStringLiteral("cpu_pct=%1 cpu_ours_pct=%2").arg(int(100.0 * busy / total)).arg(int(100.0 * ours / total));
#else
            Q_UNUSED(a)
            Q_UNUSED(b)
            return QStringLiteral("cpu_pct=-1 cpu_ours_pct=-1");
#endif
        }

        // Wi-Fi signal in percent from netsh (-1: not on Wi-Fi or unknown). Blocking, worker thread.
        int wifiSignal() {
#ifdef Q_OS_WIN
            QProcess p;
            p.start(QStringLiteral("netsh"), {QStringLiteral("wlan"), QStringLiteral("show"), QStringLiteral("interfaces")});
            if (!p.waitForFinished(4000)) {
                p.kill();
                return -1;
            }
            static const QRegularExpression re(QStringLiteral(R"((\d{1,3})\s*%)"));
            const auto m = re.match(QString::fromLocal8Bit(p.readAllStandardOutput()));
            return m.hasMatch() ? m.captured(1).toInt() : -1;
#else
            return -1;
#endif
        }

        // Ten ICMP echoes to host, 300 ms apart: percent lost and the average round trip
        // (-1 when nothing came back). Blocking, worker thread. Off the tunnel in TUN mode
        // they would go through it, which is what path=vpn wants anyway.
        QString pingFields(const QString &host) {
#ifdef Q_OS_WIN
            const QHostInfo info = QHostInfo::fromName(host);
            QHostAddress addr;
            for (const auto &a : info.addresses()) {
                if (a.protocol() == QAbstractSocket::IPv4Protocol) {
                    addr = a;
                    break;
                }
            }
            if (addr.isNull()) return QStringLiteral("loss_pct=-1 ping_ms=-1");
            HANDLE icmp = IcmpCreateFile();
            if (icmp == INVALID_HANDLE_VALUE) return QStringLiteral("loss_pct=-1 ping_ms=-1");
            char payload[32] = "shadowlos-diag";
            const DWORD replySize = sizeof(ICMP_ECHO_REPLY) + sizeof(payload) + 8;
            QByteArray reply(int(replySize), 0);
            int got = 0;
            qint64 sum = 0;
            for (int i = 0; i < 10; ++i) {
                const DWORD n = IcmpSendEcho(icmp, htonl(addr.toIPv4Address()), payload, sizeof(payload), nullptr,
                                             reply.data(), replySize, 1000);
                const auto *r = reinterpret_cast<const ICMP_ECHO_REPLY *>(reply.constData());
                if (n > 0 && r->Status == IP_SUCCESS) {
                    ++got;
                    sum += r->RoundTripTime;
                }
                QThread::msleep(300);
            }
            IcmpCloseHandle(icmp);
            return QStringLiteral("loss_pct=%1 ping_ms=%2").arg((10 - got) * 10).arg(got ? sum / got : -1);
#else
            Q_UNUSED(host)
            return QStringLiteral("loss_pct=-1 ping_ms=-1");
#endif
        }

        // Pings and Wi-Fi on a worker, then done(fields) on the UI thread.
        void lineQuality(const QString &host, std::function<void(const QString &)> done) {
            auto *window = st().window.data();
            if (!window) return done(QStringLiteral("loss_pct=-1 ping_ms=-1 wifi_signal=-1"));
            QPointer<QWidget> guard(window);
            auto *thread = QThread::create([host, done, guard] {
                const QString fields = pingFields(host) + QStringLiteral(" wifi_signal=%1").arg(wifiSignal());
                QMetaObject::invokeMethod(qApp, [fields, done, guard] {
                    if (guard) done(fields);
                }, Qt::QueuedConnection);
            });
            QObject::connect(thread, &QThread::finished, thread, &QObject::deleteLater);
            thread->start();
        }

        QNetworkProxy tunnelProxy() {
            if (tunMode()) return QNetworkProxy(QNetworkProxy::NoProxy);
            // The mixed inbound as an HTTP proxy, like the DNS warm-up (Qt's SOCKS5 got
            // «Connection closed» there on the 1.0.47-dev test).
            QString host = settings()->inbound_address;
            if (host.isEmpty() || host == QStringLiteral("0.0.0.0") || host == QStringLiteral("::")) host = QStringLiteral("127.0.0.1");
            return QNetworkProxy(QNetworkProxy::HttpProxy, host, quint16(settings()->inbound_socks_port));
        }

        void runDirect(const QString &trigger) {
            auto &s = st();
            if (s.directBusy || !OffVpnNow()) return;
            s.directBusy = true;
            QElapsedTimer runClock;
            runClock.start();
            const CpuClock cpu0 = cpuNow();
            download(QNetworkProxy(QNetworkProxy::NoProxy), kSpeedBytes, [trigger, runClock, cpu0](const Measure &m) {
                const QString cpu = cpuFields(cpu0, cpuNow());
                lineQuality(QUrl(QString::fromLatin1(kSpeedUrl)).host(), [trigger, runClock, m, cpu](const QString &quality) {
                    st().directBusy = false;
                    noteDirect(m);
                    QString net;
                    st().lastDirectNet = CurrentNetworkKey(&net);
                    Event("diag", "speed", m.bytes > 0 ? "ok" : "fail",
                          QStringLiteral("path=direct trigger=%1 net=%2 net_id=%3 ").arg(trigger, q(net), netId()) + measureFields(m) + u' ' + cpu + u' ' +
                              quality,
                          m.err, m.totalMs);
                    Event("diag", "run", "ok", QStringLiteral("what=direct trigger=%1").arg(trigger), {}, runClock.elapsed());
                    UploadSoon();
                });
            });
        }

        void runSites(std::function<void()> done) {
            auto *nam = st().nam.data();
            if (!nam) return done();
            nam->setProxy(tunnelProxy());
            auto left = std::make_shared<int>(int(std::size(kSites)));
            auto results = std::make_shared<QStringList>();
            for (const auto &site : kSites) {
                QNetworkRequest req{QUrl(QString::fromLatin1(site.url))};
                req.setTransferTimeout(kSiteMs);
                req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
                auto clock = std::make_shared<QElapsedTimer>();
                clock->start();
                auto *reply = nam->head(req);
                const QString key = QString::fromLatin1(site.key);
                QObject::connect(reply, &QNetworkReply::finished, reply, [reply, clock, key, left, results, done] {
                    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
                    QString err;
                    if (status == 0) {
                        switch (reply->error()) {
                            case QNetworkReply::TimeoutError:
                            case QNetworkReply::OperationCanceledError: err = QStringLiteral("timeout"); break;
                            case QNetworkReply::HostNotFoundError: err = QStringLiteral("dns"); break;
                            case QNetworkReply::ConnectionRefusedError: err = QStringLiteral("refused"); break;
                            case QNetworkReply::RemoteHostClosedError: err = QStringLiteral("reset"); break;
                            case QNetworkReply::SslHandshakeFailedError: err = QStringLiteral("tls"); break;
                            default: err = QStringLiteral("other"); break;
                        }
                    }
                    *results << QStringLiteral("%1=%2/%3").arg(key, status ? QString::number(status) : err).arg(clock->elapsed());
                    reply->deleteLater();
                    if (--*left == 0) {
                        results->sort();
                        Event("diag", "sites", "ok", QStringLiteral("mode=%1 ").arg(modeWord()) + results->join(u' '));
                        done();
                    }
                });
            }
        }

        void writeServers() {
            const auto g = managedGroup();
            if (!g) return;
            int n = 0;
            for (const int id : g->Profiles()) {
                if (++n > kServersMax) break;
                auto p = Configs::dataManager->profilesRepo->GetProfile(id);
                if (!p || !p->outbound) continue;
                // The latency test is a real HTTP request through the server, so a latency means
                // data went through, not only a handshake.
                // The latency test's verdicts: -1 no answer, -2 connects but the test could not
                // run through it (a VPN-type server), -3 answered but the volume check failed.
                QString lat;
                if (p->latency > 0) lat = QStringLiteral("latency_ms=%1 data_ok=1").arg(p->latency);
                else if (p->latency == Configs::kLatencyConnectOnly) lat = QStringLiteral("err=connect_only data_ok=-1");
                else if (p->latency == Configs::kLatencyBlocked) lat = QStringLiteral("err=volume data_ok=0");
                else if (p->latency < 0) lat = QStringLiteral("err=fail data_ok=0");
                else lat = QStringLiteral("err=untested data_ok=-1");
                lat += QStringLiteral(" age_s=%1").arg(p->latency_at > 0 ? QDateTime::currentSecsSinceEpoch() - p->latency_at : -1);
                Event("diag", "servers", "ok", serverFields(p) + u' ' + lat);
            }
        }

        // POSTs bytes through proxy; done(up_mbps or -1, error) on the UI thread.
        void upload(const QNetworkProxy &proxy, qint64 bytes, std::function<void(double, qint64, const QString &)> done) {
            auto *nam = st().nam.data();
            if (!nam) return done(-1, 0, QStringLiteral("no nam"));
            nam->setProxy(proxy);
            QNetworkRequest req{QUrl(QString::fromLatin1(kUploadUrl))};
            req.setHeader(QNetworkRequest::ContentTypeHeader, QByteArrayLiteral("application/octet-stream"));
            req.setHeader(QNetworkRequest::UserAgentHeader, QByteArrayLiteral("Mozilla/5.0 (Windows NT 10.0; Win64; x64)"));
            req.setTransferTimeout(kSpeedMs + 3000);
            // Qt's HTTP/2 sent no uploadProgress in 1.0.48-dev (up_bytes=0 on every PC).
            req.setAttribute(QNetworkRequest::Http2AllowedAttribute, false);
            auto clock = std::make_shared<QElapsedTimer>();
            clock->start();
            auto *reply = nam->post(req, QByteArray(int(bytes), '0'));
            // Bounded by time, not size (1.0.47-dev: 2 MB did not fit a 2-7 Mbit/s line): after
            // kSpeedMs whatever went out is the measure. done gets up_mbps and the bytes sent.
            auto sent = std::make_shared<qint64>(0);
            auto finished = std::make_shared<bool>(false);
            QObject::connect(reply, &QNetworkReply::uploadProgress, reply, [sent](qint64 n, qint64) { *sent = n; });
            const auto finish = [reply, clock, sent, finished, done, bytes](bool cut) {
                if (*finished) return;
                *finished = true;
                const qint64 ms = qMax<qint64>(1, clock->elapsed());
                const bool whole = !cut && reply->error() == QNetworkReply::NoError;
                if (whole) *sent = bytes;
                const QString err = *sent > 0 ? QString() : cut ? QStringLiteral("nothing sent in %1 ms").arg(kSpeedMs) : reply->errorString().left(120);
                reply->disconnect();
                reply->abort();
                reply->deleteLater();
                done(*sent > 0 ? double(*sent) * 8.0 / 1e6 / (double(ms) / 1000.0) : -1, *sent, err);
            };
            QObject::connect(reply, &QNetworkReply::finished, reply, [finish] { finish(false); });
            QTimer::singleShot(kSpeedMs, reply, [finish] { finish(true); });
        }

        // The server's variants in the subscription: the same address under other cores or
        // transports (current first, CDN ones left out: paid traffic).
        QList<std::shared_ptr<Configs::Profile>> variantsOf(const std::shared_ptr<Configs::Profile> &p) {
            QList<std::shared_ptr<Configs::Profile>> out;
            if (!p || !p->outbound || isCdn(p)) return out;
            out << p;
            const auto g = managedGroup();
            if (!g) return out;
            for (const int id : g->Profiles()) {
                if (out.size() >= kCompareMax) break;
                if (id == p->id) continue;
                auto v = Configs::dataManager->profilesRepo->GetProfile(id);
                if (v && v->outbound && !isCdn(v) && v->outbound->server == p->outbound->server) out << v;
            }
            return out;
        }

        bool russianExit(const std::shared_ptr<Configs::Profile> &p);

        // Besides the variants, two other servers of this network (Исследование «Авто» 29.12:
        // latency against speed): the best by latency, and one at random that passed volume.
        QList<QPair<std::shared_ptr<Configs::Profile>, QString>> compareTargets(const std::shared_ptr<Configs::Profile> &p) {
            QList<QPair<std::shared_ptr<Configs::Profile>, QString>> out;
            const auto variants = variantsOf(p);
            for (int i = 0; i < variants.size(); ++i) out << qMakePair(variants[i], QString::fromLatin1(i == 0 ? "current" : "variant"));
            const auto g = managedGroup();
            if (!g || !p || !p->outbound) return out;
            QList<std::shared_ptr<Configs::Profile>> others;
            std::shared_ptr<Configs::Profile> best;
            for (const int id : g->Profiles()) {
                auto v = Configs::dataManager->profilesRepo->GetProfile(id);
                if (!v || !v->outbound || v->latency <= 0 || isCdn(v) || russianExit(v)) continue;
                if (v->outbound->server == p->outbound->server) continue;
                if (v->type != QStringLiteral("vless") && v->type != QStringLiteral("xrayvless")) continue;
                others << v;
                if (!best || v->latency < best->latency) best = v;
            }
            if (best) out << qMakePair(best, QStringLiteral("best_latency"));
            others.removeIf([&best](const auto &v) { return v == best; });
            if (!others.isEmpty()) out << qMakePair(others[int(QRandomGenerator::global()->bounded(others.size()))], QStringLiteral("random"));
            return out;
        }

        // One core speed test per target, on a worker; one diag/compare line each, then done().
        void runCompare(const std::shared_ptr<Configs::Profile> &p, double lineMbps, std::function<void()> done) {
            const auto targets = compareTargets(p);
            if (targets.isEmpty() || !API::defaultClient) return done();
            QPointer<QWidget> guard(st().window);
            Q_UNUSED(lineMbps)
            const QString net = QString::fromLatin1(CurrentNetworkKey().toHex().left(12));
            auto *thread = QThread::create([targets, done, guard, net] {
                QStringList lines;
                for (const auto &t : targets) {
                    const auto &v = t.first;
                    const CpuClock cpu0 = cpuNow();
                    auto build = Configs::BuildTestConfig({v});
                    libcore::SpeedTestRequest req;
                    if (!build->error.isEmpty()) {
                        lines << serverFields(v) + QStringLiteral(" variant=%1 err=build").arg(q(v->type));
                        continue;
                    }
                    if (!build->fullConfigs.isEmpty()) {
                        req.config = build->fullConfigs.first().toStdString();
                        req.use_default_outbound = true;
                    } else {
                        req.config = QJsonObject2QString(build->coreConfig, false).toStdString();
                        for (const auto &tag : build->outboundTags) req.outbound_tags.push_back(tag.toStdString());
                        req.xray_config = build->isXrayNeeded ? QJsonObject2QString(build->xrayConfig, true).toStdString() : std::string();
                        req.need_xray = build->isXrayNeeded;
                        for (const auto &xc : build->xrayFullConfigs) req.xray_full_configs.push_back(xc.toStdString());
                        req.xray_outbound_dns_strategy = build->xrayDnsStrategy.toStdString();
                    }
                    req.simple_download = true;
                    req.simple_download_addr = std::string(kSpeedUrl);
                    req.timeout_ms = kCompareMs;
                    bool ok = false;
                    QString coreErr;
                    const auto res = API::defaultClient->SpeedTest(&ok, req, &coreErr);
                    const QString cpu = cpuFields(cpu0, cpuNow());
                    QString fields = serverFields(v) + QStringLiteral(" variant=%1 role=%2 net_id=%3 rtt_ms=%4 secs=%5 ")
                                         .arg(q(v->type), t.second, net).arg(v->latency).arg(kCompareMs / 1000);
                    if (!ok || res.results.empty()) {
                        lines << fields + QStringLiteral("err=%1 ").arg(q(coreErr.left(80))) + cpu;
                        continue;
                    }
                    const auto &r = res.results.front();
                    QString err = QString::fromStdString(r.error.value());
                    // A few bytes over almost no time read as +InfGbps: not a measure.
                    if (err.isEmpty() && r.dl_bytes.value() < 64 * 1024) err = QStringLiteral("too_small");
                    lines << fields +
                                 QStringLiteral("dl=%1 latency_ms=%2 bytes=%3 err=%4 ")
                                     .arg(q(QString::fromStdString(r.dl_speed.value())))
                                     .arg(r.latency.value())
                                     .arg(r.dl_bytes.value())
                                     .arg(q(err.left(80))) +
                                 cpu;
                }
                QMetaObject::invokeMethod(qApp, [lines, done, guard] {
                    for (const auto &l : lines) Event("diag", "compare", "ok", l);
                    if (guard) done();
                }, Qt::QueuedConnection);
            });
            QObject::connect(thread, &QThread::finished, thread, &QObject::deleteLater);
            thread->start();
        }

        void runVpn(const QString &trigger) {
            auto &s = st();
            if (s.vpnBusy || !TunnelActive() || Connecting()) return;
            s.vpnBusy = true;
            s.lastVpnDay = today();
            s.lastVpnNet = CurrentNetworkKey();
            QElapsedTimer runClock;
            runClock.start();
            const auto p = currentProfile();
            const qint64 cap = isCdn(p) ? kSpeedBytesCdn : kSpeedBytes;
            const CpuClock cpu0 = cpuNow();
            download(tunnelProxy(), cap, [trigger, p, runClock, cpu0](const Measure &m) {
                netMemLine(QStringLiteral("vpn_run"), p, &m);
                autoCheck(m);
                const QString cpu = cpuFields(cpu0, cpuNow());
                // The server itself, outside the tunnel in proxy mode; in TUN mode the core sends
                // its own server address around the tunnel, so the pings reach it there too.
                const QString host = p && p->outbound ? p->outbound->server : QString();
                lineQuality(host, [trigger, p, runClock, m, cpu](const QString &quality) {
                  upload(tunnelProxy(), isCdn(p) ? kUploadBytesCdn : kUploadBytes, [trigger, p, runClock, m, cpu, quality](double upMbps, qint64 upBytes, const QString &upErr) {
                    QString extra;
                    if (p) extra = u' ' + serverFields(p) + QStringLiteral(" rtt_ms=%1").arg(p->latency);
                    Event("diag", "speed", m.bytes > 0 ? "ok" : "fail",
                          QStringLiteral("path=vpn trigger=%1 mode=%2 ").arg(trigger, modeWord()) + measureFields(m) +
                              QStringLiteral(" up_mbps=%1 up_bytes=%2 ").arg(upMbps, 0, 'f', 2).arg(upBytes) + cpu + u' ' + quality + extra,
                          m.err.isEmpty() ? (upErr.isEmpty() ? QString() : QStringLiteral("upload: ") + upErr) : m.err, m.totalMs);
                    const double lineMbps = m.firstByteMs >= 0 ? double(m.bytes) * 8.0 / 1e6 / (double(qMax<qint64>(1, m.totalMs - m.firstByteMs)) / 1000.0) : 0;
                    runSites([trigger, p, runClock, lineMbps] {
                        writeServers();
                        runCompare(p, lineMbps, [trigger, runClock] {
                            st().vpnBusy = false;
                            Event("diag", "run", "ok", QStringLiteral("what=vpn,sites,servers,compare trigger=%1").arg(trigger), {},
                                  runClock.elapsed());
                            UploadSoon();
                        });
                    });
                  });
                });
            });
        }

        // ── traffic ──────────────────────────────────────────────────────────

        void trafficMinute() {
            auto &t = traffic();
            const qint64 up = t.up.exchange(0), down = t.down.exchange(0), peak = t.peakDown.exchange(0);
            const int stall = t.maxIdle.exchange(0);
            const int err = t.coreErr.exchange(0), dns = t.dnsFail.exchange(0), reconnects = t.connects.exchange(0);
            if (!TunnelActive()) return;
            Event("diag", "traffic", "ok",
                  serverFields(currentProfile()) +
                      QStringLiteral(" down_b=%1 up_b=%2 peak_down_mbps=%3 stall_s=%4 core_err=%5 dns_fail=%6 reconnects=%7")
                          .arg(down)
                          .arg(up)
                          .arg(double(peak) * 8.0 / 1e6, 0, 'f', 2)
                          .arg(stall)
                          .arg(err)
                          .arg(dns)
                          .arg(reconnects));
        }

        // A new network: direct when off the VPN, the tunnel run when connected.
        void watchNetwork() {
            auto &s = st();
            const QByteArray key = CurrentNetworkKey();
            if (key.isEmpty() || !NetworkSettled()) return;
            // Only while the user's VPN is on: nothing runs with the app merely open.
            if (TunnelActive() && !Connecting() && !s.lastVpnNet.isEmpty() && key != s.lastVpnNet) {
                Event("diag", "event", "ok", QStringLiteral("what=net_change mode=%1").arg(modeWord()));
                runVpn(QStringLiteral("network"));
            }
        }

#ifdef Q_OS_WIN
        // Sleep and resume (complaints «само отключилось»): WM_POWERBROADCAST reaches every
        // top-level window. Only a line, nothing is measured.
        class PowerFilter : public QAbstractNativeEventFilter {
        public:
            bool nativeEventFilter(const QByteArray &type, void *message, qintptr *) override {
                if (type != "windows_generic_MSG") return false;
                const auto *msg = static_cast<const MSG *>(message);
                if (msg->message != WM_POWERBROADCAST || !ConsentOn()) return false;
                const qint64 now = QDateTime::currentSecsSinceEpoch();
                if (msg->wParam == PBT_APMSUSPEND && now - lastSuspend_ > 5) {
                    lastSuspend_ = now;
                    Event("diag", "event", "ok", QStringLiteral("what=sleep vpn=%1").arg(TunnelActive() ? 1 : 0));
                } else if (msg->wParam == PBT_APMRESUMEAUTOMATIC && now - lastResume_ > 5) {
                    lastResume_ = now;
                    Event("diag", "event", "ok",
                          QStringLiteral("what=resume slept_s=%1 vpn=%2").arg(lastSuspend_ ? now - lastSuspend_ : -1).arg(TunnelActive() ? 1 : 0));
                }
                return false;
            }

        private:
            qint64 lastSuspend_ = 0, lastResume_ = 0;
        };
#endif

        // The first «Вкл» of a UTC day or of a new version; "" otherwise.
        QString pressReason() {
            auto *set = settings();
            if (set->shadowlos_diag_env_version.isEmpty()) return QStringLiteral("first");
            if (set->shadowlos_diag_env_version != QStringLiteral(NKR_VERSION)) return QStringLiteral("version");
            if (set->shadowlos_diag_env_day != today()) return QStringLiteral("day");
            return {};
        }

        void markPressed() {
            auto *set = settings();
            set->shadowlos_diag_env_version = QStringLiteral(NKR_VERSION);
            set->shadowlos_diag_env_day = today();
            set->Save();
        }

        // ── the automatic pick (Логи 29.12, Ivan «делай новую дев-версию») ───────

        constexpr qint64 kPickMemorySecs = 24 * 60 * 60;
        constexpr qint64 kPickFreshSecs = 30 * 60;
        constexpr double kAutoSwitchBelowMbps = 5.0;
        constexpr bool kAutoSwitchOn = false;
        constexpr bool kCdnReturnOn = false;
        constexpr int kCdnReturnEveryMs = 10 * 60 * 1000;
        constexpr int kCdnReturnTestMs = 60 * 1000;

        struct Pick {
            bool automatic = false;   // the running connect came from «Вкл» with no server picked
            bool checkPending = false; // its speed look after 30 s has not run yet
            bool switched = false;    // one auto_switch per «Вкл»
            QElapsedTimer connectClock;
            QHash<QString, qint64> failedUntil; // network key + server name -> until (epoch s)
            bool loaded = false;
            QPointer<QTimer> cdnReturn;
        };

        Pick &pick() {
            static Pick p;
            return p;
        }

        QString pickMemoryPath() {
            return Configs::GetBasePath() + QStringLiteral("/shadowlos-pick-memory.json");
        }

        void loadPickMemory() {
            auto &p = pick();
            if (p.loaded) return;
            p.loaded = true;
            QFile f(pickMemoryPath());
            if (!f.open(QIODevice::ReadOnly)) return;
            const auto o = QJsonDocument::fromJson(f.readAll()).object();
            const qint64 now = QDateTime::currentSecsSinceEpoch();
            for (auto it = o.begin(); it != o.end(); ++it)
                if (it.value().toInteger() > now) p.failedUntil.insert(it.key(), it.value().toInteger());
        }

        void savePickMemory() {
            const qint64 now = QDateTime::currentSecsSinceEpoch();
            QJsonObject o;
            for (auto it = pick().failedUntil.cbegin(); it != pick().failedUntil.cend(); ++it)
                if (it.value() > now) o.insert(it.key(), it.value());
            QFile f(pickMemoryPath());
            if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) f.write(QJsonDocument(o).toJson(QJsonDocument::Compact));
        }

        // The key: the network's hashed key and a hash of the server's address, port and
        // transport. Ids change with a subscription update and names were renamed in December
        // (15% of remembered servers lost, Исследование «Авто»); the address mostly stays.
        QString pickKey(const std::shared_ptr<Configs::Profile> &p) {
            QByteArray id;
            if (p && p->outbound)
                id = (p->outbound->server + u'|' + QString::number(p->outbound->server_port) + u'|' + p->outbound->GetSecurity().transport).toUtf8();
            return QString::fromLatin1(CurrentNetworkKey().toHex().left(16)) + u'|' +
                   QString::fromLatin1(QCryptographicHash::hash(id, QCryptographicHash::Sha256).toHex().left(16));
        }

        bool pickPenalized(const std::shared_ptr<Configs::Profile> &p) {
            loadPickMemory();
            return pick().failedUntil.value(pickKey(p), 0) > QDateTime::currentSecsSinceEpoch();
        }

        bool russianExit(const std::shared_ptr<Configs::Profile> &p) {
            if (p->test_country.compare(QStringLiteral("RU"), Qt::CaseInsensitive) == 0) return true;
            static const QRegularExpression ru(QStringLiteral("Росси|Russia|\\bRU\\b|🇷🇺"), QRegularExpression::CaseInsensitiveOption);
            return ru.match(p->outbound ? p->outbound->name : QString()).hasMatch();
        }

        // The fastest regular server of a fresh test other than [except], by PickScore; null when none.
        std::shared_ptr<Configs::Profile> pickCandidate(int except) {
            const auto group = Configs::dataManager->groupsRepo->CurrentGroup();
            if (!group) return nullptr;
            const qint64 now = QDateTime::currentSecsSinceEpoch();
            std::shared_ptr<Configs::Profile> best;
            int bestScore = 0;
            for (const int id : group->Profiles()) {
                if (id == except) continue;
                const auto e = Configs::dataManager->profilesRepo->GetProfile(id);
                if (!e || !e->outbound || e->latency <= 0 || now - e->latency_at > kPickFreshSecs) continue;
                if (e->type != QStringLiteral("vless") && e->type != QStringLiteral("xrayvless")) continue;
                if (isCdn(e) || russianExit(e) || pickPenalized(e)) continue;
                const int score = PickScore(e);
                if (!best || score < bestScore) best = e, bestScore = score;
            }
            return best;
        }

        void switchTo(const std::shared_ptr<Configs::Profile> &to) {
            if (auto *mw = GetMainWindow()) mw->profile_start(to->id);
        }

        // The look 30 s after an automatic connect (the vpn run's measure when that ran).
        void autoCheck(const Measure &m) {
            auto &p = pick();
            if (!p.checkPending) return;
            p.checkPending = false;
            const auto cur = currentProfile();
            if (!cur || !TunnelActive()) return;
            const double secs = m.firstByteMs >= 0 ? double(qMax<qint64>(1, m.totalMs - m.firstByteMs)) / 1000.0 : 0;
            const double mbps = secs > 0 ? double(m.bytes) * 8.0 / 1e6 / secs : 0;
            if (mbps >= kAutoSwitchBelowMbps || p.switched) return;
            // Slow or dead here: to the back of the queue on this network for a day.
            PickFailed(cur);
            Event("diag", "event", "ok", QStringLiteral("what=pick_slow mbps=%1 label=%2").arg(mbps, 0, 'f', 2).arg(q(cur->outbound->name)));
            // Ivan 29.12: no server change while connected for now; the memory serves the next «Вкл».
            if (!kAutoSwitchOn) return;
            const auto to = pickCandidate(cur->id);
            if (!to) return;
            p.switched = true;
            Event("diag", "event", "ok",
                  QStringLiteral("what=auto_switch mbps=%1 from=%2 to=%3 to_latency_ms=%4")
                      .arg(mbps, 0, 'f', 2).arg(q(cur->outbound->name), q(to->outbound->name)).arg(to->latency));
            switchTo(to);
        }

        // On a БС server after an automatic pick: every 10 min the latency test of the list, and the
        // first regular server that answers takes over.
        void startCdnReturn() {
            auto &p = pick();
            if (p.cdnReturn || !st().window) return;
            auto *t = new QTimer(st().window);
            p.cdnReturn = t;
            t->setInterval(kCdnReturnEveryMs);
            QObject::connect(t, &QTimer::timeout, t, [t] {
                const auto cur = currentProfile();
                if (!TunnelActive() || !isCdn(cur)) return t->deleteLater();
                auto *test = st().window ? st().window->findChild<QAction *>(QStringLiteral("actionUrl_Test_Group")) : nullptr;
                if (test && test->isEnabled()) test->trigger();
                QTimer::singleShot(kCdnReturnTestMs, t, [t] {
                    const auto now = currentProfile();
                    if (!TunnelActive() || !isCdn(now)) return t->deleteLater();
                    const auto to = pickCandidate(now->id);
                    if (!to) return;
                    Event("diag", "event", "ok",
                          QStringLiteral("what=cdn_return from=%1 to=%2 to_latency_ms=%3").arg(q(now->outbound->name), q(to->outbound->name)).arg(to->latency));
                    t->deleteLater();
                    switchTo(to);
                });
            });
            t->start();
        }

        bool envWrittenThisRun = false;
        bool pressPending = false; // the first «Вкл» of the day started; its connect has not come up yet

    } // namespace

    QString JournalCode() {
        static const QString code = [] {
            static const char alphabet[] = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";
            const QByteArray h = QCryptographicHash::hash(InstallId().toUtf8(), QCryptographicHash::Sha256);
            QString c;
            for (int i = 0; i < 6; ++i) c += QLatin1Char(alphabet[uchar(h[i]) % 32]);
            return c;
        }();
        return code;
    }

    void DiagInstall(QWidget *window, QMenu *tools) {
        auto &s = st();
        s.window = window;
        s.nam = new QNetworkAccessManager(window);
        sysProxyAtStart = systemProxyState();

        // The code a tester sends to support, so we find their journal; a click copies it.
        auto *code = new QAction(QStringLiteral("Код журнала: %1 (скопировать)").arg(JournalCode()), window);
        QObject::connect(code, &QAction::triggered, window, [] { QGuiApplication::clipboard()->setText(JournalCode()); });
        tools->addAction(code);

        s.minute = new QTimer(window);
        s.minute->setInterval(kTrafficEveryMs);
        // Ticks always, does something only while the user's VPN is on.
        QObject::connect(s.minute, &QTimer::timeout, window, [] {
            if (!ConsentOn() || !TunnelActive()) return;
            trafficMinute();
            watchNetwork();
        });
        s.minute->start();
#ifdef Q_OS_WIN
        qApp->installNativeEventFilter(new PowerFilter);
#endif
    }

    bool DiagHoldConnect(std::function<void()> connect) {
        auto *set = settings();
        auto &s = st();
        if (!ConsentOn() || !s.window || !s.nam || !set->spmode_vpn || TunnelActive() || s.directBusy) return false;
        // Once a version, and once on a network with no direct speed kept (Исследование «Авто»).
        if (set->shadowlos_diag_direct_version == QStringLiteral(NKR_VERSION) && directMbpsFor(CurrentNetworkKey()) >= 0) return false;
        set->shadowlos_diag_direct_version = QStringLiteral(NKR_VERSION);
        set->Save();
        if (set->shadowlos_kill_switch) {
            // The guard keeps the real address closed while the app runs: nothing to measure.
            Event("diag", "speed", "fail", QStringLiteral("path=direct trigger=preconnect skipped=kill_switch"));
            return false;
        }
        s.directBusy = true;
        auto once = std::make_shared<bool>(false);
        const auto go = [once, connect] {
            if (*once) return;
            *once = true;
            connect();
        };
        // The connect goes on after 5 s whatever the measure does (coordinator 27.12).
        QTimer::singleShot(kSpeedMs + 200, s.window, go);
        const CpuClock cpu0 = cpuNow();
        download(QNetworkProxy(QNetworkProxy::NoProxy), kSpeedBytes, [cpu0, go](const Measure &m) {
            st().directBusy = false;
            noteDirect(m);
            QString net;
            st().lastDirectNet = CurrentNetworkKey(&net);
            Event("diag", "speed", m.bytes > 0 ? "ok" : "fail",
                  QStringLiteral("path=direct trigger=preconnect net=%1 net_id=%2 ").arg(q(net), netId()) + measureFields(m) + u' ' +
                      cpuFields(cpu0, cpuNow()) + QStringLiteral(" loss_pct=-1 ping_ms=-1 wifi_signal=-1"),
                  m.err, m.totalMs);
            go();
        });
        return true;
    }

    void DiagConnectStart(bool automatic) {
        if (!qApp) return;
        QMetaObject::invokeMethod(qApp, [automatic] {
            // An auto_switch or cdn_return start (an id given) keeps the press's switch spent.
            if (automatic) pick().switched = false;
            pick().automatic = automatic;
            pick().checkPending = false;
            pick().connectClock.start();
            if (!ConsentOn() || !st().window) return;
            const QString reason = pressReason();
            if (reason.isEmpty()) return;
            markPressed();
            envWrittenThisRun = true;
            pressPending = true;
            Event("diag", "run", "ok", QStringLiteral("what=start reason=%1 automatic=%2").arg(reason).arg(automatic ? 1 : 0));
            writeEnv(reason);
            writeServers();
            UploadSoon();
            // In proxy mode our own requests still go around the tunnel; in TUN mode this waits
            // for a failed connect or the user's disconnect.
            if (!settings()->spmode_vpn) runDirect(QStringLiteral("press"));
        }, Qt::QueuedConnection);
    }

    void DiagConnectProfile(const std::shared_ptr<Configs::Profile> &ent) {
        QMutexLocker lock(&st().mutex);
        st().profile = ent;
        ++traffic().connects;
    }

    void DiagConnectEnd(bool ok, const QString &cls) {
        if (!qApp) return;
        QMetaObject::invokeMethod(qApp, [ok, cls] {
            if (!ok) PickFailed(currentProfile());
            if (ok && ConsentOn())
                netMemLine(QStringLiteral("connect"), currentProfile(), nullptr,
                           QStringLiteral(" connect_ms=%1 automatic=%2").arg(pick().connectClock.isValid() ? pick().connectClock.elapsed() : -1).arg(pick().automatic ? 1 : 0));
            if (ok && pick().automatic && st().window) {
                // Ivan 29.12: no return from БС while connected either; the next «Вкл» picks anew.
                if (isCdn(currentProfile())) { if (kCdnReturnOn) startCdnReturn(); }
                else pick().checkPending = true;
            }
            const auto lone = [] {
                // No vpn run due: a measure of its own for the automatic connect's look.
                QTimer::singleShot(kAfterConnectMs, st().window, [] {
                    if (!pick().checkPending || !TunnelActive() || !st().nam) return;
                    if (st().vpnBusy) return; // the run's measure answers it
                    download(tunnelProxy(), kSpeedBytes, [](const Measure &m) {
                        netMemLine(QStringLiteral("auto_look"), currentProfile(), &m);
                        autoCheck(m);
                    });
                });
            };
            // Without «Улучшение обхода» nothing is measured or kept.
            if (!ConsentOn()) {
                pick().checkPending = false;
                return;
            }
            if (!ok) {
                netMemLine(QStringLiteral("connect"), currentProfile(), nullptr);
                Event("diag", "fail", "fail", serverFields(currentProfile()) + QStringLiteral(" mode=%1 class=%2").arg(modeWord(), cls));
                if (!envWrittenThisRun) {
                    envWrittenThisRun = true;
                    writeEnv(QStringLiteral("fail"));
                    writeServers();
                }
                UploadSoon();
                // «Не работает вообще»: how the user's own line is, once the tunnel has gone.
                if (st().lastDirectNet != CurrentNetworkKey() && st().window)
                    QTimer::singleShot(10 * 1000, st().window, [] { runDirect(QStringLiteral("fail")); });
                return;
            }
            auto &s = st();
            const bool due = s.lastVpnDay != today() || s.lastVpnNet != CurrentNetworkKey();
            if (!due && pick().checkPending && s.window) lone();
            if (!due || !s.window) return;
            const QString trigger = pressPending ? QStringLiteral("press") : (s.lastVpnDay != today() ? QStringLiteral("day") : QStringLiteral("network"));
            pressPending = false;
            QTimer::singleShot(kAfterConnectMs, s.window, [trigger] { runVpn(trigger); });
        }, Qt::QueuedConnection);
    }

    void DiagDisconnect(bool crash, bool manual) {
        if (!qApp) return;
        QMetaObject::invokeMethod(qApp, [crash, manual] {
            if (!ConsentOn() || !st().window) return;
            if (crash) {
                Event("diag", "event", "fail", serverFields(currentProfile()) + QStringLiteral(" what=core_exit manual=%1").arg(manual ? 1 : 0));
                UploadSoon();
            }
            // The user turned TUN off: the direct look that «Вкл» could not take, once per network.
            if (!manual || !settings()->spmode_vpn || st().lastDirectNet == CurrentNetworkKey()) return;
            QTimer::singleShot(10 * 1000, st().window, [] { runDirect(QStringLiteral("disconnect")); });
        }, Qt::QueuedConnection);
    }

    int PickScore(const std::shared_ptr<Configs::Profile> &p) {
        if (!p || !p->outbound) return INT_MAX / 2;
        // Close latencies (within 20%) go to XHTTP and Reality over mKCP and gRPC (Логи 29.12:
        // mKCP 0.7-2 Mbit/s where Reality gave 15-22).
        const QString tr = p->outbound->GetSecurity().transport;
        double score = p->latency;
        if (tr == QStringLiteral("kcp") || tr == QStringLiteral("mkcp") || tr == QStringLiteral("grpc")) score *= 1.2;
        // Failed on this network within a day: after every other server.
        if (pickPenalized(p)) score += 100000;
        return int(score);
    }

    void PickFailed(const std::shared_ptr<Configs::Profile> &p) {
        // Kept only with «Улучшение обхода» on (Ivan 29.12: collection only with the checkbox).
        if (!p || !p->outbound || !ConsentOn()) return;
        loadPickMemory();
        pick().failedUntil.insert(pickKey(p), QDateTime::currentSecsSinceEpoch() + kPickMemorySecs);
        savePickMemory();
    }

    void DiagTrafficSecond(qint64 up, qint64 down) {
        auto &t = traffic();
        t.up += up;
        t.down += down;
        qint64 peak = t.peakDown.load();
        while (down > peak && !t.peakDown.compare_exchange_weak(peak, down)) {
        }
        // A pause in incoming data while something is still being sent.
        if (down == 0 && up > 0) {
            const int idle = ++t.idleSecs;
            int max = t.maxIdle.load();
            while (idle > max && !t.maxIdle.compare_exchange_weak(max, idle)) {
            }
        } else if (down > 0) {
            t.idleSecs = 0;
        }
    }

    void DiagCoreLine(bool fail, bool dns) {
        if (!fail) return;
        ++traffic().coreErr;
        if (dns) ++traffic().dnsFail;
    }

} // namespace Shadowlos::Journal

#endif // SHADOWLOS_DEV
