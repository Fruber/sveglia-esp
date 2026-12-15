#include "net.h"
#include <stdio.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>
#include "esp_check.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_system.h"
#include "esp_wifi.h"
#include "network_provisioning/manager.h"
#include "network_provisioning/scheme_softap.h"
#include "nvs_flash.h"

static const char *TAG = "net";
static volatile bool s_connected;
static volatile bool s_prov_active;
static bool s_sntp_started;
static volatile bool s_synced;

static void on_time_sync(struct timeval *tv)
{
    s_synced = true;
}
static char s_service_name[16];

static void on_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == NETWORK_PROV_EVENT) {
        switch (id) {
        case NETWORK_PROV_START:
            s_prov_active = true;
            ESP_LOGI(TAG, "provisioning avviato: rete %s", s_service_name);
            break;
        case NETWORK_PROV_WIFI_CRED_RECV:
            ESP_LOGI(TAG, "credenziali ricevute");
            break;
        case NETWORK_PROV_WIFI_CRED_FAIL:
            ESP_LOGW(TAG, "connessione con le credenziali ricevute fallita: riprova dall'app");
            break;
        case NETWORK_PROV_WIFI_CRED_SUCCESS:
            ESP_LOGI(TAG, "provisioning riuscito");
            break;
        case NETWORK_PROV_END:
            network_prov_mgr_deinit();
            break;
        case NETWORK_PROV_DEINIT:
            s_prov_active = false;
            break;
        default:
            break;
        }
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        s_connected = false;
        esp_wifi_connect();
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        s_connected = true;
        if (!s_sntp_started) {
            esp_sntp_config_t cfg = ESP_NETIF_SNTP_DEFAULT_CONFIG(CONFIG_SVEGLIA_NTP_SERVER);
            cfg.sync_cb = on_time_sync;
            if (esp_netif_sntp_init(&cfg) == ESP_OK) s_sntp_started = true;
        }
        const ip_event_got_ip_t *ev = data;
        ESP_LOGI(TAG, "connesso, IP " IPSTR, IP2STR(&ev->ip_info.ip));
    }
}

esp_err_t net_init(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_RETURN_ON_ERROR(err, TAG, "nvs");

    setenv("TZ", CONFIG_SVEGLIA_TIMEZONE, 1);
    tzset();

    ESP_RETURN_ON_ERROR(esp_netif_init(), TAG, "netif");
    ESP_RETURN_ON_ERROR(esp_event_loop_create_default(), TAG, "event loop");
    esp_netif_create_default_wifi_sta();
    esp_netif_create_default_wifi_ap();

    ESP_RETURN_ON_ERROR(esp_event_handler_register(NETWORK_PROV_EVENT, ESP_EVENT_ANY_ID, on_event, NULL), TAG, "evt");
    ESP_RETURN_ON_ERROR(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_event, NULL), TAG, "evt");
    ESP_RETURN_ON_ERROR(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_event, NULL), TAG, "evt");

    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    ESP_RETURN_ON_ERROR(esp_wifi_init(&init), TAG, "wifi init");

    network_prov_mgr_config_t cfg = {
        .scheme = network_prov_scheme_softap,
        .scheme_event_handler = NETWORK_PROV_EVENT_HANDLER_NONE,
        .app_event_handler = NETWORK_PROV_EVENT_HANDLER_NONE,
    };
    ESP_RETURN_ON_ERROR(network_prov_mgr_init(cfg), TAG, "prov init");

    bool provisioned = false;
    ESP_RETURN_ON_ERROR(network_prov_mgr_is_wifi_provisioned(&provisioned), TAG, "prov check");

    if (provisioned) {
        ESP_LOGI(TAG, "WiFi gia' configurato: connessione in corso");
        network_prov_mgr_deinit();
        ESP_RETURN_ON_ERROR(esp_wifi_set_mode(WIFI_MODE_STA), TAG, "mode");
        return esp_wifi_start();
    }

    uint8_t mac[6];
    esp_wifi_get_mac(WIFI_IF_STA, mac);
    snprintf(s_service_name, sizeof(s_service_name), "SVEGLIA_%02X%02X%02X", mac[3], mac[4], mac[5]);
    s_prov_active = true;
    ESP_LOGI(TAG, "WiFi non configurato: provisioning SoftAP, rete %s, PoP %s", s_service_name, CONFIG_SVEGLIA_PROV_POP);
    /* PoP e nome servizio devono restare validi fino al deinit: sono statici/costanti */
    return network_prov_mgr_start_provisioning(NETWORK_PROV_SECURITY_1, CONFIG_SVEGLIA_PROV_POP, s_service_name, NULL);
}

void net_reset_provisioning(void)
{
    esp_wifi_restore();   /* cancella le credenziali WiFi salvate */
    esp_restart();        /* al riavvio riparte il provisioning */
}

bool net_is_connected(void) { return s_connected; }
bool net_prov_active(void) { return s_prov_active; }
const char *net_prov_service_name(void) { return s_service_name; }
const char *net_prov_pop(void) { return CONFIG_SVEGLIA_PROV_POP; }

bool net_get_link(char *ip, size_t len, int *rssi)
{
    wifi_ap_record_t ap;
    esp_netif_ip_info_t info;
    esp_netif_t *sta = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    if (!s_connected || !sta || esp_netif_get_ip_info(sta, &info) != ESP_OK || esp_wifi_sta_get_ap_info(&ap) != ESP_OK) return false;
    snprintf(ip, len, IPSTR, IP2STR(&info.ip));
    *rssi = ap.rssi;
    return true;
}

bool net_time_synced(void) { return s_synced; }

bool net_set_time(int year, int month, int day, int hour, int minute)
{
    if (year < 2024 || year > 2099 || month < 1 || month > 12 || day < 1 || day > 31 || hour < 0 || hour > 23 ||
        minute < 0 || minute > 59) {
        return false;
    }
    struct tm tm = {.tm_year = year - 1900, .tm_mon = month - 1, .tm_mday = day, .tm_hour = hour, .tm_min = minute, .tm_isdst = -1};
    time_t t = mktime(&tm);
    if (t == (time_t)-1 || tm.tm_mday != day) return false;   /* es. 31 aprile */
    struct timeval tv = {.tv_sec = t};
    if (settimeofday(&tv, NULL) != 0) return false;
    s_synced = false;
    ESP_LOGI(TAG, "ora impostata a mano: %04d-%02d-%02d %02d:%02d", year, month, day, hour, minute);
    return true;
}

bool net_time_valid(void)
{
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    return tm.tm_year >= 120; /* >= 2020 */
}
