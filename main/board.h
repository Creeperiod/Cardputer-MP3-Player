// M5Stack Cardputer ADV (Stamp-S3A, ESP32-S3, 8 MB flash, no PSRAM) pin map.
// Source: docs.m5stack.com/en/core/Cardputer-Adv and M5Unified / M5Cardputer.
#pragma once
#include "driver/gpio.h"

// Internal I2C bus: ES8311 codec, TCA8418 keyboard, BMI270 IMU
#define BOARD_I2C_SDA        GPIO_NUM_8
#define BOARD_I2C_SCL        GPIO_NUM_9
#define BOARD_ES8311_ADDR    0x18
#define BOARD_TCA8418_ADDR   0x34
#define BOARD_KB_INT         GPIO_NUM_11

// I2S to ES8311 (MCLK is not wired: codec derives its clock from BCLK)
#define BOARD_I2S_BCLK       GPIO_NUM_41
#define BOARD_I2S_WS         GPIO_NUM_43
#define BOARD_I2S_DOUT       GPIO_NUM_42   // ESP -> codec DSDIN
#define BOARD_I2S_DIN        GPIO_NUM_46   // codec ASDOUT (mic), unused here

// ST7789V2 1.14" 240x135
#define BOARD_LCD_MOSI       GPIO_NUM_35
#define BOARD_LCD_SCK        GPIO_NUM_36
#define BOARD_LCD_CS         GPIO_NUM_37
#define BOARD_LCD_DC         GPIO_NUM_34
#define BOARD_LCD_RST        GPIO_NUM_33
#define BOARD_LCD_BL         GPIO_NUM_38
#define BOARD_LCD_H_RES      240
#define BOARD_LCD_V_RES      135
// Panel RAM offsets in landscape. If the picture is shifted, tweak these.
#define BOARD_LCD_X_GAP      40
#define BOARD_LCD_Y_GAP      53

// microSD (SPI mode)
#define BOARD_SD_CS          GPIO_NUM_12
#define BOARD_SD_MOSI        GPIO_NUM_14
#define BOARD_SD_MISO        GPIO_NUM_39
#define BOARD_SD_SCK         GPIO_NUM_40

#define BOARD_BTN_G0         GPIO_NUM_0
