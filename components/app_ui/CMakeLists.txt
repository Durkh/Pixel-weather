idf_component_register(SRCS "src/app_weather_ui.c" "src/pw_wifi_connect.c"
    INCLUDE_DIRS "include"
    PRIV_REQUIRES app_display app_network app_settings app_weather
        esp-gsp esp_mosaico_app_recovery freertos log mbedtls)

include("${MOSAICO_UTILS_ROOT}/mosaico-tools/cmake/gsp_bundle.cmake")
mosaico_gsp_add_ui_bundle(${COMPONENT_LIB} "ui/main.json")

# The skyline frame blob is embedded in app firmware rodata (target_add_binary_data);
# the controller copies each frame into GSP through esp_gsp_set_image().
target_add_binary_data(${COMPONENT_LIB} "assets/skyline/frames.bin" TEXT)

# The forecast icon blob (tools/build_icons.py) follows the same pattern: one
# 24x24 PNG per hourly/multi-day row image bind, submitted by the controller.
target_add_binary_data(${COMPONENT_LIB} "assets/icons/icons.bin" TEXT)