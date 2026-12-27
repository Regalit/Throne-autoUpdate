#pragma once

#include "Database.h"
#include "include/global/Const.hpp"
#include "include/sys/UrlScheme.hpp"
#include <QMutexLocker>
#include <QJsonObject>
#include <QMap>
#include <QKeySequence>
#include <atomic>

#ifdef Q_OS_WIN
#include "include/sys/windows/WinVersion.h"
#endif

namespace Configs {

    // Loopback/broadcast are deliberately absent: routing them into the tun breaks the sing-box <-> Xray bridges and local DNS.
    inline QStringList defaultTunPrivateRanges() {
        return {"10.0.0.0/8", "172.16.0.0/12", "192.168.0.0/16", "169.254.0.0/16", "224.0.0.0/4",
                "fc00::/7", "fe80::/10", "ff00::/8"};
    }

    class SettingsRepo {
    private:
        Database& db;

        QMap<QString, bool*>        boolMap;
        QMap<QString, int*>         intMap;
        QMap<QString, QString*>     stringMap;
        QMap<QString, QStringList*> stringListMap;

        void initMaps();
        void createTables() const;
        void loadAllSettings();
        void saveAllSettings() const;

    public:
        bool noSave = false;

        explicit SettingsRepo(Database& database);
        
        bool Save();
        
        // Runtime state and flags below are never persisted.
        QString core_socket_name = "";
        int started_id = NoProfileId;
        bool core_running = false;
        bool prepare_exit = false;
        bool spmode_vpn = false;
        bool spmode_system_proxy = false;
        QString appdataDir = "";
        QStringList ignoreConnTag = {};
        int imported_count = 0;
        bool refreshing_group_list = false;
        bool refreshing_group = false;
        std::atomic<int> resolve_count = 0;

        QStringList argv = {};
        bool flag_use_appdata = false;
        bool flag_many = false;
        bool flag_tray = false;
        bool flag_debug = false;
        bool flag_restart_tun_on = false;
        bool flag_dns_set = false;
        
        // Persisted settings.
        QString mainWindowGeometry;
        QString log_level = "info";
        QString test_latency_url = "http://cp.cloudflare.com/";
        // Fetched WITHOUT any proxy, so it must be reachable directly; empty falls back to the OS.
        QString direct_test_url = "";
        int url_test_timeout_ms = 8000;
        bool disable_tray = false;
        int test_concurrent = 10;
        bool disable_traffic_stats = false;
        int current_group = 0;
        int shadowlos_managed_group = -1; // group provisioned from shadowlos.json, -1 = none
        int shadowlos_managed_route = -1; // route profile provisioned from shadowlos.json, -1 = none
        int shadowlos_routing_revision = 0; // preset revision already installed
        int shadowlos_regional_route = -1; // «Настройка под ваш регион» profile, -1 = not made yet
        QString shadowlos_install_id; // random per install (UUID v4), sent to our API
        int shadowlos_ui_revision = 0; // Shadowlos look already applied as the default theme
        int shadowlos_test_revision = 0; // Shadowlos latency-test defaults already applied
        int shadowlos_dns_revision = 0; // Shadowlos DNS defaults already applied
        int shadowlos_simple_view = 1; // before 1.0.13: the simple server list (on) or the full one; migrated to shadowlos_view
        int shadowlos_view = -1; // main window view: 0 minimal, 1 normal, 2 advanced; -1 = take it from shadowlos_simple_view
        QString shadowlos_full_geometry; // saveGeometry() of the full view, kept while the minimal view is shown (base64)
        int shadowlos_send_journal = 0; // «Улучшение обхода» switch: the anonymous daily summary (both builds) and, in dev, the error journal; counts only once shadowlos_consent is 1
        QString shadowlos_diag_env_version; // dev: the version the last diag/env line was written for
        QString shadowlos_diag_env_day;     // dev: the UTC day of the last diag/env line
        QString shadowlos_diag_direct_version; // dev: the version whose pre-connect direct look ran
        int shadowlos_consent = 0; // the consent window's answer: 0 never answered, 1 «Да» (or the switch turned on since), 2 «Нет»
        int shadowlos_kill_switch = 0; // «Не пускать без VPN»: 1 keeps upstream's guard (WFP filters) armed while the app runs
        QString shadowlos_consent_version; // the app version the consent window was last answered for
        QString mux_protocol = "smux";
        bool mux_padding = false;
        int mux_concurrency = 8;
        bool mux_default_on = false;
        // "built-in" = sing-box tls.fragment, "custom" = hiddify dialer-level tls_fragment.
        QString fragment_implementation = "built-in";
        bool fragment_default_on = false;
        // "min-max" ranges, custom implementation only: bytes per ClientHello fragment, and ms to sleep between bursts.
        QString fragment_size = "10-100";
        QString fragment_sleep = "2-5";
        // TLS tricks = mixed-case SNI.
        bool tls_tricks_default_on = false;
        // SNI to forge and how the real server rejects the forged segment; profiles with an empty field of their own inherit these.
        QString tls_spoof = "";
        QString tls_spoof_method = "";
        bool tls_spoof_default_on = false;

        // Shared by HTTP/2 and the QUIC outbounds; empty / 0 means "leave the core's default" and is omitted from the config.
        QString h2_idle_timeout = "";
        QString h2_keep_alive_period = "";
        QString h2_stream_receive_window = "";
        QString h2_connection_receive_window = "";
        int h2_max_concurrent_streams = 0;
        int quic_initial_packet_size = 0;
        bool quic_disable_path_mtu_discovery = false;
        QString theme = "0";
        int language = 0;
        QString font = "";
        int font_size = 0;
        QString mw_size = "";
        bool log_enable_include = false;
        bool log_enable_exclude = false;
        QStringList log_include_keyword = {};
        QStringList log_include_regex = {};
        QStringList log_exclude_keyword = {};
        QStringList log_exclude_regex = {};
        bool log_auto_scroll = true;
        bool start_minimal = false;
        int max_log_line = 200;
        // On-disk diagnostic log only; log_level is the core's browser verbosity.
        QString log_file_level = "debug";
        QString splitter_state = "";
        bool enable_stats = true;
        int stats_tab = 0; // either connection or log
        // Stats::ConnectionSort; 0 == Stats::Default, the core's own ordering.
        int connection_sort = 0;
        bool connection_sort_asc = false;
        // Days of hour-resolution history to retain (the 48h minute-resolution window is fixed); clamped to >= 1 in use.
        int traffic_stats_retention_days = 90;
        bool disable_traffic_aggregation = false;
        int speed_test_mode = TestConfig::FULL;
        int speed_test_timeout_ms = 5000;
        QString simple_dl_url = "http://cachefly.cachefly.net/1mb.test";
        bool allow_beta_update = false;
        bool show_system_dns = false;
        bool use_custom_icons = false;
        bool follow_status_in_taskbar = true;
        bool skip_delete_confirmation = false;
        bool show_config_security = false;
        // -1 until a filter column has been used.
        int last_filter_column = -1;

        // Mirrors of the registrations we last wrote to the OS; startup re-registers only when they differ.
        QString url_scheme_mirror = "";
        bool url_scheme_auto_register = UrlScheme_AutoRegisterByDefault();
        QString file_assoc_mirror = "";
        bool file_assoc_auto_register = false;

        // Network
        bool net_use_proxy = false;
        bool net_insecure = false;
        bool reset_proxy_on_disable_sp = false;

        // Subscription
        QString user_agent = ""; // set at main.cpp
        // Configs::subTlsVersion / Configs::subHttpVersion values.
        int sub_tls_version = 0;
        int sub_http_version = 0;
        // Sign encodes enabled (negative = off), magnitude = interval minutes (ignored if < 30).
        int sub_auto_update = -30;
        // Follow a server's profile-update-interval instead of sub_auto_update's minutes.
        bool sub_respect_server_interval = false;
        bool sub_clear = false;
        bool sub_show_change_popup = true;
        bool sub_send_hwid = false;
        QString sub_custom_hwid_params = "";
        bool allow_stopping_active_profile = false;

        // Security
        bool skip_cert = false;
        QString utlsFingerprint = "";
        bool disable_run_admin = false; // windows only
        bool use_mozilla_certs = false;

        // Remember
        bool remember_system_proxy = false;
        bool remember_tun = false;
        int remember_id = NoProfileId;
        bool remember_enable = false;
        bool windows_set_admin = false;
        QMap<QString, QKeySequence> shortcuts;

        // Routing
        int current_route_id = 1;
        // Same sign-encoded interval scheme as sub_auto_update.
        int route_auto_update = -1440;
        qint64 route_auto_update_last = 0;
        QString remote_dns = "https://8.8.8.8/dns-query";
        bool remote_dns_disable_ipv6 = false;
        QString direct_dns = "localhost";
        bool direct_dns_disable_ipv6 = false;
        int dns_cache_capacity = 65536;
        bool dns_disable_cache = false;
        bool dns_disable_expire = false;
        bool dns_persist_cache = false;
        bool dns_reverse_mapping = false;
        bool enable_dns_routing = true;
        bool use_dns_object = false;
        QString dns_object = "";
        QString dns_final_out = "remote";
        bool dns_optimistic = false;
        QString dns_optimistic_timeout = "";
        QString dns_query_timeout = "";
        bool dns_use_hosts = false;
        bool dns_predefined_enable = true;
        QStringList dns_predefined_rules = {"127.0.0.1 localhost"};
        QString resolve_domain_strategy = "";
        QString default_domain_strategy = "";
        int ruleset_mirror = Mirrors::CLOUDFLARE;

        // Socks & HTTP Inbound
        bool disable_mixed_inbound = false;
        QString inbound_address = "127.0.0.1";
        int inbound_socks_port = 2080; // Mixed, actually
        bool random_inbound_port = false;
        QString custom_inbound = "{\"inbounds\": []}";
        QString proxy_scheme = "{ip}:{port}";
        bool inbound_auth = false;
        QString inbound_user = "";
        QString inbound_pass = "";

        // Routing
        QString custom_route_global = "{\"rules\": []}";
        QString active_routing = "Default";
        bool adblock_enable = false;

        // VPN
        bool fake_dns = false;
        bool fakeip_disable_ipv6 = false;
        bool enable_tun_routing = false;
#ifdef Q_OS_MACOS
        QString vpn_implementation = "gvisor";
        bool vpn_strict_route = false;
#elif defined(Q_OS_WIN)
        QString vpn_implementation = WinVersion::IsBuildNumGreaterOrEqual(BuildNumber::Windows_10_1507) ? "system" : "gvisor";
        bool vpn_strict_route = WinVersion::IsBuildNumGreaterOrEqual(BuildNumber::Windows_10_1507);
#else
        QString vpn_implementation = "system";
        bool vpn_strict_route = false;
#endif
        // Linux only: newer kernels need `auto_redirect` for the system/mixed stacks to pass traffic, at the cost of acting as a gateway.
        bool vpn_auto_redirect = true;
        // Only UDP and ICMP reach the bridge: pre-match aborts at the sniff rule for TCP.
        bool vpn_l3_bridge = false;
        int vpn_mtu = 1500;
        bool disable_private_range_bypass = false;
        QStringList vpn_private_ranges = defaultTunPrivateRanges();
        bool vpn_ipv6 = false;
        QString vpn_tun_ipv4_cidr = "172.19.0.1/24";
        QString vpn_tun_ipv6_cidr = "fdfe:dcba:9876::1/96";
        bool disable_privilege_req = false;

        // NTP
        bool enable_ntp = false;
        QString ntp_server_address = "";
        int ntp_server_port = 0;
        QString ntp_interval = "";
        QString ntp_outbound = "direct"; // "direct" or "proxy"

        // Warp
        bool enable_warp = false;
        QString warp_private_key = "";
        QString warp_public_key = "";
        QStringList warp_ifc_addrs = {};
        QString warp_ep = "";
        QStringList warp_reserved = {};
        bool warp_tos_accepted = false;
        QString warp_mode = "wireguard"; // "wireguard" or "masque"
        QString warp_masque_private_key = "";
        QString warp_masque_peer_public_key = "";
        QString warp_masque_ep = "";
        QStringList warp_masque_ifc_addrs = {};
        QString warp_masque_sni = "consumer-masque.cloudflareclient.com";
        int warp_masque_http_mode = 0; // 0 = HTTP/3 with fallback, 1 = HTTP/3 only, 2 = HTTP/2
        QStringList warp_api_hosts = {}; // registration API domains, tried in order; empty = api.cloudflareclient.com

        // Hijack
        bool enable_dns_server = false;
        bool dns_server_listen_lan = false;
        int dns_server_listen_port = 53;
        QString dns_v4_resp = "127.0.0.1";
        QString dns_v6_resp = "::1";
        QStringList dns_server_rules = {};
        bool enable_redirect = false;
        QString redirect_listen_address = "127.0.0.1";
        int redirect_listen_port = 443;

        // System dns
        bool system_dns_set = false;

        // Hotkey
        QString hotkey_mainwindow = "";
        QString hotkey_group = "";
        QString hotkey_route = "";
        QString hotkey_system_proxy_menu = "";
        QString hotkey_toggle_system_proxy = "";

        // Core
        int core_box_clash_api = -9090;
        QString core_box_clash_listen_addr = "127.0.0.1";
        QString core_box_clash_api_secret = "";
        // Port only publishes the dashboard; the service itself also carries the stats tracker.
        int core_box_api_port = -9091;
        QString core_box_api_secret = "";
        QString core_box_underlying_dns = "";
        int core_dns_in_port = 5533;

        // Xray
        QString xray_log_level = "warning";
        int xray_mux_concurrency = 8;
        bool xray_mux_default_on = false;
        Xray::XrayVlessPreference xray_vless_preference = Xray::XhttpAndReality;
        // Fetched on demand into GetBasePath(), which the core exposes to Xray via XRAY_LOCATION_ASSET.
        QString xray_geoip_url = "https://github.com/Loyalsoldier/v2ray-rules-dat/raw/release/geoip.dat";
        QString xray_geosite_url = "https://github.com/Loyalsoldier/v2ray-rules-dat/raw/release/geosite.dat";
        // Last 5 hand-typed URLs per field, offered alongside the built-in providers.
        QStringList xray_geoip_url_history = {};
        QStringList xray_geosite_url_history = {};

        // Extra Core Paths
        QStringList extraCorePaths = {};

        // Last 5 custom entries per field.
        QStringList dial_bind_interface_history = {};
        QStringList dial_inet4_bind_address_history = {};
        QStringList dial_inet6_bind_address_history = {};

        void UpdateStartedId(int id);

        [[nodiscard]] QString GetUserAgent(bool isDefault = false) const;
        
        [[nodiscard]] QStringList GetExtraCorePaths() const;
        bool AddExtraCorePath(const QString &path);
    };
}
