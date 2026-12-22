idf_component_register(SRCS "src/app_orientation.c" "src/pw_orientation_logic.c"
    INCLUDE_DIRS "include"
    REQUIRES esp_common
    PRIV_REQUIRES esp-mosaico-bsp freertos log)