#pragma once

/*
 * Device side of the SPI link: the ESP device is SPI master and pushes JSON payloads to the controller,
 * which POSTs them to the server unchanged.
 * Copy components/link_proto and components/spi_link_master into the device project.
 *
 * spi_link_master_send() returns only after the controller confirmed the message is queued
 * (DATA transaction, then POLL transaction to fetch the reply), retrying while the controller
 * reports BUSY or CRC errors until timeout.
 */

#include "driver/spi_master.h"
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "link_proto.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    spi_host_device_t host;
    int gpio_mosi;
    int gpio_miso;
    int gpio_sclk;
    int gpio_cs;
    int gpio_ready;   /* input: handshake from the controller */
    uint8_t mode;     /* must match the controller */
    int clock_hz;     /* ESP32 SPI slave with DMA: keep <= 10 MHz */
} spi_link_master_config_t;

#define SPI_LINK_MASTER_DEFAULT_CONFIG() \
    {                                    \
        .host = SPI2_HOST,               \
        .gpio_mosi = -1,                 \
        .gpio_miso = -1,                 \
        .gpio_sclk = -1,                 \
        .gpio_cs = -1,                   \
        .gpio_ready = -1,                \
        .mode = 0,                       \
        .clock_hz = 8 * 1000 * 1000,     \
    }

/* Installs the SPI bus/device and the ready-line ISR (calls gpio_install_isr_service if needed). */
esp_err_t spi_link_master_init(const spi_link_master_config_t *cfg);

/*
 * Sends one JSON object (len bytes, see link_payload_valid). Thread safe.
 * ESP_OK: controller queued it. ESP_ERR_INVALID_ARG: payload empty, too long or not {...}.
 * ESP_ERR_TIMEOUT: no ready signal / still BUSY when timeout expired.
 */
esp_err_t spi_link_master_send(const char *payload, size_t len, TickType_t timeout);

/* spi_link_master_send() for a NUL-terminated JSON string. */
esp_err_t spi_link_send(const char *json, TickType_t timeout);

/*
 * Idle keep-alive: one POLL frame, no message is queued. Call every ~500 ms while nothing is sent so
 * the controller's link LED stays solid (it blinks after 2 s without a valid frame).
 * ESP_OK: frame exchanged. ESP_ERR_TIMEOUT: controller not ready.
 */
esp_err_t spi_link_master_heartbeat(TickType_t timeout);

#ifdef __cplusplus
}
#endif
