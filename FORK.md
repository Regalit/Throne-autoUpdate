# Fork maintenance

This is a permanent hard fork of [throneproj/Throne](https://github.com/throneproj/Throne),
maintained for Shadowlos. We pull upstream releases in periodically; we never
send anything back. Nothing here is written with upstream mergeability in mind.

`dev` is our product branch. Upstream is a source of updates, not a base we
track — no local branch tracks `upstream/*`.

## Our changes

| Area | Commits | Conflict risk on bump |
| --- | --- | --- |
| Auto-update subscriptions on open, "Update Conf" button | `auto update`, `Added updating + better buttons` | **High** — edits `src/ui/mainWindow/mainwindow_setup.cpp` and `mainwindow_deeplink.cpp` in place |
| VLESS config checking | `Added checking of vless configs` | Medium — a Go RPC (`core/internal/rpc/debugcheck.go`, `core/internal/probe/debug_check_utils.go`, one `dispatch.go` line, proto messages) plus UI in our own `src/ui/mainWindow/mainwindow_debugcheck.cpp` |
| Russian translations | `Added translations` | Medium — our strings appended to upstream's `ru_RU.ts`; merge by (context, source), keep upstream's translations |
| Slim core | `script/build_go.sh` drops `with_tailscale`, `with_openvpn`, `with_openconnect` and NaiveProxy (`with_naive_outbound`, `with_purego`, `libcronet.dll`) on Windows and Linux | Low — a few lines; re-apply if upstream rewrites them. The archive is sent as a Telegram document, capped at 50MB; shadowlos's `TestThroneArchivesFitTelegramUploadLimit` fails first if it grows past that |
| Desktop build / icons | `windows build`, `hide update client button` | Low — `.github/workflows/windows64-artifact.yml` (name kept so it stays dispatchable; it builds Linux too) is upstream's `build.yml` cut to windows-amd64 + linux-amd64; re-derive it from `build.yml` each bump |
| Shadowlos provisioning | `provision Shadowlos subscription from shadowlos.json` | **Low by design** — see below |
| Shadowlos desktop UI | `feat: Shadowlos theme and card layout from the Figma design` | **Low by design** — see below |
| Rule-set downloads go direct | `fix: download remote rule sets over the direct outbound` | Low — one `download_detour` key in `buildRuleSetArray` (`src/configs/generate.cpp`); re-apply if upstream rewrites that function. Must stay the legacy `download_detour`: `http_client{detour:"direct"}` is refused at start for a plain direct outbound. `core/internal/boxmain/ruleset_download_test.go` pins this; sing-box removes the legacy key in 1.16, so when a bump trips that test switch to a second direct outbound that carries a `domain_resolver` and point `http_client.detour` at it |
| AmneziaWG subscription links | `feat: import awg:// subscription links` | Low — `awgLink` plus a three-line dispatch in `Parser::link` (`src/configs/sub/SubscriptionParser.cpp`); re-apply if upstream rewrites `Parser::link`. Our subscription serves `awg://<base64 .conf>#name`, which upstream drops because it only knows `wg://` and `wireguard://`. The WireGuard parser already reads the Amnezia keys, so this only unwraps the base64 |
| Start retries over DoH when the system DNS times out | `feat: retry start over DoH when the system DNS times out` | Medium — edits upstream's `src/ui/mainWindow/mainwindow_profile_lifecycle.cpp` (one retry on a DNS timeout) and `src/configs/generate.{h,cpp}` (a direct-DNS override for that start). Only when the direct DNS is `localhost`; the retry uses `https://1.1.1.1/dns-query` and is not saved |
| "Throne Shadowlos" in the window title | `feat: name the build Throne Shadowlos in the window title` | Low — `software_name` in `src/ui/mainWindow/mainwindow_setup.cpp`; it also titles message boxes and the tray tooltip |
| Log holds still while read, pause button | `feat: log pause button, follow the log tail only at the bottom` | Low — three lines in upstream's `MainWindow::flush_log_batch` (`src/ui/mainWindow/mainwindow_log.cpp`): follow the tail only when the view is at the bottom and `masterLogBrowser` has no `slLogPaused`. The button itself is `installLogPause` in `ShadowlosChrome.cpp` |
| Subscription strip: plan only, details on click | `feat: plan-only subscription strip, Telegram app link, plain Russian mode names` | Medium — edits upstream's `src/ui/widget/SubscriptionInfoCard.cpp` in place (`planLine`, `intervalText`, `showDetails`, the plane glyph, layout order). Mode and tab names are only `ru_RU.ts` translations (`Tun Mode`, `System Proxy`, `Connections` in `MainWindow`) |
| Latency test that does not cry wolf | `fix: latency test over DoH, three targets, one retry, 8 s` | Medium — core `internal/probe/urltest.go` (`raceURLTest` passes on a valid answer from the test URL or any of `crossCheckURLs`: any status over HTTPS, only 2xx over plain HTTP; `measureURLTest` retries once and keeps the cold time if the warm round fails. Trade-off: an exit that reaches only one target now passes, by the rule that a server is dead only when real traffic fails); `BuildTestConfig` in `src/configs/generate.cpp` sets the DoH override when the direct DNS is localhost; `url_test_timeout_ms` default 8000 and `TestRunner` RPC budget of 3 requests per tag; `applyTestDefaults` in `ShadowlosBootstrap.cpp` raises an old 3000 once |
| dns-direct DoH falls back when the PC forbids it | `fix: fall back from a locally blocked dns-direct DoH` | Low — our own `core/internal/dnsfallback` re-registers sing-box's `https` DNS type in `boxmain.dnsRegistry`: a `dns-direct` DoH to an IP with no detour is wrapped so a dial refused locally (WSAEACCES 10013 / EACCES / EPERM: AV, firewall, Network Protection) tries `8.8.8.8`, then `9.9.9.9` over DoH, then the box's `dns-local` (kept as the last resort: the running profile's default direct DNS is localhost anyway); past the primary any failure of a fallback moves on (2 s per fallback attempt), and a failed destination is skipped for 10 min, process-wide. The switch is logged once per change at warn (`dns-direct [role]: 1.1.1.1:443 blocked locally, using 8.8.8.8:443`), so the dev journal keeps it as ok. Errors carry `dns-direct [profile]` or `dns-direct [test]` (`boxmain.CreateWithRole` from `rpc/testenv.go`). Re-check on a bump if `transport.NewHTTPS` or the option structs change |
| Start picks the fastest non-Russian server | `feat: start picks the fastest non-Russian server when none is selected` | Low — `bestProfileToStart`/`isRussianExit` (VLESS only, results under 30 min old; the last server stays while it works) ahead of upstream's fallbacks in `get_profile_to_start` (`mainwindow_profile_lifecycle.cpp`), plus one log line in `profile_start` |
| Routing profiles named for what they do, Debug in Tools | `routing: name the profiles «Все через VPN» and «Удобный»` | Low — `RouteProfile::DefaultChainName`, `renameRoutes` in `ShadowlosBootstrap.cpp`; `mainwindow_view.cpp` hides that name from the title. Debug moved from its card to `menuTools` in `ShadowlosChrome.cpp` |
| A copy of «Удобный» is the user's own and stays selected | `routing: a copy of «Удобный» is the user's own, and their pick survives a restart` | Low — `on_clone_route_clicked` in `src/ui/setting/dialog_manage_routes.cpp` drops the remote URL and auto-update from the copy (otherwise the daily refresh and «Обновить все» overwrite it); `applyRouting` in `ShadowlosBootstrap.cpp` selects «Удобный» only on a first install or when the chosen profile is gone (also on a revision bump or when «Удобный» was deleted and is recreated), and turns copies made before this change, which still carry «Удобный»'s URL, into local ones. The Windows/Linux «Гибкий» guide relies on both |
| Dev/prod flag, strict version, ShadowLos Throne exe names | `build: SHADOWLOS_DEV flag, strict X.Y.Z[-dev] version, ShadowLosThrone exe names` | Low — `cmake/nkr.cmake` (on Windows the version must be `X.Y.Z` or `X.Y.Z-dev`, `-dev` iff `-DSHADOWLOS_DEV=ON`; `SHADOWLOS_VERSION_CODE` = X*10000+Y*100+Z; exe `ShadowLosThrone.exe` / `ShadowLosThroneDev.exe`), the defines in `cmake/NkrVersion.h.in`, one `OUTPUT_NAME` in `CMakeLists.txt`, the app name (`%APPDATA%` fallback folder) in `src/main.cpp`, the accepted names in `core/internal/parentcheck`, `script/deploy_windows.sh`, and the `channel` input of the workflow. The User-Agent stays `Throne/<version>`: shadowlos recognises the client by that token |
| Self-update from our channel, «Обновить» button | `feat: self-update from the Shadowlos channel, signed, with rollback` | Low — the work is `core/internal/selfupdate` (`ThroneCore selfupdate check|apply`; ed25519 public key and the signed message `app_id|windows|version_code|size|sha256` in `verify.go`; apply journals to `update/apply.json`, rolls back a build that does not come up, never touches `config/`) and `src/ui/shadowlos/ShadowlosUpdater.cpp` (check 30 s after start then every 6 h, 20 min in dev, `SHADOWLOS_UPDATE_BASE` overrides the channel URL for tests, the button, a start that finds apply's `pending` marker writes `ok` once the core is up and resumes the profile that was running). The button is always enabled (`feat: «Обновить» checks on press, with progress beside it`): with a verified package downloaded a press installs it; otherwise it checks now, or joins the background check under way, spins its icon and shows the outcome on a status line right of it (elided, shrinks to nothing before the routing switch moves; «У вас последняя версия», «Скачиваю X… N%», «Готово, перезапускаю», one sentence per error `kind`; no dialogs), and a ready update found by that press is installed at once. A background check that finds one only gives the pill a blue outline (and the tooltip). In a window too narrow for the line beside the button (the minimum size) it hangs under the button as a small tag. `check` prints `{"state":"downloading","version","done","size"}` lines at most every 250 ms before its result line, which carries `kind` (network, server, verify, disk) on errors; `progress_test.go` pins both. Upstream-owned files carry hooks only: one dispatch line at the top of `core/main.go`; `CheckUpdate`/`isNewer` (throneproj GitHub, unsigned) deleted from `mainwindow_system.cpp` and replaced by `RequestSelfUpdate`, the `RunUpdater` exit branch calls `LaunchApply`; `TakeResumeProfile` before `core_process->Start()` in `mainwindow_setup.cpp`; the pill in `ShadowlosChrome.cpp`; `script/build_go.sh` no longer fetches throneproj's updater on Windows. The upstream "Check for updates" action stays hidden. Channel contract: shadowlos `mobile-api/deploy/desktop-update-channel.md` |
| Routing switch on the main window | `feat: routing switch «Удобный» / «Настройка под ваш регион» / «Все через VPN»` | Low — `src/ui/shadowlos/ShadowlosRouting.cpp` (three segments, since 1.0.13 in the bottom bar and in the order «Удобный» / «Все через VPN» / «Под ваш регион»; selecting is what the Routing menu does: `current_route_id`, save, restart a running connection). «Настройка под ваш регион» is a local profile we own (`shadowlos_regional_route`), refreshed daily while the VPN is off from shadowlos `GET /api/mobile/routing/regional?format=throne&platform=windows` with Sl-Sub auth (token = `user_id_hash` of the managed subscription, `shadowlos_install_id`); without a throne-route-profile answer it is a copy of «Удобный». Hooks: two settings in `SettingsRepo`, `RuleFromRoutingJson`/`ComfyRouteProfileName` exported from `ShadowlosBootstrap` |
| Dev-build error journal and upload | `feat: dev-build error journal, scrubbed, sent to client-logs` | Low — dev builds only (`SHADOWLOS_DEV`; prod gets empty inline hooks). The work is `src/ui/shadowlos/ShadowlosJournal.cpp` (Android journal format in `<config>/journal/journal.jsonl`, 2 MiB cap with a `gap` line; POST `/api/mobile/client-logs` with Sl-Sub auth every 3 min, contiguous `seq` packets ≤ 90000 chars, 429/503/413/4xx handling, backoff 6/12/24/30 min; a crash of the previous run sent once with its last 150 lines; the Tools action «Отправлять журнал ошибок разработчикам», `shadowlos_send_journal`, off clears everything) and `ShadowlosScrub.cpp` (the scrub.dart rules; `--journal-selftest`). Dialogs, taps and warning boxes come from an application event filter, so no upstream dialog is touched. Hooks: `Start()` and the self-test in `src/main.cpp`; `CoreLog` in the `MW_show_log` lambda (`mainwindow_setup.cpp`); `ConnectStart`/`ConnectEnd`/`Disconnect` in `profile_start`/`profile_stop` (`mainwindow_profile_lifecycle.cpp`); one setting in `SettingsRepo`. `ApiToken`/`InstallId` moved from ShadowlosRouting to `ShadowlosBootstrap`, with `ApiBase` (always `https://master.shadowlos.xyz`: the subscription host answers 404 to `/api/mobile/*`). Contract: shadowlos `mobile-api/deploy/windows-client-auth.md` |
| Servers from the archive when the subscription does not answer | `feat: start with the archive's servers while the group is empty` | Low — `ImportStaticProfilesIfEmpty` in `ShadowlosBootstrap.cpp`, called from `ShadowlosChrome::Install`: shadowlos.json `static_profiles` (the subscription body when the archive was built, shadowlos `lib/throne_zip.go`) goes into the managed group only while it is empty, queued before the startup refresh, which replaces it when it works. Never logged |
| Dev journal: where the user is (`net` lines, `geo`) | `feat: dev journal geo: net lines, whereami, geo in uploads` | Low — both builds since 1.0.14 prod (the region line and the summary need it; the `net` lines are no-ops in prod), all in `src/ui/shadowlos/ShadowlosGeo.cpp`; whereami only while «Улучшение обхода» is on, `X-Shadowlos-App` is the build's own app id. The active adapter (GetAdaptersAddresses: up, with a gateway, lowest metric, not loopback/tunnel/virtual, so not our Wintun) gives `net_type` ethernet/wifi/other/none; the network is known only by a SHA-256 of adapter, gateway, DNS suffix and gateway MAC, kept in memory. shadowlos `GET /api/mobile/whereami` (Sl-Sub, `X-Shadowlos-App: shadowlos-throne-dev`, no proxy; skipped while connected in TUN mode) cached per network 30 min, 5 min after a failure; country, region, asn and org only, never a city (shadowlos `2feb9c58`). `app/net` lines with a nested `geo` at start +6 s, each connect and a network change (checked every 15 s); every upload carries the latest `geo`. `SanitizeGeo` is the only way in or out (server key set minus `city`, no IP/host/link, org that is not plain text becomes `AS<asn>`): `ScrubJsonLine` only scrubs top-level strings. Hooks: `InstallGeo` from `Journal::Install`, `GeoConnectStart` from `Journal::ConnectStart`; no upstream file touched. Contract: shadowlos `mobile-api/deploy/whereami.md`, `handlers/client_logs.go` (`clientLogGeo`) |
| Dev blocking badge (census) | `feat: dev blocking badge: census verdict, region and operator` | Low — both builds since 1.0.14 prod, all in `src/ui/shadowlos/ShadowlosCensus.cpp`; the automatic passes run only while «Улучшение обхода» is on. The Android census (shadowlos `app/lib/modules/probes/network_class.dart`, a lift of `network_class_probe.dart` `classifyNetwork`): direct TLS handshakes (`QNetworkProxy::NoProxy`) to the control pair, five foreign and five resilient hosts, one 3 s pass and at most one 7 s re-ask merged over it, never while connected in TUN mode, and only after a torn-down `throne-tun` is gone (≤ 15 s; a TUN connect seen by `ConnectCount` counts even when it was over before a tick). The network key is read fresh (`FreshNetworkKey`) when a measurement starts and when it lands; a changed key drops it, and a later geo check (its counter) that reports another network re-arms even a quick switch back. Probe sockets keep the default TLS configuration: a CA list set up front would fail hosts whose root a fresh Windows store has not fetched yet, read as blocking. A real verdict (none/regular/whitelist) is kept per network (`CurrentNetworkKey` from `ShadowlosGeo.cpp`), «unknown» falls back to it, «no internet» is shown but not kept. Badge words are the Android dev badge's (`home_screen.dart` `blockingNoteLabel`, `badge_geo.dart` `badgeText`/`shortOrg`), joined with « · »; an `app/census` journal line only when the verdict or tier changes (counts only, no hosts); without a real verdict it re-measures after 60 s, 120 s, then every 300 s. Hooks: one `MakeBlockingBadge` call in `ShadowlosChrome.cpp` (since 1.0.13 a row in the bottom bar: a coloured dot and the verdict, then `geoLine`, region · operator · network; prod has nothing there), `QLabel[slRole="badge"]` in `shadowlos.qss`; the verdict cases run in `--journal-selftest` |
| Version and connect stopwatch in the status card | `feat: version and connect stopwatch at the status card's ends` | Low — dev and prod (it fits the Throne window). The Android corner watermarks (shadowlos `4145c33e`, `app/lib/ui/look/corner_watermarks.dart`) as two quiet labels (since 1.0.13 the version at the left of the bottom bar and the stopwatch at the right of the status card's title, so it shows in every view): `NKR_VERSION`, and how long the running profile has been connected (`mm:ss`, then `h:mm:ss`; hidden while nothing runs). One 1 s `QTimer`, running only while connected. Unlike Android it counts the connected session, not the connect attempt, and the sides follow the Windows spec. All in `ShadowlosChrome.cpp` (`ConnectStopwatch`, `StopwatchText`) and `QLabel[slRole="corner"]` in `shadowlos.qss`. Hooks: `ConnectStopwatch(true)` in `profile_start`'s UI-thread block once the profile has started, `ConnectStopwatch(false)` in `profile_stop`'s (`mainwindow_profile_lifecycle.cpp`); a restart is a stop then a start, so it resets. `StopwatchSelfTest` (format, and the timer on a throwaway card) runs in dev `--journal-selftest` |
| «Улучшение обхода блокировок» page (dev only) | `feat: dev page «Улучшение обхода блокировок»: consent, send logs, check now` | Low — dev builds only, `src/ui/shadowlos/ShadowlosImprove.cpp` (empty without `SHADOWLOS_DEV`). **Prod has no page and no menu item**: prod has no journal to send, so `InstallImprovePage` is an inline no-op there. The Android page of that name (shadowlos `app/lib/ui/block_help_screen.dart`, `feat/app-v2-frame`) on what the desktop has: the switch is the journal consent (it drives the Tools action, `ConsentAction()`, so the two stay in sync), «Отправить логи» is `SendManualReport` (reason `manual`, free text per journal-format.md: a header and the newest scrubbed journal lines up to 60000 chars, outside the upload queue: its busy flag, backoff and sent mark are untouched; result inline: sent / off / no connection / limit). Manual reports share the server's 20 a day per user with crash reports, so the client allows one per 10 min and 5 a UTC day and waits out a 429's Retry-After (the server's daily limit, 3600 s), kept in `<config>/journal/manual.json` (not cleared by turning sending off); the button stays disabled with its note meanwhile; `manualWait` runs in `--journal-selftest`, «Проверить доступность» is `CensusMeasureNow` (joins a pass under way, refuses in TUN mode, and waits out a torn-down tunnel with the tick's own test, «Подождите несколько секунд…», then the tick runs it; a manual census always writes its `app/census` line). Opened from the end of «Утилиты» (until 1.0.13 from «Настройки» and a link «Улучшить обход» by the badge, both gone); its consent switch is also the «Улучшение обхода» switch in the bottom bar (Обычный) and the toggle in Продвинутый. The page is a window of its own, not owned by the main window, and goes with it. Hooks: one `InstallImprovePage` line in `ShadowlosChrome.cpp`, `QToolButton[slRole="link"]` and `QLabel[slRole="improve*"]` in `shadowlos.qss` |
| Anonymous daily summary (prod and dev) | `feat: prod keeps an anonymous daily summary; journal stays dev-only` | Low — `src/ui/shadowlos/ShadowlosTelemetry.cpp`, both builds: the «Улучшение обхода» consent (`ConsentAction()`, `shadowlos_send_journal`; prod keeps it out of the Tools menu), the connect state (`ConnectCount`/`TunnelActive`, the profile hooks now live here and call the dev journal's `Journal*` halves), `Install` (consent, geo, telemetry; dev adds `InstallJournal`), and POST `/api/mobile/telemetry` once a UTC day while the switch is on: app id of the build, version, a weekly-rotated UUID v4 (never `X-Sl-Install-Id`), day, `os_major`, `kind: daily`, `net` {type, census verdict}, `listed` rows (road `direct`) from one probe pass over GET `/api/mobile/telemetry/probes.json` (markers and ok_status per site, NoProxy, skipped in TUN mode), `probe.ran`. State in `<config>/telemetry.json`. The body is checked against the server's `validate()` before sending (`contractProblem`); the rules run in dev `--journal-selftest`. The journal, log uploads, crash/manual reports and the page stay under `SHADOWLOS_DEV` (`ShadowlosJournal.cpp`, `ShadowlosImprove.cpp`, the scrub self-test). Contract: shadowlos `mobile-api/deploy/telemetry.md`, `handlers/telemetry.go` |
| First-launch consent window and the errors block (prod and dev) | `feat: consent window and the summary's errors block` | Low — `src/ui/shadowlos/ShadowlosConsent.cpp`: the «Помогите улучшить обход блокировок» window (text word for word from team/mockups/consent/consent-text.html), frameless, window-modal over the dimmed main window, only in Обычный/Продвинутый (`ConsentViewChanged` from `applyView`), never in Минимальный; `shadowlos_consent` (0 never, 1 «Да» or the switch turned on since, 2 «Нет») and `shadowlos_consent_version` («Нет»/no answer is asked again once per version, «Да» never; Esc is no answer). `ConsentOn()` = consent 1 and the switch on: before that nothing is collected or sent; while the window is open geo and the census may look (`ConsentPreview`) to fill its rows (masked IP only if whereami returns `ip`). The summary's `errors` block (shadowlos-server team/telemetry-errors-contract.md) from `<config>/telemetry-errors.json` per UTC day: crashes and abnormal exits of the previous run (`Logging::PreviousSessionCrashed` + a crash report after it began), core deaths (`Disconnect(crash, !manual)`), failed connects as (class from the core's start error, kind from the profile type/transport, server country from `test_country`); hooks `ConnectProfile`/`ConnectResult` in `mainwindow_profile_lifecycle.cpp`. Left out when all zero; a 400 with it retries once that day without it; a sent day whose counts grew is sent again (same body). The rules run in dev `--journal-selftest` |
| Main window: three views, status card, bottom bar | `feat: main window redesign: three views, status card, bottom bar` | Low — almost all in `ShadowlosChrome.cpp` and `shadowlos.qss`. **Views** Минимальный / Обычный / Продвинутый replace the «Упрощённый вид» switch: `shadowlos_view` (0/1/2; -1 migrates from `shadowlos_simple_view`, on = Обычный, off = Продвинутый, which is still written for an older build), picked from «Вид: …» at the right of the menu bar (a `QWidgetAction` list, each item with one line on what it shows) or, in Минимальный, from the quiet centred line «Вид: Минимальный · Обычный · Продвинутый» under the cards (a click on a name switches at once). Минимальный hides the menu bar, quick actions, toggles, list and bottom bar and shrinks the window to its minimum; leaving it gives back the size or maximized state. Обычный is the old simple view; Продвинутый the old full view with dense 28 px rows. **Top row**: power (button alone, centred) | quick actions (always 2x2, icons only with a name-and-one-line tooltip; labels only from about 1500 logical px when the labelled row fits, 16 px hysteresis, `WideWatch`) | toggles (Обычный: «Все приложения» and «Только браузеры» on one line each, the bracketed «(TUN)» / «(системный прокси)» in the tooltip; Продвинутый: two-line names and, dev only, «Улучшение обхода», the journal consent synced with `ConsentAction()`) | status card. Labels and wide fonts never set the window's minimum: it is measured in the narrow layout and kept while wide, with a floor of 1063 logical px (1.0.12-dev's minimum), and set again after `applyTopBarMetrics` (font/style change). **Status card** (`StatusCard`) replaces the data view text: a plain status line and one detail line («<server> · <ping> ms» while connected), a problem note (VPN endpoint) when there is one, a thin progress bar while busy, the restart notice with its two links, and at the right edge the running deer of the Mini App (`Mascot`: `res/shadowlos/mascot/moose.gif`, made from the Mini App's `moose.webp` by `webp_to_gif.py` because our static Qt has qgif but no qwebp; mirrored when painted so it runs left to right; first frame while off, looping while connecting or connected, back to frame 0 when off, paused while the window is hidden or minimized; one frame decoded at a time and scaled once). The log panel is only in Продвинутый. It reads `DataViewHtmlGenerator`'s panels through `friend struct ShadowlosDataViewPeek`; the data view itself stays, hidden, so upstream's `setHtml` and `anchorClicked` keep working. The connect stopwatch sits at the title's right end. **Bottom bar**: version, then (dev and, since 1.0.14, prod) in Обычный «Улучшение обхода» with a small muted-blue switch (`QuietSwitch`, the journal consent) and, while it is on, the blocking dot and verdict | region · operator · network (`geoLine`), while it is off a grey hint; in Продвинутый the badge alone while it is on. Then the routing switch (now «Удобный» / «Все через VPN» / «Под ваш регион»; the regional profile is renamed once in `MakeSwitch`) and, in Продвинутый only, the traffic speed. «Mixed: …» and the «Улучшить обход» link are gone; the page is in «Утилиты». The window's minimum follows the shown parts (`updateMinimum` on the central widget's layout requests); entering Минимальный saves the full view's `saveGeometry()` in `shadowlos_full_geometry` (also across a restart there) and leaving restores it, kept on screen. A wide window also gets bigger top-row text (`[slWide="true"]` in the sheet). The card says «Нет сервера» while there is nothing to start (`State::Disabled`); a click on its title or detail is passed to MainWindow's `label_running` filter (`url_test_current`), and the test and its «Результат теста: N мс» show in the detail line; while connected a group test keeps «Подключено» as the title. The card's 500 ms refresh and the stopwatch pause while the window is hidden or minimized. The «Вид» list takes Enter and Space. **Dev only**: `SHADOWLOS_UI_DEMO` (`on|busy|off`, `minimal|normal|advanced`, `min|max`, `menu|tip`) drives the card, the power button, the badge (a made-up «Москва · МТС · Wi-Fi») and the window for screenshots without a connection; `UiDemo()` is empty in prod. Hooks: `DataViewChanged` after `setHtml` in `UpdateDataView` and the `slCompactWindow` floor in `applyTopBarMetrics` (`mainwindow_view.cpp`), the friend line in `DataViewHtmlGenerator.h`, `shadowlos_view` in `SettingsRepo` |
| Dialogs fit small screens | `fix(ui): keep dialogs inside small screens` | Low — all in `src/ui/shadowlos/ShadowlosFitScreen.cpp`, called from `AppFilter`'s `QEvent::Show` in `ShadowlosChrome.cpp`. Upstream's dialogs assume a big monitor («Профиль маршрута» needs 833 logical px of height, settings and profile editors 650 to 850), so on 1366x768 or 1920x1080 at 125%+ OK / Cancel were below the screen. A dialog that fits is untouched. One that does not is capped at the screen's free area; if its layout cannot shrink that far, its layout moves into a `QScrollArea` (`QWidget::setLayout` takes it over with its widgets) and the `QDialogButtonBox` nearest the top of the layout tree, with its row when it shares a horizontal row, stays pinned under it. Contents that grow after show (the profile editor's TLS column) widen the dialog up to the screen. Message boxes and file dialogs are left to Qt. No `.ui` file is edited |
| Update download in chunks, a second way to our server, resume on connect | `fix(update): download in 4 MB chunks with a time budget, resume on connect`, `feat(update): find the channel over DoH or the last good address when its name does not resolve` | Low — our own `core/internal/selfupdate` (`check.go` chunks of `chunkSize` on a fresh connection each, a 30 min `downloadBudget` instead of 8 tries; `resolve.go` `fallbackDialer` on the direct route: DoH to 1.1.1.1/8.8.8.8 by IP, then `addr.json`, the result's `fallback` field) and `Updater::Connected()` called from `profile_start`'s UI block next to `ConnectStopwatch` |
| DoT remote DNS, optimistic and kept DNS cache | `fix(dns): remote DNS over DoT with an optimistic, kept cache` | Low — `applyDnsDefaults` in `ShadowlosBootstrap.cpp`, once per install (`shadowlos_dns_revision`): the old DoH default `https://8.8.8.8/dns-query` becomes `tls://8.8.8.8` (the core resets a DoH transport when one query times out and fails every query in flight; DoT retries on a new connection), `dns_optimistic`, `dns_persist_cache`, `dns_query_timeout` 5s; a user's own values stay |
| mKCP (VLESS over UDP) servers | `feat(xray): mKCP transport for VLESS links and Xray JSON` | Low — `kcp` in `XrayNetworks` and `xrayStreamSetting::kcpSettings` (link: `type=kcp`/`mkcp`, `mtu`, `tti`, `uplinkCapacity`, `downlinkCapacity`, `headerType`, `seed`; JSON `kcpSettings` passed through; `fm` finalmask was already parsed), `useXrayVless` sends `type=kcp` to Xray, `DisplayTransportName` «mKCP». Before this the parser refused the network and our «#1» servers (Греция, Египет, Великобритания, Швейцария) never showed a result |
| App icon ShadowLos | `feat(ui): ShadowLos app icon for the exe, window and taskbar` | Low — `res/Throne.ico` (exe, from Ivan's set) and `res/public/ShadowLos.png` (alias `:/Throne/ShadowLos.png`); `Icon::GetTaskbarIcon` returns it unless custom icons are on, so the taskbar no longer follows the state (the tray icons still do). |

### Shadowlos provisioning

Reads `config/shadowlos.json` (shipped inside the per-user archive) and
provisions the subscription group on every launch. Fields: `subscription_url`,
`group_name`, `auto_update_minutes`, `enable_tun`, `routing`, and `static_profiles`
(the subscription body at archive time, imported only into an empty group). See
`src/global/ShadowlosBootstrap.cpp`.

Deliberately built to survive bumps: 148 of its 156 lines live in two files
upstream will never have. It touches upstream-owned files in only **8 added
lines**, all pure insertions:

- `CMakeLists.txt` — 2 lines adding the sources
- `src/global/Configs.cpp` — include + `ApplyBootstrap()` call at the end of `initDB`
- `include/database/SettingsRepo.h` + `src/database/SettingsRepo.cpp` — one
  `shadowlos_managed_group` int setting

Two traps to avoid if this is ever refactored:

- **Do not store the marker in `Group::info`.** `GroupUpdater.cpp` overwrites it
  with the `Subscription-UserInfo` header on every successful update, and the
  UI parses it for quota display. That is why the group id lives in `settings`.
- **Do not add a column to the `groups` table.** It would mean editing four
  places in `GroupsRepo.cpp` and re-resolving them on every bump.

The archiver side lives in `shadowlos` at `lib/throne_zip.go`. The JSON field
names are the contract between the two — change both together.

### Shadowlos desktop UI

The look from the "Windows" page of the `Shadolos APK` Figma file. It is the default
theme ("Shadowlos" in Settings -> Theme); every install is switched to it once, gated by
the `shadowlos_ui_revision` setting, and a user who picks another theme keeps it.

Almost all of it lives in files upstream will never have:

- `res/shadowlos/shadowlos.qss` — the stylesheet. Paints every window, dialog, menu,
  form and table, so no upstream `.ui` file is edited for the look.
- `res/shadowlos/icons/` (PNGs at 1x and @2x, rendered from SVG; Windows' static Qt may
  lack the SVG plugin), `res/shadowlos/fonts/PTRootUI-VF.ttf` (ParaType's unmodified
  variable font, OFL), `res/shadowlos.qrc`.
- `src/ui/shadowlos/ShadowlosChrome.cpp` — rebuilds the main window into the design's
  cards at runtime by re-parenting the widgets uic made, so `mainwindow.ui` stays
  upstream's. Also the power button (a `StartStopButton` subclass that only repaints),
  the connected-row highlight, latency colours, and the dark Windows caption.

Upstream-owned files carry only one-line hooks:

- `CMakeLists.txt` — the two sources, `res/shadowlos.qrc`, and `SKIP_UNITY_BUILD_INCLUSION` for `ShadowlosChrome.cpp` (a unity batch-mate that defines `MW_INTERFACE` hides `Ui::MainWindow`)
- `ThemeManager.cpp` — the `shadowlos` palette, its sheet path, and `ApplyThemeFont()`
- `mainwindow_setup.cpp` — `Shadowlos::Chrome::Install(this, ui)` right after
  `setupUi`, and `shadowlos` in `themeUsesDarkLog`
- `mainwindow_view.cpp` — the `slVariableWidthMenus` early return in
  `applyTopBarMetrics` (no `.ui` floor while `slCompactWindow`), `StatusLine()` around the three status-label `setText`s,
  and `DataViewChanged` after the data view's `setHtml`
- `DataViewHtmlGenerator.h` — `friend struct ShadowlosDataViewPeek` (the status card reads the panels)
- `dialog_basic_settings.cpp` — the "Shadowlos" theme entry
- `SettingsRepo.h/.cpp` — `shadowlos_ui_revision`, `shadowlos_simple_view` (before 1.0.13 the «Упрощённый вид» switch) and `shadowlos_view` (the three views, see the table). ShadowlosChrome also runs the group latency test once at startup, when the core is up.

If upstream renames or removes a widget `Install()` moves (the five menu buttons,
`toolButton_startstop`, `toolButton_update_subs`, `toolButton_debug`, the three mode
checkboxes, `data_view`, `splitter`, the three status labels, or the layouts
`horizontalLayout_2`, `verticalLayout_3`, `verticalLayout_4`, `horizontalLayout`), the
build fails there rather than at runtime — fix `Install()` to match.

## How shadowlos gets our builds

Shadowlos (the server and bot, repo `Regalit/shadowlos`) does not keep Throne
binaries in git. Its client Docker build downloads them from a release on this
repo and checks a pinned SHA-256:

- Release tag `X.Y.Z`, assets `shadowlos-throne-X.Y.Z-windows-amd64.tgz` and
  `shadowlos-throne-X.Y.Z-linux-amd64.tgz`, plus `SHA256SUMS`. Each `.tgz` unpacks
  to `Shadowlos/`: Windows `ShadowLosThrone.exe`, `ThroneCore.exe`; Linux
  (system-Qt build) `Throne`, `ThroneCore`, `Throne.png`. No `.debug` files.
- Shadowlos pins the tag and both hashes in `client/throne-release.env`
  (`client/fetch-throne.sh` does the download). It only reads releases, so the
  asset names and the `Shadowlos/` layout are a contract: change them and
  shadowlos' fetch script changes too.
- To ship a new build: run the "Shadowlos desktop artifacts" workflow (`prod` channel,
  tag `X.Y.Z`), repack the Windows and Linux (system Qt) artifacts as above, create
  the release (`--prerelease` like the others), then bump the tag and hashes in
  shadowlos. The workflow's own `publish` option attaches the raw `Throne-<tag>-<target>.tgz`
  artifacts instead, which include `Throne.debug` (about 226 MB) and a different layout,
  so shadowlos cannot use them as they are.
- The 1.0.16 release was packed by hand: Linux from CI run 41196483225, Windows from
  the 1.0.16 prod build shadowlos already shipped, because the Windows CI job failed
  on that commit.
- Releases are public. They hold no per-user data: shadowlos adds the subscription
  config when it builds each user's zip.

## Bumping to a new upstream release

```bash
git fetch upstream --tags
git tag --sort=-creatordate | head          # pick a release tag, not upstream/dev
git branch backup-dev-pre-bump-$(date +%Y%m%d) dev
git checkout -b bump/upstream-<version> dev
git rebase --onto <version> <previous-base> bump/upstream-<version>
```

`<previous-base>` is the upstream commit the current `dev` was built on. Record
it below each time so the next bump does not have to go looking for it.

Prefer a release tag over `upstream/dev` — a moving dev head makes a fork's
history hard to reason about later.

After resolving conflicts, verify our features survived the replay. The rebase
merges much of this silently, so grep rather than trust it:

```bash
for s in "RefreshAll(false)" actionDebug_Check_All_Vless toolButton_update_subs \
         ApplyBootstrap shadowlos_managed_group WantsTunOnStart DebugCheck Shadowlos.exe \
         "Chrome::Install" ApplyThemeFont slVariableWidthMenus StatusLine shadowlos_ui_revision ConnectStopwatch; do
  printf '%-32s -> ' "$s"; grep -rl "$s" src/ include/ core/ | tr '\n' ' '; echo
done
```

Then build before letting it near `dev`:

```bash
./build_local.sh
```

Landing it rewrites history, so `dev` needs a force push:

```bash
git push --force-with-lease origin bump/upstream-<version>:dev
```

Use `--force-with-lease`, never `--force` — it aborts if someone else pushed to
`dev` since your last fetch.

### Bump log

| Date | Upstream base | Previous base | Notes |
| --- | --- | --- | --- |
| 2026-07-23 | `1.2.0` | `ed7f6dcc` | 97 commits. Two conflicts, both include-block collisions (`mainwindow.ui`, `mainwindow_rpc.cpp`), resolved as unions. |
| 2026-09-28 | `1.3.1` | `1.2.0` | 215 commits. Upstream split `mainwindow.cpp`/`mainwindow_rpc.cpp` into `src/ui/mainWindow/*`, moved the core to `core/internal/{rpc,probe,parentcheck}`, and replaced `UI_update_all_groups` with `Subscription::updater()->RefreshAll()`. Every UI patch was hand-ported; `CheckNaive` (unused, always true) dropped. Toolchain moved to Go 1.27 / Qt 6.11.2, hence the re-derived workflow. |
| 2026-10-07 | `1.3.2` | `1.3.1` | 14 commits. One conflict, `ru_RU.ts`: both sides appended messages at the same spot, resolved as a union (no duplicate sources). `build_go.sh` and upstream `build.yml` unchanged, so the workflow was not re-derived. 1.3.2's `SubscriptionInfoCard` lives in the profile table header. 1.4.0-beta.1 skipped as a pre-release. |
