#pragma once

/*
 * Ethernet uplink: brings up the internal EMAC + RMII PHY, then forwards every link_msg_t taken
 * from in_queue to the server as an HTTP POST with a JSON body:
 *   {"device":"<name>","value":<int32>,"session_id":<int64>}
 *
 * A message is removed from the queue only after the server answers 2xx; on network or server
 * errors it is retried with backoff, so ordering is preserved and nothing is lost while the link
 * is down (the producer sees a full queue instead).
 */

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    const char *url;         /* http:// or https:// (certificate bundle); copied */
    QueueHandle_t in_queue;  /* items are link_msg_t */
    int core_id;             /* core for the EMAC rx task and the HTTP task */
    UBaseType_t task_prio;
    uint32_t task_stack;
    int http_timeout_ms;
    uint32_t probe_interval_ms; /* idle health check (GET) when no message was sent for this long */
    /* Board wiring */
    int phy_addr;
    int phy_power_gpio;      /* enables the PHY 50 MHz oscillator, -1 if none */
    int mdc_gpio;
    int mdio_gpio;
    int rmii_clk_gpio;       /* external 50 MHz clock input */
} eth_uplink_config_t;

/* WT32-ETH01: LAN8720 at address 1, oscillator enable on GPIO16, clock in on GPIO0. */
#define ETH_UPLINK_WT32_ETH01_CONFIG(server_url, queue) \
    {                                                   \
        .url = (server_url),                            \
        .in_queue = (queue),                            \
        .core_id = 0,                                   \
        .task_prio = 5,                                 \
        .task_stack = 8192, /* TLS handshake */        \
        .http_timeout_ms = 5000,                        \
        .probe_interval_ms = 5000,                      \
        .phy_addr = 1,                                  \
        .phy_power_gpio = 16,                           \
        .mdc_gpio = 23,                                 \
        .mdio_gpio = 18,                                \
        .rmii_clk_gpio = 0,                             \
    }

/*
 * Must be called from a task running on cfg->core_id: the EMAC driver pins its rx task to the
 * installing core. Initializes esp_netif and the default event loop. Single instance.
 */
esp_err_t eth_uplink_start(const eth_uplink_config_t *cfg);

/*
 * true when the last exchange with the server succeeded: a POST got 2xx, or the idle probe got
 * any answer below 500. false before the first exchange, after a failure and while the link/IP is down.
 */
bool eth_uplink_server_ok(void);

#ifdef __cplusplus
}
#endif
