#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <driver/gpio.h>

/* Debounced digital input. Wiring: switch between pin and GND (active low, internal pull-up). */
typedef struct
{
    gpio_num_t pin;
    bool stable;      /* debounced state, true = pressed */
    bool last_raw;    /* last raw sample, true = pressed */
    int64_t last_t;   /* time (us) last_raw changed */
} Pins_state;

void init_p(Pins_state *p, gpio_num_t pin);
bool read_p(Pins_state *p);
