#include "eth_uplink.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include "freertos/event_groups.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "esp_check.h"
#include "esp_crt_bundle.h"
#include "esp_eth.h"
#include "esp_event.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "link_proto.h"

#if !CONFIG_ETH_USE_ESP32_EMAC
#error "eth_uplink needs the internal EMAC (ESP32 / ESP32-P4, e.g. WT32-ETH01); this target has none"
#endif

static const char *TAG = "eth_uplink";

#define BIT_GOT_IP     BIT0
#define BACKOFF_MIN_MS 250
#define BACKOFF_MAX_MS 10000
/* {"device":"<31>","value":-2147483648,"session_id":-9223372036854775808} */
#define JSON_MAX       (64 + LINK_DEVICE_MAX_LEN + 11 + 20)

static eth_uplink_config_t s_cfg;
static EventGroupHandle_t s_events;
static TaskHandle_t s_task;
static volatile bool s_server_ok; /* last exchange with the server succeeded */

static void on_eth_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    switch (id) {
    case ETHERNET_EVENT_CONNECTED:
        ESP_LOGI(TAG, "link up");
        break;
    case ETHERNET_EVENT_DISCONNECTED:
        ESP_LOGW(TAG, "link down");
        xEventGroupClearBits(s_events, BIT_GOT_IP);
        s_server_ok = false;
        break;
    default:
        break;
    }
}

static void on_ip_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (id == IP_EVENT_ETH_GOT_IP) {
        const ip_event_got_ip_t *ev = data;
        ESP_LOGI(TAG, "got ip " IPSTR " gw " IPSTR, IP2STR(&ev->ip_info.ip), IP2STR(&ev->ip_info.gw));
        xEventGroupSetBits(s_events, BIT_GOT_IP);
    } else if (id == IP_EVENT_ETH_LOST_IP) {
        ESP_LOGW(TAG, "lost ip");
        xEventGroupClearBits(s_events, BIT_GOT_IP);
        s_server_ok = false;
    }
}

static esp_err_t eth_driver_start(void)
{
    if (s_cfg.phy_power_gpio >= 0) {
        gpio_config_t io = {.pin_bit_mask = BIT64(s_cfg.phy_power_gpio), .mode = GPIO_MODE_OUTPUT};
        ESP_RETURN_ON_ERROR(gpio_config(&io), TAG, "phy power gpio");
        gpio_set_level(s_cfg.phy_power_gpio, 1);
        vTaskDelay(pdMS_TO_TICKS(10)); /* oscillator start-up */
    }

    eth_mac_config_t mac_cfg = ETH_MAC_DEFAULT_CONFIG();
    mac_cfg.flags |= ETH_MAC_FLAG_PIN_TO_CORE;
    eth_esp32_emac_config_t emac_cfg = ETH_ESP32_EMAC_DEFAULT_CONFIG();
    emac_cfg.smi_gpio.mdc_num = s_cfg.mdc_gpio;
    emac_cfg.smi_gpio.mdio_num = s_cfg.mdio_gpio;
    emac_cfg.clock_config.rmii.clock_mode = EMAC_CLK_EXT_IN;
    emac_cfg.clock_config.rmii.clock_gpio = s_cfg.rmii_clk_gpio;

    eth_phy_config_t phy_cfg = ETH_PHY_DEFAULT_CONFIG();
    phy_cfg.phy_addr = s_cfg.phy_addr;
    phy_cfg.reset_gpio_num = -1;

    esp_eth_mac_t *mac = esp_eth_mac_new_esp32(&emac_cfg, &mac_cfg);
    ESP_RETURN_ON_FALSE(mac, ESP_FAIL, TAG, "create MAC failed");
    esp_eth_phy_t *phy = esp_eth_phy_new_generic(&phy_cfg);
    if (phy == NULL) {
        mac->del(mac);
        ESP_LOGE(TAG, "create PHY failed");
        return ESP_FAIL;
    }
    esp_eth_handle_t eth = NULL;
    esp_eth_config_t eth_cfg = ETH_DEFAULT_CONFIG(mac, phy);
    esp_err_t err = esp_eth_driver_install(&eth_cfg, &eth);
    if (err != ESP_OK) {
        mac->del(mac);
        phy->del(phy);
        ESP_LOGE(TAG, "driver install: %s", esp_err_to_name(err));
        return err;
    }

    ESP_RETURN_ON_ERROR(esp_netif_init(), TAG, "netif init");
    err = esp_event_loop_create_default();
    ESP_RETURN_ON_FALSE(err == ESP_OK || err == ESP_ERR_INVALID_STATE, err, TAG, "event loop");
    esp_netif_config_t netif_cfg = ESP_NETIF_DEFAULT_ETH();
    esp_netif_t *netif = esp_netif_new(&netif_cfg);
    ESP_RETURN_ON_FALSE(netif, ESP_FAIL, TAG, "netif new");
    ESP_RETURN_ON_ERROR(esp_netif_attach(netif, esp_eth_new_netif_glue(eth)), TAG, "netif attach");
    ESP_RETURN_ON_ERROR(esp_event_handler_register(ETH_EVENT, ESP_EVENT_ANY_ID, on_eth_event, NULL), TAG, "eth evt");
    ESP_RETURN_ON_ERROR(esp_event_handler_register(IP_EVENT, ESP_EVENT_ANY_ID, on_ip_event, NULL), TAG, "ip evt");
    return esp_eth_start(eth);
}

/* Returns true when the server acknowledged the message with 2xx. */
static bool post_msg(esp_http_client_handle_t http, const link_msg_t *msg)
{
    char body[JSON_MAX];
    int len = snprintf(body, sizeof(body), "{\"device\":\"%s\",\"value\":%" PRId32 ",\"session_id\":%" PRId64 "}",
                       msg->device, msg->value, msg->session_id);
    esp_http_client_set_post_field(http, body, len);
    esp_err_t err = esp_http_client_perform(http);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "POST %s failed: %s", msg->device, esp_err_to_name(err));
        esp_http_client_close(http);
        s_server_ok = false;
        return false;
    }
    int status = esp_http_client_get_status_code(http);
    if (status < 200 || status >= 300) {
        ESP_LOGW(TAG, "POST %s -> HTTP %d", msg->device, status);
        s_server_ok = false;
        return false;
    }
    ESP_LOGD(TAG, "POST %s value=%" PRId32 " session=%" PRId64 " -> %d", msg->device, msg->value,
             msg->session_id, status);
    s_server_ok = true;
    return true;
}

/*
 * Idle health check: GET on the same URL. Any answer below 500 means the server itself replied
 * (the test server answers 405); 5xx comes from a proxy/tunnel whose backend is down.
 */
static void probe_server(esp_http_client_handle_t http)
{
    esp_http_client_set_method(http, HTTP_METHOD_GET);
    esp_http_client_set_post_field(http, NULL, 0);
    esp_err_t err = esp_http_client_perform(http);
    int status = err == ESP_OK ? esp_http_client_get_status_code(http) : 0;
    esp_http_client_set_method(http, HTTP_METHOD_POST);
    esp_http_client_set_header(http, "Content-Type", "application/json");
    if (err != ESP_OK) {
        esp_http_client_close(http);
    }
    bool ok = err == ESP_OK && status > 0 && status < 500;
    if (ok != s_server_ok) {
        if (ok) {
            ESP_LOGI(TAG, "server reachable (HTTP %d)", status);
        } else {
            ESP_LOGW(TAG, "server unreachable: %s, HTTP %d", esp_err_to_name(err), status);
        }
    }
    s_server_ok = ok;
}

static void uplink_task(void *arg)
{
    esp_http_client_config_t http_cfg = {
        .url = s_cfg.url,
        .method = HTTP_METHOD_POST,
        .timeout_ms = s_cfg.http_timeout_ms,
        .keep_alive_enable = true,
        .crt_bundle_attach = esp_crt_bundle_attach,
    };
    esp_http_client_handle_t http = esp_http_client_init(&http_cfg);
    if (http == NULL) {
        ESP_LOGE(TAG, "http client init failed");
        vTaskDelete(NULL);
        return;
    }
    esp_http_client_set_header(http, "Content-Type", "application/json");

    uint32_t backoff_ms = BACKOFF_MIN_MS;
    TickType_t last_contact = xTaskGetTickCount();
    const TickType_t probe_every = pdMS_TO_TICKS(s_cfg.probe_interval_ms);
    link_msg_t msg;
    for (;;) {
        xEventGroupWaitBits(s_events, BIT_GOT_IP, pdFALSE, pdTRUE, portMAX_DELAY);
        if (xQueuePeek(s_cfg.in_queue, &msg, probe_every) != pdTRUE) {
            if (xTaskGetTickCount() - last_contact >= probe_every) {
                probe_server(http);
                last_contact = xTaskGetTickCount();
            }
            continue;
        }
        last_contact = xTaskGetTickCount();
        if (post_msg(http, &msg)) {
            xQueueReceive(s_cfg.in_queue, &msg, 0); /* single consumer: same item as peeked */
            backoff_ms = BACKOFF_MIN_MS;
        } else {
            vTaskDelay(pdMS_TO_TICKS(backoff_ms));
            backoff_ms = backoff_ms * 2 > BACKOFF_MAX_MS ? BACKOFF_MAX_MS : backoff_ms * 2;
        }
    }
}

bool eth_uplink_server_ok(void)
{
    return s_server_ok;
}

esp_err_t eth_uplink_start(const eth_uplink_config_t *cfg)
{
    ESP_RETURN_ON_FALSE(cfg && cfg->url && cfg->in_queue, ESP_ERR_INVALID_ARG, TAG, "url/in_queue required");
    ESP_RETURN_ON_FALSE(cfg->core_id == xPortGetCoreID(), ESP_ERR_INVALID_STATE, TAG,
                        "call from core %d (EMAC task pins to the installing core)", cfg->core_id);
    ESP_RETURN_ON_FALSE(s_task == NULL, ESP_ERR_INVALID_STATE, TAG, "already started");

    s_cfg = *cfg;
    s_cfg.url = strdup(cfg->url);
    s_events = xEventGroupCreate();
    ESP_RETURN_ON_FALSE(s_cfg.url && s_events, ESP_ERR_NO_MEM, TAG, "no mem");
    ESP_RETURN_ON_ERROR(eth_driver_start(), TAG, "ethernet start");
    ESP_RETURN_ON_FALSE(xTaskCreatePinnedToCore(uplink_task, "eth_uplink", cfg->task_stack, NULL, cfg->task_prio,
                                                &s_task, cfg->core_id) == pdPASS,
                        ESP_ERR_NO_MEM, TAG, "task create");
    ESP_LOGI(TAG, "forwarding to %s on core %d", s_cfg.url, cfg->core_id);
    return ESP_OK;
}
