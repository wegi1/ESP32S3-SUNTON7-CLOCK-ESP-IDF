#include "ds3231.h"
#include "driver/i2c_master.h"
#include "esp_log.h"
#include "pins_config.h"

static const char *TAG = "DS3231";
static i2c_master_dev_handle_t s_rtc_dev = NULL;
static bool s_osf_flag = false;

static inline uint8_t bcd_to_bin(uint8_t v)
{
    return (uint8_t)(((v >> 4) * 10U) + (v & 0x0FU));
}

static inline uint8_t bin_to_bcd(uint8_t v)
{
    return (uint8_t)(((v / 10U) << 4) | (v % 10U));
}

esp_err_t ds3231_init(void)
{
    i2c_master_bus_handle_t bus = NULL;
    if (i2c_master_get_bus_handle(RTC_I2C_PORT, &bus) != ESP_OK)
    {
        i2c_master_bus_config_t cfg = {};
        cfg.clk_source = I2C_CLK_SRC_DEFAULT;
        cfg.i2c_port = RTC_I2C_PORT;
        cfg.scl_io_num = RTC_I2C_SCL_PIN;
        cfg.sda_io_num = RTC_I2C_SDA_PIN;
        cfg.glitch_ignore_cnt = 7;
        cfg.flags.enable_internal_pullup = true;
        ESP_ERROR_CHECK(i2c_new_master_bus(&cfg, &bus));
    }

    if (s_rtc_dev == NULL)
    {
        i2c_device_config_t dev = {};
        dev.dev_addr_length = I2C_ADDR_BIT_LEN_7;
        dev.device_address = DS3231_ADDR;
        dev.scl_speed_hz = 100000;
        ESP_ERROR_CHECK(i2c_master_bus_add_device(bus, &dev, &s_rtc_dev));

        uint8_t reg_st = DS3231_REG_STATUS;
        uint8_t st = 0;
        if (i2c_master_transmit_receive(s_rtc_dev, &reg_st, 1, &st, 1, 1000) == ESP_OK)
        {
            if (st & 0x80U)
            {
                s_osf_flag = true;
                uint8_t clr[2] = {DS3231_REG_STATUS, (uint8_t)(st & ~0x80U)};
                i2c_master_transmit(s_rtc_dev, clr, 2, 1000);
            }
        }
    }

    uint8_t ctrl[2] = {DS3231_REG_CTRL, 0x00};
    esp_err_t res = i2c_master_transmit(s_rtc_dev, ctrl, 2, 1000);
    if (res == ESP_OK)
    {
        ESP_LOGI(TAG, "DS3231 gotowy.");
    }
    return res;
}

esp_err_t ds3231_get_time(ds3231_time_t *time)
{
    if (s_rtc_dev == NULL || time == NULL)
    {
        return ESP_ERR_INVALID_STATE;
    }

    uint8_t reg = DS3231_REG_SEC;
    uint8_t buf[7] = {0};
    esp_err_t res = i2c_master_transmit_receive(s_rtc_dev, &reg, 1, buf, 7, 1000);
    if (res != ESP_OK)
    {
        return res;
    }

    time->second = bcd_to_bin(buf[0] & 0x7FU);
    time->minute = bcd_to_bin(buf[1] & 0x7FU);
    time->hour = bcd_to_bin(buf[2] & 0x3FU);
    time->weekday = buf[3] & 0x07U;
    time->day = bcd_to_bin(buf[4] & 0x3FU);
    time->month = bcd_to_bin(buf[5] & 0x1FU);
    time->year = (uint16_t)(2000U + bcd_to_bin(buf[6]));
    return ESP_OK;
}

esp_err_t ds3231_set_time(const ds3231_time_t *time)
{
    if (s_rtc_dev == NULL || time == NULL)
    {
        return ESP_ERR_INVALID_STATE;
    }

    uint8_t frame[8] = {DS3231_REG_SEC,
                        bin_to_bcd(time->second),
                        bin_to_bcd(time->minute),
                        bin_to_bcd(time->hour),
                        (uint8_t)(time->weekday & 0x07U),
                        bin_to_bcd(time->day),
                        bin_to_bcd(time->month),
                        bin_to_bcd((uint8_t)(time->year % 100U))};
    return i2c_master_transmit(s_rtc_dev, frame, 8, 1000);
}

bool ds3231_is_battery_low(void)
{
    return s_osf_flag;
}
