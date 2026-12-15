// Host stub: only the fields/functions weather.cpp's httpGet() uses.
// Never called by the renderer (wifi_sta_connected() stays false).
#pragma once
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

typedef enum {
    HTTP_EVENT_ON_DATA,
} esp_http_client_event_id_t;

typedef struct {
    esp_http_client_event_id_t event_id;
    void* user_data;
    char* data;
    int data_len;
} esp_http_client_event_t;

typedef esp_err_t (*http_event_handle_cb)(esp_http_client_event_t*);

typedef struct {
    const char* url;
    int timeout_ms;
    int buffer_size;
    http_event_handle_cb event_handler;
    void* user_data;
} esp_http_client_config_t;

typedef void* esp_http_client_handle_t;

static inline esp_http_client_handle_t esp_http_client_init(
    const esp_http_client_config_t* cfg) { (void)cfg; return (void*)1; }
static inline esp_err_t esp_http_client_perform(esp_http_client_handle_t c) {
    (void)c; return ESP_FAIL;
}
static inline int esp_http_client_get_status_code(esp_http_client_handle_t c) {
    (void)c; return 0;
}
static inline esp_err_t esp_http_client_cleanup(esp_http_client_handle_t c) {
    (void)c; return ESP_OK;
}
