#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "esp_err.h"
#include "esp_log.h"
#include "sdkconfig.h"

#include "eth_uplink.h"
#include "link_proto.h"
#include "spi_link_slave.h"

#define DEBUG_SYS 1
/* 1 = tanpa SPI: kirim "ping" ke server tiap PING_PERIOD_MS untuk tes uplink (pong = "-> 200" di log). */
#define PING_PONG 1
#define PING_PERIOD_MS 2000

#if PING_PONG
static void ping_task(void *arg)
{
    QueueHandle_t q = arg;
    link_msg_t msg = {.device = "ping"};
    for (;;) {
        msg.value++;
        if (xQueueSend(q, &msg, 0) == pdTRUE) {
            ESP_LOGI("ping", "ping %ld", (long)msg.value);
        } else {
            ESP_LOGW("ping", "ping %ld dropped: queue full (server not answering)", (long)msg.value);
        }
        vTaskDelay(pdMS_TO_TICKS(PING_PERIOD_MS));
    }
}
#endif

/*
 * Core 0: EMAC rx task, lwIP, HTTP uplink task (app_main runs on core 0, so the EMAC driver pins there).
 * Core 1: SPI slave ISR + receive task, filling the message queue.
 */
void app_main(void)
{
#if DEBUG_SYS || PING_PONG
    esp_log_level_set("eth_uplink", ESP_LOG_DEBUG);
#endif
#if DEBUG_SYS
    esp_log_level_set("spi_link_slave", ESP_LOG_DEBUG);
#endif

    QueueHandle_t msgs = xQueueCreate(CONFIG_CONTROLLER_MSG_QUEUE_LEN, sizeof(link_msg_t));
    ESP_ERROR_CHECK(msgs ? ESP_OK : ESP_ERR_NO_MEM);
    eth_uplink_config_t eth_cfg = ETH_UPLINK_WT32_ETH01_CONFIG(CONFIG_CONTROLLER_SERVER_URL, msgs);
    ESP_ERROR_CHECK(eth_uplink_start(&eth_cfg));

#if PING_PONG
    ESP_ERROR_CHECK(xTaskCreatePinnedToCore(ping_task, "ping", 3072, msgs, 5, NULL, 1) == pdPASS ? ESP_OK
                                                                                                  : ESP_ERR_NO_MEM);
#else
    spi_link_slave_config_t spi_cfg = SPI_LINK_SLAVE_WT32_ETH01_CONFIG(msgs);
    ESP_ERROR_CHECK(spi_link_slave_start(&spi_cfg));
#endif
}
