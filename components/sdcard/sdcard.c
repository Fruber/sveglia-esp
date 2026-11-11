#include "sdcard.h"
#include "board.h"
#include "driver/sdspi_host.h"
#include "driver/spi_common.h"
#include "esp_log.h"
#include "esp_vfs_fat.h"
#include "sdmmc_cmd.h"

static const char *TAG = "sdcard";
static bool s_mounted;

esp_err_t sdcard_mount(void)
{
    if (s_mounted) return ESP_OK;

    spi_bus_config_t bus = {
        .mosi_io_num = BOARD_PIN_SD_MOSI,
        .miso_io_num = BOARD_PIN_SD_MISO,
        .sclk_io_num = BOARD_PIN_SD_CLK,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = 4096,
    };
    esp_err_t err = spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_CH_AUTO);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "bus SPI: %s", esp_err_to_name(err));
        return err;
    }

    sdmmc_host_t host = SDSPI_HOST_DEFAULT();
    host.slot = SPI2_HOST;
    sdspi_device_config_t slot = SDSPI_DEVICE_CONFIG_DEFAULT();
    slot.gpio_cs = BOARD_PIN_SD_CS;
    slot.host_id = SPI2_HOST;

    esp_vfs_fat_mount_config_t mnt = {
        .format_if_mount_failed = false,
        .max_files = 6,
        .allocation_unit_size = 16 * 1024,
    };
    sdmmc_card_t *card = NULL;
    err = esp_vfs_fat_sdspi_mount(SDCARD_MOUNT_POINT, &host, &slot, &mnt, &card);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "montaggio SD fallito: %s (scheda assente o non FAT?)", esp_err_to_name(err));
        spi_bus_free(SPI2_HOST);
        return err;
    }
    sdmmc_card_print_info(stdout, card);
    s_mounted = true;
    return ESP_OK;
}

bool sdcard_is_mounted(void) { return s_mounted; }
