#include "RTC.hpp"
#include "driver/ledc.h"
#include "ds3231.h"
#include "esp_cache.h"
#include "esp_jpeg_dec.h"
#include "esp_lcd_panel_ops.h"
#include "esp_log.h"
#include "esp_spiffs.h"
#include "esp_timer.h"
#include "fonty.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "i2c_gatekeeper.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "pins_config.h"
#include "renderer.hpp"
#include "vectordotsball.hpp"
#include "web_manager.h"
#include "wifi_ntp.hpp"
#include "wifi_portal.hpp"
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>

#include "bat_full_90x40.h"
#include "bat_low_94x54.h"
#include "ntp_off_104x59.h"
#include "ntp_on_100x55.h"
#include "wifi_off_44x44.h"
#include "wifi_on_44x44.h"
#include <math.h>

//===================================================================

//===================================================================
// Skonfigurujmy parametry PWM dla pinu GPIO 2
#define BL_LEDC_TIMER LEDC_TIMER_0
#define BL_LEDC_MODE LEDC_LOW_SPEED_MODE
#define BL_LEDC_CHANNEL LEDC_CHANNEL_0
#define BL_LEDC_DUTY_RES LEDC_TIMER_8_BIT // Zakres regulacji 0 - 255
#define BL_LEDC_FREQUENCY 5000            // 5 kHz (brak migotania)
//===================================================================
volatile uint8_t BRIGHTNESS = 50; // Domyślna jasność użytkownika
volatile uint8_t BRIGHTNESS_NIGHT = 30;
static uint8_t saved_brightness = 100;
volatile bool ntp_read = false;
volatile bool temp_read = false;
volatile float g_outdoor_temp = -999.0f;
volatile bool try_ntp = false;
volatile bool try_temp = false;

// Zmienne stanu ekranu i dotyku (używane przez vectordotsball.cpp i menu)
SemaphoreHandle_t fb_mutex = NULL;
QueueHandle_t g_i2c_queue = NULL;
TaskHandle_t hTaskHardwareTouchDriver = NULL;
TaskHandle_t hTaskDisableColon = NULL;
TaskHandle_t hTaskTouch = NULL;
TaskHandle_t hTaskMenuEngine = NULL;

static int old_seconds = 111;
static struct tm dane_czasu;
static time_t sekundy_epoch;

volatile bool is_editing_time = false;
extern gt911_touch touch;
extern esp_lcd_panel_handle_t lcd_panel;
extern SemaphoreHandle_t vsync_sem;
extern uint16_t *fbs[2]; // Bufory ramki (framebuffer) dla wyświetlacza
uint8_t *jpg_scratch_buf = nullptr;

volatile uint8_t active_fb_idx = 0;
uint16_t *back_buffer = NULL;

volatile bool global_is_touched = false;
volatile bool demo_exit_requested = false;
volatile bool g_trigger_auto_photo = false;
volatile int PHOTO_NR = 0;
bool g_slide_enabled = true;
uint8_t g_slide_interval = 5;
uint8_t g_slide_photo_count = 2;
static const uint8_t SLIDE_INTERVALS[] = {5, 10, 15, 20, 30, 60};
static const int SLIDE_INTERVALS_COUNT = 6;

volatile uint16_t global_touchX = 0, global_touchY = 0;

static void set_raw_pwm(uint8_t val);

//======================================================================================
void vTaskMenuEngine(void *pvParameters)
{
    uint32_t menu_choice = 0;
    while (1)
    {
        xTaskNotifyWait(0, UINT32_MAX, &menu_choice, portMAX_DELAY);
        xTaskNotifyStateClear(hTaskDisableColon);
        vTaskSuspend(hTaskDisableColon);
        if (menu_choice == 1)
            set_minutes_menu();
        else if (menu_choice == 2)
            set_hours_menu();
        else if (menu_choice == 3)
            set_light_menu();
        else if (menu_choice == 4)
            set_day_menu();
        else if (menu_choice == 5)
            set_month_menu();
        else if (menu_choice == 6)
            set_year_menu();
        else if (menu_choice == 7)
            set_ntp_and_demo_menu();

        xSemaphoreTake(fb_mutex, portMAX_DELAY);
        safe_clear_screen(back_buffer, 0x0000);
        flush_screen_vsync();
        xSemaphoreGive(fb_mutex);

        old_seconds = 111;
        is_editing_time = false;
        time_t now_m = time(NULL);
        struct tm tm_m;
        localtime_r(&now_m, &tm_m);
        apply_scheduled_brightness(tm_m.tm_hour, true);

        xTaskNotifyStateClear(hTaskDisableColon);
        vTaskResume(hTaskDisableColon);
        vTaskResume(hTaskTouch);
    }
}
//======================================================================================
void vTaskTouch(void *pvParameters)
{
    uint16_t touchX = 0, touchY = 0;
    while (1)
    {
        if (g_trigger_auto_photo) // pokaz zdjecia
        {
            handle_auto_photo_trigger();
            continue;
        }

        if (is_editing_time)
        {
            vTaskDelay(pdMS_TO_TICKS(50));
            continue;
        }
        if (gk_get_touch(&touchX, &touchY))
        {
            // printf("[TOUCH] X = %d, Y = %d\n", touchX, touchY);
            demo_exit_requested = true;

            // PORTAL 192.168.4.1 TYMCZASOWO
            if (touchX >= 170 && touchX <= 799 && touchY >= 300 && touchY <= 390)
            {
                is_editing_time = true;
                xTaskNotify(hTaskMenuEngine, 7, eSetValueWithOverwrite);
                vTaskSuspend(NULL);
            }

            // SET LIGHT MENU TEST
            if (touchX >= 570 && touchX <= 799 && touchY >= 395 && touchY <= 479 && hTaskMenuEngine != NULL)
            {
                is_editing_time = true;
                xTaskNotify(hTaskMenuEngine, 3, eSetValueWithOverwrite);
                vTaskSuspend(NULL);
            }

            // HOURS MENU
            if (touchX > 0 && touchX < 365 && touchY > 0 && touchY < 275 && hTaskMenuEngine != NULL)
            {
                is_editing_time = true;
                xTaskNotify(hTaskMenuEngine, 2, eSetValueWithOverwrite);
                vTaskSuspend(NULL);
            }

            // MINUTS MENU
            if (touchX > 430 && touchX < 799 && touchY > 0 && touchY < 275 && hTaskMenuEngine != NULL)
            {
                is_editing_time = true;
                xTaskNotify(hTaskMenuEngine, 1, eSetValueWithOverwrite);
                vTaskSuspend(NULL);
            }

            // RESET SECONDS
            if (touchX > 0 && touchX < 120 && touchY > 285 && touchY < 385 && hTaskMenuEngine != NULL)
            {
                printf("[TOUCH] -> Wyzwalanie zerowania sekund z ekranu głównego!\n");
                reset_seconds_to_zero();
                old_seconds = 111;
                vTaskDelay(pdMS_TO_TICKS(250));
            }

            // YAER MENU
            if (touchX > 0 && touchX < 195 && touchY > 390 && touchY < 479 && hTaskMenuEngine != NULL)
            {
                is_editing_time = true;
                xTaskNotify(hTaskMenuEngine, 6, eSetValueWithOverwrite);
                vTaskSuspend(NULL);
            }

            // MONTH MENU
            if (touchX > 200 && touchX < 335 && touchY > 390 && touchY < 479 && hTaskMenuEngine != NULL)
            {
                is_editing_time = true;
                xTaskNotify(hTaskMenuEngine, 5, eSetValueWithOverwrite);
                vTaskSuspend(NULL);
            }

            // DAY MENU
            if (touchX > 340 && touchX < 535 && touchY > 390 && touchY < 479 && hTaskMenuEngine != NULL)
            {
                is_editing_time = true;
                xTaskNotify(hTaskMenuEngine, 4, eSetValueWithOverwrite);
                vTaskSuspend(NULL);
            }

            vTaskDelay(pdMS_TO_TICKS(250));
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}
//====================================================================================
void init_RTC_subsystem(void)
{
    set_raw_pwm(0);
    i2c_gatekeeper_init();
    load_slide_settings_from_NVS();

    if (g_slide_enabled)
        show_photo_with_fade("/spiffs/FOTO1.jpg", 0, 255, 4000);

    uint16_t dummyX = 0, dummyY = 0;
    while (gk_get_touch(&dummyX, &dummyY))
        vTaskDelay(pdMS_TO_TICKS(20));
    global_is_touched = false;
    global_touchX = 0;
    global_touchY = 0;
    is_editing_time = false;

    xTaskCreatePinnedToCore(vTaskHardwareTouchDriver, "vTaskHwTouch", 4096, NULL, 3, &hTaskHardwareTouchDriver, 1);
    // 1. Rejestracja zadania wygaszania dwukropka (Priorytet 5)
    xTaskCreatePinnedToCore(vTaskDisableColon, "TaskDisableColon", 4096, NULL, 5, &hTaskDisableColon, 1);
    xTaskCreatePinnedToCore(vTaskTouch, "vTaskTouch", 4096, NULL, 4, &hTaskTouch, 1);
    xTaskCreatePinnedToCore(vTaskMenuEngine, "vTaskMenuEngine", 8192, NULL, 4, &hTaskMenuEngine, 1);
    xTaskCreatePinnedToCore(vTaskWeather, "TaskWeather", 6144, NULL, 2, NULL, 1);
    xTaskCreatePinnedToCore(vTaskFourHourIncrementer, "Task4hNtp", 4096, NULL, 2, NULL, 1);
    web_manager_confirm_valid();

    // 1. Wyczysc oba bufory ze zdjecia w ciemnosci i wymus pierwsze narysowanie zegara
    xSemaphoreTake(fb_mutex, portMAX_DELAY);
    safe_clear_screen(fbs[0], 0x0000);
    safe_clear_screen(fbs[1], 0x0000);
    old_seconds = 111;
    xSemaphoreGive(fb_mutex);

    sync_internal_rtc_with_ds3231();
    print_RTC(); // Zegar rysuje sie na buforze przy zgaszonym podswietleniu

    // 2. Plynnie rozjasnij zegar do zapisanej jasnosci (dziennej lub nocnej)
    uint8_t target_br = (dane_czasu.tm_hour >= 20 || dane_czasu.tm_hour < 6) ? BRIGHTNESS_NIGHT : BRIGHTNESS;
    pwm_fade_in(0, target_br);
    print_internal_ram_stats("INIT_DONE");
}
//=======================================================================================
void print_RTC(void)
{
    if (is_editing_time)
        return;

    time(&sekundy_epoch);
    localtime_r(&sekundy_epoch, &dane_czasu);

    if (dane_czasu.tm_sec == old_seconds)
        return;

    // int64_t t_start = esp_timer_get_time();

    old_seconds = dane_czasu.tm_sec;

    apply_scheduled_brightness(dane_czasu.tm_hour, false);

    xSemaphoreTake(fb_mutex, portMAX_DELAY);

    char str_hh[4], str_mm[4], str_ss[4], str_date[32];

    snprintf(str_hh, sizeof(str_hh), "%02d", dane_czasu.tm_hour);
    snprintf(str_mm, sizeof(str_mm), "%02d", dane_czasu.tm_min);
    snprintf(str_ss, sizeof(str_ss), "%02d", dane_czasu.tm_sec);
    snprintf(str_date, sizeof(str_date), "%04d-%02d-%02d", dane_czasu.tm_year + 1900, dane_czasu.tm_mon + 1,
             dane_czasu.tm_mday);

    safe_clear_screen(back_buffer, 0x0000);

    // Godziny (lewa gora) i minuty (prawa gora) przeskalowane pod 800x480
    draw_clock_perfect_monospace(back_buffer, LCD_H_RES, LCD_V_RES, digital_7_ttf, str_hh, 4, 4, 230.0f, 0xFFFF);
    draw_clock_perfect_monospace(back_buffer, LCD_H_RES, LCD_V_RES, digital_7_ttf, str_mm, 434, 4, 230.0f, 0xFFFF);

    // Dwukropek (na razie statyczny)
    draw_rectangle(back_buffer, LCD_H_RES, LCD_V_RES, 384, 65, 30, 30, 0xFFFF);
    draw_rectangle(back_buffer, LCD_H_RES, LCD_V_RES, 384, 185, 30, 30, 0xFFFF);

    // Sekundy i dzien tygodnia (srodek)
    draw_clock_perfect_monospace(back_buffer, LCD_H_RES, LCD_V_RES, digital_7_ttf, str_ss, 6, 300, 64.0f, 0xFFFF);
    int dow = calc_dow(dane_czasu.tm_year + 1900, dane_czasu.tm_mon + 1, dane_czasu.tm_mday);
    draw_text(back_buffer, LCD_H_RES, LCD_V_RES, getDayofweek(dow), 125, 285, 100.0f, 0xFFFF);
    // Data (dol ekranu)
    draw_clock_perfect_monospace(back_buffer, LCD_H_RES, LCD_V_RES, digital_7_ttf, str_date, 8, 395, 62.0f, 0xFFFF);

    // Ramka temperatury (prawy dolny rog: X=570..796, Y=395..476)
    char txt_temp[16];
    uint16_t f_col = temp_read ? 0x07E0 : 0xF100;
    uint16_t t_col = 0xFFFF;
    if (g_outdoor_temp < -100.0f)
        snprintf(txt_temp, sizeof(txt_temp), "--.-");
    else
    {
        float ts = (g_outdoor_temp > -0.05f && g_outdoor_temp < 0.0f) ? 0.0f : g_outdoor_temp;
        snprintf(txt_temp, sizeof(txt_temp), "%.1f", ts);
        if (ts <= 1.1f)
        {
            f_col = 0x07FF;
            t_col = 0x07FF;
        }
    }
    int t_len = strlen(txt_temp);
    int num_w = (t_len * 38) - 16;
    int tx_pos = 668 - ((num_w + 70) / 2);
    draw_hollow_rectangle(back_buffer, LCD_H_RES, LCD_V_RES, 545, 395, 251, 81, 4, f_col);
    draw_text(back_buffer, LCD_H_RES, LCD_V_RES, txt_temp, tx_pos, 398, 76.0f, t_col);
    draw_text(back_buffer, LCD_H_RES, LCD_V_RES, "o", tx_pos + num_w + 8, 392, 44.0f, t_col);
    draw_text(back_buffer, LCD_H_RES, LCD_V_RES, "C", tx_pos + num_w + 26, 398, 76.0f, t_col);

    if (try_ntp)
        draw_rectangle(back_buffer, LCD_H_RES, LCD_V_RES, 553, 363, 12, 12, 0x07E0);

    if (try_temp == true)
        draw_rectangle(back_buffer, LCD_H_RES, LCD_V_RES, 553, 403, 15, 15, 0x07e0); // green rect

    if (ntp_read)
        Draw_Bitmap_RGB565(back_buffer, 570, 342, ntp_on_100x55_map, NTP_ON_100X55_W, NTP_ON_100X55_H);
    else
        Draw_Bitmap_RGB565(back_buffer, 570, 340, ntp_off_104x59_map, NTP_OFF_104X59_W, NTP_OFF_104X59_H);

    if (ntp_read && temp_read)
        Draw_Bitmap_RGB565(back_buffer, 600, 295, wifi_on_44x44_map, WIFI_ON_44X44_W, WIFI_ON_44X44_H);
    else
        Draw_Bitmap_RGB565(back_buffer, 600, 295, wifi_off_44x44_map, WIFI_OFF_44X44_W, WIFI_OFF_44X44_H);

    if (ds3231_is_battery_low())
        Draw_Bitmap_RGB565(back_buffer, 698, 318, bat_low_94x54_map, BAT_LOW_94X54_W, BAT_LOW_94X54_H);
    else
        Draw_Bitmap_RGB565(back_buffer, 702, 325, bat_full_90x40_map, BAT_FULL_90X40_W, BAT_FULL_90X40_H);

    flush_screen_vsync();
    xSemaphoreGive(fb_mutex);

    // Automatyczny wyzwalacz pokazu slajdów co g_slide_interval minut (w godzinach 7:00 - 22:00)
    static int last_auto_photo_min = -1;
    if (g_slide_enabled && dane_czasu.tm_sec == 20)
    {
        if ((dane_czasu.tm_min % g_slide_interval) == 0 && last_auto_photo_min != dane_czasu.tm_min)
        {
            last_auto_photo_min = dane_czasu.tm_min;
            g_trigger_auto_photo = true;
        }
    }
    else if (dane_czasu.tm_sec != 20)
    {
        last_auto_photo_min = -1;
    }

    if (hTaskDisableColon != NULL)
        xTaskNotifyGive(hTaskDisableColon);
    // int64_t dt_us = esp_timer_get_time() - t_start;
    // printf("[PROFILER] print_RTC: %lld us (%.2f ms)\n", dt_us, dt_us / 1000.0f);
}
//===================================================================================
void vTaskDisableColon(void *pvParameters)
{
    while (1)
    {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        if (is_editing_time)
            continue;
        vTaskDelay(pdMS_TO_TICKS(500));
        if (is_editing_time)
            continue;
        xSemaphoreTake(fb_mutex, portMAX_DELAY);
        memcpy(back_buffer, (void *)fbs[active_fb_idx], LCD_H_RES * LCD_V_RES * 2);
        draw_rectangle(back_buffer, LCD_H_RES, LCD_V_RES, 384, 65, 30, 30, 0x0000);
        draw_rectangle(back_buffer, LCD_H_RES, LCD_V_RES, 384, 185, 30, 30, 0x0000);
        draw_rectangle(back_buffer, LCD_H_RES, LCD_V_RES, 553, 403, 15, 15, 0); // black rect
        draw_rectangle(back_buffer, LCD_H_RES, LCD_V_RES, 553, 363, 12, 12, 0);
        flush_screen_vsync();
        xSemaphoreGive(fb_mutex);
    }
}
//===================================================================
int calc_dow(int y, int m, int d)
{
    y -= m < 3;
    int res = (y + y / 4 - y / 100 + y / 400 + "-bed=pen+mad."[m] + d) % 7;
    return (res == 0) ? 7 : res;
}
//====================================================================
const char *getDayofweek(uint8_t num)
{
    static const char *days[] = {"MONDAY", "TUESDAY", "WEDNESDAY", "THURSDAY", "FRIDAY", "SATURDAY", "SUNDAY"};
    if (num < 1)
        num = 1;
    if (num > 7)
        num = 7;
    return days[num - 1];
}
//==============================================================================
void vTaskFourHourIncrementer(void *pvParameters)
{
    printf("[SYSTEM] Zadanie cykliczne NTP (24h / 4h) wystartowało.\n");

    // Licznik wybudzeń (6 wywołań * 4 godziny = 24 godziny)
    static int licznik_4h = 0;
    static bool ostatnia_sync_udana = false;
    try_ntp = true;

    // Po restarcie urządzenia wykonujemy pierwszą natychmiastową próbę synchronizacji
    start_ntp_sync_task_async();
    vTaskDelay(pdMS_TO_TICKS(200));
    while (is_ntp_sync_running())
    {
        vTaskDelay(pdMS_TO_TICKS(200));
    }

    try_ntp = false;
    while (1)
    {
        // Zadanie śpi przez dokładnie 4 godziny
        vTaskDelay(pdMS_TO_TICKS(4 * 60 * 60 * 1000));

        licznik_4h++;
        sync_internal_rtc_with_ds3231();
        old_seconds = 111;
        printf("[RESYNC] -> Zsynchronizowano RTC z DS3231...\n");

        // Flaga sprawdzająca, czy to czas na dobową synchronizację
        bool czas_na_dobowa_sync = (licznik_4h >= 6);

        // Jeśli minęła doba LUB poprzednia próba zakończyła się błędem:
        if (czas_na_dobowa_sync || !ostatnia_sync_udana)
        {
            printf("[HARMONOGRAM] Uruchamiam cykliczne zadanie NTP (Czas na dobową: %d, Stan poprzedniej: %d)\n",
                   czas_na_dobowa_sync, ostatnia_sync_udana);

            if (!is_ntp_sync_running())
            {
                try_ntp = true;

                start_ntp_sync_task_async();
                while (is_ntp_sync_running())
                {
                    vTaskDelay(pdMS_TO_TICKS(200));
                }

                time_t teraz;
                struct tm info;
                time(&teraz);
                localtime_r(&teraz, &info);

                if (ntp_read == true)
                {
                    try_ntp = false;
                    ostatnia_sync_udana = true;
                    licznik_4h = 0; // Sukces! Resetujemy licznik dobowy
                    printf("[HARMONOGRAM] Cykliczna synchronizacja udana. Następna próba za 24h.\n");
                }
                else
                {
                    try_ntp = false;
                    ostatnia_sync_udana = false;
                    printf("[HARMONOGRAM] Cykliczna synchronizacja nieudana! Ponowienie nastąpi za 4 godziny.\n");
                }
            }
        }
    }
}
//===========================================================================
void vTaskWeather(void *pvParameters)
{
    printf("[WEATHER] Zadanie pogodowe wystartowalo na rdzeniu %d.\n", xPortGetCoreID());
    vTaskDelay(pdMS_TO_TICKS(3000));
    while (is_ntp_sync_running())
    {
        vTaskDelay(pdMS_TO_TICKS(500));
    }
    vTaskDelay(pdMS_TO_TICKS(1000));
    while (1)
    {
        try_temp = true;
        if (!is_wifi_portal_active() && !is_ntp_sync_running())
        {
            float temp_val = -999.0f;
            if (fetch_weather_temperature(&temp_val))
            {
                g_outdoor_temp = temp_val;
                old_seconds = 111;
                printf("[WEATHER] Zaktualizowano temperature: %.1f C\n", g_outdoor_temp);
            }
            else
                printf("[WEATHER] Nie udalo sie pobrac temperatury (zachowuje poprzednia).\n");
        }
        else
            printf("[WEATHER] Radio zajete przez NTP lub SoftAP - pomijam cykl.\n");
        try_temp = false;
        vTaskDelay(pdMS_TO_TICKS(10 * 60 * 1000));
        try_temp = true;
    }
}
//===================================================================
void draw_hollow_rectangle(uint16_t *buf, uint16_t bw, uint16_t bh, uint16_t rx, uint16_t ry, uint16_t rw, uint16_t rh,
                           uint16_t thick, uint16_t col)
{
    draw_rectangle(buf, bw, bh, rx, ry, rw, thick, col);
    draw_rectangle(buf, bw, bh, rx, ry + rh - thick, rw, thick, col);
    draw_rectangle(buf, bw, bh, rx, ry, thick, rh, col);
    draw_rectangle(buf, bw, bh, rx + rw - thick, ry, thick, rh, col);
}

//===================================================================
//---------------------------------------
void init_lcd_backlight_pwm(int gpio_num)
{
    ledc_timer_config_t ledc_timer = {};
    ledc_timer.speed_mode = BL_LEDC_MODE;
    ledc_timer.duty_resolution = BL_LEDC_DUTY_RES;
    ledc_timer.timer_num = BL_LEDC_TIMER;
    ledc_timer.freq_hz = BL_LEDC_FREQUENCY;
    ledc_timer.clk_cfg = LEDC_AUTO_CLK;
    ledc_timer.deconfigure = false;
    ledc_timer_config(&ledc_timer);

    ledc_channel_config_t ledc_channel = {};

    ledc_channel.gpio_num = gpio_num;
    ledc_channel.speed_mode = BL_LEDC_MODE;
    ledc_channel.channel = BL_LEDC_CHANNEL;
    ledc_channel.intr_type = LEDC_INTR_DISABLE;
    ledc_channel.timer_sel = BL_LEDC_TIMER;
    ledc_channel.duty = 255; // Zaczynamy od maksymalnej jasności (255)
    ledc_channel.hpoint = 0;
    ledc_channel_config(&ledc_channel);
}
//===================================================================
void set_brightness(uint8_t dana)
{
    BRIGHTNESS = dana;
    ledc_set_duty(BL_LEDC_MODE, BL_LEDC_CHANNEL, dana);
    ledc_update_duty(BL_LEDC_MODE, BL_LEDC_CHANNEL);
}
//===================================================================
void set_max_brightness(void)
{
    saved_brightness = BRIGHTNESS;
    ledc_set_duty(BL_LEDC_MODE, BL_LEDC_CHANNEL, 255);
    ledc_update_duty(BL_LEDC_MODE, BL_LEDC_CHANNEL);
}
//===================================================================
void restore_brightness(void)
{
    set_brightness(saved_brightness);
}
//===================================================================

//===================================================================

//===================================================================

//===================================================================
void vTaskHardwareTouchDriver(void *pvParameters)
{
    int idle_cnt = 0;
    vTaskSuspend(NULL);
    while (1)
    {
        uint16_t rx = 0, ry = 0;
        if (gk_get_touch(&rx, &ry))
        {
            idle_cnt = 0;
            global_touchX = rx;
            global_touchY = ry;
            // if (!global_is_touched)
            // {
            //     printf("[TOUCH] X=%u, Y=%u\n", rx, ry);
            // }
            global_is_touched = true;
            demo_exit_requested = true;
        }
        else if (++idle_cnt >= 3)
        {
            global_touchX = 0;
            global_touchY = 0;
            global_is_touched = false;
        }
        vTaskDelay(pdMS_TO_TICKS(15));
    }
}
//===================================================================
void init_NVS_system(void)
{
    esp_err_t res = nvs_flash_init();
    if (res == ESP_ERR_NVS_NO_FREE_PAGES || res == ESP_ERR_NVS_NEW_VERSION_FOUND)
    {
        ESP_ERROR_CHECK(nvs_flash_erase());
        res = nvs_flash_init();
    }
    ESP_ERROR_CHECK(res);
    printf("[NVS] Gotowe.\n");
}
//===================================================================
static time_t epoch_from_utc(const struct tm *u)
{
    int64_t y = (int64_t)u->tm_year + 1900 - (u->tm_mon < 2);
    int64_t er = (y >= 0 ? y : y - 399) / 400;
    int64_t ye = y - er * 400;
    int64_t dy = (153 * (u->tm_mon + (u->tm_mon > 1 ? -2 : 10)) + 2) / 5 + u->tm_mday - 1;
    int64_t d = er * 146097 + ye * 365 + ye / 4 - ye / 100 + dy - 719468;
    return (time_t)(d * 86400LL + u->tm_hour * 3600LL + u->tm_min * 60LL + u->tm_sec);
}
//===================================================================
void sync_internal_rtc_with_ds3231(void)
{
    ds3231_time_t hw_time = {};
    if (gk_rtc_get_time(&hw_time) == ESP_OK)
    {
        struct tm u = {};
        u.tm_sec = hw_time.second;
        u.tm_min = hw_time.minute;
        u.tm_hour = hw_time.hour;
        u.tm_mday = hw_time.day;
        u.tm_mon = hw_time.month - 1;
        u.tm_year = hw_time.year - 1900;

        struct timeval tv = {.tv_sec = epoch_from_utc(&u), .tv_usec = 0};
        settimeofday(&tv, NULL);
        ESP_LOGI("SYS_RTC", "Zegar systemowy ESP32-S3 ustawiony z DS3231.");
    }
    else
    {
        ESP_LOGE("SYS_RTC", "Blad odczytu DS3231 przy synchronizacji!");
    }
}
//===================================================================
void flush_screen_vsync(void)
{
    uint8_t next_idx = 1 - active_fb_idx;
    esp_cache_msync((void *)fbs[next_idx], LCD_H_RES * LCD_V_RES * 2, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    esp_lcd_panel_draw_bitmap(lcd_panel, 0, 0, LCD_H_RES, LCD_V_RES, fbs[next_idx]);
    xSemaphoreTake(vsync_sem, portMAX_DELAY);
    active_fb_idx = next_idx;
    back_buffer = (uint16_t *)fbs[1 - active_fb_idx];
}
//===================================================================

//===================================================================
void save_brightness_to_NVS(uint8_t day_val, uint8_t night_val)
{
    nvs_handle_t my_handle;
    if (nvs_open("storage", NVS_READWRITE, &my_handle) == ESP_OK)
    {
        uint8_t old_d = 255, old_n = 255;
        bool dirty = false;
        if (nvs_get_u8(my_handle, "bl_day", &old_d) != ESP_OK || old_d != day_val)
        {
            nvs_set_u8(my_handle, "bl_day", day_val);
            dirty = true;
        }
        if (nvs_get_u8(my_handle, "bl_night", &old_n) != ESP_OK || old_n != night_val)
        {
            nvs_set_u8(my_handle, "bl_night", night_val);
            dirty = true;
        }
        if (dirty)
            nvs_commit(my_handle);
        nvs_close(my_handle);
    }
}
//===================================================================
uint8_t load_brightness_from_NVS(volatile uint8_t *night_ptr)
{
    nvs_handle_t h;
    uint8_t d_val = 180, n_val = 40;
    if (nvs_open("storage", NVS_READONLY, &h) == ESP_OK)
    {
        nvs_get_u8(h, "bl_day", &d_val);
        nvs_get_u8(h, "bl_night", &n_val);
        nvs_close(h);
    }
    if (night_ptr)
        *night_ptr = n_val;
    return d_val;
}
//===================================================================
void apply_scheduled_brightness(uint8_t hr, bool force)
{
    static uint8_t prev_br = 255;
    uint8_t day_keep = BRIGHTNESS;
    uint8_t target = (hr >= 20 || hr < 6) ? BRIGHTNESS_NIGHT : BRIGHTNESS;
    if (force || target != prev_br)
    {
        set_brightness(target);
        BRIGHTNESS = day_keep;
        prev_br = target;
    }
}
//===================================================================
void set_light_menu(void)
{
    uint16_t tx = 0, ty = 0;
    bool redraw = true;
    xSemaphoreTake(fb_mutex, portMAX_DELAY);
    safe_clear_screen(back_buffer, 0x0000);
    draw_text(back_buffer, LCD_H_RES, LCD_V_RES, "SET LIGHT", 250, 5, 65.0f, 0xFFFF);
    draw_text(back_buffer, LCD_H_RES, LCD_V_RES, "DAY 06:00-19:59", 230, 72, 42.0f, 0x07E0);
    draw_hollow_rectangle(back_buffer, LCD_H_RES, LCD_V_RES, 96, 115, 608, 76, 4, 0xFFFF);
    draw_text(back_buffer, LCD_H_RES, LCD_V_RES, "NIGHT 20:00-05:59", 210, 202, 42.0f, 0x07FF);
    draw_hollow_rectangle(back_buffer, LCD_H_RES, LCD_V_RES, 96, 245, 608, 76, 4, 0xFFFF);
    draw_hollow_rectangle(back_buffer, LCD_H_RES, LCD_V_RES, 250, 370, 300, 76, 4, 0xFFFF);
    draw_text(back_buffer, LCD_H_RES, LCD_V_RES, "DONE", 315, 360, 95.0f, 0xFFFF);
    flush_screen_vsync();
    memcpy(back_buffer, (void *)fbs[active_fb_idx], LCD_H_RES * LCD_V_RES * 2);
    xSemaphoreGive(fb_mutex);
    wait_for_release();
    while (1)
    {
        if (!gk_get_touch(&tx, &ty))
        {
            tx = 0;
            ty = 0;
        }
        if (redraw)
        {
            xSemaphoreTake(fb_mutex, portMAX_DELAY);
            int pct_d = (BRIGHTNESS * 100) / 255;
            uint16_t len_d = pct_d * 6;
            draw_rectangle(back_buffer, LCD_H_RES, LCD_V_RES, 100, 119, len_d, 68, 0x07E0);
            draw_rectangle(back_buffer, LCD_H_RES, LCD_V_RES, 100 + len_d, 119, 600 - len_d, 68, 0x0000);
            char s_pct[16];
            snprintf(s_pct, sizeof(s_pct), "%d%%", pct_d);
            draw_text(back_buffer, LCD_H_RES, LCD_V_RES, s_pct, 360, 122, 60.0f, 0xFFFF);
            int pct_n = (BRIGHTNESS_NIGHT * 100) / 255;
            uint16_t len_n = pct_n * 6;
            draw_rectangle(back_buffer, LCD_H_RES, LCD_V_RES, 100, 249, len_n, 68, 0x07FF);
            draw_rectangle(back_buffer, LCD_H_RES, LCD_V_RES, 100 + len_n, 249, 600 - len_n, 68, 0x0000);
            snprintf(s_pct, sizeof(s_pct), "%d%%", pct_n);
            draw_text(back_buffer, LCD_H_RES, LCD_V_RES, s_pct, 360, 252, 60.0f, 0xFFFF);
            flush_screen_vsync();
            memcpy(back_buffer, (void *)fbs[active_fb_idx], LCD_H_RES * LCD_V_RES * 2);
            redraw = false;
            xSemaphoreGive(fb_mutex);
        }
        if (tx >= 96 && tx <= 704 && ty >= 115 && ty <= 191)
        {
            int pct = (tx - 100) / 6;
            if (pct < 5)
                pct = 5;
            if (pct > 100)
                pct = 100;
            BRIGHTNESS = (uint8_t)((pct * 255) / 100);
            set_brightness(BRIGHTNESS);
            redraw = true;
        }
        else if (tx >= 96 && tx <= 704 && ty >= 245 && ty <= 321)
        {
            int pct = (tx - 100) / 6;
            if (pct < 5)
                pct = 5;
            if (pct > 100)
                pct = 100;
            BRIGHTNESS_NIGHT = (uint8_t)((pct * 255) / 100);
            uint8_t keep_d = BRIGHTNESS;
            set_brightness(BRIGHTNESS_NIGHT);
            BRIGHTNESS = keep_d;
            redraw = true;
        }
        else if (tx >= 250 && tx <= 550 && ty >= 370 && ty <= 446)
        {
            save_brightness_to_NVS(BRIGHTNESS, BRIGHTNESS_NIGHT);
            time_t now_t = time(NULL);
            struct tm tm_t;
            localtime_r(&now_t, &tm_t);
            apply_scheduled_brightness(tm_t.tm_hour, true);
            break;
        }

        vTaskDelay(pdMS_TO_TICKS(15));
    }
    wait_for_release();
}
//===================================================================
void wait_for_release(void)
{
    // Sprawdzamy stan wątku sprzętowego w tle
    eTaskState state = eTaskGetState(hTaskHardwareTouchDriver);
    int no_touch_streak = 0;

    // Jeśli wątek sprzętowy NIE jest zawieszony (czyli działa i sam odpytuje I2C)
    if (state != eSuspended && state != eDeleted)
    {
        // Poziom 2: Bezpiecznie czekamy na flagę w pamięci RAM
        for (int i = 0; i < 3; i++)
        {
            while (global_is_touched == true)
            {
                vTaskDelay(pdMS_TO_TICKS(15));
            }
            if (global_is_touched == true)
            {
                i = 0;
            }
        }
    }
    else
    {
        uint16_t dummyX = 0, dummyY = 0;
        while (no_touch_streak < 3)
        {
            vTaskDelay(pdMS_TO_TICKS(15));
            no_touch_streak = (gk_get_touch(&dummyX, &dummyY) == true) ? 0 : (no_touch_streak + 1);
        }
    }
}
//===================================================================
void init_spiffs_storage(void)
{
    esp_vfs_spiffs_conf_t conf = {
        .base_path = "/spiffs", .partition_label = "storage", .max_files = 5, .format_if_mount_failed = true};
    esp_err_t ret = esp_vfs_spiffs_register(&conf);
    if (ret != ESP_OK)
    {
        printf("[SPIFFS_ERROR] Blad montowania: %s\n", esp_err_to_name(ret));
        return;
    }
    size_t total = 0, used = 0;
    esp_spiffs_info(conf.partition_label, &total, &used);
    printf("[SPIFFS] Zamontowano! Rozmiar: %d KB, Uzyto: %d KB\n", total / 1024, used / 1024);
}
//===================================================================
bool save_wifi_credentials_to_SPIFFS(const char *ssid, const char *pass)
{
    FILE *fp = fopen("/spiffs/prefs.ini", "w");
    if (!fp)
        return false;
    fprintf(fp, "%s\n%s\n", ssid, pass);
    fclose(fp);
    return true;
}
//===================================================================
bool load_wifi_credentials_from_SPIFFS(char *s_out, size_t s_max, char *p_out, size_t p_max)
{
    FILE *fp = fopen("/spiffs/prefs.ini", "r");
    if (!fp)
        return false;
    bool r1 = (fgets(s_out, s_max, fp) != NULL);
    bool r2 = (fgets(p_out, p_max, fp) != NULL);
    fclose(fp);
    if (!r1 || !r2)
        return false;
    s_out[strcspn(s_out, "\r\n")] = '\0';
    p_out[strcspn(p_out, "\r\n")] = '\0';
    return (strlen(s_out) > 0);
}
//===================================================================
void refresh_menu_self(void)
{
    xSemaphoreTake(fb_mutex, portMAX_DELAY);
    safe_clear_screen(back_buffer, 0x0000);
    draw_hollow_rectangle(back_buffer, LCD_H_RES, LCD_V_RES, 44, 5, 312, 72, 4, 0x07E0);
    draw_text(back_buffer, LCD_H_RES, LCD_V_RES, "NTP", 156, 7, 64.0f, 0x07E0);
    draw_hollow_rectangle(back_buffer, LCD_H_RES, LCD_V_RES, 444, 5, 312, 72, 4, 0xF100);
    draw_text(back_buffer, LCD_H_RES, LCD_V_RES, "DEMO", 544, 7, 64.0f, 0xF100);
    draw_hollow_rectangle(back_buffer, LCD_H_RES, LCD_V_RES, 44, 120, 312, 80, 4, 0xFFE0);
    draw_text(back_buffer, LCD_H_RES, LCD_V_RES, "PAINT", 128, 126, 64.0f, 0xFFE0);
    draw_hollow_rectangle(back_buffer, LCD_H_RES, LCD_V_RES, 444, 120, 312, 80, 4, 0xFFE0);
    draw_text(back_buffer, LCD_H_RES, LCD_V_RES, "SLIDE", 528, 126, 64.0f, 0xFFE0);
    draw_hollow_rectangle(back_buffer, LCD_H_RES, LCD_V_RES, 44, 244, 312, 72, 4, 0x07FF);
    draw_text(back_buffer, LCD_H_RES, LCD_V_RES, "WiFi", 145, 246, 64.0f, 0x07FF);
    draw_hollow_rectangle(back_buffer, LCD_H_RES, LCD_V_RES, 444, 244, 312, 72, 4, 0x07FF);
    draw_text(back_buffer, LCD_H_RES, LCD_V_RES, "OTA!", 543, 246, 64.0f, 0x07FF);
    draw_hollow_rectangle(back_buffer, LCD_H_RES, LCD_V_RES, 244, 344, 312, 72, 4, 0xFFFF);
    draw_text(back_buffer, LCD_H_RES, LCD_V_RES, "DONE", 343, 346, 64.0f, 0xFFFF);
    flush_screen_vsync();
    memcpy(back_buffer, (void *)fbs[active_fb_idx], LCD_H_RES * LCD_V_RES * 2);
    xSemaphoreGive(fb_mutex);
    wait_for_release();
}
//===================================================================
void set_ntp_and_demo_menu(void)
{
    bool exit_menu = false;
    refresh_menu_self();
    global_is_touched = false;
    global_touchX = 0;
    global_touchY = 0;
    vTaskResume(hTaskHardwareTouchDriver);

    while (!exit_menu)
    {
        uint16_t tx = global_touchX, ty = global_touchY;
        if (global_is_touched)
        {
            // SLIDE HIT-BOX (prawy srodek)
            if (tx >= 444 && tx <= 756 && ty >= 120 && ty <= 200)
            {
                set_slide_menu();
                vTaskDelay(pdMS_TO_TICKS(30));
                refresh_menu_self();
            }

            // DONE HIT BOX
            if (tx >= 244 && tx <= 556 && ty >= 344 && ty <= 416)
                exit_menu = true;
            // OTA HIT-BOX (prawy dolny kafelek przed DONE)
            if (tx >= 444 && tx <= 756 && ty >= 244 && ty <= 316)
            {
                set_ota_menu();
                refresh_menu_self();
                vTaskResume(hTaskHardwareTouchDriver);
            }
            // DEMO HIT-BOX
            if (tx >= 444 && tx <= 756 && ty >= 5 && ty <= 77)
            {
                run_vector_dots_demo_loop();
                wait_for_release();
                demo_exit_requested = false;
                global_is_touched = false;
                vTaskDelay(pdMS_TO_TICKS(50));
            }
            // NTP HIT-BOX (lewa gorna cwiartka)
            if (tx >= 44 && tx <= 356 && ty >= 5 && ty <= 77)
            {
                set_ntp_menu();
                vTaskDelay(pdMS_TO_TICKS(30));
                vTaskResume(hTaskHardwareTouchDriver);
                vTaskDelay(pdMS_TO_TICKS(150));
                refresh_menu_self();
            }
            // PAINT HIT-BOX (lewy srodek)
            if (tx >= 44 && tx <= 356 && ty >= 120 && ty <= 200)
            {
                vTaskSuspend(hTaskHardwareTouchDriver);
                run_paint_menu();
                exit_menu = true;
            }

            // WIFI PORTAL AP 192.168.4.1
            if (tx >= 44 && tx <= 356 && ty >= 244 && ty <= 316)
            {
                start_wifi_portal();
                xSemaphoreTake(fb_mutex, portMAX_DELAY);
                safe_clear_screen(back_buffer, 0x0000);
                draw_text(back_buffer, LCD_H_RES, LCD_V_RES, "AP: ESP32-CLOCK-SETUP", 50, 80, 48.0f, 0x07FF);
                draw_text(back_buffer, LCD_H_RES, LCD_V_RES, "URL: http://192.168.4.1", 50, 155, 48.0f, 0x07E0);
                draw_hollow_rectangle(back_buffer, LCD_H_RES, LCD_V_RES, 444, 324, 312, 72, 4, 0xF100);
                draw_text(back_buffer, LCD_H_RES, LCD_V_RES, "CANCEL", 508, 328, 64.0f, 0xF100);
                flush_screen_vsync();
                xSemaphoreGive(fb_mutex);
                wait_for_release();
                global_is_touched = false;
                while (is_wifi_portal_active())
                {
                    if (global_is_touched && global_touchX >= 444 && global_touchX <= 756 && global_touchY >= 324 &&
                        global_touchY <= 396)
                    {
                        stop_wifi_portal();
                        break;
                    }
                    vTaskDelay(pdMS_TO_TICKS(30));
                }
                refresh_menu_self();
            }
        }
        vTaskDelay(pdMS_TO_TICKS(15));
    }
    vTaskSuspend(hTaskHardwareTouchDriver);
    wait_for_release();
    old_seconds = 111;
}
//=======================================================================================
void run_vector_dots_demo_loop(void)
{
    wait_for_release();
    vTaskDelay(pdMS_TO_TICKS(150));
    start_vectordots_ball();
    vTaskDelay(pdMS_TO_TICKS(50));
}
//=====================================================================================================
void Draw_Bitmap_RGB565(uint16_t *framebuffer, uint16_t x, uint16_t y, const uint16_t *bitmap, uint16_t w, uint16_t h)
{
    uint16_t *my_buf = framebuffer;
    uint16_t color;
    my_buf = my_buf + (x) + (y * LCD_H_RES);

    for (uint16_t row = 0; row < h; row++)
    {
        for (uint16_t col = 0; col < w; col++)
        {
            color = bitmap[col];
            if (color != 0)
            {
                my_buf[col] = bitmap[col];
            }
        }
        bitmap = bitmap + w;
        my_buf = my_buf + LCD_H_RES;
    }
}
//=============================================================================================
static void draw_ntp_loc_and_tz_buttons(void)
{
    draw_rectangle(back_buffer, LCD_H_RES, LCD_V_RES, 10, 56, 224, 84, 0x0000);
    draw_hollow_rectangle(back_buffer, LCD_H_RES, LCD_V_RES, 12, 60, 220, 76, 4, 0xFFE0);
    draw_text(back_buffer, LCD_H_RES, LCD_V_RES, LOCATIONS[g_weather_loc_idx].name, 30, 82, 32.0f, 0xFFE0);

    char tz_buf[24];
    snprintf(tz_buf, sizeof(tz_buf), "TZ: %s", LOCATIONS[g_tz_loc_idx].name);
    draw_rectangle(back_buffer, LCD_H_RES, LCD_V_RES, 566, 56, 224, 84, 0x0000);
    draw_hollow_rectangle(back_buffer, LCD_H_RES, LCD_V_RES, 568, 60, 220, 76, 4, 0x07E0);
    draw_text(back_buffer, LCD_H_RES, LCD_V_RES, tz_buf, 580, 82, 30.0f, 0x07E0);
}
//=====================================================================================================
void set_ntp_menu(void)
{
    printf("[MENU] -> Uruchomiono graficzne Menu synchronizacji NTP.\n");
    wait_for_release(); // Czekamy na puszczenie ekranu przed wejściem do menu, aby uniknąć natychmiastowego wyzwolenia
                        // przycisku
    vTaskDelay(pdMS_TO_TICKS(50)); // Dajemy czas na fizyczne przemieszczenie kontrolera i zdejmujemy blokadę czasu

    //  WAIT FOR DMA
    xSemaphoreTake(vsync_sem, 0);
    xSemaphoreTake(vsync_sem, portMAX_DELAY);
    // Czyszczenie i przygotowanie czystego bufora ekranu
    xSemaphoreTake(fb_mutex, portMAX_DELAY);
    memset(back_buffer, 0x00, 800 * 480 * 2); // Czyszczenie na czarno (RGB565)

    // 0. PRZYCISK "GET TEMP" (NA SAMEJ GÓRZE: X=312, Y=85, W=400, H=100)
    draw_hollow_rectangle(back_buffer, LCD_H_RES, LCD_V_RES, 244, 60, 312, 76, 4, 0x06E0);
    draw_text(back_buffer, LCD_H_RES, LCD_V_RES, "GET TEMP", 275, 68, 60.0f, 0x06E0);
    draw_ntp_loc_and_tz_buttons();
    // =================================================================================
    // 1. PRZYCISK "START NTP" (WYŻEJ NA OSI Y)
    // =================================================================================
    // Pozycja: X=390, Y=300, Szerokość=500, Wysokość=120, grubość=4, kolor=zielony
    draw_hollow_rectangle(back_buffer, LCD_H_RES, LCD_V_RES, 244, 170, 312, 76, 4, 0x3DDF);
    draw_text(back_buffer, LCD_H_RES, LCD_V_RES, "START NTP", 266, 178, 60.0f, 0x3DDF);
    // 4. To ZOSTAJE: Przycisk DONE (Ramka i napis) - użytkownik musi jakoś wyjść z menu
    draw_hollow_rectangle(back_buffer, LCD_H_RES, LCD_V_RES, 244, 360, 312, 72, 4, 0xFFFF);
    draw_text(back_buffer, LCD_H_RES, LCD_V_RES, "DONE", 315, 350, 85.0f, 0xFFFF);
    flush_screen_vsync();
    memcpy(back_buffer, (void *)fbs[active_fb_idx], LCD_H_RES * LCD_V_RES * 2);
    xSemaphoreGive(fb_mutex);

    // vTaskResume(hTaskTouch); // Budzimy dotyk dedykowany dla tego menu

    // 👇 WYBUDZENIE PRZED PĘTLĄ WHILE 👇
    vTaskResume(hTaskHardwareTouchDriver);

    bool exit_menu = false;
    while (!exit_menu)
    {
        // Sprawdzamy stan z niskopoziomowego wątku sprzętowego
        if (global_is_touched)
        {
            uint16_t tx = global_touchX;
            uint16_t ty = global_touchY;

            // SET TZ (lewy przycisk: lokalizacja pogody)
            if (tx >= 12 && tx <= 232 && ty >= 60 && ty <= 136)
            {
                g_weather_loc_idx = (g_weather_loc_idx + 1) % 3;
                draw_ntp_loc_and_tz_buttons();
                flush_screen_vsync();
                memcpy(back_buffer, (void *)fbs[active_fb_idx], LCD_H_RES * LCD_V_RES * 2);
                wait_for_release();
            }

            // SET LOCATION (prawy przycisk: strefa czasowa TZ)
            if (tx >= 568 && tx <= 788 && ty >= 60 && ty <= 136)
            {
                g_tz_loc_idx = (g_tz_loc_idx + 1) % 3;
                apply_timezone_by_idx(g_tz_loc_idx);
                draw_ntp_loc_and_tz_buttons();
                flush_screen_vsync();
                memcpy(back_buffer, (void *)fbs[active_fb_idx], LCD_H_RES * LCD_V_RES * 2);
                wait_for_release();
            }

            // --- DEBUGER DOTYKU NA EKRANIE ---
            // Czyścimy mały pasek pod cyframi w lewym rogu i rysujemy koordynaty
            // draw_rectangle(back_buffer, LCD_H_RES, LCD_V_RES, 7, 7, 300, 35, 0x0000);
            // show_debug_touch(tx, ty);

            // 1. START NTP --- HIT-BOX dla przycisku START NTP (800x480)
            if (tx >= 244 && tx <= 556 && ty >= 170 && ty <= 246)
            {
                if (!is_ntp_sync_running())
                {
                    printf("[MENU NTP] -> Ręczne wywołanie synchronizacji czasu...\n");

                    // Czyścimy przestrzeń pomiędzy przyciskami (Y=450 do 580) na czarno pod status
                    draw_rectangle(back_buffer, LCD_H_RES, LCD_V_RES, 0, 260, 800, 85, 0x0943);
                    draw_text(back_buffer, LCD_H_RES, LCD_V_RES, "SYNCHRONIZACJA...", 210, 278, 44.0f, 0xFE80);

                    // Wypychamy status na ekran przed uruchomieniem workera
                    flush_screen_vsync();
                    memcpy(back_buffer, (void *)fbs[active_fb_idx], LCD_H_RES * LCD_V_RES * 2);
                    start_ntp_sync_task_async(); // Start wątku sieciowego

                    // Czekamy na zakończenie pobierania czasu
                    while (is_ntp_sync_running())
                    {
                        vTaskDelay(pdMS_TO_TICKS(50));
                    }

                    if (ntp_read == true)
                    {
                        time_t now = 0;
                        struct tm timeinfo = {};
                        time(&now);
                        localtime_r(&now, &timeinfo);
                        ds3231_time_t rtc_time;
                        rtc_time.second = timeinfo.tm_sec;
                        rtc_time.minute = timeinfo.tm_min;
                        rtc_time.hour = timeinfo.tm_hour;
                        rtc_time.day = timeinfo.tm_mday;
                        rtc_time.month = timeinfo.tm_mon + 1;
                        rtc_time.year = timeinfo.tm_year + 1900;
                        rtc_time.weekday = timeinfo.tm_wday;

                        char buf[64]; // Bufor na gotowy tekst (64 bajty w zupełności wystarczą)

                        snprintf(buf, sizeof(buf), "SUKCES NTP! %04d-%02d-%02d %02d:%02d:%02d", rtc_time.year,
                                 rtc_time.month, rtc_time.day, rtc_time.hour, rtc_time.minute, rtc_time.second);
                        draw_rectangle(back_buffer, LCD_H_RES, LCD_V_RES, 0, 260, 800, 85, 0x1E);
                        draw_text(back_buffer, LCD_H_RES, LCD_V_RES, &buf[0], 20, 280, 46.0f, 0xFFFF);
                        flush_screen_vsync();
                        memcpy(back_buffer, (void *)fbs[active_fb_idx], LCD_H_RES * LCD_V_RES * 2);
                    }
                    else
                    {
                        draw_rectangle(back_buffer, LCD_H_RES, LCD_V_RES, 0, 260, 800, 85, 0xF100);
                        draw_text(back_buffer, LCD_H_RES, LCD_V_RES, "NIEPOWODZENIE--NTP !", 180, 278, 44.0f, 0xFFFF);
                        flush_screen_vsync();
                        memcpy(back_buffer, (void *)fbs[active_fb_idx], LCD_H_RES * LCD_V_RES * 2);
                    }
                }
            }

            // 0. GET TEMP --- HIT-BOX dla przycisku GET TEMP (800x480)
            if (tx >= 244 && tx <= 556 && ty >= 60 && ty <= 136)
            {
                // GET_TEMP Obsługa kliknięcia przycisku GET TEMP, wywołanie funkcji pobierania temperatury oraz
                // aktualizacja bufora ramki i ekranu LCD.
                if (!is_weather_fetch_running())
                {
                    if (!is_ntp_sync_running())
                    {
                        printf("[MENU NTP] -> Ręczne wywołanie synchronizacji czasu...\n");

                        // Czyścimy przestrzeń pomiędzy przyciskami (Y=450 do 580) na czarno pod status
                        draw_rectangle(back_buffer, LCD_H_RES, LCD_V_RES, 0, 260, 800, 85, 0x2841);
                        draw_text(back_buffer, LCD_H_RES, LCD_V_RES, "POBIERANIE TEMP...", 210, 278, 44.0f, 0xFE80);

                        // Wypychamy status na ekran przed uruchomieniem workera
                        flush_screen_vsync();
                        memcpy(back_buffer, (void *)fbs[active_fb_idx], LCD_H_RES * LCD_V_RES * 2);
                        float nowa_temp = -999.0f;
                        bool ok = fetch_weather_temperature(&nowa_temp);

                        if (ok && temp_read)
                        {
                            g_outdoor_temp = nowa_temp;
                            char buf[64];
                            snprintf(buf, sizeof(buf), "SUKCES GET TEMP ! %.1f", g_outdoor_temp);
                            draw_rectangle(back_buffer, LCD_H_RES, LCD_V_RES, 0, 260, 800, 85, 0x06E0);
                            draw_text(back_buffer, LCD_H_RES, LCD_V_RES, &buf[0], 60, 280, 50.0f, 0xFFE0);
                            int end_x = 60 + (strlen(buf) * 24) + 4;
                            draw_text(back_buffer, LCD_H_RES, LCD_V_RES, "o", end_x + 3, 276, 30.0f, 0xFFE0);
                            draw_text(back_buffer, LCD_H_RES, LCD_V_RES, "C", end_x + 14, 280, 50.0f, 0xFFE0);
                            flush_screen_vsync();
                            memcpy(back_buffer, (void *)fbs[active_fb_idx], LCD_H_RES * LCD_V_RES * 2);
                        }
                        else
                        {
                            draw_rectangle(back_buffer, LCD_H_RES, LCD_V_RES, 0, 260, 800, 85, 0xF100);
                            draw_text(back_buffer, LCD_H_RES, LCD_V_RES, "NIEPOWODZENIE GET TEMP !", 140, 278, 44.0f,
                                      0xFFFF);
                            flush_screen_vsync();
                            memcpy(back_buffer, (void *)fbs[active_fb_idx], LCD_H_RES * LCD_V_RES * 2);
                        }
                    }
                }
            }

            // 2. DONE --- HIT-BOX dla przycisku DONE (800x480)
            if (tx >= 244 && tx <= 556 && ty >= 360 && ty <= 432)
            {
                printf("[MENU NTP] -> Kliknięto DONE. Powrót do zegara.\n");
                save_location_prefs_to_NVS(g_weather_loc_idx, g_tz_loc_idx);
                wait_for_release(); // Czekamy na puszczenie ekranu przed wyjściem z menu, aby uniknąć natychmiastowego
                                    // wyzwolenia przycisku
                vTaskDelay(pdMS_TO_TICKS(150));
                exit_menu = true;
            }
        }
        vTaskDelay(pdMS_TO_TICKS(15)); // Częstotliwość odświeżania pętli
    }

    vTaskSuspend(hTaskHardwareTouchDriver);

    wait_for_release(); // Czekamy na puszczenie ekranu przed wejściem do menu, aby uniknąć natychmiastowego wyzwolenia
                        // przycisku
    vTaskDelay(pdMS_TO_TICKS(150)); // Dajemy czas na fizyczne przemieszczenie kontrolera i zdejmujemy blokadę czasu

    // Powrót do ekranu głównego
    // is_editing_time = false;
    old_seconds = 111; // Wymuszenie pełnego odświeżenia grafiki ekranu głównego
}
//=====================================================================================================
void set_ota_menu(void)
{
    char ip_buf[32] = {0}, url_buf[64] = {0};
    bool ota_running = false;
    xSemaphoreTake(fb_mutex, portMAX_DELAY);
    safe_clear_screen(back_buffer, 0x0000);
    draw_hollow_rectangle(back_buffer, LCD_H_RES, LCD_V_RES, 100, 75, 600, 80, 4, 0x07E0);
    draw_text(back_buffer, LCD_H_RES, LCD_V_RES, "ROUTER (STA)", 250, 87, 56.0f, 0x07E0);
    draw_hollow_rectangle(back_buffer, LCD_H_RES, LCD_V_RES, 100, 185, 600, 80, 4, 0x07FF);
    draw_text(back_buffer, LCD_H_RES, LCD_V_RES, "AP: 192.168.4.4", 215, 197, 56.0f, 0x07FF);
    draw_hollow_rectangle(back_buffer, LCD_H_RES, LCD_V_RES, 244, 360, 312, 72, 4, 0xFFFF);
    draw_text(back_buffer, LCD_H_RES, LCD_V_RES, "DONE", 325, 366, 62.0f, 0xFFFF);
    flush_screen_vsync();
    xSemaphoreGive(fb_mutex);

    wait_for_release();
    global_is_touched = false;
    vTaskResume(hTaskHardwareTouchDriver);
    while (1)
    {
        uint16_t tx = global_touchX, ty = global_touchY;
        if (global_is_touched)
        {
            if (tx >= 244 && tx <= 556 && ty >= 360 && ty <= 432)
                break;

            if (!ota_running && tx >= 100 && tx <= 700 && ty >= 75 && ty <= 155)
            {
                xSemaphoreTake(fb_mutex, portMAX_DELAY);
                safe_clear_screen(back_buffer, 0x0000);
                draw_text(back_buffer, LCD_H_RES, LCD_V_RES, "LACZENIE Z ROUTEREM...", 110, 140, 48.0f, 0xFFE0);
                flush_screen_vsync();
                xSemaphoreGive(fb_mutex);

                bool ok = start_ota_sta_mode(ip_buf, sizeof(ip_buf));
                snprintf(url_buf, sizeof(url_buf), ok ? "http://%s/" : "BLAD POLACZENIA WIFI!", ip_buf);

                xSemaphoreTake(fb_mutex, portMAX_DELAY);
                safe_clear_screen(back_buffer, 0x0000);
                draw_text(back_buffer, LCD_H_RES, LCD_V_RES, url_buf, 80, 140, 52.0f, ok ? 0x07E0 : 0xF800);
                draw_hollow_rectangle(back_buffer, LCD_H_RES, LCD_V_RES, 244, 360, 312, 72, 4, 0xFFFF);
                draw_text(back_buffer, LCD_H_RES, LCD_V_RES, "DONE", 325, 366, 62.0f, 0xFFFF);
                flush_screen_vsync();
                xSemaphoreGive(fb_mutex);

                ota_running = ok;
                wait_for_release();
            }

            if (!ota_running && tx >= 100 && tx <= 700 && ty >= 185 && ty <= 265)
            {
                bool ok = start_ota_ap_mode();
                xSemaphoreTake(fb_mutex, portMAX_DELAY);
                safe_clear_screen(back_buffer, 0x0000);
                draw_text(back_buffer, LCD_H_RES, LCD_V_RES, "AP: ESP32-OTA-UPDATE", 60, 90, 48.0f, 0x07FF);
                draw_text(back_buffer, LCD_H_RES, LCD_V_RES, "URL: http://192.168.4.4", 60, 165, 48.0f, 0x07E0);
                draw_hollow_rectangle(back_buffer, LCD_H_RES, LCD_V_RES, 244, 360, 312, 72, 4, 0xFFFF);
                draw_text(back_buffer, LCD_H_RES, LCD_V_RES, "DONE", 325, 366, 62.0f, 0xFFFF);
                flush_screen_vsync();
                xSemaphoreGive(fb_mutex);

                ota_running = ok;
                wait_for_release();
            }
        }
        vTaskDelay(pdMS_TO_TICKS(30));
    }
    if (ota_running)
        stop_ota_mode();
    wait_for_release();
}
//=====================================================================================================
void draw_brush_circle(uint16_t *buf, int cx, int cy, int r, uint16_t color)
{
    for (int dy = -r; dy <= r; dy++)
    {
        int py = cy + dy;
        if (py < 60 || py >= 480)
            continue;
        int dx = (int)sqrtf((float)(r * r - dy * dy));
        int x1 = cx - dx;
        int w = (dx * 2) + 1;
        if (x1 < 0)
        {
            w += x1;
            x1 = 0;
        }
        if (x1 + w > 800)
        {
            w = 800 - x1;
        }
        if (w > 0)
            draw_rectangle(buf, LCD_H_RES, LCD_V_RES, x1, py, w, 1, color);
    }
}

//=====================================================================================================
void draw_paint_toolbar(int sel_color_idx, int sel_size_idx)
{
    uint16_t colors[7] = {0xFFFF, 0xF800, 0x07E0, 0x001F, 0xFFE0, 0xF81F, 0x0000};
    draw_rectangle(back_buffer, LCD_H_RES, LCD_V_RES, 0, 0, 800, 56, 0x18E3);
    draw_rectangle(back_buffer, LCD_H_RES, LCD_V_RES, 0, 56, 800, 3, 0x8410);

    for (int i = 0; i < 7; i++)
    {
        int bx = 6 + (i * 54);
        draw_rectangle(back_buffer, LCD_H_RES, LCD_V_RES, bx, 5, 48, 46, colors[i]);
        uint16_t border = (i == sel_color_idx) ? 0xFFFF : 0x4208;
        int thick = (i == sel_color_idx) ? 4 : 2;
        draw_hollow_rectangle(back_buffer, LCD_H_RES, LCD_V_RES, bx, 5, 48, 46, thick, border);
    }

    int radii[3] = {3, 7, 15};
    for (int s = 0; s < 3; s++)
    {
        int sx = 392 + (s * 58);
        uint16_t s_border = (s == sel_size_idx) ? 0x07FF : 0x4208;
        int s_thick = (s == sel_size_idx) ? 4 : 2;
        draw_hollow_rectangle(back_buffer, LCD_H_RES, LCD_V_RES, sx, 5, 52, 46, s_thick, s_border);

        int r = radii[s];
        for (int dy = -r; dy <= r; dy++)
        {
            int dx = (int)sqrtf((float)(r * r - dy * dy));
            draw_rectangle(back_buffer, LCD_H_RES, LCD_V_RES, sx + 26 - dx, 28 + dy, (dx * 2) + 1, 1, 0xFFFF);
        }
    }
    draw_hollow_rectangle(back_buffer, LCD_H_RES, LCD_V_RES, 576, 5, 104, 46, 3, 0xFD20);
    draw_text(back_buffer, LCD_H_RES, LCD_V_RES, "CLR", 596, 11, 34.0f, 0xFD20);

    draw_hollow_rectangle(back_buffer, LCD_H_RES, LCD_V_RES, 688, 5, 106, 46, 3, 0xF800);
    draw_text(back_buffer, LCD_H_RES, LCD_V_RES, "EXIT", 702, 11, 34.0f, 0xF800);
}
//=====================================================================================================
void run_paint_menu(void)
{
    uint16_t colors[7] = {0xFFFF, 0xF800, 0x07E0, 0x001F, 0xFFE0, 0xF81F, 0x0000};
    int radii[3] = {3, 7, 15};
    int sel_color = 3;
    int sel_size = 1;

    xSemaphoreTake(fb_mutex, portMAX_DELAY);
    safe_clear_screen(back_buffer, 0x0000);
    draw_paint_toolbar(sel_color, sel_size);
    flush_screen_vsync();
    memcpy(back_buffer, (void *)fbs[active_fb_idx], LCD_H_RES * LCD_V_RES * 2);
    xSemaphoreGive(fb_mutex);

    vTaskDelay(pdMS_TO_TICKS(250));

    bool exit_paint = false;
    bool is_drawing = false;
    int prev_x = -1;
    int prev_y = -1;
    uint16_t tx = 0, ty = 0;

    while (!exit_paint)
    {
        if (gk_get_touch(&tx, &ty))
        {
            int px = (int)tx;
            int py = (int)ty;

            if (py < 58)
            {
                is_drawing = false;
                bool toolbar_changed = false;

                for (int i = 0; i < 7; i++)
                {
                    int bx = 6 + (i * 54);
                    if (px >= bx && px <= bx + 48)
                    {
                        sel_color = i;
                        toolbar_changed = true;
                    }
                }

                for (int s = 0; s < 3; s++)
                {
                    int sx = 392 + (s * 58);
                    if (px >= sx && px <= sx + 52)
                    {
                        sel_size = s;
                        toolbar_changed = true;
                    }
                }

                if (px >= 576 && px <= 680)
                {
                    xSemaphoreTake(fb_mutex, portMAX_DELAY);
                    memset((uint8_t *)fbs[0] + (59 * 800 * 2), 0x00, 421 * 800 * 2);
                    memset((uint8_t *)fbs[1] + (59 * 800 * 2), 0x00, 421 * 800 * 2);
                    toolbar_changed = true;
                    xSemaphoreGive(fb_mutex);
                }

                if (px >= 688 && px <= 794)
                {
                    exit_paint = true;
                }

                if (toolbar_changed && !exit_paint)
                {
                    xSemaphoreTake(fb_mutex, portMAX_DELAY);
                    draw_paint_toolbar(sel_color, sel_size);
                    flush_screen_vsync();
                    memcpy(back_buffer, (void *)fbs[active_fb_idx], LCD_H_RES * LCD_V_RES * 2);
                    xSemaphoreGive(fb_mutex);
                    vTaskDelay(pdMS_TO_TICKS(150));
                }
            }
            else
            {
                xSemaphoreTake(fb_mutex, portMAX_DELAY);
                int r = radii[sel_size];
                uint16_t col = colors[sel_color];

                if (!is_drawing || prev_x < 0)
                {
                    draw_brush_circle((uint16_t *)fbs[0], px, py, r, col);
                    draw_brush_circle((uint16_t *)fbs[1], px, py, r, col);
                }
                else
                {
                    int dx = px - prev_x;
                    int dy = py - prev_y;
                    int steps = (abs(dx) > abs(dy)) ? abs(dx) : abs(dy);
                    if (steps == 0)
                        steps = 1;
                    for (int st = 0; st <= steps; st++)
                    {
                        int ix = prev_x + (dx * st) / steps;
                        int iy = prev_y + (dy * st) / steps;
                        draw_brush_circle((uint16_t *)fbs[0], ix, iy, r, col);
                        draw_brush_circle((uint16_t *)fbs[1], ix, iy, r, col);
                    }
                }
                prev_x = px;
                prev_y = py;
                is_drawing = true;
                // esp_cache_msync((void *)fbs[0], LCD_H_RES * LCD_V_RES * 2, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
                // esp_cache_msync((void *)fbs[1], LCD_H_RES * LCD_V_RES * 2, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
                esp_cache_msync((void *)fbs[active_fb_idx], LCD_H_RES * LCD_V_RES * 2, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
                xSemaphoreGive(fb_mutex);
            }
        }
        else
        {
            is_drawing = false;
            prev_x = -1;
            prev_y = -1;
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }

    old_seconds = 111;
}
//=====================================================================================================
void save_slide_settings_to_NVS(void)
{
    nvs_handle_t my_handle;
    if (nvs_open("storage", NVS_READWRITE, &my_handle) == ESP_OK)
    {
        uint8_t en = g_slide_enabled ? 1 : 0, old_v = 255;
        bool dirty = false;
        if (nvs_get_u8(my_handle, "slide_en", &old_v) != ESP_OK || old_v != en)
        {
            nvs_set_u8(my_handle, "slide_en", en);
            dirty = true;
        }
        if (nvs_get_u8(my_handle, "slide_int", &old_v) != ESP_OK || old_v != g_slide_interval)
        {
            nvs_set_u8(my_handle, "slide_int", g_slide_interval);
            dirty = true;
        }
        if (nvs_get_u8(my_handle, "slide_cnt", &old_v) != ESP_OK || old_v != g_slide_photo_count)
        {
            nvs_set_u8(my_handle, "slide_cnt", g_slide_photo_count);
            dirty = true;
        }
        if (dirty)
            nvs_commit(my_handle);
        nvs_close(my_handle);
    }
}
//=====================================================================================================
void load_slide_settings_from_NVS(void)
{
    nvs_handle_t my_handle;
    if (nvs_open("storage", NVS_READONLY, &my_handle) == ESP_OK)
    {
        uint8_t en = 1, inter = 5, cnt = 10;
        if (nvs_get_u8(my_handle, "slide_en", &en) == ESP_OK)
            g_slide_enabled = (en != 0);
        if (nvs_get_u8(my_handle, "slide_int", &inter) == ESP_OK)
            g_slide_interval = inter;
        if (nvs_get_u8(my_handle, "slide_cnt", &cnt) == ESP_OK)
            g_slide_photo_count = cnt;
        nvs_close(my_handle);
    }
}
//=====================================================================================================
void wyswietl_jpeg_ze_spiffs(const char *sciezka_pliku)
{
    xSemaphoreTake(fb_mutex, portMAX_DELAY);
    printf("[JPEG] Odczyt pliku: %s\n", sciezka_pliku);
    FILE *f = fopen(sciezka_pliku, "rb");
    if (f == NULL)
    {
        printf("[JPEG_ERROR] Nie mozna otworzyc pliku: %s\n", sciezka_pliku);
        xSemaphoreGive(fb_mutex);
        return;
    }

    // 1. Sprawdzamy rozmiar pliku JPEG
    fseek(f, 0, SEEK_END);
    long file_size = ftell(f);
    fseek(f, 0, SEEK_SET);

    const size_t max_jpg_bytes = 1024 * 1024; // Poza buforem obrazu: bufor na plik .jpg

    if (file_size <= 0 || (size_t)file_size > max_jpg_bytes)
    {
        printf("[JPEG_ERROR] Plik za duzy (%ld B) lub pusty! Limit to 1 MB.\n", file_size);
        fclose(f);
        xSemaphoreGive(fb_mutex);
        return;
    }

    // 2. Wczytujemy plik .jpg dokladnie na poczatek trzeciego megabajta (offset +2 MB)
    uint8_t *base_ptr = (uint8_t *)jpg_scratch_buf;
    uint8_t *jpeg_input_ptr = base_ptr;

    size_t read_bytes = fread(jpeg_input_ptr, 1, file_size, f);
    fclose(f);

    if (read_bytes != (size_t)file_size)
    {
        printf("[JPEG_ERROR] Blad odczytu pliku ze SPIFFS!\n");
        xSemaphoreGive(fb_mutex);
        return;
    }

    // 3. Konfiguracja dekodera esp_new_jpeg (bezposrednio do RGB565_LE)
    jpeg_dec_config_t config = DEFAULT_JPEG_DEC_CONFIG();
    config.output_type = JPEG_PIXEL_FORMAT_RGB565_LE;
    config.rotate = JPEG_ROTATE_0D;

    jpeg_dec_handle_t jpeg_dec = NULL;
    if (jpeg_dec_open(&config, &jpeg_dec) != JPEG_ERR_OK)
    {
        printf("[JPEG_ERROR] Nie udalo sie zainicjalizowac dekodera JPEG!\n");
        xSemaphoreGive(fb_mutex);
        return;
    }

    jpeg_dec_io_t jpeg_io = {};
    jpeg_io.inbuf = jpeg_input_ptr;
    jpeg_io.inbuf_len = file_size;

    jpeg_dec_header_info_t out_info = {};
    if (jpeg_dec_parse_header(jpeg_dec, &jpeg_io, &out_info) != JPEG_ERR_OK)
    {
        printf("[JPEG_ERROR] Nieprawidlowy naglowek pliku JPEG!\n");
        jpeg_dec_close(jpeg_dec);
        xSemaphoreGive(fb_mutex);
        return;
    }

    // Dekodujemy zbufora
    jpeg_io.outbuf = (uint8_t *)back_buffer;

    if (jpeg_dec_process(jpeg_dec, &jpeg_io) != JPEG_ERR_OK)
    {
        printf("[JPEG_ERROR] Blad podczas dekompresji obrazu JPEG!\n");
        jpeg_dec_close(jpeg_dec);
        xSemaphoreGive(fb_mutex);
        return;
    }

    jpeg_dec_close(jpeg_dec);

    flush_screen_vsync();
    printf("[JPEG_SUCCESS] Obraz %dx%d zdekompresowany i wyslany na LCD!\n", out_info.width, out_info.height);
    xSemaphoreGive(fb_mutex);
}
//=====================================================================================================
void show_all_photos_manual(void)
{
    for (int idx = 1; idx <= g_slide_photo_count; idx++)
    {
        char path[32];
        snprintf(path, sizeof(path), "/spiffs/FOTO%d.jpg", idx);
        struct stat st;
        if (stat(path, &st) != 0)
            break;
        wyswietl_jpeg_ze_spiffs(path);
        wait_for_release();
        while (!global_is_touched)
            vTaskDelay(pdMS_TO_TICKS(20));
    }
    wait_for_release();
    draw_slide_menu_screen();
}
//===================================================================
void draw_slide_menu_screen(void)
{
    char buf[32];
    xSemaphoreTake(fb_mutex, portMAX_DELAY);
    safe_clear_screen(back_buffer, 0x0000);

    draw_text(back_buffer, LCD_H_RES, LCD_V_RES, "SLIDE SHOW SETTINGS", 170, 12, 42.0f, 0x07FF);

    draw_text(back_buffer, LCD_H_RES, LCD_V_RES, "AUTO SLIDE:", 50, 78, 36.0f, 0xFFFF);
    uint16_t en_color = g_slide_enabled ? 0x07E0 : 0xF800;
    draw_hollow_rectangle(back_buffer, LCD_H_RES, LCD_V_RES, 460, 68, 280, 56, 4, en_color);
    draw_text(back_buffer, LCD_H_RES, LCD_V_RES, g_slide_enabled ? "YES" : "NO", g_slide_enabled ? 565 : 578, 78, 38.0f,
              en_color);

    draw_text(back_buffer, LCD_H_RES, LCD_V_RES, "PHOTOS COUNT:", 50, 160, 36.0f, 0xFFFF);
    draw_hollow_rectangle(back_buffer, LCD_H_RES, LCD_V_RES, 460, 150, 68, 56, 4, 0xFFFF);
    draw_text(back_buffer, LCD_H_RES, LCD_V_RES, "-", 485, 158, 42.0f, 0xFFFF);

    snprintf(buf, sizeof(buf), "%d", g_slide_photo_count);
    draw_text(back_buffer, LCD_H_RES, LCD_V_RES, buf, (g_slide_photo_count >= 10) ? 580 : 592, 158, 42.0f, 0xFFE0);

    draw_hollow_rectangle(back_buffer, LCD_H_RES, LCD_V_RES, 672, 150, 68, 56, 4, 0xFFFF);
    draw_text(back_buffer, LCD_H_RES, LCD_V_RES, "+", 695, 158, 42.0f, 0xFFFF);

    draw_text(back_buffer, LCD_H_RES, LCD_V_RES, "INTERVAL:", 50, 242, 36.0f, 0xFFFF);
    draw_hollow_rectangle(back_buffer, LCD_H_RES, LCD_V_RES, 460, 232, 280, 56, 4, 0x07FF);
    snprintf(buf, sizeof(buf), "%d MIN", g_slide_interval);
    draw_text(back_buffer, LCD_H_RES, LCD_V_RES, buf, (g_slide_interval >= 10) ? 542 : 556, 242, 38.0f, 0x07FF);

    draw_hollow_rectangle(back_buffer, LCD_H_RES, LCD_V_RES, 50, 355, 320, 68, 4, 0xFFE0);
    draw_text(back_buffer, LCD_H_RES, LCD_V_RES, "SHOW PHOTOS", 95, 372, 36.0f, 0xFFE0);

    draw_hollow_rectangle(back_buffer, LCD_H_RES, LCD_V_RES, 440, 355, 300, 68, 4, 0x07E0);
    draw_text(back_buffer, LCD_H_RES, LCD_V_RES, "DONE", 542, 370, 42.0f, 0x07E0);

    flush_screen_vsync();
    xSemaphoreGive(fb_mutex);
}

//=====================================================================================================
void set_slide_menu(void)
{
    draw_slide_menu_screen();
    wait_for_release();
    vTaskDelay(pdMS_TO_TICKS(50));
    while (1)
    {
        if (global_is_touched)
        {
            uint16_t tx = global_touchX, ty = global_touchY;
            // Przycisk AUTO SLIDE
            if (tx >= 460 && tx <= 740 && ty >= 68 && ty <= 124)
            {
                g_slide_enabled = !g_slide_enabled;
                draw_slide_menu_screen();
            }
            // Przycisk - (zmniejszenie licznika)
            else if (tx >= 460 && tx <= 528 && ty >= 150 && ty <= 206)
            {
                if (g_slide_photo_count > 1)
                    g_slide_photo_count--;
                draw_slide_menu_screen();
            }
            // Przycisk + (zwiększenie licznika)
            else if (tx >= 672 && tx <= 740 && ty >= 150 && ty <= 206)
            {
                if (g_slide_photo_count < 99)
                    g_slide_photo_count++;
                draw_slide_menu_screen();
            }
            // interval
            else if (tx >= 460 && tx <= 740 && ty >= 232 && ty <= 288)
            {
                int idx = 0;
                for (int i = 0; i < SLIDE_INTERVALS_COUNT; i++)
                    if (SLIDE_INTERVALS[i] == g_slide_interval)
                    {
                        idx = (i + 1) % SLIDE_INTERVALS_COUNT;
                        break;
                    }
                g_slide_interval = SLIDE_INTERVALS[idx];
                draw_slide_menu_screen();
            }
            // show photos
            else if (tx >= 50 && tx <= 370 && ty >= 355 && ty <= 423)
            {
                set_max_brightness();
                show_all_photos_manual();
                apply_scheduled_brightness(dane_czasu.tm_hour, true);
            }
            // DONE
            else if (tx >= 440 && tx <= 740 && ty >= 355 && ty <= 423)
            {
                save_slide_settings_to_NVS();
                break;
            }
            vTaskDelay(pdMS_TO_TICKS(200));
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    wait_for_release();
    vTaskDelay(pdMS_TO_TICKS(150));
}
//===================================================================
void handle_auto_photo_trigger(void)
{
    g_trigger_auto_photo = false;
    is_editing_time = true;
    vTaskSuspend(hTaskDisableColon);

    uint8_t target_br = (dane_czasu.tm_hour >= 20 || dane_czasu.tm_hour < 6) ? BRIGHTNESS_NIGHT : BRIGHTNESS;

    char filepath[64];
    if (PHOTO_NR >= g_slide_photo_count)
        PHOTO_NR = 0;

    snprintf(filepath, sizeof(filepath), "/spiffs/FOTO%d.jpg", PHOTO_NR + 1);
    struct stat st;
    if (stat(filepath, &st) != 0)
    {
        PHOTO_NR = 0;
        snprintf(filepath, sizeof(filepath), "/spiffs/FOTO1.jpg");
    }

    show_photo_with_fade(filepath, 0, target_br, 10000);
    PHOTO_NR = (PHOTO_NR + 1) % g_slide_photo_count;

    xSemaphoreTake(fb_mutex, portMAX_DELAY);
    safe_clear_screen(fbs[0], 0x0000);
    safe_clear_screen(fbs[1], 0x0000);
    old_seconds = 111;
    xSemaphoreGive(fb_mutex);

    uint16_t dummyX = 0, dummyY = 0;
    while (gk_get_touch(&dummyX, &dummyY))
        vTaskDelay(pdMS_TO_TICKS(20));
    global_is_touched = false;
    global_touchX = 0;
    global_touchY = 0;
    is_editing_time = false;

    is_editing_time = false;
    vTaskResume(hTaskDisableColon);
    print_RTC();

    pwm_fade_in(0, target_br);
}
//===================================================================
static void set_raw_pwm(uint8_t val)
{
    ledc_set_duty(BL_LEDC_MODE, BL_LEDC_CHANNEL, val);
    ledc_update_duty(BL_LEDC_MODE, BL_LEDC_CHANNEL);
}
//===================================================================
void pwm_fade_in(uint8_t start_val, uint8_t end_val)
{
    if (start_val >= end_val)
    {
        set_raw_pwm(end_val);
        return;
    }
    for (int v = start_val; v <= end_val; v += 2)
    {
        set_raw_pwm((uint8_t)v);
        vTaskDelay(pdMS_TO_TICKS(15));
    }
    set_raw_pwm(end_val);
}
//===================================================================
void pwm_fade_out(uint8_t start_val, uint8_t end_val)
{
    if (start_val <= end_val)
    {
        set_raw_pwm(end_val);
        return;
    }
    for (int v = start_val; v >= end_val; v -= 2)
    {
        set_raw_pwm((uint8_t)v);
        vTaskDelay(pdMS_TO_TICKS(15));
    }
    set_raw_pwm(end_val);
}
//===================================================================
void pwm_fade_in_from_current(uint8_t end_val)
{
    uint8_t cur = (uint8_t)ledc_get_duty(BL_LEDC_MODE, BL_LEDC_CHANNEL);
    pwm_fade_in(cur, end_val);
}
//===================================================================
void pwm_fade_out_from_current(uint8_t end_val)
{
    uint8_t cur = (uint8_t)ledc_get_duty(BL_LEDC_MODE, BL_LEDC_CHANNEL);
    pwm_fade_out(cur, end_val);
}
//===================================================================
void show_photo_with_fade(const char *filepath, uint8_t fade_min, uint8_t fade_max, uint32_t display_ms)
{
    pwm_fade_out_from_current(fade_min);
    wyswietl_jpeg_ze_spiffs(filepath);
    pwm_fade_in(fade_min, fade_max);

    uint16_t tx = 0, ty = 0;
    uint32_t elapsed = 0;
    while (elapsed < display_ms)
    {
        if (gk_get_touch(&tx, &ty))
        {
            while (gk_get_touch(&tx, &ty))
                vTaskDelay(pdMS_TO_TICKS(20));
            vTaskDelay(pdMS_TO_TICKS(150)); // Czas na wygaszenie bufora GT911
            while (gk_get_touch(&tx, &ty))  // Opróżnienie ewentualnych resztek z kolejki
                vTaskDelay(pdMS_TO_TICKS(20));
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(50));
        elapsed += 50;
    }

    pwm_fade_out_from_current(fade_min);
}
//===================================================================
void draw_common_menu_base(void)
{
    // MINUS X 40-240 Y 165-390
    // PLUS  784-984  165-390
    // DONE  312-712 450-540

    // A. Czyszczenie ekranu na czarno
    safe_clear_screen(back_buffer, 0x0000);

    // D. Rysowanie elementów interfejsu (Przyciski sterujące: PLUS, MINUS, DONE)
    // Format: draw_hollow_rectangle(buffer, buf_w, buf_h, x, y, w, h, grubość, kolor)
    // Rysowanie ramki MINUS (od X=50, Y=220, szerokość=250, wysokość=300)
    draw_clock_perfect_monospace(back_buffer, LCD_H_RES, LCD_V_RES, digital_7_ttf, "-", 70, 165, 95.0f, 0xFFFF);
    draw_hollow_rectangle(back_buffer, LCD_H_RES, LCD_V_RES, 30, 130, 160, 180, 4, 0xFFFF);

    // Rysowanie ramki PLUS (od X=980, Y=220, szerokość=250, wysokość=300)
    draw_clock_perfect_monospace(back_buffer, LCD_H_RES, LCD_V_RES, digital_7_ttf, "+", 655, 165, 95.0f, 0xFFFF);
    draw_hollow_rectangle(back_buffer, LCD_H_RES, LCD_V_RES, 610, 130, 160, 180, 4, 0xFFFF);

    // Rysowanie ramki DONE (od X=390, Y=600, szerokość=500, wysokość=120)
    draw_text(back_buffer, LCD_H_RES, LCD_V_RES, "DONE", 315, 350, 85.0f, 0xFFFF);
    draw_hollow_rectangle(back_buffer, LCD_H_RES, LCD_V_RES, 244, 360, 312, 72, 4, 0xFFFF);
}
//===================================================================
int edit_number_menu(const char *title, int title_x, int start_val, int min_val, int max_val, bool is_year)
{
    // uint16_t old_touchX = 9999;
    // uint16_t old_touchY = 9999;
    // !!!
    char txt_val[16];
    uint16_t touchX = 0, touchY = 0;
    int hold_counter = 0, val = start_val;
    bool content_changed = true;

    draw_common_menu_base();
    draw_text(back_buffer, LCD_H_RES, LCD_V_RES, title, title_x, 12, 90.0f, 0xFFFF);
    snprintf(txt_val, sizeof(txt_val), is_year ? "%04d" : "%02d", val);
    draw_clock_perfect_monospace(back_buffer, LCD_H_RES, LCD_V_RES, digital_7_ttf, txt_val, is_year ? 220 : 295, 145,
                                 is_year ? 110.0f : 140.0f, 0xFFFF);

    flush_screen_vsync();
    memcpy(back_buffer, (void *)fbs[active_fb_idx], LCD_H_RES * LCD_V_RES * 2);

    global_is_touched = false;
    global_touchX = 0;
    global_touchY = 0;
    vTaskResume(hTaskHardwareTouchDriver);
    wait_for_release();
    vTaskDelay(pdMS_TO_TICKS(100));

    while (is_editing_time)
    {
        touchX = global_touchX;
        touchY = global_touchY;

        // MINUS X 40-240 Y 165-390
        // PLUS  784-984  165-390
        // DONE  312-712 450-540

        if (touchX > 0 && touchY > 0)
        {
            // MINUS button pressed
            // if (touchX >= 200 && touchX <= 600 && touchY >= 50 && touchY <= 350 && (hold_counter == 1 ||
            // (hold_counter > 500 && hold_counter % 15 == 0)))
            if (touchX >= 30 && touchX <= 190 && touchY >= 130 && touchY <= 310 &&
                (hold_counter == 1 || (hold_counter > 10 && hold_counter % 2 == 0)))
            {
                val = (val <= min_val) ? max_val : val - 1;
                content_changed = true;
            }
            // PLUS button pressed
            // else if (touchX >= 200 && touchX <= 600 && touchY >= 950 && touchY <= 1250 && (hold_counter == 1 ||
            // (hold_counter > 500 && hold_counter % 15 == 0)))
            else if (touchX >= 610 && touchX <= 770 && touchY >= 130 && touchY <= 310 &&
                     (hold_counter == 1 || (hold_counter > 10 && hold_counter % 2 == 0)))
            {
                val = (val >= max_val) ? min_val : val + 1;
                content_changed = true;
            }
            // DONE button pressed
            else if (touchX >= 244 && touchX <= 556 && touchY >= 360 && touchY <= 432)
            {
                vTaskSuspend(hTaskHardwareTouchDriver);
                break;
            }

            hold_counter++;
        }
        else
        {

            hold_counter = 0;
        }

        // =========================================================================
        // NIEZALEŻNE ODŚWIEŻANIE DEBUGERA DOTYKU (BEZ ZAKŁÓCANIA REPETYCJI!)
        // =========================================================================
        bool need_flush = content_changed;

        // if (touchX > 0 && touchY > 0)
        // {
        //     if (touchX != old_touchX || touchY != old_touchY)
        //     {
        //         old_touchX = touchX;
        //         old_touchY = touchY;
        //         // Rysujemy debuger dotyku (pole o szerokości 300 idealnie mieści się przed ramką minusa)
        //         draw_rectangle(back_buffer, LCD_H_RES, LCD_V_RES, 7, 7, 300, 35, 0x0000);
        //         show_debug_touch(touchX, touchY);
        //         need_flush = true;
        //     }
        // }

        // Obsługa zmiany cyfry

        if (content_changed)
        {
            snprintf(txt_val, sizeof(txt_val), is_year ? "%04d" : "%02d", val);
            draw_rectangle(back_buffer, LCD_H_RES, LCD_V_RES, 195, 120, 410, 210, 0x0000);
            draw_clock_perfect_monospace(back_buffer, LCD_H_RES, LCD_V_RES, digital_7_ttf, txt_val, is_year ? 220 : 295,
                                         145, is_year ? 110.0f : 140.0f, 0xFFFF);
            content_changed = false;
        }

        if (need_flush)
        {
            flush_screen_vsync();
            memcpy(back_buffer, (void *)fbs[active_fb_idx], LCD_H_RES * LCD_V_RES * 2);
            content_changed = false;
        }

        vTaskDelay(pdMS_TO_TICKS(15));
    }
    vTaskSuspend(hTaskHardwareTouchDriver);
    wait_for_release();
    return val;
}
//===================================================================
// ZWRACA MAKSYMALNĄ LICZBĘ DNI DLA PODANEGO MIESIĄCA I ROKU (UWZGLĘDNIA LATA PRZESTĘPNE)
//=====================================================================================================
uint8_t get_max_days_in_month(int year, uint8_t month)
{
    if (month == 2)
    {
        // Rok przestępny: podzielny przez 4, ale nie przez 100, chyba że podzielny przez 400
        if ((year % 4 == 0 && year % 100 != 0) || (year % 400 == 0))
        {
            return 29;
        }
        return 28;
    }
    // Kwiecień, Czerwiec, Wrzesień, Listopad mają 30 dni
    if (month == 4 || month == 6 || month == 9 || month == 11)
    {
        return 30;
    }
    return 31;
}
//===================================================================
static void backup_epoch_to_chip(time_t ep)
{
    struct tm u = {};
    gmtime_r(&ep, &u);

    ds3231_time_t w = {};
    w.second = u.tm_sec;
    w.minute = u.tm_min;
    w.hour = u.tm_hour;
    w.day = u.tm_mday;
    w.month = u.tm_mon + 1;
    w.year = u.tm_year + 1900;
    w.weekday = u.tm_wday;

    (void)gk_rtc_set_time(&w);
}
//===================================================================
static void commit_local_tm(struct tm *loc)
{
    loc->tm_isdst = -1;
    time_t ep = mktime(loc);
    struct timeval tv = {.tv_sec = ep, .tv_usec = 0};
    settimeofday(&tv, nullptr);
    backup_epoch_to_chip(ep);
}
//===================================================================
void reset_seconds_to_zero(void)
{
    time_t now = time(nullptr);
    struct tm loc = {};
    localtime_r(&now, &loc);

    loc.tm_sec = 59;
    commit_local_tm(&loc);

    printf("[RTC] Sekundy wyzerowane w układzie zewnętrznym DS3231.\n");
    printf("[RTC] Wewnętrzne RTC ESP32P4 zsynchronizowane z nową bazą czasu.\n");
}
//===================================================================
void set_minutes_menu(void)
{
    time_t now = time(nullptr);
    struct tm loc = {};
    localtime_r(&now, &loc);

    uint8_t new_min = edit_number_menu("SET MINUTS", 195, loc.tm_min, 0, 59, false);

    now = time(nullptr);
    localtime_r(&now, &loc);
    loc.tm_min = new_min;
    commit_local_tm(&loc);
}
//===================================================================
void set_hours_menu(void)
{
    time_t now = time(nullptr);
    struct tm loc = {};
    localtime_r(&now, &loc);

    uint8_t new_h = edit_number_menu("SET HOURS", 215, loc.tm_hour, 0, 23, false);

    now = time(nullptr);
    localtime_r(&now, &loc);
    loc.tm_hour = new_h;
    commit_local_tm(&loc);
}
//===================================================================
void set_day_menu(void)
{
    wait_for_release();

    time_t now = time(nullptr);
    struct tm loc = {};
    localtime_r(&now, &loc);

    uint8_t max_d = get_max_days_in_month(loc.tm_year + 1900, loc.tm_mon + 1);
    uint8_t new_d = edit_number_menu("SET DAY", 245, loc.tm_mday, 1, max_d, false);

    now = time(nullptr);
    localtime_r(&now, &loc);
    loc.tm_mday = new_d;
    commit_local_tm(&loc);
}
//===================================================================
void set_month_menu(void)
{
    wait_for_release();

    time_t now = time(nullptr);
    struct tm loc = {};
    localtime_r(&now, &loc);

    uint8_t new_m = edit_number_menu("SET MONTH", 210, loc.tm_mon + 1, 1, 12, false);

    now = time(nullptr);
    localtime_r(&now, &loc);
    loc.tm_mon = new_m - 1;

    uint8_t max_d = get_max_days_in_month(loc.tm_year + 1900, new_m);
    if (loc.tm_mday > max_d)
    {
        loc.tm_mday = max_d;
    }

    commit_local_tm(&loc);
}
//===================================================================
void set_year_menu(void)
{
    time_t now = time(nullptr);
    struct tm loc = {};
    localtime_r(&now, &loc);

    int start_y = loc.tm_year + 1900;
    int new_y = edit_number_menu("SET YEAR", 230, start_y, 2026, 2099, true);

    now = time(nullptr);
    localtime_r(&now, &loc);
    loc.tm_year = new_y - 1900;

    uint8_t max_d = get_max_days_in_month(new_y, loc.tm_mon + 1);
    if (loc.tm_mday > max_d)
    {
        loc.tm_mday = max_d;
    }

    commit_local_tm(&loc);
}
//===================================================================
void print_internal_ram_stats(const char *etap)
{
    size_t free_internal = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    size_t min_free_internal = heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL);
    size_t largest_block = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL);

    printf("[SRAM_STAT - %s] Wolne teraz: %u KB (%u B) | Najmniej w historii: %u KB | Najwiekszy blok: %u KB\n", etap,
           free_internal / 1024, free_internal, min_free_internal / 1024, largest_block / 1024);
}
//===================================================================
void nothing__TO__DO(void)
{
    __asm__ volatile("nop");
}
//===================================================================
