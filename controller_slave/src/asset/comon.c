#include <comon.h>
#include <esp_timer.h>

#define DEBOUNCE_US 20000

void init_p(Pins_state *p, gpio_num_t pin)
{
    gpio_config_t cfg = {
        .pin_bit_mask = 1ULL << pin,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&cfg));

    p->pin = pin;
    p->last_raw = gpio_get_level(pin) == 0;
    p->stable = p->last_raw;
    p->last_t = esp_timer_get_time();
}

bool read_p(Pins_state *p)
{
    bool raw = gpio_get_level(p->pin) == 0;
    int64_t now = esp_timer_get_time();

    if (raw != p->last_raw)
    {
        p->last_raw = raw;
        p->last_t = now;
    }
    else if (raw != p->stable && now - p->last_t >= DEBOUNCE_US)
    {
        p->stable = raw;
    }
    return p->stable;
}
