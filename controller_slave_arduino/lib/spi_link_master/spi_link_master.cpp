#include "spi_link_master.h"

#include <string.h>
#include <esp_random.h>
#include <freertos/semphr.h>

#define RETRY_DELAY_MS 20

static spi_link_master_config_t s_cfg;
static SPIClass *s_spi;
static SemaphoreHandle_t s_ready; /* given on every rising edge of the ready line */
static SemaphoreHandle_t s_lock;
static uint8_t s_tx[LINK_FRAME_SIZE];
static uint8_t s_rx[LINK_FRAME_SIZE];
static uint16_t s_seq;

static void IRAM_ATTR on_ready_edge()
{
    BaseType_t woken = pdFALSE;
    xSemaphoreGiveFromISR(s_ready, &woken);
    if (woken)
    {
        portYIELD_FROM_ISR();
    }
}

static TickType_t remaining(TickType_t start, TickType_t timeout)
{
    if (timeout == portMAX_DELAY)
    {
        return portMAX_DELAY;
    }
    TickType_t elapsed = xTaskGetTickCount() - start;
    return elapsed >= timeout ? 0 : timeout - elapsed;
}

/* One full-duplex frame exchange, gated on the controller having armed a transaction. */
static esp_err_t exchange(TickType_t start, TickType_t timeout)
{
    /* The edge can be missed if the controller armed before our ISR existed: fall back to the level. */
    if (xSemaphoreTake(s_ready, remaining(start, timeout)) != pdTRUE && digitalRead(s_cfg.gpio_ready) == LOW)
    {
        return ESP_ERR_TIMEOUT;
    }
    s_spi->beginTransaction(SPISettings(s_cfg.clock_hz, MSBFIRST, s_cfg.mode));
    digitalWrite(s_cfg.gpio_cs, LOW);
    s_spi->transferBytes(s_tx, s_rx, LINK_FRAME_SIZE);
    delayMicroseconds(1); /* hold CS after the last clock: slave must not miss the last bit */
    digitalWrite(s_cfg.gpio_cs, HIGH);
    s_spi->endTransaction();
    return ESP_OK;
}

esp_err_t spi_link_master_send(const link_msg_t *msg, uint32_t timeout_ms)
{
    if (s_spi == nullptr)
    {
        log_e("not initialized");
        return ESP_ERR_INVALID_STATE;
    }
    if (msg == nullptr || !link_device_name_valid(msg->device))
    {
        log_e("invalid device");
        return ESP_ERR_INVALID_ARG;
    }

    TickType_t timeout = timeout_ms == UINT32_MAX ? portMAX_DELAY : pdMS_TO_TICKS(timeout_ms);
    TickType_t start = xTaskGetTickCount();
    if (xSemaphoreTake(s_lock, timeout) != pdTRUE)
    {
        return ESP_ERR_TIMEOUT;
    }
    uint16_t seq = ++s_seq;
    esp_err_t err;
    for (;;)
    {
        link_encode_data(s_tx, seq, msg);
        err = exchange(start, timeout);
        if (err != ESP_OK)
        {
            break;
        }
        link_encode_poll(s_tx, seq);
        err = exchange(start, timeout);
        if (err != ESP_OK)
        {
            break;
        }

        uint16_t ack = 0;
        link_status_t status = LINK_STATUS_NONE;
        esp_err_t derr = link_decode_reply(s_rx, &ack, &status);
        if (derr == ESP_OK && ack == seq && status == LINK_STATUS_OK)
        {
            err = ESP_OK;
            break;
        }
        log_d("seq=%u not acked (decode=%s ack=%u status=%d), retrying", seq, esp_err_to_name(derr), ack, status);
        if (remaining(start, timeout) == 0)
        {
            err = ESP_ERR_TIMEOUT;
            break;
        }
        if (derr == ESP_OK && status == LINK_STATUS_BUSY)
        {
            vTaskDelay(pdMS_TO_TICKS(RETRY_DELAY_MS));
        }
    }
    xSemaphoreGive(s_lock);
    return err;
}

esp_err_t spi_link_send(const char *device, int32_t value, int64_t session_id, uint32_t timeout_ms)
{
    if (!link_device_name_valid(device))
    {
        log_e("invalid device");
        return ESP_ERR_INVALID_ARG;
    }
    link_msg_t msg = {};
    msg.value = value;
    msg.session_id = session_id;
    strlcpy(msg.device, device, sizeof(msg.device));
    return spi_link_master_send(&msg, timeout_ms);
}

esp_err_t spi_link_master_heartbeat(uint32_t timeout_ms)
{
    if (s_spi == nullptr)
    {
        return ESP_ERR_INVALID_STATE;
    }
    TickType_t timeout = timeout_ms == UINT32_MAX ? portMAX_DELAY : pdMS_TO_TICKS(timeout_ms);
    TickType_t start = xTaskGetTickCount();
    if (xSemaphoreTake(s_lock, timeout) != pdTRUE)
    {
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
    if (cfg == nullptr)
    {
        return ESP_ERR_INVALID_ARG;
    }
    if (s_spi != nullptr)
    {
        return ESP_ERR_INVALID_STATE;
    }
    s_cfg = *cfg;
    /* Random start so a rebooted device never repeats the controller's last acknowledged seq. */
    s_seq = (uint16_t)esp_random();

    s_ready = xSemaphoreCreateBinary();
    s_lock = xSemaphoreCreateMutex();
    if (s_ready == nullptr || s_lock == nullptr)
    {
        return ESP_ERR_NO_MEM;
    }

    /* CS driven by hand so it stays low for the whole frame. */
    pinMode(cfg->gpio_cs, OUTPUT);
    digitalWrite(cfg->gpio_cs, HIGH);
    s_spi = new SPIClass(cfg->spi_bus);
    s_spi->begin(cfg->gpio_sclk, cfg->gpio_miso, cfg->gpio_mosi, -1);

    pinMode(cfg->gpio_ready, INPUT_PULLDOWN); /* controller absent -> not ready */
    attachInterrupt(digitalPinToInterrupt(cfg->gpio_ready), on_ready_edge, RISING);
    log_i("master on bus %u, %u Hz, mode %u", cfg->spi_bus, cfg->clock_hz, cfg->mode);
    return ESP_OK;
}
