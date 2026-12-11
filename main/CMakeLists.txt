# SET(SOURCES screens/ui_Screen1.c
#     ui.c
#     ui_helpers.c)

# add_library(ui ${SOURCES})

file(GLOB_RECURSE SOURCES_C *.c)
file(GLOB_RECURSE SOURCES_CPP *.cpp)

idf_component_register(
    SRCS ${SOURCES_C} ${SOURCES_CPP}
    INCLUDE_DIRS
        "."
        "fonts"
    REQUIRES
        touch
        driver
        esp_lcd
        esp_mm
        esp_timer
        nvs_flash
        spiffs
        esp_wifi
        esp_netif
        esp_event
        lwip
        esp_http_server
        esp_http_client
        app_update
        esp_new_jpeg
)
add_custom_target(force_app_desc_rebuild ALL
    COMMAND ${CMAKE_COMMAND} -E touch "${IDF_PATH}/components/esp_app_format/esp_app_desc.c"
)
add_dependencies(__idf_esp_app_format force_app_desc_rebuild)
spiffs_create_partition_image(storage "${CMAKE_CURRENT_LIST_DIR}/../FOTOS" FLASH_IN_PROJECT)

