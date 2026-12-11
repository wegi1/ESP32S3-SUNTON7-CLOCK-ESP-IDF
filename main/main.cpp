/*
 * SPDX-FileCopyrightText: 2022-2024 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "RTC.hpp"
#include "boldfonts.h"
#include "driver/gpio.h"
#include "esp_attr.h"
#include "esp_err.h"
#include "esp_heap_caps.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_rgb.h"
#include "esp_log.h"
#include "fonty.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "gt911_touch.h"
#include "i2c_gatekeeper.h"
#include "pins_config.h"
#include "renderer.hpp"
#include "wifi_ntp.hpp"
#include <sys/time.h>
#include <time.h>

//===================================================================

/* LCD size */
#define EXAMPLE_LCD_H_RES (800)
#define EXAMPLE_LCD_V_RES (480)

/* LCD settings */

#define EXAMPLE_LCD_RGB_BOUNCE_BUFFER_MODE (1)
#define EXAMPLE_LCD_RGB_BUFFER_NUMS (2)
#define EXAMPLE_LCD_RGB_BOUNCE_BUFFER_HEIGHT (10)

/* LCD pins */
#define EXAMPLE_LCD_GPIO_VSYNC (GPIO_NUM_40)
#define EXAMPLE_LCD_GPIO_HSYNC (GPIO_NUM_39)
#define EXAMPLE_LCD_GPIO_DE (GPIO_NUM_41)
#define EXAMPLE_LCD_GPIO_PCLK (GPIO_NUM_42)
#define EXAMPLE_LCD_GPIO_DISP (GPIO_NUM_NC)

// 🔵 BLUE CHANNEL (Sunton B0 - B4)
#define EXAMPLE_LCD_GPIO_DATA0 (GPIO_NUM_15) // B0 (lowest)
#define EXAMPLE_LCD_GPIO_DATA1 (GPIO_NUM_7)  // B1
#define EXAMPLE_LCD_GPIO_DATA2 (GPIO_NUM_6)  // B2
#define EXAMPLE_LCD_GPIO_DATA3 (GPIO_NUM_5)  // B3
#define EXAMPLE_LCD_GPIO_DATA4 (GPIO_NUM_4)  // B4 (highest)

// 🟢 GREEN CHANNEL (Sunton G0 - G5)
#define EXAMPLE_LCD_GPIO_DATA5 (GPIO_NUM_9)  // G0 (lowest)
#define EXAMPLE_LCD_GPIO_DATA6 (GPIO_NUM_46) // G1
#define EXAMPLE_LCD_GPIO_DATA7 (GPIO_NUM_3)  // G2
#define EXAMPLE_LCD_GPIO_DATA8 (GPIO_NUM_8)  // G3
#define EXAMPLE_LCD_GPIO_DATA9 (GPIO_NUM_16) // G4
#define EXAMPLE_LCD_GPIO_DATA10 (GPIO_NUM_1) // G5 (highest)

// 🔴 RED CHANNEL (Sunton R0 - R4)
#define EXAMPLE_LCD_GPIO_DATA11 (GPIO_NUM_14) // R0 (lowest)
#define EXAMPLE_LCD_GPIO_DATA12 (GPIO_NUM_21) // R1
#define EXAMPLE_LCD_GPIO_DATA13 (GPIO_NUM_47) // R2
#define EXAMPLE_LCD_GPIO_DATA14 (GPIO_NUM_48) // R3
#define EXAMPLE_LCD_GPIO_DATA15 (GPIO_NUM_45) // R4 (highest)

#define GPIO_LCD_BL (GPIO_NUM_2)

/* Touch settings */
#define EXAMPLE_TOUCH_I2C_NUM (0)
#define EXAMPLE_TOUCH_I2C_CLK_HZ (400000)

/* LCD touch pins */
#define EXAMPLE_TOUCH_I2C_SCL (GPIO_NUM_20)
#define EXAMPLE_TOUCH_I2C_SDA (GPIO_NUM_19)

//===================================================================
extern SemaphoreHandle_t fb_mutex;
extern uint16_t *back_buffer;
extern volatile uint8_t active_fb_idx;
extern volatile uint8_t BRIGHTNESS;
extern volatile uint8_t BRIGHTNESS_NIGHT;
uint16_t *fbs[2] = {NULL, NULL};
extern uint8_t *jpg_scratch_buf;

//===================================================================

/* LCD IO and panel */
esp_lcd_panel_handle_t lcd_panel = NULL;
gt911_touch touch(TP_I2C_SDA, TP_I2C_SCL, TP_RST, TP_INT);

//===================================================================
SemaphoreHandle_t vsync_sem = NULL;

static bool IRAM_ATTR on_vsync_cb(esp_lcd_panel_handle_t panel, const esp_lcd_rgb_panel_event_data_t *edata,
                                  void *user_ctx)
{
    BaseType_t high_task_awoken = pdFALSE;
    if (vsync_sem)
    {
        xSemaphoreGiveFromISR(vsync_sem, &high_task_awoken);
    }
    return (high_task_awoken == pdTRUE);
}
//===================================================================
void print_free_ram(void)
{
    // Całkowity wolny wewnętrzny SRAM (z którego korzysta DMA i stosy)
    size_t free_internal = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    // Największy ciągły blok w wewnętrznym SRAM (ważne przy dużych buforach DMA!)
    size_t largest_internal = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    // Wolny zewnętrzny PSRAM
    size_t free_psram = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);

    ESP_LOGI("[RAM - INFO]", "Wolny wewnetrzny SRAM: %u bajtow (~%u KB)", free_internal, free_internal / 1024);
    ESP_LOGI("[RAM - INFO]", "Najwiekszy ciagly blok SRAM: %u bajtow", largest_internal);
    ESP_LOGI("[RAM - INFO]", "Wolny PSRAM: %u bajtow (~%.2f MB)", free_psram, free_psram / (1024.0 * 1024.0));
}
//===================================================================
static esp_err_t app_lcd_init(void)
{
    esp_lcd_rgb_panel_event_callbacks_t cbs = {};
    esp_lcd_rgb_panel_config_t panel_conf = {};
    panel_conf.clk_src = LCD_CLK_SRC_DEFAULT;
    panel_conf.timings.pclk_hz = 15 * 1000 * 1000;
    panel_conf.timings.h_res = EXAMPLE_LCD_H_RES;
    panel_conf.timings.v_res = EXAMPLE_LCD_V_RES;
    panel_conf.timings.hsync_pulse_width = 48;
    panel_conf.timings.hsync_back_porch = 40;
    panel_conf.timings.hsync_front_porch = 88;
    panel_conf.timings.vsync_pulse_width = 6;
    panel_conf.timings.vsync_back_porch = 26;
    panel_conf.timings.vsync_front_porch = 30;
    panel_conf.timings.flags.pclk_active_neg = true;
    panel_conf.data_width = 16;
    panel_conf.bits_per_pixel = 16;
    panel_conf.num_fbs = EXAMPLE_LCD_RGB_BUFFER_NUMS;
    panel_conf.bounce_buffer_size_px = EXAMPLE_LCD_H_RES * EXAMPLE_LCD_RGB_BOUNCE_BUFFER_HEIGHT;
    panel_conf.num_fbs = EXAMPLE_LCD_RGB_BUFFER_NUMS;
    panel_conf.bounce_buffer_size_px = EXAMPLE_LCD_H_RES * EXAMPLE_LCD_RGB_BOUNCE_BUFFER_HEIGHT;
    panel_conf.hsync_gpio_num = EXAMPLE_LCD_GPIO_HSYNC;
    panel_conf.hsync_gpio_num = EXAMPLE_LCD_GPIO_HSYNC;
    panel_conf.vsync_gpio_num = EXAMPLE_LCD_GPIO_VSYNC;
    panel_conf.de_gpio_num = EXAMPLE_LCD_GPIO_DE;
    panel_conf.pclk_gpio_num = EXAMPLE_LCD_GPIO_PCLK;
    panel_conf.disp_gpio_num = EXAMPLE_LCD_GPIO_DISP;
    panel_conf.flags.fb_in_psram = true;
    const int pins[16] = {15, 7, 6, 5, 4, 9, 46, 3, 8, 16, 1, 14, 21, 47, 48, 45};
    for (int i = 0; i < 16; i++)
    {
        panel_conf.data_gpio_nums[i] = pins[i];
    }
    ESP_ERROR_CHECK(esp_lcd_new_rgb_panel(&panel_conf, &lcd_panel));
    ESP_ERROR_CHECK(esp_lcd_panel_reset(lcd_panel));
    vsync_sem = xSemaphoreCreateBinary();
    cbs.on_vsync = on_vsync_cb;
    ESP_ERROR_CHECK(esp_lcd_rgb_panel_register_event_callbacks(lcd_panel, &cbs, NULL));
    ESP_ERROR_CHECK(esp_lcd_panel_init(lcd_panel));
    return ESP_OK;
}

//===================================================================

//===================================================================================================================

//-----------------
extern "C" void app_main(void)
{
    print_free_ram();
    init_NVS_system();
    BRIGHTNESS = load_brightness_from_NVS(&BRIGHTNESS_NIGHT);
    init_spiffs_storage();
    load_location_prefs_from_NVS();
    init_lcd_backlight_pwm(2);
    set_brightness(BRIGHTNESS);

    ESP_ERROR_CHECK(app_lcd_init());

    if (!init_renderer_scratchpad(digital_7_ttf, SourceCodePro_Bold_ttf))
    {
        printf("[CRITICAL ERROR] Brak pamieci PSRAM dla renderera!\n");
        return;
    }
    touch.begin();
    ds3231_init();
    fb_mutex = xSemaphoreCreateMutex();
    ESP_ERROR_CHECK(esp_lcd_rgb_panel_get_frame_buffer(lcd_panel, 2, (void **)&fbs[0], (void **)&fbs[1]));
    back_buffer = fbs[1 - active_fb_idx];
    jpg_scratch_buf = (uint8_t *)heap_caps_aligned_alloc(64, 1024 * 1024, MALLOC_CAP_SPIRAM);
    if (!jpg_scratch_buf)
        return;
    safe_clear_screen(fbs[0], 0x0000);
    safe_clear_screen(fbs[1], 0x0000);
    print_free_ram();
    init_RTC_subsystem();
    print_free_ram();
    sync_internal_rtc_with_ds3231();

    while (1)
    {
        print_RTC();
        vTaskDelay(pdMS_TO_TICKS(50));
    }
}
//============================================
void nothing_to_do(void)
{
    __asm__ volatile("nop");
}
//============================================
//-------------------

//-------------------------------------------------
