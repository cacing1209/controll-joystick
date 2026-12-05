#pragma once

/*
 * Arduino port of components/spi_link_master (ESP-IDF). Same wire protocol (link_proto) and behaviour:
 * the ESP32 is SPI master and pushes JSON payloads to the controller, which POSTs them to the server unchanged.
 *
 * spi_link_master_send() returns only after the controller confirmed the message is queued
 * (DATA transaction, then POLL transaction to fetch the reply), retrying while the controller
 * reports BUSY or CRC errors until timeout.
 */

#include <Arduino.h>
#include <SPI.h>
#include "link_proto.h"

struct spi_link_master_config_t
{
    uint8_t spi_bus; /* VSPI or HSPI */
    int8_t gpio_mosi;
    int8_t gpio_miso;
    int8_t gpio_sclk;
    int8_t gpio_cs;
    int8_t gpio_ready; /* input: handshake from the controller */
    uint8_t mode;      /* SPI_MODE0..3, must match the controller */
    uint32_t clock_hz; /* ESP32 SPI slave with DMA: keep <= 10 MHz */
};

#define SPI_LINK_MASTER_DEFAULT_CONFIG() \
    {                                    \
        .spi_bus = VSPI,                 \
        .gpio_mosi = -1,                 \
        .gpio_miso = -1,                 \
        .gpio_sclk = -1,                 \
        .gpio_cs = -1,                   \
        .gpio_ready = -1,                \
        .mode = SPI_MODE0,               \
        .clock_hz = 8 * (1000 * 1000),   \
    }

/* Starts the SPI bus and the ready-line interrupt. ESP_ERR_INVALID_STATE if called twice. */
esp_err_t spi_link_master_init(const spi_link_master_config_t *cfg);

/*
 * Sends one JSON object (len bytes, see link_payload_valid). Thread safe.
 * ESP_OK: controller queued it. ESP_ERR_INVALID_ARG: payload empty, too long or not {...}.
 * ESP_ERR_TIMEOUT: no ready signal / still BUSY when timeout_ms expired.
 */
esp_err_t spi_link_master_send(const char *payload, size_t len, uint32_t timeout_ms);

/* spi_link_master_send() for a NUL-terminated JSON string. */
esp_err_t spi_link_send(const char *json, uint32_t timeout_ms);

/*
 * Idle keep-alive: one POLL frame, no message is queued. Call every ~500 ms while nothing is sent so
 * the controller's link LED stays solid (it blinks after 2 s without a valid frame).
 * ESP_OK: frame exchanged. ESP_ERR_TIMEOUT: controller not ready.
 */
esp_err_t spi_link_master_heartbeat(uint32_t timeout_ms);
