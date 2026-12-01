#include <comon.h>

#define DEBOUNCE_US 20000

void init_p(Pins_state *p, uint8_t pin)
{
    pinMode(pin, INPUT_PULLUP);
    p->pin = pin;
    p->last_raw = digitalRead(pin) == LOW;
    p->stable = p->last_raw;
    p->last_t = micros();
}

bool read_p(Pins_state *p)
{
    bool raw = digitalRead(p->pin) == LOW;
    uint32_t now = micros();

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
