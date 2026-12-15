#include "panels.h"
#include <string.h>
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lwip/sockets.h"
#include "nvs.h"

static const char *TAG = "panels";

#define PORT        47814
#define MAGIC       0x31485453u   /* "STH1" */
#define SEND_MS     1000
#define STALE_MS    15000         /* oltre, la richiesta di un pannello non conta piu' */

/* stato attivo/disattivo di un pannello: vince la versione piu' alta (a parita', disattivato) */
typedef struct __attribute__((packed)) {
    uint32_t version;
    uint8_t disabled;
} shared_t;

typedef struct __attribute__((packed)) {
    uint32_t magic;
    uint32_t nonce;               /* casuale a ogni avvio: serve a riconoscere i propri pacchetti */
    uint8_t id;
    uint8_t demand;
    shared_t sh[PANELS_MAX];
} packet_t;

typedef struct {
    uint32_t ip;                  /* 0 = posto libero */
    uint8_t id;
    bool demand;
    int64_t seen_ms;
} peer_t;

static SemaphoreHandle_t s_lock;
static shared_t s_sh[PANELS_MAX];
static peer_t s_peer[PANELS_MAX];
static int s_id = 1;
static bool s_demand, s_dirty, s_send_now;
static uint32_t s_nonce;
static int64_t s_conflict_ms;

static int64_t now_ms(void) { return esp_timer_get_time() / 1000; }

static bool fresh(const peer_t *p, int64_t now) { return p->ip && now - p->seen_ms < STALE_MS; }

static void load(void)
{
    nvs_handle_t h;
    if (nvs_open("panels", NVS_READONLY, &h) != ESP_OK) return;
    uint8_t id = 1;
    if (nvs_get_u8(h, "id", &id) == ESP_OK && id >= 1 && id <= PANELS_MAX) s_id = id;
    shared_t sh[PANELS_MAX];
    size_t sz = sizeof(sh);
    if (nvs_get_blob(h, "sh", sh, &sz) == ESP_OK && sz == sizeof(sh)) memcpy(s_sh, sh, sizeof(sh));
    nvs_close(h);
}

static void save(uint8_t id, const shared_t *sh)
{
    nvs_handle_t h;
    if (nvs_open("panels", NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_u8(h, "id", id);
    nvs_set_blob(h, "sh", sh, sizeof(s_sh));
    nvs_commit(h);
    nvs_close(h);
}

static void handle(const packet_t *p, uint32_t ip)
{
    if (p->magic != MAGIC || p->nonce == s_nonce || p->id < 1 || p->id > PANELS_MAX) return;
    int64_t now = now_ms();
    xSemaphoreTake(s_lock, portMAX_DELAY);
    peer_t *slot = NULL;
    for (int i = 0; i < PANELS_MAX && !slot; i++) {
        if (s_peer[i].ip == ip) slot = &s_peer[i];
    }
    for (int i = 0; i < PANELS_MAX && !slot; i++) {
        if (!fresh(&s_peer[i], now)) slot = &s_peer[i];
    }
    if (slot) {
        *slot = (peer_t){.ip = ip, .id = p->id, .demand = p->demand != 0, .seen_ms = now};
    }
    if (p->id == s_id) s_conflict_ms = now;
    for (int i = 0; i < PANELS_MAX; i++) {
        uint32_t v = p->sh[i].version;
        bool dis = p->sh[i].disabled != 0;
        if (v > s_sh[i].version || (v == s_sh[i].version && dis && !s_sh[i].disabled)) {
            s_sh[i] = p->sh[i];
            s_dirty = true;
        }
    }
    xSemaphoreGive(s_lock);
}

static void send_state(int sock)
{
    packet_t p = {.magic = MAGIC, .nonce = s_nonce};
    uint32_t ips[PANELS_MAX] = {0};
    int64_t now = now_ms();
    xSemaphoreTake(s_lock, portMAX_DELAY);
    p.id = (uint8_t)s_id;
    p.demand = s_demand;
    memcpy(p.sh, s_sh, sizeof(p.sh));
    for (int i = 0; i < PANELS_MAX; i++) {
        if (fresh(&s_peer[i], now)) ips[i] = s_peer[i].ip;
    }
    s_send_now = false;
    xSemaphoreGive(s_lock);

    struct sockaddr_in to = {.sin_family = AF_INET, .sin_port = htons(PORT)};
    to.sin_addr.s_addr = htonl(INADDR_BROADCAST);   /* per farsi trovare */
    sendto(sock, &p, sizeof(p), 0, (struct sockaddr *)&to, sizeof(to));
    for (int i = 0; i < PANELS_MAX; i++) {          /* ai pannelli noti anche diretto: il WiFi ritrasmette */
        if (!ips[i]) continue;
        to.sin_addr.s_addr = ips[i];
        sendto(sock, &p, sizeof(p), 0, (struct sockaddr *)&to, sizeof(to));
    }
}

static void panels_task(void *arg)
{
    int sock = -1;
    int64_t last_send = 0;
    for (;;) {
        if (sock < 0) {
            sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
            if (sock >= 0) {
                int one = 1;
                setsockopt(sock, SOL_SOCKET, SO_BROADCAST, &one, sizeof(one));
                struct timeval tv = {.tv_usec = 200000};
                setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
                struct sockaddr_in me = {.sin_family = AF_INET, .sin_port = htons(PORT), .sin_addr.s_addr = htonl(INADDR_ANY)};
                if (bind(sock, (struct sockaddr *)&me, sizeof(me)) != 0) {
                    ESP_LOGW(TAG, "bind fallito");
                    close(sock);
                    sock = -1;
                }
            }
            if (sock < 0) {
                vTaskDelay(pdMS_TO_TICKS(2000));
                continue;
            }
        }

        packet_t p;
        struct sockaddr_in from;
        socklen_t len = sizeof(from);
        if (recvfrom(sock, &p, sizeof(p), 0, (struct sockaddr *)&from, &len) == sizeof(p)) handle(&p, from.sin_addr.s_addr);

        xSemaphoreTake(s_lock, portMAX_DELAY);
        bool urgent = s_send_now, dirty = s_dirty;
        shared_t sh[PANELS_MAX];
        memcpy(sh, s_sh, sizeof(sh));
        uint8_t id = (uint8_t)s_id;
        s_dirty = false;
        xSemaphoreGive(s_lock);
        if (dirty) save(id, sh);

        if (urgent || now_ms() - last_send >= SEND_MS) {
            send_state(sock);
            last_send = now_ms();
        }
    }
}

esp_err_t panels_init(void)
{
    s_lock = xSemaphoreCreateMutex();
    if (!s_lock) return ESP_ERR_NO_MEM;
    load();
    s_nonce = esp_random();
    /* stack in RAM interna: scrive su NVS */
    return xTaskCreate(panels_task, "panels", 4096, NULL, 2, NULL) == pdPASS ? ESP_OK : ESP_ERR_NO_MEM;
}

int panels_id(void) { return s_id; }

bool panels_set_id(int id)
{
    if (id < 1 || id > PANELS_MAX) return false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_id = id;
    s_dirty = s_send_now = true;
    s_conflict_ms = 0;
    xSemaphoreGive(s_lock);
    return true;
}

void panels_set_demand(bool demand)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (demand != s_demand) {
        s_demand = demand;
        s_send_now = true;
    }
    xSemaphoreGive(s_lock);
}

void panels_set_enabled(int id, bool enabled)
{
    if (id < 1 || id > PANELS_MAX) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_sh[id - 1].version++;
    s_sh[id - 1].disabled = !enabled;
    s_dirty = s_send_now = true;
    xSemaphoreGive(s_lock);
}

static void info_locked(int id, panel_info_t *o)
{
    int64_t now = now_ms();
    o->enabled = !s_sh[id - 1].disabled;
    o->online = id == s_id;
    o->demand = id == s_id && s_demand;
    for (int i = 0; i < PANELS_MAX; i++) {
        if (s_peer[i].id == id && fresh(&s_peer[i], now)) {
            o->online = true;
            o->demand |= s_peer[i].demand;
        }
    }
}

void panels_get(int id, panel_info_t *out)
{
    memset(out, 0, sizeof(*out));
    if (id < 1 || id > PANELS_MAX) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    info_locked(id, out);
    xSemaphoreGive(s_lock);
}

bool panels_any_demand(void)
{
    bool any = false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int id = 1; id <= PANELS_MAX; id++) {
        panel_info_t i;
        info_locked(id, &i);
        any |= i.enabled && i.demand;
    }
    xSemaphoreGive(s_lock);
    return any;
}

bool panels_id_conflict(void)
{
    return s_conflict_ms && now_ms() - s_conflict_ms < STALE_MS;
}
