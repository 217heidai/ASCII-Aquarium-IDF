idf_component_register(SRCS "app_main.cpp"
                            "gfx.cpp"
                            "display.cpp"
                            "settings.cpp"
                            "aquarium.cpp"
                            "wifi_portal.cpp"
                    INCLUDE_DIRS "."
                    REQUIRES esp_lcd esp_wifi esp_netif nvs_flash esp_http_server
                             esp_timer driver lwip esp_driver_ledc esp_driver_gpio)
