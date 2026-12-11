#pragma once
#include <stdbool.h>
#include <stddef.h>

void start_wifi_portal(void);
void stop_wifi_portal(void);
bool is_wifi_portal_active(void);
bool was_wifi_credentials_saved(void);
bool start_ota_ap_mode(void);
void stop_ota_mode(void);
bool start_ota_sta_mode(char *out_ip, size_t max_len);
