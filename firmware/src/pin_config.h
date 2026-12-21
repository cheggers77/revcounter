#pragma once

// Waveshare ESP32-S3-Touch-AMOLED-1.75 (from the board's HARDWARE_REFERENCE.md)
#define LCD_SDIO0 4
#define LCD_SDIO1 5
#define LCD_SDIO2 6
#define LCD_SDIO3 7
#define LCD_SCLK  38
#define LCD_CS    12
#define LCD_RESET 39
#define LCD_WIDTH  466
#define LCD_HEIGHT 466

#define BOOT_BUTTON 0  // external pull-up, reads LOW when pressed

// Shared onboard I2C bus (RTC PCF85063 at 0x51, touch, PMIC, IMU, ...)
#define IIC_SDA 15
#define IIC_SCL 14

// CST9217 touch controller (I2C address 0x5A, from the board's HARDWARE_REFERENCE.md)
#define TP_INT   11
#define TP_RESET 40
