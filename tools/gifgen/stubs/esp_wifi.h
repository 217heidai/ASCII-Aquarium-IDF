// Host stub: weather.cpp only reads the AP station list for its DHCP log.
#pragma once
#include "esp_err.h"

typedef struct { int num; } wifi_sta_list_t;
static inline esp_err_t esp_wifi_ap_get_sta_list(wifi_sta_list_t* l) {
    l->num = 0; return ESP_FAIL;
}
