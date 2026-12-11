#pragma once

// Rozdzielczość matrycy SUNTON 7"
#define LCD_H_RES 800
#define LCD_V_RES 480

// Podświetlenie LCD (PWM)
#define LCD_LED GPIO_NUM_2

// Magistrala I2C0 (wspólna dla dotyku GT911 i zegara DS3231)
#define TOUCH_I2C_PORT I2C_NUM_0
#define TOUCH_I2C_SDA_PIN GPIO_NUM_19
#define TOUCH_I2C_SCL_PIN GPIO_NUM_20
#define TOUCH_RST_PIN GPIO_NUM_NC
#define TOUCH_INT_PIN GPIO_NUM_NC

#define TP_I2C_SDA GPIO_NUM_19
#define TP_I2C_SCL GPIO_NUM_20
#define TP_RST GPIO_NUM_NC
#define TP_INT GPIO_NUM_NC

// Magistrala I2C1 dla zewnętrznego zegara DS3231
#define RTC_I2C_PORT I2C_NUM_1
#define RTC_I2C_SDA_PIN GPIO_NUM_17
#define RTC_I2C_SCL_PIN GPIO_NUM_18
