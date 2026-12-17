idf_component_register(
    SRCS "bridge_main.c" "hub_link.c" "net.c" "remote_link.c"
    INCLUDE_DIRS "." "../../protocol"
    PRIV_REQUIRES esp_driver_uart esp_driver_gpio esp_wifi esp_netif esp_event nvs_flash mqtt json esp_timer
)
