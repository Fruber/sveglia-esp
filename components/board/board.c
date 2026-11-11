#include "board.h"
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "driver/ledc.h"
#include "driver/pulse_cnt.h"
#include "esp_check.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_vendor.h"
#include "esp_lcd_st7796.h"
#include "esp_lcd_touch_ft5x06.h"
#include "esp_lvgl_port.h"

static const char *TAG = "board";
static lv_display_t *s_disp;

static const int LCD_DATA[8] = {9, 46, 3, 8, 18, 17, 16, 15};

void board_set_backlight(uint8_t percent)
{
    if (percent > 100) percent = 100;
    ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, (255 * percent) / 100);
    ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
}

static void backlight_init(void)
{
    ledc_timer_config_t t = {.speed_mode = LEDC_LOW_SPEED_MODE, .duty_resolution = LEDC_TIMER_8_BIT,
                             .timer_num = LEDC_TIMER_0, .freq_hz = 5000, .clk_cfg = LEDC_AUTO_CLK};
    ledc_timer_config(&t);
    ledc_channel_config_t c = {.gpio_num = BOARD_PIN_LCD_BL, .speed_mode = LEDC_LOW_SPEED_MODE,
                               .channel = LEDC_CHANNEL_0, .timer_sel = LEDC_TIMER_0, .duty = 0};
    ledc_channel_config(&c);
}

static pcnt_unit_handle_t s_enc;

static esp_err_t encoder_init(void)
{
    pcnt_unit_config_t uc = {.low_limit = -1000, .high_limit = 1000};
    ESP_RETURN_ON_ERROR(pcnt_new_unit(&uc, &s_enc), TAG, "pcnt unit");
    pcnt_glitch_filter_config_t fc = {.max_glitch_ns = 10000};   /* filtra i rimbalzi meccanici */
    ESP_RETURN_ON_ERROR(pcnt_unit_set_glitch_filter(s_enc, &fc), TAG, "pcnt filter");

    pcnt_chan_config_t ca = {.edge_gpio_num = BOARD_PIN_ENC_A, .level_gpio_num = BOARD_PIN_ENC_B};
    pcnt_chan_config_t cb = {.edge_gpio_num = BOARD_PIN_ENC_B, .level_gpio_num = BOARD_PIN_ENC_A};
    pcnt_channel_handle_t cha = NULL, chb = NULL;
    ESP_RETURN_ON_ERROR(pcnt_new_channel(s_enc, &ca, &cha), TAG, "pcnt ch a");
    ESP_RETURN_ON_ERROR(pcnt_new_channel(s_enc, &cb, &chb), TAG, "pcnt ch b");
    pcnt_channel_set_edge_action(cha, PCNT_CHANNEL_EDGE_ACTION_DECREASE, PCNT_CHANNEL_EDGE_ACTION_INCREASE);
    pcnt_channel_set_level_action(cha, PCNT_CHANNEL_LEVEL_ACTION_KEEP, PCNT_CHANNEL_LEVEL_ACTION_INVERSE);
    pcnt_channel_set_edge_action(chb, PCNT_CHANNEL_EDGE_ACTION_INCREASE, PCNT_CHANNEL_EDGE_ACTION_DECREASE);
    pcnt_channel_set_level_action(chb, PCNT_CHANNEL_LEVEL_ACTION_KEEP, PCNT_CHANNEL_LEVEL_ACTION_INVERSE);

    /* contatti verso GND: pull-up interni */
    gpio_set_pull_mode(BOARD_PIN_ENC_A, GPIO_PULLUP_ONLY);
    gpio_set_pull_mode(BOARD_PIN_ENC_B, GPIO_PULLUP_ONLY);
    gpio_config_t btn = {.pin_bit_mask = 1ULL << BOARD_PIN_ENC_BTN, .mode = GPIO_MODE_INPUT, .pull_up_en = GPIO_PULLUP_ENABLE};
    gpio_config(&btn);

    ESP_RETURN_ON_ERROR(pcnt_unit_enable(s_enc), TAG, "pcnt enable");
    pcnt_unit_clear_count(s_enc);
    return pcnt_unit_start(s_enc);
}

void board_encoder_read(int *delta, bool *pressed)
{
    int c = 0;
    if (s_enc) {
        pcnt_unit_get_count(s_enc, &c);
        pcnt_unit_clear_count(s_enc);
    }
    if (delta) *delta = c;
    if (pressed) *pressed = gpio_get_level(BOARD_PIN_ENC_BTN) == 0;
}

esp_err_t board_init(void)
{
    backlight_init();

    /* --- display: i80 bus + ST7796 --- */
    esp_lcd_i80_bus_handle_t bus = NULL;
    esp_lcd_i80_bus_config_t bus_cfg = {
        .clk_src = LCD_CLK_SRC_DEFAULT,
        .dc_gpio_num = BOARD_PIN_LCD_DC,
        .wr_gpio_num = BOARD_PIN_LCD_WR,
        .bus_width = 8,
        .max_transfer_bytes = BOARD_LCD_H_RES * 40 * sizeof(uint16_t),
    };
    for (int i = 0; i < 8; i++) bus_cfg.data_gpio_nums[i] = LCD_DATA[i];
    ESP_RETURN_ON_ERROR(esp_lcd_new_i80_bus(&bus_cfg, &bus), TAG, "i80 bus");

    esp_lcd_panel_io_handle_t io = NULL;
    esp_lcd_panel_io_i80_config_t io_cfg = {
        .cs_gpio_num = -1,
        .pclk_hz = 20 * 1000 * 1000,
        .trans_queue_depth = 10,
        .lcd_cmd_bits = 8,
        .lcd_param_bits = 8,
        .dc_levels = {.dc_idle_level = 0, .dc_cmd_level = 0, .dc_dummy_level = 0, .dc_data_level = 1},
    };
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_io_i80(bus, &io_cfg, &io), TAG, "panel io");

    esp_lcd_panel_handle_t panel = NULL;
    esp_lcd_panel_dev_config_t panel_cfg = {
        .reset_gpio_num = BOARD_PIN_LCD_RST,
        .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_BGR,
        .bits_per_pixel = 16,
    };
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_st7796(io, &panel_cfg, &panel), TAG, "st7796");
    esp_lcd_panel_reset(panel);
    esp_lcd_panel_init(panel);
    esp_lcd_panel_invert_color(panel, true);   /* IPS: verify on hardware */
    esp_lcd_panel_disp_on_off(panel, true);

    /* --- LVGL port --- */
    const lvgl_port_cfg_t lvgl_cfg = ESP_LVGL_PORT_INIT_CONFIG();
    ESP_RETURN_ON_ERROR(lvgl_port_init(&lvgl_cfg), TAG, "lvgl port");

    const lvgl_port_display_cfg_t disp_cfg = {
        .io_handle = io,
        .panel_handle = panel,
        .buffer_size = BOARD_LCD_H_RES * 20,   /* 2 buffer DMA in RAM interna: tenuti piccoli */
        .double_buffer = true,
        .hres = BOARD_LCD_H_RES,
        .vres = BOARD_LCD_V_RES,
        .color_format = LV_COLOR_FORMAT_RGB565,
        /* esp_lvgl_port applica queste al pannello: landscape 480x320 (verify on hardware) */
        .rotation = {.swap_xy = true, .mirror_x = false, .mirror_y = false},
        .flags = {.buff_dma = true, .swap_bytes = true},
    };
    s_disp = lvgl_port_add_disp(&disp_cfg);
    ESP_RETURN_ON_FALSE(s_disp, ESP_FAIL, TAG, "add disp");

    /* --- touch: FT5x06 on I2C --- */
    i2c_master_bus_handle_t i2c = NULL;
    i2c_master_bus_config_t i2c_cfg = {
        .i2c_port = I2C_NUM_1,
        .sda_io_num = BOARD_PIN_TP_SDA,
        .scl_io_num = BOARD_PIN_TP_SCL,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    ESP_RETURN_ON_ERROR(i2c_new_master_bus(&i2c_cfg, &i2c), TAG, "i2c");

    esp_lcd_panel_io_handle_t tp_io = NULL;
    esp_lcd_panel_io_i2c_config_t tp_io_cfg = ESP_LCD_TOUCH_IO_I2C_FT5x06_CONFIG();
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_io_i2c(i2c, &tp_io_cfg, &tp_io), TAG, "tp io");

    esp_lcd_touch_config_t tp_cfg = {
        .x_max = 320,   /* assi nativi del touch (pannello verticale 320x480) */
        .y_max = 480,
        .rst_gpio_num = GPIO_NUM_NC,
        .int_gpio_num = GPIO_NUM_NC,   /* polled; INT pin is GPIO7 */
        .flags = {.swap_xy = 1, .mirror_x = 1, .mirror_y = 0},  /* mirror prima, poi swap: verify on hardware */
    };
    esp_lcd_touch_handle_t tp = NULL;
    ESP_RETURN_ON_ERROR(esp_lcd_touch_new_i2c_ft5x06(tp_io, &tp_cfg, &tp), TAG, "ft5x06");
    const lvgl_port_touch_cfg_t touch_cfg = {.disp = s_disp, .handle = tp};
    lvgl_port_add_touch(&touch_cfg);

    if (encoder_init() != ESP_OK) ESP_LOGW(TAG, "encoder non inizializzato");

    board_set_backlight(100);
    return ESP_OK;
}

lv_display_t *board_display(void) { return s_disp; }
