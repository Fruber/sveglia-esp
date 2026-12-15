#include "alarms.h"
#include "audio.h"
#include "bme280.h"
#include "board.h"
#include "driver/gpio.h"
#include "esp_ota_ops.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "led.h"
#include "media.h"
#include "net.h"
#include "radios.h"
#include "remote.h"
#include "sdcard.h"
#include "settings.h"
#include "thermostat.h"
#include "ui.h"
#include "web.h"

/* Reset WiFi: pulsante (GPIO21) premuto in modo continuo entro 20 s dall'accensione */
#define RESET_WINDOW_S      20
#define RESET_HOLD_MS       3000
#define BTN_ACTIVE_LEVEL 0   /* pulsante verso GND con pull-up interno */

static const char *TAG = "main";

static void wifi_reset_watch(void *arg)
{
    gpio_config_t io = {
        .pin_bit_mask = 1ULL << BOARD_PIN_BTN,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = BTN_ACTIVE_LEVEL == 0 ? GPIO_PULLUP_ENABLE : GPIO_PULLUP_DISABLE,
        .pull_down_en = BTN_ACTIVE_LEVEL == 1 ? GPIO_PULLDOWN_ENABLE : GPIO_PULLDOWN_DISABLE,
    };
    gpio_config(&io);

    int64_t pressed_since = -1;
    while (esp_timer_get_time() < (int64_t)RESET_WINDOW_S * 1000000) {
        bool pressed = gpio_get_level(BOARD_PIN_BTN) == BTN_ACTIVE_LEVEL;
        int64_t now = esp_timer_get_time() / 1000;
        if (!pressed) {
            pressed_since = -1;
        } else if (pressed_since < 0) {
            pressed_since = now;
        } else if (now - pressed_since >= RESET_HOLD_MS) {
            ESP_LOGW(TAG, "pressione prolungata: reset WiFi");
            net_reset_provisioning();   /* non ritorna */
        }
        vTaskDelay(pdMS_TO_TICKS(50));
    }
    vTaskDelete(NULL);
}

/* Dopo un OTA la nuova immagine e' in prova: se si blocca prima di essere confermata il bootloader
 * torna alla versione precedente. La si conferma dopo 15 s di funzionamento regolare. */
static void ota_confirm_task(void *arg)
{
    vTaskDelay(pdMS_TO_TICKS(15000));
    esp_err_t err = esp_ota_mark_app_valid_cancel_rollback();
    ESP_LOGI(TAG, "immagine confermata (%s)", esp_err_to_name(err));
    vTaskDelete(NULL);
}

void app_main(void)
{
    /* parte per prima: la finestra dei 20 s decorre dall'accensione */
    xTaskCreate(wifi_reset_watch, "wifi_reset", 3072, NULL, 5, NULL);

    board_init();
    net_init();   /* inizializza anche NVS */
    led_init();
    bme280_init();    /* non fatale se il sensore manca */
    thermostat_init();
    remote_init();    /* nome in rete e MQTT */
    sdcard_mount();   /* non fatale se la scheda manca */
    media_init();     /* crea /sdcard/mp3 se serve */
    radios_init();
    settings_init();
    audio_init();
    alarms_init();
    ui_init();
    web_start();
    xTaskCreate(ota_confirm_task, "ota_confirm", 3072, NULL, 3, NULL);
}
