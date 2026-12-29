#include <QElapsedTimer>
#include "include/ui/mainWindow/TestRunner.h"

#include "include/ui/mainwindow.h"

#include "include/api/RPC.h"
#include "include/configs/generate.h"
#include "include/database/GroupsRepo.h"
#include "include/database/ProfilesRepo.h"
#include "include/stats/traffic/TrafficStatsManager.hpp"
#include "include/ui/shadowlos/ShadowlosJournal.hpp"

#include <QSemaphore>
#include <QThread>
#include <QThreadPool>

#include <limits>
#include <utility>

using namespace API;

namespace {
    constexpr int kTestBatchSize = 100;
    constexpr int kLatencyPollIntervalMs = 200;
    constexpr int kSpeedPollIntervalMs = 100;

    QList<int> withoutAutoSelectors(const QList<int>& profileIDs) {
        const auto selectors = Configs::dataManager->profilesRepo->GetProfileIdsByType("autoselector");
        if (selectors.isEmpty()) return profileIDs;
        const QSet<int> skip(selectors.begin(), selectors.end());
        QList<int> filtered;
        filtered.reserve(profileIDs.size());
        for (int id : profileIDs) {
            if (!skip.contains(id)) filtered << id;
        }
        return filtered;
    }

    bool isTestAborted(const QString& error) {
        return error.contains("test aborted") || error.contains("context canceled");
    }

    bool isVpnProfile(const std::shared_ptr<Configs::Profile>& ent) {
        return ent != nullptr && (ent->type == "openvpn" || ent->type == "openconnect");
    }

    // Mirror the core's URLTestTimeout, TunnelStartupTimeout, TunnelHandshakeTimeout and normalizeConcurrency.
    constexpr int kCoreDefaultTimeoutMs = 3000;
    constexpr int kTunnelStartupMs = 5000;
    constexpr int kTunnelHandshakeMs = 10000;
    constexpr int kCoreMaxConcurrency = 100;
    constexpr int kRpcSlackMs = 30000;
    // Shadowlos full check (core probe/servercheck.go): its own budget and concurrency cap.
    constexpr int kServerCheckBudgetMs = 9000;
    constexpr int kServerCheckConcurrency = 4;

    // Test/IPTest answer only once the whole batch is done, so the deadline covers its worst case.
    int batchRpcTimeoutMs(qsizetype tagCount, int requestsPerTag, bool fullCheck = false) {
        const auto& settings = Configs::dataManager->settingsRepo;
        int concurrency = settings->test_concurrent;
        if (concurrency <= 0 || concurrency >= 500) concurrency = kCoreMaxConcurrency;
        if (fullCheck) concurrency = qMin(concurrency, kServerCheckConcurrency);
        const qint64 timeoutMs = settings->url_test_timeout_ms > 0 ? settings->url_test_timeout_ms : kCoreDefaultTimeoutMs;
        const qint64 rounds = (qMax<qsizetype>(tagCount, 1) + concurrency - 1) / concurrency;
        const qint64 perRound = kTunnelHandshakeMs + requestsPerTag * timeoutMs + kTunnelStartupMs
                                + (fullCheck ? kServerCheckBudgetMs : 0);
        const qint64 total = rounds * perRound + kRpcSlackMs;
        return static_cast<int>(qMin<qint64>(total, std::numeric_limits<int>::max()));
    }

    int resolveEntID(const QMap<QString, int>& tag2entID, const std::string& tag, int fallback) {
        if (tag2entID.isEmpty()) return fallback;
        return tag2entID.value(QString::fromStdString(tag), -1);
    }

    // Target is deduced, not named: access control applies to naming a private type.
    template <typename Req, typename Target>
    void fillCommonTestReq(Req& req, const Target& target) {
        for (const auto& tag : target.outboundTags) req.outbound_tags.push_back(tag.toStdString());
        req.config = target.coreConfig.toStdString();
        req.use_default_outbound = target.useDefaultOutbound;
        req.xray_config = target.xrayConfig.toStdString();
        req.need_xray = !target.xrayConfig.isEmpty();
        req.xray_outbound_dns_strategy = target.xrayDnsStrategy.toStdString();
        for (const auto& xc : target.xrayFullConfigs) req.xray_full_configs.push_back(xc.toStdString());
    }

    // Stopping does not join: the poll may itself sit in a 30s RPC and must not stall the batch.
    class ResultPoller {
    public:
        ResultPoller(std::function<void()> tick, int intervalMs)
            : stop_(std::make_shared<std::atomic<bool>>(false)) {
            runOnNewThread([stop = stop_, tick = std::move(tick), intervalMs] {
                while (!stop->load()) {
                    QThread::msleep(intervalMs);
                    if (stop->load()) break;
                    tick();
                }
            });
        }

        ~ResultPoller() { stop_->store(true); }

        ResultPoller(const ResultPoller&) = delete;
        ResultPoller& operator=(const ResultPoller&) = delete;

    private:
        std::shared_ptr<std::atomic<bool>> stop_;
    };
}

bool TestRunner::isRunning() {
    if (!session_.tryLock()) return true;
    session_.unlock();
    return false;
}

void TestRunner::stop() {
    stopRequested_.store(true);
    bool ok;
    defaultClient->StopTests(&ok);

    if (!ok) {
        MW_show_log(MainWindow::tr("Failed to stop tests"));
    }
}

QString TestRunner::contextName(int entID) const {
    if (entID != -1) {
        if (auto e = Configs::dataManager->profilesRepo->GetProfile(entID)) return e->outbound->DisplayTypeAndName();
    }
    return MainWindow::tr("a tested profile");
}

void TestRunner::applyUrlResult(const std::shared_ptr<Configs::Profile>& ent, const libcore::URLTestResp& res,
                                const QHash<QString, bool>* vpnConnected, bool fullCheck) {
    const auto error = QString::fromStdString(res.error.value());
    const auto check = QString::fromStdString(res.check.value());
    QStringList failed;
    for (const auto& name : res.failed_services) failed << QString::fromStdString(name);
    if (error.isEmpty()) {
        // Shadowlos: the latency answered but the volume did not pass: not a working server.
        ent->SetLatency(check == QStringLiteral("blocked") ? Configs::kLatencyBlocked : res.latency_ms.value());
    } else if (isTestAborted(error)) {
        ent->SetLatency(0);
    } else if (vpnConnected != nullptr && isVpnProfile(ent)
               && vpnConnected->value(QString::fromStdString(res.outbound_tag.value()), false)) {
        ent->SetLatency(Configs::kLatencyConnectOnly);
    } else {
        ent->SetLatency(-1);
        MW_show_log(MainWindow::tr("[%1] test error: %2").arg(ent->outbound->DisplayTypeAndName(), error));
    }
    // A full check that ran to a verdict; an aborted one leaves the server unchecked.
    QHash<QString, int> services;
    for (size_t i = 0; i < res.services.size() && i < res.service_ms.size(); i++) {
        services.insert(QString::fromStdString(res.services[i]), res.service_ms[i]);
    }
    // A quick latency test leaves the last full check (and its dots) as it was.
    if (fullCheck && ent->latency != 0 && (!error.isEmpty() || !check.isEmpty())) {
        ent->SetServerCheck(failed.join(QStringLiteral(", ")), services);
    }
    Configs::dataManager->profilesRepo->Save(ent);
}

namespace {
    // One line per checked server, keys as in the Android app: only the server's name, no address.
    void journalServerCheck(const std::shared_ptr<Configs::Profile>& ent, const libcore::URLTestResp& res,
                            const QString& netType) {
        if (ent->latency == 0) return; // aborted
        const auto check = QString::fromStdString(res.check.value());
        const bool answered = res.error.value().empty();
        QStringList failed;
        for (const auto& name : res.failed_services) failed << QString::fromStdString(name);
        const auto service = [&](const char *name) {
            if (check != QStringLiteral("ok") && check != QStringLiteral("service")) return QStringLiteral("none");
            return failed.contains(QLatin1String(name)) ? QStringLiteral("fail") : QStringLiteral("ok");
        };
        const QString d = QStringLiteral("label=%1 net=%2 rtt_ms=%3 bulk=%4 bytes=%5 ms=%6 yt=%7 ig=%8 fb=%9")
            .arg(ent->outbound->name, netType.isEmpty() ? QStringLiteral("none") : netType,
                 answered ? QString::number(res.latency_ms.value()) : QStringLiteral("none"),
                 !answered ? QStringLiteral("none") : check == QStringLiteral("blocked") ? QStringLiteral("fail") : QStringLiteral("ok"))
            .arg(res.bulk_bytes.value()).arg(res.bulk_ms.value())
            .arg(service("YouTube"), service("Instagram"), service("Facebook"))
            + QStringLiteral(" wa=%1 tg=%2 x=%3 gm=%4 gpt=%5 trigger=refresh")
                  .arg(service("WhatsApp"), service("Telegram"), service("X"), service("Gemini"), service("ChatGPT"));
        // The outcome is the server's own: volume passed. A service that did not open is in its own
        // key and never makes the server a fail (28.12: 12 working servers logged fail for Gemini).
        // No answer at all says why in err=, so «not checked» and «down» can be told apart.
        const bool works = check == QStringLiteral("ok") || check == QStringLiteral("service");
        QString why;
        if (!answered) why = QStringLiteral(" err=\"%1\"").arg(QString::fromStdString(res.error.value()).left(80).replace(u'"', u'\''));
        Shadowlos::Journal::Event("app", "server-check", works ? "ok" : "fail", d + why);
        // What the services with a refusal page really answered: the refusal text is learnt from here.
        for (size_t i = 0; i < res.services.size() && i < res.service_notes.size(); i++) {
            if (res.service_notes[i].empty()) continue;
            Shadowlos::Journal::Event("app", "server-check-note", "ok",
                                      QStringLiteral("label=%1 service=%2 %3")
                                          .arg(ent->outbound->name, QString::fromStdString(res.services[i]),
                                               QString::fromStdString(res.service_notes[i])));
        }
    }
}

void TestRunner::applyIpResult(const std::shared_ptr<Configs::Profile>& ent, const libcore::IPTestRes& res) {
    const auto error = QString::fromStdString(res.error.value());
    if (error.isEmpty()) {
        ent->ip_out = QString::fromStdString(res.ip.value());
        ent->test_country = QString::fromStdString(res.country_code.value());
    } else {
        if (!isTestAborted(error)) {
            MW_show_log(MainWindow::tr("[%1] IP test error: %2").arg(ent->outbound->DisplayTypeAndName(), error));
        }
        ent->ip_out.clear();
        ent->test_country.clear();
    }
    Configs::dataManager->profilesRepo->Save(ent);
}

void TestRunner::runUrlProbe(const Target& target, bool fullCheck) {
    if (stopRequested_.load()) {
        MW_show_log(MainWindow::tr("Profile test aborted"));
        return;
    }

    libcore::TestReq req;
    fillCommonTestReq(req, target);
    req.url = Configs::dataManager->settingsRepo->test_latency_url.toStdString();
    req.max_concurrency = Configs::dataManager->settingsRepo->test_concurrent;
    req.test_timeout_ms = Configs::dataManager->settingsRepo->url_test_timeout_ms;
    req.full_check = fullCheck;

    // The test box dies with the RPC, so the verdict has to be asked for up front.
    for (auto it = target.tag2entID.cbegin(); it != target.tag2entID.cend(); ++it) {
        if (isVpnProfile(Configs::dataManager->profilesRepo->GetProfile(it.value()))) {
            req.vpn_endpoint_tags.push_back(it.key().toStdString());
        }
    }

    bool rpcOK = false;
    QString coreError;
    libcore::TestResp result;
    {
        ResultPoller poller([this, fullCheck, gen = sessionGen_.load(), tag2entID = target.tag2entID] {
            if (staleGen(gen)) return;
            bool ok = false;
            const auto resp = defaultClient->QueryURLTest(&ok);
            // Checked again: this poll can sit in the RPC while its batch ends and the tags are reused.
            if (staleGen(gen)) return;
            if (!ok || resp.results.empty()) return;

            QList<int> updated;
            for (const auto& res : resp.results) {
                mw_->dataViewHtmlGenerator_.addTestProgress();
                mw_->UpdateDataView();
                const int entid = resolveEntID(tag2entID, res.outbound_tag.value(), -1);
                if (entid == -1) continue;
                auto ent = Configs::dataManager->profilesRepo->GetProfile(entid);
                if (ent == nullptr) continue;
                applyUrlResult(ent, res, nullptr, fullCheck);
                updated << entid;
            }
            if (updated.isEmpty()) return;
            mw_->UpdateDataView(true);
            runOnUiThread([=, this] { mw_->refresh_proxy_list(updated); });
        }, kLatencyPollIntervalMs);

        result = defaultClient->Test(&rpcOK, req, &coreError, batchRpcTimeoutMs(target.outboundTags.size(), 3, fullCheck));
    }

    if (!rpcOK || result.results.empty()) {
        if (!rpcOK) mw_->handleXrayGeoAssetError(coreError, contextName(target.entID));
        return;
    }

    QHash<QString, bool> vpnConnected;
    for (const auto& st : result.vpn_status) {
        vpnConnected.insert(QString::fromStdString(st.tag.value()), st.connected.value());
    }

    for (const auto& res : result.results) {
        const int entid = resolveEntID(target.tag2entID, res.outbound_tag.value(), target.entID);
        if (entid == -1) {
            MW_show_log(MainWindow::tr("Something is very wrong, the subject ent cannot be found!"));
            continue;
        }
        auto ent = Configs::dataManager->profilesRepo->GetProfile(entid);
        if (ent == nullptr) {
            MW_show_log(MainWindow::tr("Profile manager data is corrupted, try again."));
            continue;
        }
        applyUrlResult(ent, res, &vpnConnected, fullCheck);
        if (fullCheck) journalServerCheck(ent, res, checkNetType_);
    }
}

void TestRunner::runIpProbe(const Target& target) {
    if (stopRequested_.load()) {
        MW_show_log(MainWindow::tr("Profile test aborted"));
        return;
    }

    libcore::IPTestRequest req;
    fillCommonTestReq(req, target);
    req.max_concurrency = Configs::dataManager->settingsRepo->test_concurrent;
    req.test_timeout_ms = Configs::dataManager->settingsRepo->url_test_timeout_ms;

    bool rpcOK = false;
    QString coreError;
    libcore::IPTestResp result;
    {
        ResultPoller poller([this, gen = sessionGen_.load(), tag2entID = target.tag2entID] {
            if (staleGen(gen)) return;
            bool ok = false;
            const auto resp = defaultClient->QueryIPTest(&ok);
            if (staleGen(gen)) return;
            if (!ok || resp.results.empty()) return;

            QList<int> updated;
            for (const auto& res : resp.results) {
                mw_->dataViewHtmlGenerator_.addTestProgress();
                mw_->UpdateDataView();
                const int entid = resolveEntID(tag2entID, res.outbound_tag.value(), -1);
                if (entid == -1) continue;
                auto ent = Configs::dataManager->profilesRepo->GetProfile(entid);
                if (ent == nullptr) continue;
                applyIpResult(ent, res);
                updated << entid;
            }
            if (updated.isEmpty()) return;
            mw_->UpdateDataView(true);
            runOnUiThread([=, this] { mw_->refresh_proxy_list(updated); });
        }, kLatencyPollIntervalMs);

        result = defaultClient->IPTest(&rpcOK, req, &coreError, batchRpcTimeoutMs(target.outboundTags.size(), 1));
    }

    if (!rpcOK || result.results.empty()) {
        if (!rpcOK) mw_->handleXrayGeoAssetError(coreError, contextName(target.entID));
        return;
    }

    for (const auto& res : result.results) {
        const int entid = resolveEntID(target.tag2entID, res.outbound_tag.value(), target.entID);
        if (entid == -1) {
            MW_show_log(MainWindow::tr("Something is very wrong, the subject ent cannot be found!"));
            continue;
        }
        auto ent = Configs::dataManager->profilesRepo->GetProfile(entid);
        if (ent == nullptr) {
            MW_show_log(MainWindow::tr("Profile manager data is corrupted, try again."));
            continue;
        }
        applyIpResult(ent, res);
    }
}

void TestRunner::runUrlTests(const QList<int>& profileIDs, const std::function<void()>& onFinished) {
    runLatencyGroup(LatencyKind::Url, profileIDs, onFinished);
}

QString TestRunner::serverCheckText(const libcore::URLTestResp& res) {
    if (!res.error.value().empty() || res.latency_ms.value() <= 0) return {};
    if (res.check.value() == "blocked") return QObject::tr("blocked");
    QString text = QStringLiteral("%1 ms").arg(res.latency_ms.value());
    QStringList failed;
    for (const auto& name : res.failed_services) failed << QString::fromStdString(name);
    if (!failed.isEmpty()) text += ", " + QObject::tr("does not open: %1").arg(failed.join(QStringLiteral(", ")));
    return text;
}

void TestRunner::runServerChecks(const QList<int>& profileIDs) {
    checkNet_ = Shadowlos::Journal::CurrentNetworkKey(&checkNetType_);
    runLatencyGroup(LatencyKind::Url, profileIDs, {}, false, true);
}

void TestRunner::queueUrlTests(const QList<int>& profileIDs, const std::function<void()>& onFinished) {
    runOnNewThread([=, this] { runLatencyGroup(LatencyKind::Url, profileIDs, onFinished, true); });
}

void TestRunner::runIpTests(const QList<int>& profileIDs) {
    runLatencyGroup(LatencyKind::Ip, profileIDs, {});
}

void TestRunner::runLatencyGroup(LatencyKind kind, const QList<int>& requestedIDs,
                                 const std::function<void()>& onFinished, bool waitForSession, bool fullCheck) {
    const bool isUrl = kind == LatencyKind::Url;
    const auto panelKind = isUrl ? DataViewHtmlGenerator::LatencyTestPanelState::Kind::Url
                                 : DataViewHtmlGenerator::LatencyTestPanelState::Kind::Ip;
    // Must fire on every exit path — a caller may be blocked on it.
    const auto finish = [onFinished] { if (onFinished) onFinished(); };

    const auto profileIDs = withoutAutoSelectors(requestedIDs);
    if (profileIDs.isEmpty()) {
        finish();
        return;
    }
    if (waitForSession) {
        session_.lock();
    } else if (!session_.tryLock()) {
        const auto text = isUrl
            ? MainWindow::tr("The last url test did not exit completely, please wait. If it persists, please restart the program.")
            : MainWindow::tr("The last test did not exit completely, please wait. If it persists, please restart the program.");
        // Auto-selector ranking calls in from a worker thread, where no widget may be created.
        if (QThread::currentThread() == mw_->thread()) MessageBoxWarning(software_name, text);
        else MW_show_log(text);
        finish();
        return;
    }
    sessionGen_.fetch_add(1);

    runOnNewThread([this, profileIDs, panelKind, isUrl, fullCheck, finish]() {
        QElapsedTimer checkClock;
        checkClock.start();
        stopRequested_.store(false);
        mw_->dataViewHtmlGenerator_.seedLatencyTest(panelKind, profileIDs.size());
        mw_->UpdateDataView(true);

        auto runBatch = [this, isUrl, fullCheck](const QList<std::shared_ptr<Configs::Profile>>& profileSlice, const QList<int>& ids) {
            // Per batch, not per probe: a batch's probes drain each other's results, and tags restart each batch.
            sessionGen_.fetch_add(1);
            auto buildObject = Configs::BuildTestConfig(profileSlice);
            if (!buildObject->error.isEmpty()) {
                MW_show_log(MainWindow::tr("Failed to build test config for batch: ") + buildObject->error);
                return;
            }

            const int testCount = buildObject->fullConfigs.size() + (buildObject->outboundTags.empty() ? 0 : 1);
            if (testCount == 0) return;

            QSemaphore batchDone;
            const auto probe = [this, isUrl, fullCheck, &batchDone](const Target& target) {
                mw_->parallelCoreCallPool->start([this, isUrl, fullCheck, target, &batchDone] {
                    const QSemaphoreReleaser releaser(batchDone);
                    if (isUrl) runUrlProbe(target, fullCheck);
                    else runIpProbe(target);
                });
            };

            for (const auto& entID : buildObject->fullConfigs.keys()) {
                Target target;
                target.coreConfig = buildObject->fullConfigs[entID];
                target.useDefaultOutbound = true;
                target.entID = entID;
                probe(target);
            }
            if (!buildObject->outboundTags.empty()) {
                Target target;
                target.coreConfig = QJsonObject2QString(buildObject->coreConfig, false);
                target.xrayConfig = buildObject->isXrayNeeded ? QJsonObject2QString(buildObject->xrayConfig, false) : "";
                target.xrayFullConfigs = buildObject->xrayFullConfigs;
                target.outboundTags = buildObject->outboundTags;
                target.tag2entID = buildObject->tag2entID;
                target.xrayDnsStrategy = buildObject->xrayDnsStrategy;
                probe(target);
            }
            batchDone.acquire(testCount);

            MW_show_log(isUrl ? "URL test for batch done." : "IP test for batch done.");
            runOnUiThread([=, this] {
                mw_->refresh_proxy_list(ids);
            });
        };

        std::shared_ptr<Configs::Group> currentGroup;
        for (int i = 0; i < profileIDs.length(); i += kTestBatchSize) {
            if (stopRequested_.load()) break;
            const auto profileIDsSlice = profileIDs.mid(i, kTestBatchSize);
            auto profiles = Configs::dataManager->profilesRepo->GetProfileBatch(profileIDsSlice);
            if (isUrl && !currentGroup && !profiles.isEmpty()) {
                currentGroup = Configs::dataManager->groupsRepo->GetGroup(profiles[0]->gid);
            }
            runBatch(profiles, profileIDsSlice);
        }

        // Ivan 27.12: nothing in the journal before the user's first «Вкл».
        if (isUrl && Shadowlos::Journal::ConnectCount() > 0) {
            // Dev journal: how long the list's check took and what answered (the first «Вкл»'s
            // time budget, Исследование «Авто» 29.12).
            int okRegular = 0, okCdn = 0;
            for (const auto &ent : Configs::dataManager->profilesRepo->GetProfileBatch(profileIDs)) {
                if (ent == nullptr || ent->outbound == nullptr || ent->latency <= 0) continue;
                const QString name = ent->outbound->name;
                (name.contains(QStringLiteral("БС")) || name.contains(QStringLiteral("CDN"), Qt::CaseInsensitive) ? okCdn : okRegular)++;
            }
            const QString net = QString::fromLatin1(Shadowlos::Journal::CurrentNetworkKey().toHex().left(12));
            runOnUiThread([net, n = profileIDs.size(), okRegular, okCdn, fullCheck, ms = checkClock.elapsed(), stopped = stopRequested_.load()] {
                Shadowlos::Journal::Event("diag", "check", "ok",
                    QStringLiteral("net_id=%1 full=%2 n=%3 ok_regular=%4 ok_cdn=%5 stopped=%6").arg(net).arg(fullCheck ? 1 : 0).arg(n).arg(okRegular).arg(okCdn).arg(stopped ? 1 : 0), {}, ms);
            });
        }
        mw_->dataViewHtmlGenerator_.clearTestSections();
        mw_->UpdateDataView(true);
        session_.unlock();
        finish();

        if (currentGroup != nullptr && currentGroup->auto_clear_unavailable) {
            MW_show_log("URL test finished, clearing unavailable profiles...");
            runOnUiThread([=, this] {
               mw_->clearUnavailableProfiles(false, profileIDs);
            });
        }
        MW_show_log(isUrl ? MainWindow::tr("URL test finished!") : MainWindow::tr("IP test finished!"));
    });
}

void TestRunner::runSpeedTests(const QList<int>& requestedIDs, bool testCurrent)
{
    // A live-connection test stays valid for a selector: it measures whichever member carries traffic.
    const auto profileIDs = testCurrent ? requestedIDs : withoutAutoSelectors(requestedIDs);
    if (profileIDs.isEmpty() && !testCurrent) {
        return;
    }
    if (!session_.tryLock()) {
        MessageBoxWarning(software_name, MainWindow::tr("The last test did not finish completely, please wait. If it persists, please restart the program."));
        return;
    }
    sessionGen_.fetch_add(1);

    testingCurrent_.store(testCurrent);

    runOnNewThread([this, profileIDs, testCurrent]() {
        stopRequested_.store(false);
        { QMutexLocker lk(&creditMu_); credited_.clear(); }
        if (!testCurrent)
        {
            mw_->dataViewHtmlGenerator_.seedSpeedTest(profileIDs.size());
            mw_->UpdateDataView(true);
            auto runBatch = [this](const QList<std::shared_ptr<Configs::Profile>>& profileSlice) {
                auto buildObject = Configs::BuildTestConfig(profileSlice);
                if (!buildObject->error.isEmpty()) {
                    MW_show_log(MainWindow::tr("Failed to build batch test config: ") + buildObject->error);
                    return;
                }

                for (auto it = buildObject->fullConfigs.cbegin(); it != buildObject->fullConfigs.cend(); ++it) {
                    Target target;
                    target.coreConfig = it.value();
                    target.useDefaultOutbound = true;
                    target.entID = it.key();
                    runSpeedProbe(target);
                }

                if (!buildObject->outboundTags.empty()) {
                    Target target;
                    target.coreConfig = QJsonObject2QString(buildObject->coreConfig, false);
                    target.xrayConfig = buildObject->isXrayNeeded ? QJsonObject2QString(buildObject->xrayConfig, true) : "";
                    target.xrayFullConfigs = buildObject->xrayFullConfigs;
                    target.outboundTags = buildObject->outboundTags;
                    target.tag2entID = buildObject->tag2entID;
                    target.xrayDnsStrategy = buildObject->xrayDnsStrategy;
                    runSpeedProbe(target);
                }
            };
            const int stepSize = Configs::dataManager->settingsRepo->speed_test_mode == Configs::TestConfig::COUNTRY ? kTestBatchSize : 1;
            for (int i = 0; i < profileIDs.length(); i += stepSize) {
                if (stopRequested_.load()) break;
                const auto profileIDsSlice = profileIDs.mid(i, stepSize);
                auto profiles = Configs::dataManager->profilesRepo->GetProfileBatch(profileIDsSlice);
                runBatch(profiles);
            }
        } else
        {
            mw_->dataViewHtmlGenerator_.seedSpeedTest(1);
            Target target;
            target.testCurrent = true;
            runSpeedProbe(target);
            testingCurrent_.store(false);
        }
        mw_->dataViewHtmlGenerator_.clearTestSections();
        mw_->UpdateDataView(true);
        session_.unlock();
        runOnUiThread([=,this]{
            mw_->refresh_proxy_list(profileIDs);
            MW_show_log(MainWindow::tr("Speedtest finished!"));
        });
    });
}

void TestRunner::creditTraffic(const std::shared_ptr<Configs::Profile>& profile, const QString& tag, qint64 curUp, qint64 curDown)
{
    if (profile == nullptr || tag.isEmpty()) return;
    if (Configs::dataManager->settingsRepo->disable_traffic_stats) return;
    QMutexLocker lk(&creditMu_);
    auto& base = credited_[tag];
    const qint64 dUp = curUp >= base.first ? curUp - base.first : curUp;
    const qint64 dDown = curDown >= base.second ? curDown - base.second : curDown;
    base = qMakePair(curUp, curDown);
    if (dUp <= 0 && dDown <= 0) return;

    Stats::trafficStatsManager->AddConfigDelta(profile->id, dUp, dDown);
    Stats::trafficStatsManager->AddAppDelta(Stats::SPEEDTEST_APP_NAME, "", dUp, dDown);

    profile->traffic_uplink += dUp;
    profile->traffic_downlink += dDown;
    Configs::dataManager->profilesRepo->SaveTraffic(profile);
}

void TestRunner::pollSpeedTest(const QMap<QString, int>& tag2entID, bool testCurrent, quint64 gen)
{
    bool ok = false;
    const auto res = defaultClient->QueryCurrentSpeedTests(&ok);
    if (staleGen(gen)) return;
    if (!ok || !res.is_running.value())
    {
        return;
    }
    const libcore::SpeedTestResult result = res.result.value();
    const auto tag = QString::fromStdString(result.outbound_tag.value());
    // value(tag, -1), not operator[]: a const QMap yields 0 for a missing key.
    auto profile = testCurrent ? mw_->running
                               : Configs::dataManager->profilesRepo->GetProfile(tag2entID.value(tag, -1));
    if (profile == nullptr)
    {
        return;
    }
    creditTraffic(profile, tag, result.ul_bytes.value(), result.dl_bytes.value());
    runOnUiThread([this, profile, result]
    {
        mw_->dataViewHtmlGenerator_.setSpeedtestProgress(profile->outbound->name, result);
        mw_->UpdateDataView();

        if (result.error.value().empty() && !result.cancelled.value())
        {
            if (!result.dl_speed.value().empty()) profile->dl_speed = QString::fromStdString(result.dl_speed.value());
            if (!result.ul_speed.value().empty()) profile->ul_speed = QString::fromStdString(result.ul_speed.value());
            if (profile->latency <= 0 && result.latency.value() > 0) profile->SetLatency(result.latency.value());
            if (!result.server_country.value().empty()) profile->test_country = CountryNameToCode(QString::fromStdString(result.server_country.value()));
            mw_->refresh_proxy_list({profile->id});
        }
    });
}

void TestRunner::pollCountryTest(const QMap<QString, int>& tag2entID, bool testCurrent, quint64 gen)
{
    bool ok = false;
    const auto res = defaultClient->QueryCountryTestResults(&ok);
    if (staleGen(gen)) return;
    if (!ok || res.results.empty())
    {
        return;
    }
    for (const auto& result : res.results)
    {
        mw_->dataViewHtmlGenerator_.addTestProgress();
        mw_->UpdateDataView();
        const auto tag = QString::fromStdString(result.outbound_tag.value());
        auto profile = testCurrent ? mw_->running
                                   : Configs::dataManager->profilesRepo->GetProfile(tag2entID.value(tag, -1));
        if (profile == nullptr)
        {
            continue;
        }
        runOnUiThread([this, profile, result]
        {
            if (result.error.value().empty() && !result.cancelled.value())
            {
                if (profile->latency <= 0 && result.latency.value() > 0) profile->SetLatency(result.latency.value());
                if (!result.server_country.value().empty()) profile->test_country = CountryNameToCode(QString::fromStdString(result.server_country.value()));
                mw_->refresh_proxy_list({profile->id});
            }
        });
    }
    mw_->UpdateDataView(true);
}

void TestRunner::runSpeedProbe(const Target& target)
{
    if (stopRequested_.load()) {
        MW_show_log(MainWindow::tr("Profile speed test aborted"));
        return;
    }

    sessionGen_.fetch_add(1);

    const auto speedtestConf = Configs::dataManager->settingsRepo->speed_test_mode;
    libcore::SpeedTestRequest req;
    fillCommonTestReq(req, target);
    req.test_download = speedtestConf == Configs::TestConfig::FULL || speedtestConf == Configs::TestConfig::DL;
    req.test_upload = speedtestConf == Configs::TestConfig::FULL || speedtestConf == Configs::TestConfig::UL;
    req.simple_download = speedtestConf == Configs::TestConfig::SIMPLEDL;
    req.simple_download_addr = Configs::dataManager->settingsRepo->simple_dl_url.toStdString();
    req.test_current = target.testCurrent;
    req.timeout_ms = Configs::dataManager->settingsRepo->speed_test_timeout_ms;
    req.only_country = speedtestConf == Configs::TestConfig::COUNTRY;
    req.country_concurrency = Configs::dataManager->settingsRepo->test_concurrent;

    if (speedtestConf != Configs::TestConfig::COUNTRY) {
        mw_->dataViewHtmlGenerator_.addTestProgress();
        mw_->UpdateDataView();
    }

    const int contextID = target.testCurrent ? (mw_->running ? mw_->running->id : -1) : target.entID;

    bool rpcOK = false;
    QString coreError;
    libcore::SpeedTestResponse result;
    {
        ResultPoller poller([this, gen = sessionGen_.load(), tag2entID = target.tag2entID, testCurrent = target.testCurrent, speedtestConf] {
            if (staleGen(gen)) return;
            if (speedtestConf == Configs::TestConfig::COUNTRY) pollCountryTest(tag2entID, testCurrent, gen);
            else pollSpeedTest(tag2entID, testCurrent, gen);
        }, kSpeedPollIntervalMs);

        result = defaultClient->SpeedTest(&rpcOK, req, &coreError);
    }

    if (!rpcOK || result.results.empty()) {
        if (!rpcOK) mw_->handleXrayGeoAssetError(coreError, contextName(contextID));
        return;
    }

    for (const auto& res : result.results) {
        const int entid = target.testCurrent
                              ? (mw_->running ? mw_->running->id : -1)
                              : resolveEntID(target.tag2entID, res.outbound_tag.value(), target.entID);
        if (entid == -1) {
            MW_show_log(MainWindow::tr("Something is very wrong, the subject ent cannot be found!"));
            continue;
        }

        auto ent = Configs::dataManager->profilesRepo->GetProfile(entid);
        if (ent == nullptr) {
            MW_show_log(MainWindow::tr("Profile manager data is corrupted, try again."));
            continue;
        }

        creditTraffic(ent, QString::fromStdString(res.outbound_tag.value()),
                      res.ul_bytes.value(), res.dl_bytes.value());

        if (res.cancelled.value()) continue;

        const auto error = QString::fromStdString(res.error.value());
        if (error.isEmpty()) {
            ent->dl_speed = QString::fromStdString(res.dl_speed.value());
            ent->ul_speed = QString::fromStdString(res.ul_speed.value());
            if (ent->latency <= 0 && res.latency.value() > 0) ent->SetLatency(res.latency.value());
            if (!res.server_country.value().empty()) ent->test_country = CountryNameToCode(QString::fromStdString(res.server_country.value()));
        } else {
            ent->dl_speed = "N/A";
            ent->ul_speed = "N/A";
            ent->SetLatency(-1);
            ent->test_country = "";
            MW_show_log(MainWindow::tr("[%1] speed test error: %2").arg(ent->outbound->DisplayTypeAndName(), error));
        }
        Configs::dataManager->profilesRepo->Save(ent);
    }
}
