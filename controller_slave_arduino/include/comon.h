#pragma once
#include <Arduino.h>

/* Debounced digital input. Wiring: switch between pin and GND (active low, internal pull-up). */
struct Pins_state
{
    uint8_t pin;
    bool stable;     /* debounced state, true = pressed */
    bool last_raw;   /* last raw sample, true = pressed */
    uint32_t last_t; /* time (us) last_raw changed */
};

void init_p(Pins_state *p, uint8_t pin);
bool read_p(Pins_state *p);
