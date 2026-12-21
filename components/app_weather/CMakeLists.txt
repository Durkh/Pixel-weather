idf_component_register(SRCS "src/pw_cache.c" "src/pw_forecast.c" "src/pw_geo.c" "src/pw_http.c"
    "src/pw_json.c" "src/pw_parse.c" "src/pw_state.c"
    INCLUDE_DIRS "include"
    REQUIRES esp_common
    PRIV_REQUIRES app_settings esp_http_client nvs_flash)