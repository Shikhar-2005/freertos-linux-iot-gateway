idf_component_register(
    SRCS "remote_main.c"
    INCLUDE_DIRS "." "../../protocol"
    PRIV_REQUIRES driver esp_driver_gpio esp_wifi esp_netif esp_event nvs_flash esp_timer
)
