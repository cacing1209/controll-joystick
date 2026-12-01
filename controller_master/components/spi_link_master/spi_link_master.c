#include "spi_link_master.h"

#include <string.h>
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_random.h"

static const char *TAG = "spi_link_master";

#define RETRY_DELAY_MS 20

static spi_link_master_config_t s_cfg;
static spi_device_handle_t s_dev;
static SemaphoreHandle_t s_ready; /* given on every rising edge of the ready line */
static SemaphoreHandle_t s_lock;
static uint8_t *s_tx;
static uint8_t *s_rx;
static uint16_t s_seq;

static void IRAM_ATTR on_ready_edge(void *arg)
{
    BaseType_t woken = pdFALSE;
    xSemaphoreGiveFromISR(s_ready, &woken);
    if (woken) {
        portYIELD_FROM_ISR();
    }
}

static TickType_t remaining(TickType_t start, TickType_t timeout)
{
    if (timeout == portMAX_DELAY) {
        return portMAX_DELAY;
    }
    TickType_t elapsed = xTaskGetTickCount() - start;
    return elapsed >= timeout ? 0 : timeout - elapsed;
}

/* One full-duplex frame exchange, gated on the controller having armed a transaction. */
static esp_err_t exchange(TickType_t start, TickType_t timeout)
{
    /* The edge can be missed if the controller armed before our ISR existed: fall back to the level. */
    if (xSemaphoreTake(s_ready, remaining(start, timeout)) != pdTRUE && gpio_get_level(s_cfg.gpio_ready) == 0) {
        return ESP_ERR_TIMEOUT;
    }
    spi_transaction_t t = {
        .length = LINK_FRAME_SIZE * 8,
        .tx_buffer = s_tx,
        .rx_buffer = s_rx,
    };
    return spi_device_transmit(s_dev, &t);
}

esp_err_t spi_link_master_send(const link_msg_t *msg, TickType_t timeout)
{
    ESP_RETURN_ON_FALSE(s_dev, ESP_ERR_INVALID_STATE, TAG, "not initialized");
    ESP_RETURN_ON_FALSE(msg && link_device_name_valid(msg->device), ESP_ERR_INVALID_ARG, TAG, "invalid device");

    TickType_t start = xTaskGetTickCount();
    if (xSemaphoreTake(s_lock, timeout) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    uint16_t seq = ++s_seq;
    esp_err_t err;
    for (;;) {
        link_encode_data(s_tx, seq, msg);
        err = exchange(start, timeout);
        if (err != ESP_OK) {
            break;
        }
        link_encode_poll(s_tx, seq);
        err = exchange(start, timeout);
        if (err != ESP_OK) {
            break;
        }

        uint16_t ack = 0;
        link_status_t status = LINK_STATUS_NONE;
        esp_err_t derr = link_decode_reply(s_rx, &ack, &status);
        if (derr == ESP_OK && ack == seq && status == LINK_STATUS_OK) {
            err = ESP_OK;
            break;
        }
        ESP_LOGD(TAG, "seq=%u not acked (decode=%s ack=%u status=%d), retrying", seq, esp_err_to_name(derr), ack,
                 status);
        if (remaining(start, timeout) == 0) {
            err = ESP_ERR_TIMEOUT;
            break;
        }
        if (derr == ESP_OK && status == LINK_STATUS_BUSY) {
            vTaskDelay(pdMS_TO_TICKS(RETRY_DELAY_MS));
        }
    }
    xSemaphoreGive(s_lock);
    return err;
}

esp_err_t spi_link_send(const char *device, int32_t value, int64_t session_id, TickType_t timeout)
{
    link_msg_t msg = {.value = value, .session_id = session_id};
    ESP_RETURN_ON_FALSE(link_device_name_valid(device), ESP_ERR_INVALID_ARG, TAG, "invalid device");
    strlcpy(msg.device, device, sizeof(msg.device));
    return spi_link_master_send(&msg, timeout);
}

esp_err_t spi_link_master_heartbeat(TickType_t timeout)
{
    ESP_RETURN_ON_FALSE(s_dev, ESP_ERR_INVALID_STATE, TAG, "not initialized");
    TickType_t start = xTaskGetTickCount();
    if (xSemaphoreTake(s_lock, timeout) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    /* POLL with the last seq: the controller only refreshes its link-alive timestamp. */
    link_encode_poll(s_tx, s_seq);
    esp_err_t err = exchange(start, timeout);
    xSemaphoreGive(s_lock);
    return err;
}

esp_err_t spi_link_master_init(const spi_link_master_config_t *cfg)
{
    ESP_RETURN_ON_FALSE(cfg, ESP_ERR_INVALID_ARG, TAG, "config required");
    ESP_RETURN_ON_FALSE(s_dev == NULL, ESP_ERR_INVALID_STATE, TAG, "already initialized");
    s_cfg = *cfg;
    /* Random start so a rebooted device never repeats the controller's last acknowledged seq. */
    s_seq = (uint16_t)esp_random();

    s_ready = xSemaphoreCreateBinary();
    s_lock = xSemaphoreCreateMutex();
    ESP_RETURN_ON_FALSE(s_ready && s_lock, ESP_ERR_NO_MEM, TAG, "no mem");

    spi_bus_config_t bus = {
        .mosi_io_num = cfg->gpio_mosi,
        .miso_io_num = cfg->gpio_miso,
        .sclk_io_num = cfg->gpio_sclk,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = LINK_FRAME_SIZE,
    };
    ESP_RETURN_ON_ERROR(spi_bus_initialize(cfg->host, &bus, SPI_DMA_CH_AUTO), TAG, "bus init");
    spi_device_interface_config_t dev = {
        .clock_speed_hz = cfg->clock_hz,
        .mode = cfg->mode,
        .spics_io_num = cfg->gpio_cs,
        .cs_ena_posttrans = 3, /* slave must not miss the last bit */
        .queue_size = 1,
    };
    ESP_RETURN_ON_ERROR(spi_bus_add_device(cfg->host, &dev, &s_dev), TAG, "add device");
    s_tx = spi_bus_dma_memory_alloc(cfg->host, LINK_FRAME_SIZE, 0);
    s_rx = spi_bus_dma_memory_alloc(cfg->host, LINK_FRAME_SIZE, 0);
    ESP_RETURN_ON_FALSE(s_tx && s_rx, ESP_ERR_NO_MEM, TAG, "DMA buffer alloc");

    gpio_config_t io = {
        .pin_bit_mask = BIT64(cfg->gpio_ready),
        .mode = GPIO_MODE_INPUT,
        .pull_down_en = GPIO_PULLDOWN_ENABLE, /* controller absent -> not ready */
        .intr_type = GPIO_INTR_POSEDGE,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&io), TAG, "ready gpio");
    esp_err_t err = gpio_install_isr_service(0);
    ESP_RETURN_ON_FALSE(err == ESP_OK || err == ESP_ERR_INVALID_STATE, err, TAG, "isr service");
    ESP_RETURN_ON_ERROR(gpio_isr_handler_add(cfg->gpio_ready, on_ready_edge, NULL), TAG, "isr add");
    ESP_LOGI(TAG, "master on host %d, %d Hz, mode %u", cfg->host, cfg->clock_hz, cfg->mode);
    return ESP_OK;
}
