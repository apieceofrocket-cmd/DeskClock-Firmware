idf_component_register(
    SRCS "main.c" "ble.c" "media.c" "settings.c" "font.c" "ui.c" "face.c" "notify.c" "lyrics.c"
    INCLUDE_DIRS "."
    PRIV_REQUIRES board bt nvs_flash esp_partition esp_timer esp_hw_support
)

# The rest of the firmware is built for size (sdkconfig.defaults). The drawing code runs every
# frame, so it stays fast: -O2 here and for the LCD driver.
target_compile_options(${COMPONENT_LIB} PRIVATE -O2)
idf_component_get_property(board_lib board COMPONENT_LIB)
target_compile_options(${board_lib} PRIVATE -O2)
# The system's info logs are left out of the build (CONFIG_LOG_MAXIMUM_LEVEL = warnings); the
# clock's own info lines stay (app_main turns them on).
target_compile_definitions(${COMPONENT_LIB} PRIVATE LOG_LOCAL_LEVEL=ESP_LOG_INFO)

# The flash command also writes the font pack into the "font" partition.
esptool_py_flash_to_partition(flash "font" "${CMAKE_CURRENT_LIST_DIR}/../font/font.bin")
