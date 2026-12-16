idf_component_register(
    SRCS
        "main.c"
        "ssd1327.c"
        "ws2812_bar.c"
    INCLUDE_DIRS
        "."
    REQUIRES
        esp_driver_gpio
        esp_driver_spi
        esp_driver_rmt
        esp_wifi
        esp_netif
        esp_event
        esp_http_client
        esp-tls
        mbedtls
        nvs_flash
        esp_timer
)

set(ENV_FILE "${CMAKE_CURRENT_LIST_DIR}/../.env")
if(EXISTS "${ENV_FILE}")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${ENV_FILE}")
    file(STRINGS "${ENV_FILE}" ENV_LINES ENCODING UTF-8)
    foreach(LINE IN LISTS ENV_LINES)
        string(STRIP "${LINE}" LINE)
        if(LINE AND NOT LINE MATCHES "^#")
            string(FIND "${LINE}" "=" EQ_POS)
            if(EQ_POS GREATER 0)
                string(SUBSTRING "${LINE}" 0 ${EQ_POS} KEY)
                math(EXPR VAL_START "${EQ_POS} + 1")
                string(SUBSTRING "${LINE}" ${VAL_START} -1 VAL)
                string(STRIP "${KEY}" KEY)
                string(STRIP "${VAL}" VAL)
                string(REGEX REPLACE "^\"(.*)\"$" "\\1" VAL "${VAL}")
                if(KEY MATCHES "^(WIFI_SSID|WIFI_PASS|SPOTIFY_CLIENT_ID|SPOTIFY_CLIENT_SECRET|SPOTIFY_REFRESH_TOKEN)$")
                    target_compile_definitions(${COMPONENT_LIB} PRIVATE "${KEY}=\"${VAL}\"")
                endif()
            endif()
        endif()
    endforeach()
endif()
