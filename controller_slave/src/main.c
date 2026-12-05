#include <inttypes.h>
#include <stdio.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <esp_log.h>
#include <esp_random.h>

#include <comon.h>
#include "spi_link_master.h"

static const char *TAG = "game";

#define SENSOR_NAME "game"

/* Status bits in the JSON "value"; bit set = active. */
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

    /* New session per boot so the server can tell runs apart. */
    const int64_t session_id = (int64_t)(((uint64_t)esp_random() << 32) | esp_random()) & INT64_MAX;

    int sent = -1;
    TickType_t last_tx = xTaskGetTickCount();
    for (;;)
    {
        int b = read_buttons();
        if (b != sent)
        {
            /* Body POSTed to the server unchanged. */
            char json[LINK_PAYLOAD_MAX + 1];
            int len = snprintf(json, sizeof(json), "{\"sensor\":\"" SENSOR_NAME "\",\"value\":%d,\"session\":%" PRId64 "}",
                               b, session_id);
            esp_err_t err = spi_link_master_send(json, len, pdMS_TO_TICKS(SEND_TIMEOUT_MS));
            if (err == ESP_OK)
            {
                sent = b;
                last_tx = xTaskGetTickCount();
                ESP_LOGI(TAG, "up=%d down=%d left=%d right=%d pressed=%d",
                         !!(b & BTN_UP), !!(b & BTN_DOWN), !!(b & BTN_LEFT),
                         !!(b & BTN_RIGHT), !!(b & BTN_PRESSED));
            }
            else
            {
                /* sent unchanged -> retried next loop with the latest state. */
                ESP_LOGW(TAG, "send failed: %s", esp_err_to_name(err));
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
