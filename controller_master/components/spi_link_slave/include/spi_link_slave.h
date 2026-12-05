#pragma once

/*
 * Controller side of the SPI link: SPI slave that receives JSON payload frames from an ESP device
 * (SPI master) and pushes them into a FreeRTOS queue.
 *
 * Handshake: gpio_ready goes high when a transaction is armed and low when it completes.
 * The master must wait for a rising edge before every transaction.
 */

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "driver/spi_slave.h"
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    spi_host_device_t host;
    int gpio_mosi;
    int gpio_miso;
    int gpio_sclk;
    int gpio_cs;
    int gpio_ready;          /* output: handshake to the master */
    uint8_t mode;            /* SPI mode, must match the master */
    QueueHandle_t out_queue; /* items are link_msg_t; full queue -> LINK_STATUS_BUSY */
    int core_id;             /* core for the receive task and the SPI ISR */
    UBaseType_t task_prio;
    uint32_t task_stack;
} spi_link_slave_config_t;

/* WT32-ETH01 header pins not used by the LAN8720 / RMII interface. */
#define SPI_LINK_SLAVE_WT32_ETH01_CONFIG(queue) \
    {                                           \
        .host = SPI2_HOST,                      \
        .gpio_mosi = 15,                        \
        .gpio_miso = 4,                         \
        .gpio_sclk = 14,                        \
        .gpio_cs = 32,                          \
        .gpio_ready = 33,                       \
        .mode = 0,                              \
        .out_queue = (queue),                   \
        .core_id = 1,                           \
        .task_prio = 10,                        \
        .task_stack = 4096,                     \
    }

/* Initializes the SPI slave and starts the receive task pinned to cfg->core_id. Single instance. */
esp_err_t spi_link_slave_start(const spi_link_slave_config_t *cfg);

/*
 * true when a valid frame (DATA or POLL) arrived within the last timeout_ms. The device sends an
 * idle POLL heartbeat (spi_link_master_heartbeat), so an attached, idle device still counts as alive.
 */
bool spi_link_slave_alive(uint32_t timeout_ms);

#ifdef __cplusplus
}
#endif
