idf_component_register(
    SRCS "lcd.c"
    INCLUDE_DIRS "."
    PRIV_REQUIRES esp_lcd esp_driver_spi esp_driver_ledc esp_driver_gpio
)
