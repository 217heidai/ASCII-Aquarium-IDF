/* Minimal host LVGL config for the offline weather-page renderer.
 * Everything not set here falls back to lv_conf_internal.h defaults.
 * Must match the device: 16-bit RGB565, default theme, no OS. */
#pragma once
#define LV_CONF_H 1

#define LV_COLOR_DEPTH 16
#define LV_USE_OS LV_OS_NONE
#define LV_USE_STDLIB_MALLOC  LV_STDLIB_CLIB
#define LV_USE_STDLIB_STRING  LV_STDLIB_CLIB
#define LV_USE_STDLIB_SPRINTF LV_STDLIB_CLIB

#define LV_USE_LOG 0
#define LV_USE_ASSERT_MALLOC 0
#define LV_USE_ASSERT_OBJ 0

#define LV_USE_DRAW_SW 1
#define LV_DRAW_SW_COMPLEX 1
#define LV_USE_THEME_DEFAULT 1
#define LV_USE_LABEL 1
#define LV_USE_IMAGE 1
#define LV_USE_BAR 1
#define LV_USE_BTN 1
#define LV_USE_ANIMIMG 0
#define LV_USE_CANVAS 0
#define LV_USE_IMGFONT 0

#define LV_FONT_MONTSERRAT_14 1
#define LV_USE_FONT_COMPRESSED 0
#define LV_DEF_REFR_PERIOD 33
