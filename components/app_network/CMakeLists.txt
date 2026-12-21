idf_component_register(SRCS "src/pw_net.c"
    INCLUDE_DIRS "include"
    PRIV_REQUIRES esp_event esp_netif esp_wifi esp_timer lwip log)