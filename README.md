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

## Features

12 fish species, bubbles, seaweed, octopus / seahorse / snail / jellyfish /
Cthulhu, 4 background styles, dithered/smooth gradient, Auto Sky, rainbow,
light schedule, small + ASCII clocks (20 glyph sets), auto-feed, BOOT-button
feed, backlight PWM, and a Wi-Fi config portal (AP `Aquarium-C6`,
http://192.168.4.1) with captive-portal DNS. Settings persist in NVS
(namespace `ascii-aq`); the clock is intentionally not persisted and is
expected to come from NTP once STA Wi-Fi is enabled.

## Build and flash

```sh
source ~/esp/esp-idf/export.sh
idf.py build
idf.py merge-bin -o /tmp/aquarium-c6-idf-merged.bin
```

Flash the merged image at `0x0` (e.g. via ESP Launchpad in Chrome).
Note: flashing the merged image erases NVS (0x9000 is inside the image), so
settings reset to defaults and must be reconfigured on the portal.

## Notes

- The display panel behaves as RGB in this stack: `rgb_ele_order` must be
  `LCD_RGB_ELEMENT_ORDER_RGB`; BGR swaps red and blue (blue shows as red).
- Weather / Bilibili / EFC UI are not implemented yet (pending Amap key,
  Bilibili UID, and AP/STA decisions).
