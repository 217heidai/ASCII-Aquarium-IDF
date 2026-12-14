# ASCII-Aquarium-IDF

ASCII-Aquarium ported to ESP-IDF for the Waveshare ESP32-C6-LCD-1.3 board.

Upstream Arduino project: [POWER-PILL/ASCII-Aquarium](https://github.com/POWER-PILL/ASCII-Aquarium).
The Arduino C6 port lives on branch `esp32-c6-lcd-1.3` of
[217heidai/ASCII-Aquarium](https://github.com/217heidai/ASCII-Aquarium).
This repo is the ESP-IDF rewrite of that port (single source of truth going forward).

## Board

Waveshare ESP32-C6-LCD-1.3 — ESP32-C6FH4, 4 MB flash, no PSRAM, 1.3" 240x240
ST7789V2 IPS display, 4-wire SPI.

| Signal | GPIO |
|---|---|
| MOSI / MISO / SCLK | 6 / 5 / 7 |
| CS / DC / RST / BL | 14 / 15 / 21 / 22 |
| BOOT button | 9 |

## Stack

- ESP-IDF 6.1.0, LVGL 9.6.0, esp_lvgl_port 2.9.3
- `esp_lcd` ST7789 driver, RGB element order, display inversion on,
  row offset 80 at rotation 2 (mirrored)
- Partitions: No-FS 4 MB layout (NVS 20K, otadata 8K, app0/app1 1984K each,
  coredump 64K), same as Arduino `PartitionScheme=no_fs`
- Flash mode QIO (never DIO), set by `CONFIG_ESPTOOLPY_FLASHMODE_QIO` in
  `sdkconfig.defaults`. `idf.py` still passes `--flash-mode dio` to esptool
  by design: on ESP-IDF 6.1 the 2nd-stage bootloader upgrades itself to quad
  mode during init, so only the bootloader is written in dio. `sdkconfig` is
  generated and gitignored; `sdkconfig.defaults` is the only source of
  non-default Kconfig values

## Features

12 fish species, bubbles, seaweed, octopus / seahorse / snail / jellyfish /
Cthulhu, 4 background styles, dithered/smooth gradient, Auto Sky, rainbow,
light schedule, small + ASCII clocks (20 glyph sets), auto-feed, backlight
PWM, and a Wi-Fi config portal at http://192.168.4.1 with captive-portal DNS.
The AP SSID is automatic: `Aquarium-` plus the last 6 hex digits of the
board's WiFi STA MAC (e.g. `Aquarium-A1B2C3`), so each board has a distinct
name. The AP password is set on the portal (empty = open AP, WPA2 needs at
least 8 chars; changing it reboots the board after the NVS save). The portal
has four tables (Wi-Fi, weather, aquarium, device pages) in one save form:
the device-pages table also switches pages and sets 180-degree rotation and
left-right mirror. `/feed`, `/cycle-bg` and `/page` are GET endpoints.
Saving a WiFi SSID enables STA (AP+STA); the timezone is fixed to China
(UTC+8, `CST-8`) with no setting. Settings persist in NVS (namespace
`ascii-aq`, dirty-saved 1.2 s after a change); the clock is intentionally not
persisted and comes from NTP once STA Wi-Fi is connected (defaults to 12:00
after reboot).

BOOT button cycles pages: aquarium -> weather -> code rain -> creative
animations -> dynamic heart -> Lorenz attractor -> boids -> aquarium.

Weather page: Amap live weather (today only), city/adcode auto-located by
public IP (no city field on the portal), fetched over plain HTTP in a
background task that starts only once STA is connected *and* the weather
page is opened (its stack/buffer would otherwise starve AP DHCP). An Amap
Web-service key is set on the portal weather table.

## Build and flash

```sh
source ~/esp/esp-idf/export.sh
idf.py build
```

Flash the app image only, at `0x10000`, to keep NVS settings:

```sh
idf.py -p PORT app-flash
# or explicitly (equivalent, only 0x10000 is written):
esptool.py --chip esp32c6 -p PORT write_flash --flash_mode dio \
    --flash_freq 80m --flash_size 4MB 0x10000 build/aquarium-c6-idf.bin
```

`idf.py flash` writes the bootloader and partition table as well, and a
merged image at `0x0` erases NVS (0x9000 is inside the image), so settings
reset to defaults and must be reconfigured on the portal. ESP Launchpad in
Chrome with a single app image at `0x10000` is fine too.

## Notes

- The display panel behaves as RGB in this stack: `rgb_ele_order` must be
  `LCD_RGB_ELEMENT_ORDER_RGB`; BGR swaps red and blue (blue shows as red).
- The 240x240 canvas is a 115,200-byte RGB565 buffer allocated with
  `MALLOC_CAP_8BIT` (not `MALLOC_CAP_DMA`); on this no-PSRAM board the two
  regions overlap and DMA heap is tight, so keep LVGL buffers, WiFi buffers
  and network tasks small or AP DHCP starves.

## License

GPL-3.0 (see [LICENSE](LICENSE)).

The weather page (layout, weather-code map, air-quality derivation and
image assets), code-rain, creative-animation and heartbeat pages are
ported from [ClimbSnail/HoloCubic_AIO](https://github.com/ClimbSnail/HoloCubic_AIO)
(GPL-3.0); see the file headers in `main/weather*`, `main/coderain*`,
`main/ideaanim*` and `main/heartbeat*`.
