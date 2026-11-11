#include "alarms.h"
#include <string.h>
#include <time.h>
#include "audio.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "media.h"
#include "net.h"
#include "nvs.h"

static const char *TAG = "alarms";

static alarm_t s_list[ALARMS_MAX];
static SemaphoreHandle_t s_lock;
static alarm_state_t s_state = ALARM_IDLE;
static int s_ring_idx = -1;
static time_t s_ring_start, s_snooze_until, s_last_retry;
static int s_last_key = -1;   /* minuto dell'ultimo scatto: evita di rifarla scattare nello stesso minuto */

/* ---------- persistenza ---------- */

static void save_locked(void)
{
    nvs_handle_t h;
    if (nvs_open("alarms", NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_blob(h, "list", s_list, sizeof(s_list));
    nvs_commit(h);
    nvs_close(h);
}

static void load_defaults(void)
{
    memset(s_list, 0, sizeof(s_list));
    for (int i = 0; i < ALARMS_MAX; i++) {
        s_list[i].hour = 7;
        s_list[i].minute = 0;
        s_list[i].days = 0x1F;   /* lun-ven */
        s_list[i].volume = 60;
    }
}

/* ---------- riproduzione ---------- */

static void play_alarm(const alarm_t *a)
{
    audio_set_volume(a->volume);
    if (a->source == ALARM_SRC_RADIO) {
        audio_play_url(a->target);
    } else {
        char path[MEDIA_NAME_MAX + sizeof(MEDIA_DIR) + 2];
        media_path(a->target, path, sizeof(path));
        audio_play_file(path);
    }
}

static void start_ring_locked(int idx, time_t now)
{
    s_ring_idx = idx;
    s_state = ALARM_RINGING;
    s_ring_start = now;
    s_last_retry = now;
    ESP_LOGI(TAG, "sveglia %d: %s", idx + 1, s_list[idx].name);
    play_alarm(&s_list[idx]);
}

/* ---------- task ---------- */

static void alarm_task(void *arg)
{
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(500));
        if (!net_time_valid()) continue;

        time_t now = time(NULL);
        struct tm tm;
        localtime_r(&now, &tm);
        int key = (tm.tm_year * 366 + tm.tm_yday) * 1440 + tm.tm_hour * 60 + tm.tm_min;
        int day_bit = 1 << ((tm.tm_wday + 6) % 7);   /* tm_wday: 0 = domenica -> bit6 */

        xSemaphoreTake(s_lock, portMAX_DELAY);
        switch (s_state) {
        case ALARM_IDLE:
            for (int i = 0; i < ALARMS_MAX; i++) {
                alarm_t *a = &s_list[i];
                if (!a->enabled || a->hour != tm.tm_hour || a->minute != tm.tm_min || key == s_last_key) continue;
                if (a->days != 0 && !(a->days & day_bit)) continue;
                s_last_key = key;
                start_ring_locked(i, now);
                if (a->days == 0) {   /* una volta sola: si disattiva dopo lo scatto */
                    a->enabled = false;
                    save_locked();
                }
                break;
            }
            break;

        case ALARM_RINGING:
            if (now - s_ring_start >= ALARM_MAX_RING_MIN * 60) {
                ESP_LOGI(TAG, "sveglia terminata dopo %d minuti", ALARM_MAX_RING_MIN);
                audio_stop();
                s_state = ALARM_IDLE;
                s_ring_idx = -1;
            } else if (audio_get_state() == AUDIO_ERROR && now - s_last_retry >= 10) {
                ESP_LOGW(TAG, "audio in errore: nuovo tentativo");
                s_last_retry = now;
                play_alarm(&s_list[s_ring_idx]);
            }
            break;

        case ALARM_SNOOZED:
            if (now >= s_snooze_until) {
                s_state = ALARM_RINGING;
                s_ring_start = now;
                s_last_retry = now;
                play_alarm(&s_list[s_ring_idx]);
            }
            break;
        }
        xSemaphoreGive(s_lock);
    }
}

/* ---------- API ---------- */

esp_err_t alarms_init(void)
{
    s_lock = xSemaphoreCreateMutex();
    if (!s_lock) return ESP_ERR_NO_MEM;

    load_defaults();
    nvs_handle_t h;
    if (nvs_open("alarms", NVS_READONLY, &h) == ESP_OK) {
        alarm_t tmp[ALARMS_MAX];
        size_t sz = sizeof(tmp);
        if (nvs_get_blob(h, "list", tmp, &sz) == ESP_OK && sz == sizeof(tmp)) {
            memcpy(s_list, tmp, sizeof(s_list));
        }
        nvs_close(h);
    }
    xTaskCreate(alarm_task, "alarms", 4096, NULL, 4, NULL);
    return ESP_OK;
}

bool alarms_get(int index, alarm_t *out)
{
    if (index < 0 || index >= ALARMS_MAX) return false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    *out = s_list[index];
    xSemaphoreGive(s_lock);
    return true;
}

esp_err_t alarms_set(int index, const alarm_t *a)
{
    if (index < 0 || index >= ALARMS_MAX || a->hour > 23 || a->minute > 59 || (a->days & 0x80) ||
        a->volume > 100 || a->source > ALARM_SRC_FILE) {
        return ESP_ERR_INVALID_ARG;
    }
    alarm_t c = *a;
    c.name[ALARM_NAME_MAX - 1] = 0;
    c.target[ALARM_TARGET_MAX - 1] = 0;

    if (c.target[0]) {
        bool ok = c.source == ALARM_SRC_FILE
                      ? media_name_valid(c.target)
                      : (strncmp(c.target, "http://", 7) == 0 || strncmp(c.target, "https://", 8) == 0);
        if (!ok) return ESP_ERR_INVALID_ARG;
    }
    if (c.enabled && !c.target[0]) return ESP_ERR_INVALID_STATE;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_list[index] = c;
    save_locked();
    xSemaphoreGive(s_lock);
    return ESP_OK;
}

bool alarms_next(time_t *when, int *index)
{
    time_t now = time(NULL);
    struct tm base;
    localtime_r(&now, &base);
    time_t best = 0;
    int best_i = -1;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int i = 0; i < ALARMS_MAX; i++) {
        const alarm_t *a = &s_list[i];
        if (!a->enabled || !a->target[0]) continue;
        for (int d = 0; d <= 7; d++) {
            struct tm t = base;
            t.tm_mday += d;
            t.tm_hour = a->hour;
            t.tm_min = a->minute;
            t.tm_sec = 0;
            t.tm_isdst = -1;
            time_t ts = mktime(&t);
            if (ts <= now) continue;
            struct tm c;
            localtime_r(&ts, &c);
            if (a->days != 0 && !(a->days & (1 << ((c.tm_wday + 6) % 7)))) continue;
            if (best == 0 || ts < best) { best = ts; best_i = i; }
            break;
        }
    }
    xSemaphoreGive(s_lock);

    if (best_i < 0) return false;
    *when = best;
    *index = best_i;
    return true;
}

alarm_state_t alarms_state(void)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    alarm_state_t st = s_state;
    xSemaphoreGive(s_lock);
    return st;
}

int alarms_ringing_index(void)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    int i = s_state == ALARM_IDLE ? -1 : s_ring_idx;
    xSemaphoreGive(s_lock);
    return i;
}

void alarms_snooze(void)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_state == ALARM_RINGING) {
        audio_stop();
        s_state = ALARM_SNOOZED;
        s_snooze_until = time(NULL) + ALARM_SNOOZE_MIN * 60;
        ESP_LOGI(TAG, "snooze di %d minuti", ALARM_SNOOZE_MIN);
    }
    xSemaphoreGive(s_lock);
}

int alarms_snooze_remaining(void)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    int rem = 0;
    if (s_state == ALARM_SNOOZED) {
        rem = (int)(s_snooze_until - time(NULL));
        if (rem < 0) rem = 0;
    }
    xSemaphoreGive(s_lock);
    return rem;
}

void alarms_dismiss(void)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_state != ALARM_IDLE) {
        audio_stop();
        s_state = ALARM_IDLE;
        s_ring_idx = -1;
    }
    xSemaphoreGive(s_lock);
}
