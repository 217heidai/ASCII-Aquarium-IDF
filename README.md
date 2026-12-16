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
left-right mirror. `/feed`, `/cycle-bg`, `/page` and the read-only `/status`
and `/heap` (JSON diagnostics; `/heap` reports per-cap DMA/default/RTCRAM
free, largest block and block counts) are GET endpoints.
Saving a WiFi SSID enables STA (AP+STA); the timezone is fixed to China
(UTC+8, `CST-8`) with no setting. Settings persist in NVS (namespace
`ascii-aq`, dirty-saved 1.2 s after a change); the clock is intentionally not
persisted and comes from NTP once STA Wi-Fi is connected (defaults to 12:00
after reboot).

BOOT button cycles pages: aquarium -> weather -> code rain -> clock ->
starfield -> molecules -> cube -> heart -> Lorenz attractor -> boids ->
fireworks -> christmas tree -> aquarium.

Weather page: Amap live weather (today only), city/adcode auto-located by
public IP (no city field on the portal), fetched over plain HTTP in a
background task that starts only once STA is connected *and* the weather
page is opened (the fetch's DNS/HTTP allocations still draw DMA during
association, so the task waits until AP DHCP is done). Fetches are throttled
by a 15 min refresh / 60 s retry deadline that survives task restarts, so
reopening the page repeatedly cannot trigger a new DNS/HTTP burst each time
(it still fetches on the very first open and once the deadline expires).
A STA reconnect invalidates the IP city cache but does not reset the
deadline, so re-detection waits until the current deadline expires. An Amap
Web-service key is set on the portal weather table.

## Display pages

The BOOT button and the portal's device-pages buttons share these 12 pages;
`/page?p=<name>` switches directly (204 No Content; the buttons use
`fetch()`, so no page reload) and `/status` reports the current one.

| Page | What it shows | Based on | Preview |
|---|---|---|---|
| `aquarium` | Default page: 12 fish species, bubbles, seaweed, octopus / seahorse / snail / jellyfish / Cthulhu, 4 background styles | ASCII-Aquarium | <img src="docs/animations/aquarium.gif" width="120" alt="aquarium"> |
| `weather` | Amap live weather for today (LVGL page, not an animation) | HoloCubic_AIO | <img src="docs/animations/weather.gif" width="120" alt="weather"> |
| `coderain` | Matrix-style digital rain, 20 columns of falling ASCII | Eric Nam (public domain) / HoloCubic_AIO | <img src="docs/animations/coderain.gif" width="120" alt="code rain"> |
| `clock` | 32-frame clock-face intro, then a live dial with hour / minute / second hands | HoloCubic_AIO `idea_anim` | <img src="docs/animations/clock.gif" width="120" alt="clock"> |
| `starfield` | 100 stars flying out from the centre | HoloCubic_AIO `idea_anim` | <img src="docs/animations/starfield.gif" width="120" alt="starfield"> |
| `molecules` | 10 bouncing dots with bonds between pairs closer than 80 px | HoloCubic_AIO `idea_anim` | <img src="docs/animations/molecules.gif" width="120" alt="molecules"> |
| `cube` | Rotating 3D wireframe cube | HoloCubic_AIO `idea_anim` | <img src="docs/animations/cube.gif" width="120" alt="cube"> |
| `heart` | Dynamic heart outline built from spring-linked particles | HoloCubic_AIO `heartbeat_` | <img src="docs/animations/heart.gif" width="120" alt="heart"> |
| `lorenz` | Lorenz attractor, 1000-point fixed-point trail | xanderchinxyz/OpenGhost (MIT) | <img src="docs/animations/lorenz.gif" width="120" alt="lorenz"> |
| `boids` | Boids flocking with a static spatial grid | xanderchinxyz/OpenGhost (MIT) | <img src="docs/animations/boids.gif" width="120" alt="boids"> |
| `fireworks` | Rockets, willow trails, warm-colour bursts and secondary breaks | Adafruit / Ladyada (MIT) | <img src="docs/animations/fireworks.gif" width="120" alt="fireworks"> |
| `christmas` | Snow-frosted tree with glowing warm lamps, ornaments, a gold star, a shallow snow drift, a short exposed trunk and three-depth falling snow | Bodmer's Xmas TFT sketch (reworked) | <img src="docs/animations/christmas.gif" width="120" alt="christmas"> |

Previews are real frames, not mock-ups: `python3 tools/gifgen/make_gifs.py`
compiles the project's own page sources on the host, captures the canvas as
RGB565 and encodes 3 s at 20 fps (code rain 10 fps). Three renderers, all
sharing `tools/gifgen/stubs/` for the ESP-side services:

- The 10 `_step` pages compile `main/gfx.cpp` + `<page>.cpp` and step them
  exactly like the firmware main loop (50 ms ticks, 100 ms for code rain).
- `aquarium` compiles `gfx.cpp` + `aquarium.cpp` and drives them in
  `app_main`'s call order (clock, services, simulation, render).
- `weather` builds LVGL for the host from `managed_components/lvgl__lvgl`
  using `tools/gifgen/lvgl/lv_conf.h` (16-bit RGB565, default theme), then
  compiles `weather.cpp`, `weather_img.c` and the three fonts and captures
  the display flush. No STA or fetch task runs on the host, so the preview
  shows the page's initial labels — the clock, scrolling text and spaceman
  still animate; live values only arrive after a real Amap fetch on the
  device.

The host LVGL archive is cached under `build/gifgen/`, so only the first run
compiles the library. The `weather` renderer needs the IDF-managed component
sources in `managed_components/` (gitignored; `idf.py build` fetches them).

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

## Automated tests

The suite is stdlib-only `unittest` (`tests/test_device.py`), so no pip
install is needed. It drives the running firmware over HTTP and asserts the
page state via the read-only `/status` endpoint (current page, uptime, STA
state, DMA/RTCRAM/default heap, AP station count):

- `/status` schema and types; the portal lists a button for all 12 pages
- every page switches to itself and is reported back by `/status`
- an unknown page name falls back to `aquarium`
- rapid page switching never hangs (>3 s per switch) or reboots the device
  (uptime must not go backwards) — this is the regression for the weather
  task holding DMA and breaking the phone's web/AP reconnect
- the weather page keeps DMA headroom (`dma_free` within 1.5 KB of the
  aquarium baseline; `dma_largest >= 6000`), takes its 2 KB task stack from
  RTCRAM, and returns that RTCRAM on page close; three open/close cycles
  must not leak RTCRAM (the static task buffers are reaped by the main loop)
- animation pages (fireworks/christmas) keep DMA headroom (`dma_free` within
  1.5 KB of the aquarium baseline) — regression for "AP won't connect /
  phone gets no IP"
- `/status` is read-only; optional serial-log panic scan

```sh
tests/run_tests.sh                       # test the device already running
tests/run_tests.sh --flash               # build + app-flash, then test
tests/run_tests.sh --serial /dev/cu.usbmodem144301
AQ_HOST=192.168.3.125 python3 tests/test_device.py -v
```

`--flash` uses `app-flash` only (NVS preserved) and switches the display back
to the fireworks page. The default host is `192.168.3.125`; override with
`AQ_HOST`. The script bypasses `HTTP_PROXY`, which otherwise intercepts
device traffic with a 502. The serial check needs `pyserial` and skips
otherwise. Tests are on-device integration tests: they need a flashed,
network-connected board, not just a local build.

## Notes

- The display panel behaves as RGB in this stack: `rgb_ele_order` must be
  `LCD_RGB_ELEMENT_ORDER_RGB`; BGR swaps red and blue (blue shows as red).
- The 240x240 canvas is a 115,200-byte RGB565 buffer allocated with
  `MALLOC_CAP_8BIT` (not `MALLOC_CAP_DMA`), but on this no-PSRAM C6 every
  normal RAM heap carries `MALLOC_CAP_DMA`, so the canvas does consume DMA
  RAM. It is taken once at boot and is part of the ~12.6 KB DMA baseline.
  Per-page state (fireworks particles, christmas tree, weather response
  buffer) therefore goes to RTCRAM/LPRAM via `heap_caps_malloc_prefer`;
  leaving it in the default heap starves AP authentication and DHCP.
  Keep LVGL buffers, WiFi buffers and network task stacks small too.

## License

GPL-3.0 (see [LICENSE](LICENSE)).

The weather page (layout, weather-code map, air-quality derivation and
image assets), code-rain, clock, starfield, molecules, cube and heartbeat
pages are ported from [ClimbSnail/HoloCubic_AIO](https://github.com/ClimbSnail/HoloCubic_AIO)
(GPL-3.0); see the file headers in `main/weather*`, `main/coderain*`,
`main/clock*`, `main/starfield*`, `main/molecules*`, `main/cube*` and
`main/heartbeat*`. The fireworks page is based on Adafruit Industries'
fireworks demo (Limor Fried/Ladyada, MIT license); see `main/fireworks*`.
The Christmas tree is ported from Bodmer's "A seasonal (Xmas) TFT sketch"
(Arduino forum); see `main/christmas*`.
