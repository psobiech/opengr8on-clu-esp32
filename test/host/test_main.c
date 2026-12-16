// Host tests for the boot wiring (main/main.c, included: handlers are static). Every ESP-IDF and
// module call is a stub that appends to a call log, so the tests check the boot order (e.g. the
// PIN is logged before the telnet log hook exists), the configuration handed to each module, the
// WiFi event handling and the CLU feature -> module mapping.
#include <math.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static const char *cfg_bssid = "";
#define CONFIG_CLU_WIFI_SSID          "HomeNet"
#define CONFIG_CLU_WIFI_PASSWORD      "secretpw"
#define CONFIG_CLU_WIFI_BSSID         cfg_bssid
#define CONFIG_CLU_WIFI_MAX_TX_POWER  60
#define CONFIG_CLU_TELNET             1
#define CONFIG_CLU_TELNET_PORT        23
#define CONFIG_CLU_TELNET_MAX_CLIENTS 2
#define CONFIG_CLU_TELNET_HISTORY     4096
#define CONFIG_CLU_TELNET_ALLOW       "192.168.1.0/24"
#define CONFIG_CLU_OTA                1
#define CONFIG_CLU_OTA_PASSWORD       "menupass"
#define CONFIG_CLU_OTA_PORT           8080
#define CONFIG_CLU_OTA_CORS_ORIGIN    "https://example.github.io"
#define CONFIG_CLU_RS485_UART         1
#define CONFIG_CLU_RS485_TX_GPIO      17
#define CONFIG_CLU_RS485_RX_GPIO      18
#define CONFIG_CLU_RS485_DE_GPIO      8
#define CONFIG_CLU_TFBUS_BAUD         115200
#define CONFIG_CLU_MYSENSORS_BAUD     57600
#define CONFIG_CLU_HTTP_PORT          80
#define CONFIG_CLU_HTTP_MAX_BODY      16384
#define CONFIG_CLU_HTTP_LISTENER_TIMEOUT_MS 10000

// storage_mount() creates the drive directories under /fs: never on the host
static char s_mkdirs[128];
static int test_mkdir(const char *p, mode_t m)
{
    strcat(s_mkdirs, p);
    strcat(s_mkdirs, " ");
    return 0;
}
#define mkdir test_mkdir

// file_exists(): a:\CONFIG.TXT present or not (the bus scan writes it, the boot only when missing)
static bool s_config_txt_exists;
__attribute__((unused)) // main.c calls stat() only with a bus master
static int test_stat(const char *path, struct stat *status)
{
    memset(status, 0, sizeof *status);
    return s_config_txt_exists && !strcmp(path, "/fs/a/CONFIG.TXT") ? 0 : -1;
}
#define stat(path, status) test_stat(path, status)

#include "../../main/main.c"

static int failures;

static void check(const char *name, int cond)
{
    printf("%s %s\n", cond ? "ok  " : "FAIL", name);
    failures += !cond;
}

static char s_log[4096];
static void L(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    size_t n = strlen(s_log);
    vsnprintf(s_log + n, sizeof s_log - n, fmt, ap);
    va_end(ap);
    strncat(s_log, " ", sizeof s_log - strlen(s_log) - 1);
}

static void check_log(const char *name, const char *want)
{
    int ok = strcmp(s_log, want) == 0;
    check(name, ok);
    if (!ok) {
        printf("  got  %s\n  want %s\n", s_log, want);
    }
    s_log[0] = 0;
}

// ---------------------------------------------------------------- stubs
clu_state_t g_clu = {.sn = 330017203};
esp_event_base_t const WIFI_EVENT = "WIFI_EVENT", IP_EVENT = "IP_EVENT";

static esp_err_t s_nvs_init[2] = {ESP_OK, ESP_OK};
static int s_nvs_inits;
esp_err_t nvs_flash_init(void) { L("nvs_init"); return s_nvs_init[s_nvs_inits++ % 2]; }
esp_err_t nvs_flash_erase(void) { L("nvs_erase"); return ESP_OK; }
esp_err_t clu_crypto_init(void) { L("crypto"); return ESP_OK; }
const esp_app_desc_t *esp_app_get_description(void)
{
    static const esp_app_desc_t app_description = {.version = "test", .project_name = "opengr8on-clu"};
    return &app_description;
}
void esp_chip_info(esp_chip_info_t *out_info) { out_info->revision = 2; }
void clu_state_load(void) { L("state_load"); }
// NVS cfg/* settings: key -> value (NULL = not provisioned)
static const char *s_set_wifi_ssid, *s_set_wifi_pass, *s_set_mqtt_uri = "mqtt://10.0.0.5", *s_set_mqtt_user,
                  *s_set_ota_pass = "cfgpass1";
const char *clu_state_setting(const char *key, const char *fallback)
{
    const char *v = !strcmp(key, "wifi_ssid") ? s_set_wifi_ssid
                  : !strcmp(key, "wifi_pass") ? s_set_wifi_pass
                  : !strcmp(key, "mqtt_uri")  ? s_set_mqtt_uri
                  : !strcmp(key, "mqtt_user") ? s_set_mqtt_user
                  : !strcmp(key, "ota_pass")  ? s_set_ota_pass : NULL;
    return v ? v : fallback;
}
static clu_telnet_cfg_t s_tc;
void clu_telnet_init(const clu_telnet_cfg_t *c) { s_tc = *c; L("telnet_init"); }
void clu_telnet_start(void) { L("telnet_start"); }
void clu_time_init(void) { L("time_init"); }
void clu_time_store(void) {}
void clu_time_start_sntp(void) { L("sntp"); }
void clu_time_set_ntp_server(const char *s) { L("ntp(%s)", s); }
void clu_time_set_zone(int z) { L("zone(%d)", z); }
void clu_time_set_ntp_enabled(bool on) { L("ntp_on(%d)", on); }
static esp_reset_reason_t s_reset_reason = ESP_RST_POWERON;
esp_reset_reason_t esp_reset_reason(void) { return s_reset_reason; }
#if CONFIG_CLU_SATEL
void clu_satel_init(void) { L("satel_init"); }
void clu_satel_start(void) { L("satel_start"); }
#endif
#if CONFIG_CLU_HTTP
static clu_http_cfg_t s_hc;
void clu_http_init(const clu_http_cfg_t *c) { s_hc = *c; L("http_init"); }
void clu_http_start(void) { L("http_start"); }
#endif
static esp_err_t s_mount = ESP_OK;
esp_err_t esp_vfs_fat_spiflash_mount_rw_wl(const char *base, const char *label, const esp_vfs_fat_mount_config_t *c,
                                           wl_handle_t *wl)
{
    L("mount(%s,%s,%d)", base, label, c->format_if_mount_failed);
    return s_mount;
}
void clu_state_write_config_files(void) { L("config_files"); }
static tfbus_uart_cfg_t s_uc;
esp_err_t tfbus_uart_init(const tfbus_uart_cfg_t *c) { s_uc = *c; L("uart"); return ESP_OK; }
void tfbus_drivers_register_all(void) { L("drivers"); }
void tfbus_master_init(void) { L("master_init"); }
static const char *s_master_tag = "tfbus";
void tfbus_master_set_log_tag(const char *t) { s_master_tag = t; }
static void (*s_scan_cb)(void);
void tfbus_master_on_scan(void (*cb)(void)) { s_scan_cb = cb; L("on_scan"); }
static void (*s_refresh_cb)(void);
void tfbus_master_on_refresh(void (*cb)(void)) { s_refresh_cb = cb; }
void tfbus_master_start(void) { L("master_start"); }
static bool s_reset_ok = true;
bool tfbus_master_reset(uint32_t ms) { L("master_reset(%u)", (unsigned)ms); return s_reset_ok; }
#if CONFIG_CLU_MYSENSORS
static clu_mysensors_cfg_t s_msc;
esp_err_t clu_mysensors_init(const clu_mysensors_cfg_t *c) { s_msc = *c; L("mysensors"); return ESP_OK; }
void clu_mysensors_refresh(void) {}
#endif

bool sntp_restart(void) { L("sntp_restart"); return true; }

static esp_netif_t *const STA = (esp_netif_t *)0x5a;
esp_err_t esp_netif_init(void) { L("netif"); return ESP_OK; }
esp_netif_t *esp_netif_create_default_wifi_sta(void) { return STA; }
void clu_net_init(clu_net_if_t i, esp_netif_t *n)
{
    L("net_init(%s,%s)", i == CLU_NET_WIFI ? "wifi" : "eth", n == STA ? "sta" : "?");
}
void clu_net_set_dns(int i, const char *a) { L("dns%d(%s)", i, a); }
esp_err_t esp_event_loop_create_default(void) { return ESP_OK; }
static esp_event_handler_t s_wifi_handler, s_ip_handler;
esp_err_t esp_event_handler_register(esp_event_base_t base, int32_t id, esp_event_handler_t fn, void *arg)
{
    *(base == IP_EVENT ? &s_ip_handler : &s_wifi_handler) = fn;
    L("handler(%s,%d)", base, (int)id);
    return ESP_OK;
}

static wifi_config_t s_wc;
esp_err_t esp_wifi_init(const wifi_init_config_t *c) { L("wifi_init"); return ESP_OK; }
esp_err_t esp_wifi_set_mode(wifi_mode_t m) { return ESP_OK; }
esp_err_t esp_wifi_set_config(wifi_interface_t i, wifi_config_t *c) { s_wc = *c; L("wifi_config"); return ESP_OK; }
esp_err_t esp_wifi_set_ps(wifi_ps_type_t t) { L("ps(%d)", t); return ESP_OK; }
esp_err_t esp_wifi_start(void) { L("wifi_start"); return ESP_OK; }
esp_err_t esp_wifi_set_max_tx_power(int8_t p) { L("txpower(%d)", p); return ESP_OK; }
esp_err_t esp_wifi_get_max_tx_power(int8_t *p) { *p = 60; return ESP_OK; }
esp_err_t esp_wifi_connect(void) { L("connect"); return ESP_OK; }
esp_err_t esp_wifi_sta_get_rssi(int *r) { return ESP_FAIL; }

static clu_mqtt_cfg_t s_mc;
void clu_mqtt_init(const clu_mqtt_cfg_t *c) { s_mc = *c; L("mqtt_init"); }
void clu_mqtt_start(void) { L("mqtt_start"); }
void clu_mqtt_set_enabled(bool on) { L("mqtt(%d)", on); }
void clu_mqtt_set_online(bool on) { L("online(%d)", on); }
bool clu_mqtt_connected(void) { return false; }
void clu_sysinfo_init(void) { L("sysinfo"); }
void clu_crash_init(void) { L("crash_init"); }
bool clu_crash_lua_boot_loop(void) { return true; } // MAIN.LUA crashed the previous boots
static clu_ota_cfg_t s_oc;
bool clu_ota_start(const clu_ota_cfg_t *c) { s_oc = *c; L("ota_start"); return true; }
void clu_ota_confirm(void) { L("ota_confirm"); }
static clu_lua_cfg_t s_lc;
void clu_lua_start(const clu_lua_cfg_t *c) { s_lc = *c; L("lua_start"); }
void clu_tftp_init(const char *root) { L("tftp(%s)", root); }
void udp_server_start(void) { L("udp_start"); }
void udp_server_net_up(void) { L("net_up"); }
void udp_server_send_report(const char *a, int p, const char *b) {}
uint32_t udp_server_remote_exec(uint32_t ip, const char *s) { return 0; }

// ---------------------------------------------------------------- tests
#if CONFIG_CLU_TFBUS
#define BUS_BOOT "uart drivers on_scan master_init "
#elif CONFIG_CLU_MYSENSORS
#define BUS_BOOT "uart mysensors drivers on_scan master_init "
#else
#define BUS_BOOT ""
#endif

#define NET_BOOT                                                                                                 \
    "netif handler(IP_EVENT,0) handler(IP_EVENT,4) handler(IP_EVENT,1) handler(IP_EVENT,5) net_init(wifi,sta) " \
    "wifi_init handler(WIFI_EVENT,-1) wifi_config ps(0) wifi_start txpower(60) "

#if CONFIG_CLU_HTTP
#define HTTP_BOOT "http_init http_start " // before Lua: http.lua registers as an extension
#else
#define HTTP_BOOT ""
#endif
#if CONFIG_CLU_SATEL
#define SATEL_BOOT "satel_init satel_start " // before Lua: satel.lua registers as an extension
#else
#define SATEL_BOOT ""
#endif

int main(void)
{
    app_main();
    check_log("boot order: NVS, crypto, identity (PIN logged) before the telnet hook, then WiFi first (no wait "
              "for an IP), storage, config files (missing), bus, services, TFTP, UDP before Lua",
              "nvs_init crypto state_load telnet_init crash_init time_init " NET_BOOT "mount(/fs,storage,1) config_files " BUS_BOOT
              "sntp telnet_start ota_start mqtt_init " HTTP_BOOT SATEL_BOOT "sysinfo tftp(/fs) udp_start "
              "lua_start ");
    s_log[0] = 0;
    s_mkdirs[0] = 0;
    s_config_txt_exists = true;
    app_main();
#if CONFIG_CLU_TFBUS_MASTER
    check("CONFIG.TXT present: no boot write (the bus scan writes the files)", !strstr(s_log, "config_files"));
#else
    check("no bus: config files written at boot (only if changed)", strstr(s_log, "config_files") != NULL);
#endif
    s_config_txt_exists = false;
    s_log[0] = 0;
    check("storage: a:\\ and p:\\ created", !strcmp(s_mkdirs, "/fs/a /fs/p "));
    check("telnet config from Kconfig", s_tc.port == 23 && s_tc.max_clients == 2 && s_tc.history == 4096 &&
                                            !strcmp(s_tc.allow, "192.168.1.0/24"));
#if CONFIG_CLU_TFBUS
    check("RS485 config from Kconfig", s_uc.uart_num == 1 && s_uc.tx_pin == 17 && s_uc.rx_pin == 18 &&
                                           s_uc.de_pin == 8 && s_uc.baud == 115200);
    check("bus scans rewrite CONFIG.JSON / config.txt", s_scan_cb == clu_state_write_config_files);
#else
#if !CONFIG_CLU_MYSENSORS
    check("CLU_TFBUS off: no UART, drivers or bus master", !s_scan_cb && !strstr(s_log, "uart"));
#endif
#endif
#if CONFIG_CLU_MYSENSORS
    check("MySensors gateway: RS485 pins / baud from Kconfig, imperial, emulated modules",
          s_msc.uart_num == 1 && s_msc.tx_pin == 17 && s_msc.rx_pin == 18 && s_msc.de_pin == 8 &&
              s_msc.baud == 57600 && !s_msc.metric && s_msc.max_modules == 2);
    check("MySensors: TF-Bus master without a wire (emulated modules only), logging as mysensors",
          s_uc.uart_num == -1 && s_scan_cb == clu_state_write_config_files && !strcmp(s_master_tag, "mysensors") &&
              s_refresh_cb == clu_mysensors_refresh);
#endif
    check("WiFi: SSID / password, WPA2-PSK minimum, SAE both, PMF capable, no BSSID lock",
          !strcmp((char *)s_wc.sta.ssid, "HomeNet") && !strcmp((char *)s_wc.sta.password, "secretpw") &&
              s_wc.sta.threshold.authmode == WIFI_AUTH_WPA2_PSK && s_wc.sta.sae_pwe_h2e == WPA3_SAE_PWE_BOTH &&
              s_wc.sta.pmf_cfg.capable && !s_wc.sta.bssid_set);
    check("OTA: port / CORS origin from Kconfig, password from the cfg partition", s_oc.port == 8080 && !strcmp(s_oc.password, "cfgpass1") &&
              !strcmp(s_oc.cors_origin, "https://example.github.io"));
    check("MQTT: serial, build version (not the Grenton one), board, chip, CA path on a:\\",
          s_mc.sn == 330017203 && !strcmp(s_mc.fw_version, "test") && !strcmp(s_mc.model, "Custom esp32s3 board") &&
              !strcmp(s_mc.hw_version, "esp32s3 v0.2") && !strcmp(s_mc.ca_path, "/fs/a/MQTT_CA.PEM"));
    check("MQTT: broker URI from NVS, unset user / password left to menuconfig (NULL)",
          s_mc.broker_uri && !strcmp(s_mc.broker_uri, "mqtt://10.0.0.5") && !s_mc.username && !s_mc.password);
    check("Lua: root a:\\, serial, transport / feature / reload hooks wired",
          !strcmp(s_lc.root, "/fs/a") && s_lc.sn == 330017203 && s_lc.report == udp_server_send_report &&
              s_lc.remote == udp_server_remote_exec && s_lc.cloud_connected == clu_mqtt_connected &&
              s_lc.on_init == on_lua_init && s_lc.on_reload == on_lua_reload && s_lc.clu_feature == on_clu_feature &&
              s_lc.on_time_set == clu_time_store);
    check("Lua: device type, power-on reset reason", s_lc.gate == CLU_IS_GATE && s_lc.reset_reason == 0);
#if CONFIG_CLU_DEVICE_GATE_ALARM
    // fwApiVer / fwVer: predefined by stubs/sdkconfig.h on the host
    check("GATE ALARM identity: hwType 0x12, hwVer 2, fwType 2",
          CLU_IS_GATE && CLU_HW_TYPE == 0x12 && CLU_HW_VERSION == 2 && CLU_FW_TYPE == 2);
#endif
    check("Lua: a boot loop of MAIN.LUA crashes skips it", s_lc.skip_main_script);
#if CONFIG_CLU_HTTP
    check("GATE HTTP objects: port / body limit / listener timeout from Kconfig",
          s_hc.port == 80 && s_hc.max_body == 16384 && s_hc.listener_timeout_ms == 10000);
#endif
    static const struct { esp_reset_reason_t r; int want; } RR[] = {
        {ESP_RST_POWERON, 0}, {ESP_RST_EXT, 1}, {ESP_RST_SW, 2}, {ESP_RST_PANIC, 3}, {ESP_RST_TASK_WDT, 3},
        {ESP_RST_BROWNOUT, 3}, {ESP_RST_DEEPSLEEP, 0},
    };
    bool rr_ok = true;
    for (size_t i = 0; i < sizeof RR / sizeof RR[0]; i++) {
        s_reset_reason = RR[i].r;
        rr_ok &= boot_reset_reason() == RR[i].want;
    }
    s_reset_reason = ESP_RST_POWERON;
    check("GATE ResetReason: power-on 0, external 1, software 2, exception / watchdog / brownout 3", rr_ok);

    // NVS partition full / from a newer IDF: erased and initialised again; mount failure tolerated
    s_nvs_init[0] = ESP_ERR_NVS_NO_FREE_PAGES;
    s_nvs_inits = 0;
    s_mount = ESP_FAIL;
    s_mkdirs[0] = 0;
    app_main();
    check("NVS without free pages: erased, initialised again", !strncmp(s_log, "nvs_init nvs_erase nvs_init crypto", 34));
    check("storage mount failure: no drive directories, boot continues", !s_mkdirs[0] && strstr(s_log, "lua_start"));
    s_log[0] = 0;
    s_mount = ESP_OK;

    // WiFi events
    s_wifi_handler(NULL, WIFI_EVENT, WIFI_EVENT_STA_START, NULL);
    check_log("STA start: connect at once, no separate scan", "connect ");
    wifi_event_sta_connected_t con = {.ssid = "HomeNet", .ssid_len = 7, .channel = 6, .authmode = 3};
    s_wifi_handler(NULL, WIFI_EVENT, WIFI_EVENT_STA_CONNECTED, &con);
    ip_event_got_ip_t ip = {.ip_info.ip.addr = 0x1401a8c0};
    s_log[0] = 0;
    s_ip_handler(NULL, IP_EVENT, IP_EVENT_STA_GOT_IP, &ip);
    check_log("WiFi got IP: setup window armed, SNTP polls now, MQTT online, OTA image confirmed",
              "net_up sntp_restart online(1) ota_confirm ");
    s_ip_handler(NULL, IP_EVENT, IP_EVENT_STA_GOT_IP, &ip);
    check_log("WiFi got IP again (DHCP renew): MQTT state unchanged", "net_up sntp_restart ota_confirm ");
    s_ip_handler(NULL, IP_EVENT, IP_EVENT_ETH_GOT_IP, &ip);
    check_log("Ethernet got IP too: MQTT stays online", "net_up sntp_restart online(1) ota_confirm ");
    s_ip_handler(NULL, IP_EVENT, IP_EVENT_ETH_LOST_IP, NULL);
    check_log("Ethernet lost IP, WiFi still up: MQTT stays online", "online(1) ");
    s_ip_handler(NULL, IP_EVENT, IP_EVENT_STA_LOST_IP, NULL);
    check_log("WiFi lost IP too: MQTT offline", "online(0) ");
    s_ip_handler(NULL, IP_EVENT, IP_EVENT_STA_LOST_IP, NULL);
    check_log("lost IP again: nothing", "");
    s_ip_handler(NULL, IP_EVENT, IP_EVENT_ETH_GOT_IP, &ip);
    check_log("Ethernet alone: MQTT online", "net_up sntp_restart online(1) ota_confirm ");
    s_ip_handler(NULL, IP_EVENT, IP_EVENT_ETH_LOST_IP, NULL);
    s_ip_handler(NULL, IP_EVENT, IP_EVENT_STA_GOT_IP, &ip);
    s_log[0] = 0;

#if CONFIG_CLU_WIFI
    // ---- prebuilt firmware: WiFi credentials from NVS win over menuconfig; no SSID -> WiFi off
    s_set_wifi_ssid = "NvsNet";
    s_set_wifi_pass = "nvspass1";
    memset(&s_wc, 0, sizeof s_wc);
    wifi_start();
    check("WiFi: SSID / password from NVS",
          !strcmp((char *)s_wc.sta.ssid, "NvsNet") && !strcmp((char *)s_wc.sta.password, "nvspass1"));
    s_set_wifi_ssid = "";
    s_log[0] = 0;
    wifi_start();
    check_log("WiFi: no SSID anywhere -> WiFi stays off", "");
    s_set_wifi_ssid = s_set_wifi_pass = NULL;
#endif
    wifi_event_sta_disconnected_t dis = {.reason = 201, .rssi = -80};
    s_log[0] = 0;
    s_wifi_handler(NULL, WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, &dis);
    check_log("disconnected: MQTT offline at once (no waiting for the lost-IP timer), reconnect", "online(0) connect ");
    s_wifi_handler(NULL, WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, &dis);
    check_log("disconnected again (auth retries): reconnect only", "connect ");
    s_log[0] = 0;
    s_wifi_handler(NULL, WIFI_EVENT, 99, NULL);
    check_log("other events ignored", "");

    // BSSID lock
    cfg_bssid = "AA:bb:0c:1d:2e:3f";
    wifi_start();
    check("BSSID configured: AP locked", s_wc.sta.bssid_set && s_wc.sta.bssid[0] == 0xaa && s_wc.sta.bssid[5] == 0x3f);
    cfg_bssid = "aa:bb:cc";
    wifi_start();
    check("malformed BSSID: ignored", !s_wc.sta.bssid_set);
    s_log[0] = 0;

    // CLU features -> modules
#if CLU_IS_GATE
    on_clu_feature(14, NULL, 5);
    on_clu_feature(14, NULL, INT32_MIN); // NaN
    on_clu_feature(2, "8.8.8.8", 0);
    on_clu_feature(3, "1.1.1.1", 0);
    on_clu_feature(18, NULL, 0);
    on_clu_feature(21, NULL, 0);
    on_clu_feature(21, NULL, 1);
    on_clu_feature(22, "ntp.example", 0); // NTPServer of a CLU: no such GATE feature
    on_clu_feature(23, NULL, 4);          // TelnetLogLevel on a GATE
    check_log("GATE features: TimeZone 14, DNS 2/3, UseCloud 18, UseNTP 21; CLU indices ignored",
              "zone(5) zone(-1) dns0(8.8.8.8) dns1(1.1.1.1) mqtt(0) ntp_on(0) ntp_on(1) ");
#else
    on_clu_feature(22, "ntp.example", 0);
    on_clu_feature(23, NULL, 5);
    on_clu_feature(23, NULL, INT32_MIN); // NaN
    on_clu_feature(23, NULL, 1000000000);
    on_clu_feature(23, NULL, -3);
    on_clu_feature(25, "8.8.8.8", 0);
    on_clu_feature(26, "1.1.1.1", 0);
    on_clu_feature(18, NULL, 0);
    on_clu_feature(18, NULL, 1);
    on_clu_feature(99, "x", 1);
    check_log("features: NTPServer, TimeZone (NaN / out of range -> -1), DNS 1/2, UseCloud; others ignored",
              "ntp(ntp.example) zone(5) zone(-1) zone(-1) zone(-1) dns0(8.8.8.8) dns1(1.1.1.1) mqtt(0) mqtt(1) ");

#endif

    // Lua lifecycle hooks
    on_lua_init();
#if CONFIG_CLU_TFBUS_MASTER
    check("SYSTEM.Init: bus polling and MQTT start", !strcmp(s_log, "master_start mqtt_start ") && (s_log[0] = 0, 1));
    check("reload: bus registry reset (8 s)", on_lua_reload() && !strcmp(s_log, "master_reset(8000) "));
    s_reset_ok = false;
    check("reload: bus reset failure reported", !on_lua_reload());
#else
    check("CLU_TFBUS off: SYSTEM.Init starts only MQTT", !strcmp(s_log, "mqtt_start ") && (s_log[0] = 0, 1));
    s_reset_ok = false;
    check("CLU_TFBUS off: reload succeeds, bus untouched", on_lua_reload() && !s_log[0]);
#endif

    printf("\n%s (%d failures)\n", failures ? "FAILED" : "PASSED", failures);
    return failures ? EXIT_FAILURE : EXIT_SUCCESS;
}
