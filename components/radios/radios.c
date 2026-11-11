#include "radios.h"
#include <string.h>
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "nvs.h"

static const char *TAG = "radios";
static radio_t s_list[RADIOS_MAX];
static int s_count;
static SemaphoreHandle_t s_lock;

static void save_locked(void)
{
    nvs_handle_t h;
    if (nvs_open("radios", NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_u8(h, "n", (uint8_t)s_count);
    if (s_count > 0) nvs_set_blob(h, "list", s_list, sizeof(radio_t) * s_count);
    nvs_commit(h);
    nvs_close(h);
}

esp_err_t radios_init(void)
{
    s_lock = xSemaphoreCreateMutex();
    if (!s_lock) return ESP_ERR_NO_MEM;

    nvs_handle_t h;
    bool loaded = false;
    if (nvs_open("radios", NVS_READONLY, &h) == ESP_OK) {
        uint8_t n = 0;
        size_t sz = sizeof(s_list);
        if (nvs_get_u8(h, "n", &n) == ESP_OK && n <= RADIOS_MAX &&
            (n == 0 || nvs_get_blob(h, "list", s_list, &sz) == ESP_OK)) {
            s_count = n;
            loaded = true;
        }
        nvs_close(h);
    }
    if (!loaded) {
        ESP_LOGI(TAG, "nessuna lista salvata: inserisco la stazione di esempio");
        strlcpy(s_list[0].name, "Groove Salad", sizeof(s_list[0].name));
        strlcpy(s_list[0].url, "http://ice1.somafm.com/groovesalad-128-mp3", sizeof(s_list[0].url));
        s_count = 1;
        save_locked();
    }
    return ESP_OK;
}

int radios_count(void)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    int n = s_count;
    xSemaphoreGive(s_lock);
    return n;
}

bool radios_get(int index, radio_t *out)
{
    bool ok = false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (index >= 0 && index < s_count) {
        *out = s_list[index];
        ok = true;
    }
    xSemaphoreGive(s_lock);
    return ok;
}

esp_err_t radios_add(const char *name, const char *url)
{
    if (!name || !url || !name[0] || strlen(name) >= RADIO_NAME_MAX || strlen(url) >= RADIO_URL_MAX ||
        (strncmp(url, "http://", 7) != 0 && strncmp(url, "https://", 8) != 0)) {
        return ESP_ERR_INVALID_ARG;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    esp_err_t err = ESP_OK;
    if (s_count >= RADIOS_MAX) {
        err = ESP_ERR_NO_MEM;
    } else {
        strlcpy(s_list[s_count].name, name, sizeof(s_list[s_count].name));
        strlcpy(s_list[s_count].url, url, sizeof(s_list[s_count].url));
        s_count++;
        save_locked();
    }
    xSemaphoreGive(s_lock);
    return err;
}

esp_err_t radios_remove(int index)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    esp_err_t err = ESP_ERR_NOT_FOUND;
    if (index >= 0 && index < s_count) {
        memmove(&s_list[index], &s_list[index + 1], sizeof(radio_t) * (s_count - index - 1));
        s_count--;
        save_locked();
        err = ESP_OK;
    }
    xSemaphoreGive(s_lock);
    return err;
}
