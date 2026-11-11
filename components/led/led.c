#include "led.h"
#include "esp_check.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "esp_timer.h"
#include "led_strip.h"
#include "nvs.h"

static const char *TAG = "led";
static led_strip_handle_t s_strip;
static SemaphoreHandle_t s_lock;
static uint8_t s_r = 255, s_g = 255, s_b = 255;
static bool s_on = true;
static esp_timer_handle_t s_save_timer;

/* configurazione salvata in NVS (namespace "led") */
typedef struct { uint8_t r, g, b, on; } led_saved_t;

static void save_cb(void *arg)
{
    led_saved_t v;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    v = (led_saved_t){s_r, s_g, s_b, s_on};
    xSemaphoreGive(s_lock);
    nvs_handle_t h;
    if (nvs_open("led", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_blob(h, "cfg", &v, sizeof(v));
        nvs_commit(h);
        nvs_close(h);
    }
}

/* scrive 2 s dopo l'ultima modifica: muovendo uno slider non si consuma la flash */
static void schedule_save(void)
{
    if (!s_save_timer) return;
    esp_timer_stop(s_save_timer);
    esp_timer_start_once(s_save_timer, 2 * 1000 * 1000);
}

static void apply(void)
{
    for (int i = 0; i < LED_COUNT; i++) {
        led_strip_set_pixel(s_strip, i, s_on ? s_r : 0, s_on ? s_g : 0, s_on ? s_b : 0);
    }
    led_strip_refresh(s_strip);
}

esp_err_t led_init(void)
{
    led_strip_config_t strip_cfg = {
        .strip_gpio_num = LED_PIN,
        .max_leds = LED_COUNT,
        .led_model = LED_MODEL_WS2812,
        .color_component_format = LED_STRIP_COLOR_COMPONENT_FMT_GRB,
    };
    led_strip_rmt_config_t rmt_cfg = {
        .clk_src = RMT_CLK_SRC_DEFAULT,
        .resolution_hz = 10 * 1000 * 1000,
    };
    s_lock = xSemaphoreCreateMutex();
    ESP_RETURN_ON_FALSE(s_lock, ESP_ERR_NO_MEM, TAG, "mutex");
    ESP_RETURN_ON_ERROR(led_strip_new_rmt_device(&strip_cfg, &rmt_cfg, &s_strip), TAG, "rmt strip");
    /* ripristina l'ultima configurazione salvata (richiede NVS gia' inizializzata) */
    nvs_handle_t h;
    if (nvs_open("led", NVS_READONLY, &h) == ESP_OK) {
        led_saved_t v;
        size_t sz = sizeof(v);
        if (nvs_get_blob(h, "cfg", &v, &sz) == ESP_OK && sz == sizeof(v)) {
            s_r = v.r; s_g = v.g; s_b = v.b; s_on = v.on != 0;
        }
        nvs_close(h);
    }
    const esp_timer_create_args_t targs = {.callback = save_cb, .name = "led_save"};
    esp_timer_create(&targs, &s_save_timer);

    xSemaphoreTake(s_lock, portMAX_DELAY);
    apply();
    xSemaphoreGive(s_lock);
    return ESP_OK;
}

void led_set_color(uint8_t r, uint8_t g, uint8_t b)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_r = r; s_g = g; s_b = b;
    apply();
    xSemaphoreGive(s_lock);
    schedule_save();
}

void led_get_color(uint8_t *r, uint8_t *g, uint8_t *b)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (r) *r = s_r;
    if (g) *g = s_g;
    if (b) *b = s_b;
    xSemaphoreGive(s_lock);
}

void led_set_enabled(bool on)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_on = on;
    apply();
    xSemaphoreGive(s_lock);
    schedule_save();
}

bool led_is_enabled(void) { return s_on; }
