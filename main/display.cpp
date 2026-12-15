// Display: esp_lcd ST7789 panel + esp_lvgl_port + backlight PWM + BOOT.
// The aquarium draws into a full-screen LVGL canvas backed by its own
// RGB565 buffer; this module owns the panel, the LVGL display and the
// backlight. Rotation is done with the panel MADCTL mirror (same as the
// Arduino TFT_eSPI rotation): flip=false means Arduino rotation 2
// (mirror_x + mirror_y), flip=true means rotation 0 (no mirror).
#include "display.h"
#include "settings.h"
#include "c6_log.h"

#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_st7789.h"
#include "esp_lvgl_port.h"
#include "driver/spi_master.h"
#include "driver/ledc.h"
#include "driver/gpio.h"
#include "esp_timer.h"
#include "esp_log.h"
#include "lvgl.h"

#define LCD_HOST SPI2_HOST
#define LCD_PIXEL_CLOCK_HZ (80 * 1000 * 1000)  // fix20: 40 -> 80 MHz, flush ~23 -> ~12 ms; if the screen garbles, revert to 40 MHz

static esp_lcd_panel_handle_t s_panel = nullptr;
static lv_obj_t* s_canvas = nullptr;
static uint16_t* s_canvas_buf = nullptr;
static Sprite* s_sprite = nullptr;
static bool s_boot_stable_pressed = false;
static bool s_boot_last_raw = true;  // BOOT is active low; idle = high
static uint32_t s_boot_change_ms = 0;

Sprite* display_init() {
    // ---- SPI bus ----
    spi_bus_config_t buscfg = {};
    buscfg.mosi_io_num = LCD_PIN_MOSI;
    buscfg.miso_io_num = LCD_PIN_MISO;
    buscfg.sclk_io_num = LCD_PIN_SCLK;
    buscfg.quadwp_io_num = -1;
    buscfg.quadhd_io_num = -1;
    buscfg.max_transfer_sz = SCREEN_W * SCREEN_H * 2 + 8;
    ESP_ERROR_CHECK(spi_bus_initialize(LCD_HOST, &buscfg, SPI_DMA_CH_AUTO));

    // ---- Panel IO ----
    esp_lcd_panel_io_handle_t io_handle = nullptr;
    esp_lcd_panel_io_spi_config_t io_config = {};
    io_config.dc_gpio_num = LCD_PIN_DC;
    io_config.cs_gpio_num = LCD_PIN_CS;
    io_config.pclk_hz = LCD_PIXEL_CLOCK_HZ;
    io_config.lcd_cmd_bits = 8;
    io_config.lcd_param_bits = 8;
    io_config.spi_mode = 0;
    io_config.trans_queue_depth = 10;
    ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)LCD_HOST,
                                             &io_config, &io_handle));

    // ---- ST7789 panel (RGB order: BGR swaps R/B on this panel, blue shows red) ----
    esp_lcd_panel_dev_config_t panel_config = {};
    panel_config.reset_gpio_num = LCD_PIN_RST;
    panel_config.rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB;
    panel_config.bits_per_pixel = 16;
    ESP_ERROR_CHECK(esp_lcd_new_panel_st7789(io_handle, &panel_config, &s_panel));
    ESP_ERROR_CHECK(esp_lcd_panel_reset(s_panel));
    ESP_ERROR_CHECK(esp_lcd_panel_init(s_panel));
    // This panel needs display inversion (INVON): TFT_eSPI's ST7789 init
    // sends INVON and the Waveshare vendor demo sends 0x21, but the IDF
    // ST7789 driver does not. Without it colors are inverted (green
    // seaweed shows magenta, black background shows white).
    ESP_ERROR_CHECK(esp_lcd_panel_invert_color(s_panel, true));
    ESP_ERROR_CHECK(esp_lcd_panel_disp_on_off(s_panel, true));

    // ---- LVGL ----
    lvgl_port_cfg_t lvgl_cfg = ESP_LVGL_PORT_INIT_CONFIG();
    ESP_ERROR_CHECK(lvgl_port_init(&lvgl_cfg));

    lvgl_port_display_cfg_t disp_cfg = {};
    disp_cfg.io_handle = io_handle;
    disp_cfg.panel_handle = s_panel;
    // 20 lines (9600 B DMA). fix24 cut this to 10 for DMA headroom,
    // but that costs fps and the user asked for a fix that doesn't.
    // fix25 restores 20 and frees the DMA elsewhere instead: WiFi's
    // static RX buffers were cut, and the weather response buffer plus
    // the animation pages' state now prefer RTCRAM (LPRAM) — on the C6
    // it is the only heap type without the DMA cap. Baseline DMA
    // ~12.6 KB, and the fetch is still gated on AP stations (see
    // weather.cpp), so DHCP keeps its window.
    disp_cfg.buffer_size = SCREEN_W * 20;
    disp_cfg.double_buffer = false;
    disp_cfg.hres = SCREEN_W;
    disp_cfg.vres = SCREEN_H;
    disp_cfg.monochrome = false;
    disp_cfg.color_format = LV_COLOR_FORMAT_RGB565;
    disp_cfg.rotation.swap_xy = false;
    disp_cfg.rotation.mirror_x = false;
    disp_cfg.rotation.mirror_y = false;
    disp_cfg.flags.buff_dma = true;
    disp_cfg.flags.buff_spiram = false;
    disp_cfg.flags.sw_rotate = false;
    disp_cfg.flags.swap_bytes = true;  // panel expects MSB-first RGB565
    disp_cfg.flags.full_refresh = false;
    disp_cfg.flags.direct_mode = false;
    lv_display_t* disp = lvgl_port_add_disp(&disp_cfg);
    (void)disp;

    // ---- Full-screen canvas backed by our own RGB565 buffer ----
    // CPU-only: LVGL copies it into the small DMA draw buffer, which is
    // what goes out via SPI DMA. MALLOC_CAP_8BIT does NOT avoid DMA here:
    // on the C6 every normal RAM heap carries MALLOC_CAP_DMA (see
    // components/heap/port/esp32c6/memory_layout.c). This 115 KB is taken
    // once at boot, so it is already baked into the ~12.6 KB DMA baseline;
    // what keeps the AP alive is the reduced WiFi buffer counts in
    // wifi_init_config_t and moving per-page state to RTCRAM (LPRAM).
    s_canvas_buf = (uint16_t*)heap_caps_malloc(SCREEN_W * SCREEN_H * 2,
                                               MALLOC_CAP_8BIT);
    assert(s_canvas_buf);
    memset(s_canvas_buf, 0, SCREEN_W * SCREEN_H * 2);

    lvgl_port_lock(0);
    lv_obj_set_style_bg_color(lv_scr_act(), lv_color_black(), 0);
    s_canvas = lv_canvas_create(lv_scr_act());
    lv_canvas_set_buffer(s_canvas, s_canvas_buf, SCREEN_W, SCREEN_H,
                         LV_COLOR_FORMAT_RGB565);
    lv_obj_set_size(s_canvas, SCREEN_W, SCREEN_H);
    lv_obj_set_pos(s_canvas, 0, 0);
    lvgl_port_unlock();

    static Sprite sprite(s_canvas_buf, SCREEN_W, SCREEN_H);
    s_sprite = &sprite;

    // ---- Backlight PWM (GPIO22, LEDC, 5 kHz) ----
    ledc_timer_config_t timer_cfg = {};
    timer_cfg.speed_mode = LEDC_LOW_SPEED_MODE;
    timer_cfg.timer_num = LEDC_TIMER_0;
    timer_cfg.duty_resolution = LEDC_TIMER_13_BIT;
    timer_cfg.freq_hz = 5000;
    timer_cfg.clk_cfg = LEDC_AUTO_CLK;
    ESP_ERROR_CHECK(ledc_timer_config(&timer_cfg));
    ledc_channel_config_t ch_cfg = {};
    ch_cfg.gpio_num = LCD_PIN_BL;
    ch_cfg.speed_mode = LEDC_LOW_SPEED_MODE;
    ch_cfg.channel = LEDC_CHANNEL_0;
    ch_cfg.timer_sel = LEDC_TIMER_0;
    ch_cfg.duty = 0;
    ch_cfg.hpoint = 0;
    ESP_ERROR_CHECK(ledc_channel_config(&ch_cfg));
    display_set_backlight_duty(g_settings.lcdBacklightBrightness);

    // ---- BOOT button (GPIO9, active low) ----
    gpio_config_t boot_cfg = {};
    boot_cfg.pin_bit_mask = (1ULL << BOOT_PIN);
    boot_cfg.mode = GPIO_MODE_INPUT;
    boot_cfg.pull_up_en = GPIO_PULLUP_ENABLE;
    boot_cfg.pull_down_en = GPIO_PULLDOWN_DISABLE;
    boot_cfg.intr_type = GPIO_INTR_DISABLE;
    ESP_ERROR_CHECK(gpio_config(&boot_cfg));

    // ---- Initial flip from NVS ----
    display_set_flip(g_settings.displayFlip180);
    display_set_mirror_x(g_settings.displayMirrorX);

    C6_LOG("display init ok (LVGL 9, ST7789 BGR, 240x240)");
    return s_sprite;
}

static bool s_flip180 = false;
static bool s_mirror_x = false;

static void apply_orientation() {
    if (!s_panel) return;
    // flip=false -> Arduino rotation 2 (mirror both axes);
    // flip=true  -> Arduino rotation 0 (no mirror).
    bool mirror = !s_flip180;
    // Mirror X is relative to the flip state: it flips the image
    // left-right as currently shown. mirror_y and the row offset follow
    // the flip only.
    esp_lcd_panel_mirror(s_panel, mirror ^ s_mirror_x, mirror);
    // Row offset follows the mirror: the ST7789 is a 240x320 controller
    // but this panel is 240x240. TFT_eSPI uses rowstart=80 for rotation 2
    // (mirrored) and rowstart=0 for rotation 0. Without it the image is
    // shifted/clipped instead of fullscreen.
    esp_lcd_panel_set_gap(s_panel, 0, mirror ? 80 : 0);
    if (s_canvas) {
        lvgl_port_lock(0);
        lv_obj_invalidate(s_canvas);
        lvgl_port_unlock();
    }
}

void display_set_flip(bool flip) {
    s_flip180 = flip;
    apply_orientation();
}

void display_set_mirror_x(bool mirror) {
    s_mirror_x = mirror;
    apply_orientation();
}

void display_set_backlight_duty(int duty_percent) {
    if (duty_percent < 0) duty_percent = 0;
    if (duty_percent > 100) duty_percent = 100;
    uint32_t duty = (uint32_t)duty_percent * ((1 << 13) - 1) / 100;
    ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, duty);
    ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
}

void display_present() {
    if (!s_canvas) return;
    lvgl_port_lock(0);
    lv_obj_invalidate(s_canvas);
    lvgl_port_unlock();
}

bool display_poll_boot_press(uint32_t now_ms) {
    bool raw = gpio_get_level((gpio_num_t)BOOT_PIN) == 0;  // pressed = low
    if (raw != s_boot_last_raw) {
        s_boot_last_raw = raw;
        s_boot_change_ms = now_ms;
    }
    // Debounce 180 ms (same as the sketch's serviceBootButton).
    if (now_ms - s_boot_change_ms < 180) return false;
    if (raw && !s_boot_stable_pressed) {
        s_boot_stable_pressed = true;
        return true;  // newly debounced press
    }
    if (!raw) s_boot_stable_pressed = false;
    return false;
}
