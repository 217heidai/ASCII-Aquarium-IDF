// Display layer: esp_lcd ST7789 panel + esp_lvgl_port + backlight PWM.
// The aquarium draws into an LVGL full-screen canvas backed by its own
// RGB565 buffer; this module owns the panel, the LVGL display and the
// backlight, and exposes the buffer through a Sprite.
#pragma once

#include <stdint.h>
#include "driver/gpio.h"
#include "gfx.h"

#define SCREEN_W 240
#define SCREEN_H 240

#define LCD_PIN_MOSI ((gpio_num_t)6)
#define LCD_PIN_MISO ((gpio_num_t)5)
#define LCD_PIN_SCLK ((gpio_num_t)7)
#define LCD_PIN_CS ((gpio_num_t)14)
#define LCD_PIN_DC ((gpio_num_t)15)
#define LCD_PIN_RST ((gpio_num_t)21)
#define LCD_PIN_BL ((gpio_num_t)22)
#define BOOT_PIN ((gpio_num_t)9)

// Initialise panel, LVGL display and backlight. Returns the sprite wrapping
// the canvas buffer (240x240 RGB565). Must be called once from app_main.
Sprite* display_init();
// Set the 180-degree flip (panel mirror). flip=false means Arduino
// rotation 2 (mirror_x + mirror_y); flip=true means no mirror.
void display_set_flip(bool flip);
// Mirror the image left-right (panel mirror_x, relative to the flip
// state). For viewing through a beam-splitter glass, which flips the
// image back. Panel-level, so it mirrors every page (aquarium, weather,
// code rain). Takes effect immediately.
void display_set_mirror_x(bool mirror);
// Set backlight duty 0..100 (LEDC PWM on GPIO22).
void display_set_backlight_duty(int duty_percent);
// Present the canvas buffer (invalidate the LVGL canvas so esp_lvgl_port
// flushes it to the panel). Called after each renderFrame().
void display_present();
// BOOT button: true on a newly debounced press (feed a pellet).
bool display_poll_boot_press(uint32_t now_ms);
