/* Weather image assets ported from ClimbSnail/HoloCubic_AIO (GPL-3.0).
 * Pixel data copied verbatim from AIO's weather_image.h; descriptors are
 * re-expressed as LVGL 9 lv_image_dsc_t (stride=0: decoder auto-computes
 * the legacy stride). weaImage_map order matches AIO weather_gui.c. */
#pragma once

#include "lvgl.h"

extern const lv_image_dsc_t weather_0;
extern const lv_image_dsc_t weather_5;
extern const lv_image_dsc_t weather_9;
extern const lv_image_dsc_t weather_11;
extern const lv_image_dsc_t weather_14;
extern const lv_image_dsc_t weather_23;
extern const lv_image_dsc_t weather_25;
extern const lv_image_dsc_t weather_26;
extern const lv_image_dsc_t weather_30;
extern const lv_image_dsc_t temp;
extern const lv_image_dsc_t humi;
extern const lv_image_dsc_t man_0;
extern const lv_image_dsc_t man_1;
extern const lv_image_dsc_t man_2;
extern const lv_image_dsc_t man_3;
extern const lv_image_dsc_t man_4;
extern const lv_image_dsc_t man_5;
extern const lv_image_dsc_t man_6;
extern const lv_image_dsc_t man_7;
extern const lv_image_dsc_t man_8;
extern const lv_image_dsc_t man_9;

extern const lv_image_dsc_t * const weaImage_map[9];
extern const lv_image_dsc_t * const manImage_map[10];
