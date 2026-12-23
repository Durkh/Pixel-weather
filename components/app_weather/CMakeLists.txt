idf_component_register(SRCS "src/pw_cache.c" "src/pw_forecast.c" "src/pw_geo.c" "src/pw_http.c"
    "src/pw_json.c" "src/pw_parse.c" "src/pw_state.c" "src/pw_time.c"
    "src/pw_scheduler.c" "src/pw_scheduler_task.c"
    INCLUDE_DIRS "include"
    REQUIRES esp_common app_settings
    PRIV_REQUIRES esp_http_client mbedtls nvs_flash esp_timer freertos)