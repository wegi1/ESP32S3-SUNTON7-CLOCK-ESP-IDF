#pragma once

#include "esp_err.h"
#include <stdbool.h>
#include <stdint.h>


#define DS3231_ADDR 0x68
#define DS3231_REG_SEC 0x00
#define DS3231_REG_CTRL 0x0E
#define DS3231_REG_STATUS 0x0F

typedef struct
{
    uint8_t second;  // 0 - 59
    uint8_t minute;  // 0 - 59
    uint8_t hour;    // 0 - 23
    uint8_t weekday; // 1 - 7
    uint8_t day;     // 1 - 31
    uint8_t month;   // 1 - 12
    uint16_t year;   // np. 2026
} ds3231_time_t;

#ifdef __cplusplus
extern "C"
{
#endif

    esp_err_t ds3231_init(void);
    esp_err_t ds3231_get_time(ds3231_time_t *time);
    esp_err_t ds3231_set_time(const ds3231_time_t *time);
    bool ds3231_is_battery_low(void);

#ifdef __cplusplus
}
#endif
