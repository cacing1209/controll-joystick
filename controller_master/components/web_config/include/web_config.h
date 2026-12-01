#pragma once

/*
 * Web config page on port 80 (every interface: Ethernet, WiFi station and the setup AP):
 *   GET  /            status page + WiFi network picker
 *   GET  /api/status  JSON status (eth_uplink_get_status)
 *   GET  /api/scan    JSON list of visible networks
 *   POST /api/wifi    form fields ssid, password: saved to NVS, applied without reboot
 * Requires eth_uplink_start() to have run.
 */

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    /* HTTP Basic auth, user "admin". NULL or "" = no login. Copied. */
    const char *password;
    int core_id;
} web_config_config_t;

esp_err_t web_config_start(const web_config_config_t *cfg);

#ifdef __cplusplus
}
#endif
