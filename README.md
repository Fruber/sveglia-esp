# SvegliaEsp

An alarm clock radio and heating thermostat firmware for the **WT32-SC01-PLUS** board (ESP32-S3, 480x320 ST7796 display, FT5x06 touch), built with **ESP-IDF 6.1** and **LVGL 9**.

## Features

A radio alarm clock that is also a heating chronothermostat, with one or more panels working together.

### Radio and alarm clock

- Internet radio streaming (MP3, http or https) and MP3 playback from the microSD card (`/mp3` folder)
- Station list editable from the web page, volume slider on the display
- Multiple alarms with days of the week, volume, radio or MP3 source, snooze and a countdown while ringing
- Stopwatch and countdown timer on a split screen; the end of the countdown beeps and wakes the display, and active counters are shown on the home and idle pages

### Thermostat (heating only)

- Three temperature levels (high, low, frost) and a weekly schedule in half-hour steps, edited by dragging on the display or on the web page
- Base selector **Off / Weekly / On**: one button on the display (tap for Off or Weekly, long press for On)
- Temporary programmes, with priority over the base selector: **Disable / P1 / P2 / Manual**, opened by tapping the 48 bars. P1 and P2 are day profiles that switch off at midnight; Manual holds its own setpoint for a configurable time (0 = never expires)
- The editable setpoint is realigned whenever the schedule slot or a selector changes
- Configurable hysteresis, minimum on/off time and probe offset
- With no working probe, only On and Manual still ask for heat (with **no temperature limit**)
- Flame indicator on the home, idle and thermostat pages: grey at rest, red while heating
- Heating output on GPIO 14 driving a relay with a potential-free contact for the boiler

### Multiple panels

- Up to four boards on the same network (ID 1-4), synchronised over UDP, with no server
- Each panel keeps its own programme; the relay closes if any enabled panel asks for heat, and all panels show the same flame
- Panels 1 and 2 can be disabled from any display, or over MQTT (synchronised)
- A panel not heard for 15 seconds no longer counts

### Sensor

- BME280 temperature, humidity and pressure on the home and idle pages, in the REST API and over MQTT
- A missing or loose sensor is retried every 5 seconds

### Home automation

- MQTT under `<prefix>/<name>/`, with prefix, broker and credentials set from the web page
- Home Assistant style MQTT discovery, so openHAB finds the device by itself
- Works with Google Home through openHAB's Google Assistant integration
- REST API for everything the web page does

### Web page and system

- Web interface at `http://<name>.local/`, organised in tabs: thermostat, radio and MP3, alarms, screen and LED, system
- Device name set from the web page (mDNS, DHCP and MQTT topics); default `sveglia`, or `sveglia-N` for panel N
- WiFi setup through SoftAP provisioning (Espressif "ESP SoftAP Prov" app); signal strength and IP address shown in the settings page
- Time from NTP, or set by hand on the display or the web page when there is no internet
- Over-the-air (OTA) updates, password protected, with automatic rollback
- WS2812B LED with colour and on/off state saved in flash

### Display

- Idle mode: large clock, date, sensor values, active stopwatch/countdown and next alarm
- Configurable dimmed backlight in a time window (smooth 2 s fade); on the thermostat pages the screen only dims and stays on the page
- Black theme, icon navigation bar and left/right swipe between pages; only the two settings pages scroll

### Pages

Home, Radio, LED, Alarms, Timer, Thermostat (with Schedule and Settings sub-pages), Settings. The navigation bar at the bottom is on every page (the current page icon is green); the idle page and the ringing alarm page have no bar.

## Hardware

| Item | Detail |
|------|--------|
| Board | WT32-SC01-PLUS (ESP32-S3, 16 MB flash, 2 MB quad PSRAM) |
| Audio | I2S: BCLK 36, LRC 35, DOUT 37 (on-board amplifier, 2.5 W @ 4 ohm) |
| microSD | SPI: CS 41, CLK 39, MOSI 40, MISO 38 |
| LED | WS2812B on GPIO 10 |
| Heating relay | GPIO 14, active high |
| Button | GPIO 21, to GND (WiFi reset) |
| BME280 | I2C on GPIO 12 (SDA) and GPIO 11 (SCL), address 0x76 or 0x77 |

The PSRAM is quad: do not enable octal mode, it would take GPIO 35-37 used by I2S. The touch controller uses its own I2C bus (GPIO 5/6), separate from the BME280.

### Wiring

The peripherals connect to the Extended IO connector (J5, 8 pins, pin 1 marked with a circle on the silkscreen), the speaker connector (J4) and, for the sensor supply, the debug connector (J3).

![Wiring diagram](docs/wiring.svg)

| Peripheral | Signal | Board |
|------------|--------|-------|
| WS2812B LED | +5V, GND, DIN | J5 pin 1, 2, 3 (IO10) |
| BME280 | SDA, SCL | J5 pin 5 (IO12), pin 4 (IO11) |
| BME280 | VCC, GND | J3 pin 2 (+3.3 V), J5 pin 2 |
| Relay driver | +5 V, GND, IN | J5 pin 1, pin 2, pin 7 (IO14) |
| Button | SW | J5 pin 8 (IO21) |
| Button | other terminal | J5 pin 2 (GND) |
| Speaker 4 ohm | SPK+, SPK- | J4 pin 1, 2 |

Notes:
- J5 has no 3.3 V pin. The BME280 module (use a 3.3 V one, such as the GY-BME280) takes its supply from J3 pin 2; the datasheet marks it "for reference, not for power input", which is fine for a sensor drawing under 1 mA.
- The LED runs at 5 V with a 3.3 V data line: with one LED and a short wire it works; add a 330 ohm resistor in series on DIN if it flickers.
- The display, touch, amplifier and microSD slot are on board and need no wiring.
- Keep the BME280 away from the display and the regulator: they warm the board and bias the temperature. The probe offset in the thermostat settings compensates.

The diagram is generated by `tools/gen_wiring_svg.py`.

### Heating relay

The relay gives the boiler a potential-free contact on its room thermostat (TA) terminals. Never connect a GPIO to the boiler.

- GPIO 14 → 1 kΩ → base of a 2N2222; 10 kΩ from GPIO 14 to GND
- 5 V relay coil (e.g. Omron G5LE-1, about 80 mA) between +5 V and the collector, with a 1N4007 across the coil (band to +5 V); emitter to GND
- relay COM and NO → boiler TA terminals
- transistor pinouts differ between makers: check E, B and C with a multimeter

![Heating relay wiring](docs/relay.svg)

Resistor colour codes: 1 kΩ is brown-black-red-gold (brown-black-black-brown-brown with five bands), 10 kΩ is brown-black-orange-gold (brown-black-black-red-brown).

![2N2222 pinout and multimeter check](docs/transistor-pinout.svg)

Some versions (for example the P2N2222A) are C-B-E, so always check. On the relay, find the coil with the multimeter (about 63 Ω); of the other three legs, the one that changes over when the coil is powered is NO.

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
3. To reset WiFi credentials, hold the button on GPIO 21 for 3 seconds within 20 seconds of power-up.

The microSD card must be FAT formatted; the `mp3` folder is created automatically. File names must be ASCII and end in `.mp3`.

## OTA updates

Two app slots (`ota_0`, `ota_1`, 3 MB each) with rollback. The new image is confirmed after 15 s of normal operation, otherwise the bootloader returns to the previous version.

Update from the Firmware section of the web page, or with:

```
curl -X POST -H "X-OTA-Password: sveglia" --data-binary @build/sveglia_esp.bin http://sveglia.local/api/ota
```

The web page and the REST API have no login and the MQTT password is stored in clear text on the board, so keep the board on a trusted network. The default OTA password is `sveglia` (`CONFIG_SVEGLIA_OTA_PASSWORD`): change it with `idf.py menuconfig`. It travels in clear text over HTTP, so use it only on a trusted network. The server rejects files that are not a firmware of this project. Bump `PROJECT_VER` in the root `CMakeLists.txt` at every release.

If an OTA transfer is dropped while a radio stream is playing, stop the stream and retry, or flash over USB with `idf.py -p COMx app-flash`.

## Multiple panels

Flash the same firmware on each board, connect them to the same network and give each a different ID (thermostat settings on the display, or the web page). Only one of them needs the relay: every panel raises GPIO 14 on the combined demand. The panel protocol (UDP port 47814) has no authentication.

## MQTT and openHAB

Set the broker in the System tab of the web page. Topics are under `<prefix>/<name>/` (default prefix `sveglia`), state messages are retained and sent on change.

| Topic | Value | Command topic |
|-------|-------|---------------|
| `status` | `online` / `offline` | |
| `temperature`, `humidity`, `pressure` | °C, %, hPa | |
| `setpoint` | °C | `setpoint/set` (5-30) |
| `mode` | `off`, `heat`, `auto` (weekly) | `mode/set` |
| `program` | `off`, `p1`, `p2`, `manual` | `program/set` |
| `panel1`, `panel2` | `ON` = enabled | `panel1/set`, `panel2/set` |
| `heating` | relay state, `ON` / `OFF` | |
| `demand` | this panel's own request | |
| `action` | `heating`, `idle`, `off` | |

Retained command messages are ignored. Renaming the device or changing the prefix leaves the old retained messages on the broker.

In openHAB (MQTT binding, plus the Home Assistant binding from 5.2) the device appears in the Inbox. If new entities are added by a firmware update to an existing Thing, add their topics to the Thing configuration. `docs/openhab/` has example `.things` and `.items` files for a manual setup.

For Google Home, give the group `ga="Thermostat"` with `thermostatModes="off=off,heat=heat,auto=auto"` and its members `thermostatTemperatureAmbient`, `thermostatTemperatureSetpoint`, `thermostatHumidityAmbient` and `thermostatMode`.

## REST API

| Endpoint | Description |
|----------|-------------|
| `GET /api/info` | Firmware version, running partition, free memory |
| `GET/POST /api/device` | Device name and MQTT settings (`name`, `mqtt_host`, `mqtt_port`, `mqtt_user`, `mqtt_pass`, `mqtt_prefix`); the password is never returned, and clearing the user removes it |
| `GET/POST /api/time` | Date and time; POST `{"date":"YYYY-MM-DD","time":"HH:MM"}` sets them by hand when there is no internet (lost at power off, overwritten by NTP) |
| `GET /api/sensor` | BME280 reading: `{"valid":true,"temperature":..,"humidity":..,"pressure":..}` (°C, %, hPa) |
| `GET/POST /api/thermo` | Thermostat state and settings (`m1` 0-2, `m2` 0-3, `setpoint`, `heating`, `temp`, levels, hysteresis, `min_cycle`, ...); POST accepts partial updates, `panel_id` and `panel` (`{"id":2,"enabled":false}`). `heating` is the combined relay state |
| `GET/POST /api/thermo/schedule` | Weekly schedule (`days`: 7 strings of 48 digits 0 = frost, 1 = low, 2 = high), `p1`, `p2` |
| `/api/radios`, `/api/files`, `/api/alarms`, `/api/settings`, `/api/led` | Management used by the web page |
| `POST /api/ota` | Firmware upload (header `X-OTA-Password`) |

## Project layout

```
main/                 app_main, WiFi reset task, OTA confirmation
components/board      display, touch, backlight, LVGL glue
components/audio      HTTP/file reader, Helix MP3 decoder, I2S output, beeps
components/ui         LVGL pages: home, radio, LED, alarms, timer, thermostat, settings, idle
components/net        SoftAP provisioning, SNTP, manual time
components/web        HTTP server, REST API, web page, OTA
components/alarms     alarm storage and scheduling
components/radios     radio station list (NVS)
components/settings   idle and dimming settings (NVS)
components/led        WS2812B control (NVS)
components/thermostat chronothermostat logic, schedule, panel synchronisation
components/remote     device name and MQTT client (discovery, commands)
components/bme280     BME280 driver (I2C) and periodic reading
components/media      MP3 files on the SD card
components/sdcard     SD card over SPI
tools/gen_icons.py    generates the navigation icons from Material Icons
tools/gen_env_icons.py generates the sensor and timer icons (Pillow only)
tools/gen_wiring_svg.py generates docs/wiring.svg
tools/gen_relay_svg.py generates docs/relay.svg and docs/transistor-pinout.svg
docs/                 board documentation, wiring diagrams and openHAB examples
```

See `CLAUDE.md` for memory and performance notes measured on the board.

## Licence

Navigation icons are from Google Material Icons (Apache 2.0); the sensor and timer icons are drawn by `tools/gen_env_icons.py`. No licence has been chosen yet for the project code.
