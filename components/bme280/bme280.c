#include <stdint.h>
#include "bme280.h"
#include "driver/i2c_master.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "bme280";

static volatile float s_offset;   /* correzione se il sensore e' scaldato dalla scheda (impostabile dal termostato) */

static i2c_master_dev_handle_t s_dev;
static volatile bool s_valid;
static volatile float s_t, s_h, s_p;

/* coefficienti di calibrazione (datasheet Bosch, par. 4.2.2) */
static uint16_t T1, P1;
static int16_t T2, T3, P2, P3, P4, P5, P6, P7, P8, P9, H2, H4, H5;
static uint8_t H1, H3;
static int8_t H6;
static int32_t t_fine;

static esp_err_t rd(uint8_t reg, uint8_t *buf, size_t n)
{
    return i2c_master_transmit_receive(s_dev, &reg, 1, buf, n, 100);
}

static esp_err_t wr(uint8_t reg, uint8_t val)
{
    uint8_t b[2] = {reg, val};
    return i2c_master_transmit(s_dev, b, 2, 100);
}

static esp_err_t load_calibration(void)
{
    uint8_t a[26], h[7];
    esp_err_t e = rd(0x88, a, sizeof(a));
    if (e != ESP_OK) return e;
    e = rd(0xE1, h, sizeof(h));
    if (e != ESP_OK) return e;
    T1 = (uint16_t)(a[0] | a[1] << 8);   T2 = (int16_t)(a[2] | a[3] << 8);   T3 = (int16_t)(a[4] | a[5] << 8);
    P1 = (uint16_t)(a[6] | a[7] << 8);   P2 = (int16_t)(a[8] | a[9] << 8);   P3 = (int16_t)(a[10] | a[11] << 8);
    P4 = (int16_t)(a[12] | a[13] << 8);  P5 = (int16_t)(a[14] | a[15] << 8); P6 = (int16_t)(a[16] | a[17] << 8);
    P7 = (int16_t)(a[18] | a[19] << 8);  P8 = (int16_t)(a[20] | a[21] << 8); P9 = (int16_t)(a[22] | a[23] << 8);
    H1 = a[25];
    H2 = (int16_t)(h[0] | h[1] << 8);
    H3 = h[2];
    H4 = (int16_t)((h[3] << 4) | (h[4] & 0x0F));
    H5 = (int16_t)((h[5] << 4) | (h[4] >> 4));
    H6 = (int8_t)h[6];
    return ESP_OK;
}

static float comp_temp(int32_t adc)
{
    int32_t v1 = ((((adc >> 3) - ((int32_t)T1 << 1))) * (int32_t)T2) >> 11;
    int32_t v2 = (((((adc >> 4) - (int32_t)T1) * ((adc >> 4) - (int32_t)T1)) >> 12) * (int32_t)T3) >> 14;
    t_fine = v1 + v2;
    return ((t_fine * 5 + 128) >> 8) / 100.0f;
}

static float comp_press(int32_t adc)
{
    int64_t v1 = (int64_t)t_fine - 128000;
    int64_t v2 = v1 * v1 * P6;
    v2 += (v1 * P5) << 17;
    v2 += (int64_t)P4 << 35;
    v1 = ((v1 * v1 * P3) >> 8) + ((v1 * P2) << 12);
    v1 = (((int64_t)1 << 47) + v1) * P1 >> 33;
    if (v1 == 0) return 0;
    int64_t p = 1048576 - adc;
    p = (((p << 31) - v2) * 3125) / v1;
    v1 = ((int64_t)P9 * (p >> 13) * (p >> 13)) >> 25;
    v2 = ((int64_t)P8 * p) >> 19;
    p = ((p + v1 + v2) >> 8) + ((int64_t)P7 << 4);
    return p / 256.0f / 100.0f;   /* Pa -> hPa */
}

static float comp_hum(int32_t adc)
{
    int32_t v = t_fine - 76800;
    v = (((((adc << 14) - ((int32_t)H4 << 20) - ((int32_t)H5 * v)) + 16384) >> 15) *
         (((((((v * (int32_t)H6) >> 10) * (((v * (int32_t)H3) >> 11) + 32768)) >> 10) + 2097152) * (int32_t)H2 + 8192) >> 14));
    v -= (((((v >> 15) * (v >> 15)) >> 7) * (int32_t)H1) >> 4);
    if (v < 0) v = 0;
    if (v > 419430400) v = 419430400;
    return (v >> 12) / 1024.0f;
}

static i2c_master_bus_handle_t s_bus;

static void disconnect(void)
{
    s_valid = false;
    if (s_dev) i2c_master_bus_rm_device(s_dev);
    s_dev = NULL;
    i2c_master_bus_reset(s_bus);   /* libera le linee se il sensore e' rimasto a meta' di un trasferimento */
}

/* cerca il sensore (0x76 o 0x77, chip ID 0x60 = BME280), legge la calibrazione e lo configura */
static bool try_connect(void)
{
    static const uint8_t addrs[2] = {0x76, 0x77};
    for (int i = 0; i < 2; i++) {
        i2c_device_config_t dc = {
            .dev_addr_length = I2C_ADDR_BIT_LEN_7,
            .device_address = addrs[i],
            .scl_speed_hz = 100000,
        };
        if (i2c_master_bus_add_device(s_bus, &dc, &s_dev) != ESP_OK) continue;
        uint8_t id = 0;
        if (rd(0xD0, &id, 1) == ESP_OK && id == 0x60 && load_calibration() == ESP_OK &&
            wr(0xF2, 0x01) == ESP_OK &&   /* umidita' x1 (prima di ctrl_meas) */
            wr(0xF5, 0xA0) == ESP_OK &&   /* standby 1 s, filtro spento */
            wr(0xF4, 0x4F) == ESP_OK) {   /* temperatura x2, pressione x4, modo normale */
            ESP_LOGI(TAG, "BME280 collegato a 0x%02x", addrs[i]);
            vTaskDelay(pdMS_TO_TICKS(100));   /* attesa della prima misura */
            return true;
        }
        disconnect();
    }
    return false;
}

static bool read_sample(void)
{
    uint8_t d[8];
    if (rd(0xF7, d, sizeof(d)) != ESP_OK) return false;
    int32_t adc_p = (d[0] << 12) | (d[1] << 4) | (d[2] >> 4);
    int32_t adc_t = (d[3] << 12) | (d[4] << 4) | (d[5] >> 4);
    int32_t adc_h = (d[6] << 8) | d[7];
    if (adc_t == 0x80000) return false;   /* nessuna misura: il sensore si e' riavviato e va riconfigurato */
    float t = comp_temp(adc_t);   /* aggiorna t_fine: va chiamata per prima */
    float p = comp_press(adc_p);
    float h = comp_hum(adc_h);
    s_t = t;
    s_p = p;
    s_h = h;
    s_valid = true;
    return true;
}

/* non rinuncia mai: un contatto incerto all'avvio o durante il funzionamento si recupera da solo */
static void bme280_task(void *arg)
{
    int errors = 0;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(5000));
        if (!s_dev && !try_connect()) continue;
        if (read_sample()) {
            errors = 0;
        } else if (++errors >= 2) {
            ESP_LOGW(TAG, "letture fallite: ricollego il sensore");
            errors = 0;
            disconnect();
        }
    }
}

esp_err_t bme280_init(void)
{
    i2c_master_bus_config_t bc = {
        .i2c_port = I2C_NUM_0,
        .sda_io_num = BME280_PIN_SDA,
        .scl_io_num = BME280_PIN_SCL,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    esp_err_t e = i2c_new_master_bus(&bc, &s_bus);
    if (e != ESP_OK) return e;

    bool found = try_connect();
    if (found) read_sample();
    else ESP_LOGW(TAG, "BME280 non trovato (SDA %d, SCL %d): riprovo ogni 5 s", BME280_PIN_SDA, BME280_PIN_SCL);
    if (xTaskCreate(bme280_task, "bme280", 3072, NULL, 1, NULL) != pdPASS) return ESP_ERR_NO_MEM;
    return found ? ESP_OK : ESP_ERR_NOT_FOUND;
}

bool bme280_get(float *temp_c, float *hum_pct, float *press_hpa)
{
    if (!s_valid) return false;
    if (temp_c) *temp_c = s_t + s_offset;
    if (hum_pct) *hum_pct = s_h;
    if (press_hpa) *press_hpa = s_p;
    return true;
}

void bme280_set_offset(float delta_c) { s_offset = delta_c; }
