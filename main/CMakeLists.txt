idf_component_register(
    SRCS "main.c" "i2c_bus.c" "es8311.c" "audio_out.c" "keyboard.c"
         "display.c" "sdcard.c" "player.c" "ui.c" "art.c" "eq.c" "settings.c" "battery.c" "meta.c"
    INCLUDE_DIRS "."
    REQUIRES esp_driver_i2c esp_driver_i2s esp_driver_spi esp_driver_gpio
             esp_driver_sdspi esp_lcd fatfs vfs sdmmc esp_timer esp_rom
             esp_driver_usb_serial_jtag nvs_flash esp_adc)
