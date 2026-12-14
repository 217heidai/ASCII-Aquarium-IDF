// WiFi + web portal: AP (SSID "Aquarium-" + chip ID, automatic) at
// 192.168.4.1 with a captive portal
// (official ESP-IDF dns_server component), the esp_http_server settings page,
// STA WiFi + NTP when wifiEnabled is set in NVS.
#pragma once

#include <stdint.h>

// Start the AP, DNS responder and HTTP server (startAquariumWeb).
// Called once from app_main.
void wifi_portal_start();
// Pump the web server / DNS responder (serviceAquariumWeb).
// Called every loop iteration.
void wifi_portal_service();
// STA WiFi state machine + NTP (serviceWifi / serviceInternetTime).
// No-op while wifiEnabled is false. Called every loop iteration.
void wifi_service(uint32_t now_ms);
// True when the STA interface is connected (for the web status page).
bool wifi_sta_connected();
