# SvegliaEsp

An alarm clock radio firmware for the **WT32-SC01-PLUS** board (ESP32-S3, 480x320 ST7796 display, FT5x06 touch), built with **ESP-IDF 6.1** and **LVGL 9**.

## Features

- Internet radio streaming (MP3) and MP3 playback from the microSD card (`/mp3` folder)
- Multiple alarms with days of the week, volume, snooze and a countdown while ringing
- Web interface at `http://sveglia.local/` to manage radio stations, MP3 files, alarms, LED, screen settings and firmware
- Over-the-air (OTA) updates, password protected, with automatic rollback
- WiFi setup through SoftAP provisioning (Espressif "ESP SoftAP Prov" app)
- WS2812B LED (GPIO 10) with colour and on/off state saved in flash
- Rotary encoder (A = GPIO 14, B = GPIO 13, button = GPIO 21)
- Idle mode: large clock, date and next alarm, with a configurable dimmed backlight in a time window (smooth 2 s fade)
- Black theme, no scrollbars, icon navigation bar and left/right swipe between pages

## Hardware

| Item | Detail |
|------|--------|
| Board | WT32-SC01-PLUS (ESP32-S3, 16 MB flash, 2 MB quad PSRAM) |
| Audio | I2S: BCLK 36, LRC 35, DOUT 37 |
| microSD | SPI: CS 41, CLK 39, MOSI 40, MISO 38 |
| LED | WS2812B on GPIO 10 |
| Encoder | A 14, B 13, button 21 |

The PSRAM is quad: do not enable octal mode, it would take GPIO 35-37 used by I2S.

## Build

Requires ESP-IDF 6.1. On Windows PowerShell:

```
. C:\Espressif\tools\Microsoft.v6.1.PowerShell_profile.ps1
idf.py set-target esp32s3
idf.py build
idf.py -p COM5 flash monitor
```

The first build takes a while. `build/`, `managed_components/` and `sdkconfig` are not versioned; defaults live in `sdkconfig.defaults`.

## First installation

Write the complete image to a new board at address `0x0` (bootloader, partition table, OTA data and app in a single file). Generate it from the build folder:

```
cd build
python -m esptool --chip esp32s3 merge-bin -o sveglia_esp_complete.bin --flash-mode dio --flash-freq 80m --flash-size 16MB @flash_args
python -m esptool --chip esp32s3 -p COMx -b 460800 write-flash --flash-mode dio --flash-freq 80m --flash-size 16MB 0x0 sveglia_esp_complete.bin
```

If the board already holds another firmware, run `python -m esptool --chip esp32s3 -p COMx erase-flash` first.

## First boot and WiFi

1. The board starts a SoftAP named `SVEGLIA_xxxxxx`. Use the ESP SoftAP Prov app, proof of possession `abcd1234` (security 1).
2. Once connected, the time is synchronised via NTP (Europe/Rome time zone by default) and the web interface is available at `http://sveglia.local/`.
3. To reset WiFi credentials, hold the encoder button for 3 seconds within 20 seconds of power-up.

The microSD card must be FAT formatted; the `mp3` folder is created automatically. File names must be ASCII and end in `.mp3`.

## OTA updates

Two app slots (`ota_0`, `ota_1`, 3 MB each) with rollback. The new image is confirmed after 15 s of normal operation, otherwise the bootloader returns to the previous version.

Update from the Firmware section of the web page, or with:

```
curl -X POST -H "X-OTA-Password: sveglia" --data-binary @build/sveglia_esp.bin http://sveglia.local/api/ota
```

The default password is `sveglia` (`CONFIG_SVEGLIA_OTA_PASSWORD`): change it with `idf.py menuconfig`. It travels in clear text over HTTP, so use it only on a trusted network. The server rejects files that are not a firmware of this project. Bump `PROJECT_VER` in the root `CMakeLists.txt` at every release.

## Project layout

```
main/                 app_main, WiFi reset task, OTA confirmation
components/board      display, touch, backlight, encoder, LVGL glue
components/audio      HTTP/file reader, Helix MP3 decoder, I2S output
components/ui         LVGL pages: home, radio, LED, alarms, settings, idle
components/net        SoftAP provisioning, SNTP
components/web        HTTP server, REST API, web page, OTA
components/alarms     alarm storage and scheduling
components/radios     radio station list (NVS)
components/settings   idle and dimming settings (NVS)
components/led        WS2812B control (NVS)
components/media      MP3 files on the SD card
components/sdcard     SD card over SPI
tools/gen_icons.py    generates the icon bitmaps from Material Icons
docs/                 board documentation
```

See `CLAUDE.md` for memory and performance notes measured on the board.

## Licence

Icons are from Google Material Icons (Apache 2.0). No licence has been chosen yet for the project code.
