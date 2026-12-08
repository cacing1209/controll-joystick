#include <inttypes.h>
#include <stdbool.h>
#include <stdio.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <esp_log.h>
#include <esp_mac.h>

#include <comon.h>
#include "spi_link_master.h"

static const char *TAG = "game";

/* Internal state bits, one per button; bit set = active. */
#define BTN_UP (1 << 0)
#define BTN_DOWN (1 << 1)
#define BTN_LEFT (1 << 2)
#define BTN_RIGHT (1 << 3)
#define BTN_PRESSED (1 << 4)

/* Digital joystick + push button: switch to GND, internal pull-up. */
#define PIN_UP GPIO_NUM_25
#define PIN_DOWN GPIO_NUM_26
#define PIN_LEFT GPIO_NUM_27
#define PIN_RIGHT GPIO_NUM_13
#define PIN_PRESSED GPIO_NUM_32

#define POLL_MS 5
#define SEND_TIMEOUT_MS 200
#define HEARTBEAT_MS 500 /* idle POLL so the controller's blue LED stays solid */

static Pins_state inputs[5];
static const int input_bits[5] = {BTN_UP, BTN_DOWN, BTN_LEFT, BTN_RIGHT, BTN_PRESSED};
static const char *const input_names[5] = {"up", "down", "left", "right", "pressed"};
/* Payload codes: u/d/l/r = joystick, a = momentary button (b/c/e reserved for more buttons). */
static const char *const input_codes[5] = {"u", "d", "l", "r", "a"};

static int read_buttons(void)
{
    int b = 0;
    for (int i = 0; i < 5; i++)
    {
        if (read_p(&inputs[i]))
            b |= input_bits[i];
    }
    return b;
}

void app_main(void)
{
    init_p(&inputs[0], PIN_UP);
    init_p(&inputs[1], PIN_DOWN);
    init_p(&inputs[2], PIN_LEFT);
    init_p(&inputs[3], PIN_RIGHT);
    init_p(&inputs[4], PIN_PRESSED);

    /* VSPI pins; must be wired to SPI_LINK_SLAVE_WT32_ETH01_CONFIG on the controller. */
    spi_link_master_config_t cfg = SPI_LINK_MASTER_DEFAULT_CONFIG();
    cfg.host = SPI3_HOST;
    cfg.gpio_mosi = 23; /* -> controller IO15 */
    cfg.gpio_miso = 19; /* <- controller IO4 */
    cfg.gpio_sclk = 18; /* -> controller IO14 */
    cfg.gpio_cs = 5;    /* -> controller IO32 */
    cfg.gpio_ready = 4; /* <- controller IO33 */
    ESP_ERROR_CHECK(spi_link_master_init(&cfg));

    /* "AA:BB:CC:DD:EE:FF", identifies this slave to the server. */
    uint8_t mac[6];
    ESP_ERROR_CHECK(esp_read_mac(mac, ESP_MAC_WIFI_STA));
    char mac_str[18];
    snprintf(mac_str, sizeof(mac_str), "%02X:%02X:%02X:%02X:%02X:%02X", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);

    int sent = 0; /* last state the server acknowledged; boot assumes all released */
    TickType_t last_tx = xTaskGetTickCount();
    for (;;)
    {
        int b = read_buttons();
        if (b != sent)
        {
            /* One event per changed button, POSTed unchanged: {"b":"u","v":1,"m":"AA:BB:CC:DD:EE:FF","t":"d"} */
            for (int i = 0; i < 5; i++)
            {
                int bit = input_bits[i];
                if (!((b ^ sent) & bit))
                    continue;
                bool on = b & bit;
                char json[LINK_PAYLOAD_MAX + 1];
                int len = snprintf(json, sizeof(json), "{\"b\":\"%s\",\"v\":%d,\"m\":\"%s\",\"t\":\"d\"}",
                                   input_codes[i], on ? 1 : 0, mac_str);
                esp_err_t err = spi_link_master_send(json, len, pdMS_TO_TICKS(SEND_TIMEOUT_MS));
                if (err == ESP_OK)
                {
                    sent ^= bit; /* failed bits stay pending and retry next poll */
                    last_tx = xTaskGetTickCount();
                    ESP_LOGI(TAG, "%s=%d", input_names[i], on);
                }
                else
                {
                    ESP_LOGW(TAG, "send %s failed: %s", input_names[i], esp_err_to_name(err));
                }
            }
        }
        else if (xTaskGetTickCount() - last_tx >= pdMS_TO_TICKS(HEARTBEAT_MS))
        {
            /* Failure is not logged: send failures above already report a missing controller. */
            spi_link_master_heartbeat(pdMS_TO_TICKS(SEND_TIMEOUT_MS));
            last_tx = xTaskGetTickCount();
        }
        vTaskDelay(pdMS_TO_TICKS(POLL_MS));
    }
}
