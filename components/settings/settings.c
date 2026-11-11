#include "settings.h"
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "nvs.h"

static settings_t s_cur;
static SemaphoreHandle_t s_lock;

static void set_defaults(void)
{
    memset(&s_cur, 0, sizeof(s_cur));
    s_cur.idle_minutes = 5;
    s_cur.dim_enabled = false;
    s_cur.dim_start_h = 23;
    s_cur.dim_end_h = 7;
    s_cur.dim_level = 10;
}

esp_err_t settings_init(void)
{
    s_lock = xSemaphoreCreateMutex();
    if (!s_lock) return ESP_ERR_NO_MEM;
    set_defaults();

    nvs_handle_t h;
    if (nvs_open("settings", NVS_READONLY, &h) == ESP_OK) {
        settings_t tmp;
        size_t sz = sizeof(tmp);
        if (nvs_get_blob(h, "cfg", &tmp, &sz) == ESP_OK && sz == sizeof(tmp)) s_cur = tmp;
        nvs_close(h);
    }
    return ESP_OK;
}

void settings_get(settings_t *out)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    *out = s_cur;
    xSemaphoreGive(s_lock);
}

esp_err_t settings_set(const settings_t *s)
{
    if (s->idle_minutes > 240 || s->dim_start_h > 23 || s->dim_end_h > 23 || s->dim_start_m > 59 ||
        s->dim_end_m > 59 || s->dim_level < 1 || s->dim_level > 100) {
        return ESP_ERR_INVALID_ARG;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_cur = *s;
    nvs_handle_t h;
    if (nvs_open("settings", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_blob(h, "cfg", &s_cur, sizeof(s_cur));
        nvs_commit(h);
        nvs_close(h);
    }
    xSemaphoreGive(s_lock);
    return ESP_OK;
}
