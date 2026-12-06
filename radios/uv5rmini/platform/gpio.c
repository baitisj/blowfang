/* SPDX-License-Identifier: MIT */
#include "ac695n.h"
#include "platform.h"

void pin_out(uint32_t port, uint32_t pin, int level)
{
    uint32_t m = 1u << pin;
    if (level)
        PORT_OUT(port) |= m;
    else
        PORT_OUT(port) &= ~m;
    PORT_DIR(port) &= ~m;
}

void pin_in_pullup(uint32_t port, uint32_t pin)
{
    uint32_t m = 1u << pin;
    PORT_PD(port) &= ~m;
    PORT_PU(port) |= m;
    PORT_DIE(port) |= m;
    PORT_DIR(port) |= m;
}

int pin_get(uint32_t port, uint32_t pin)
{
    return (PORT_IN(port) >> pin) & 1u;
}

static void settle(uint32_t n)
{
    for (volatile uint32_t i = 0; i < n; i++)
        ;
}

/* The stock update-mode chord: PTT-A (PA4) and "=" (PC2 column, direct key) both low at power-on.
 * The pull-ups get time to raise a released line, and three readings must agree. */
int update_keys_held(void)
{
    pin_in_pullup(PORTA_BASE, PIN_PTTA);
    pin_in_pullup(PORTC_BASE, PIN_KEYCOL0);
    settle(600);
    for (int k = 0; k < 3; k++) {
        if (pin_get(PORTA_BASE, PIN_PTTA) || pin_get(PORTC_BASE, PIN_KEYCOL0))
            return 0;
        settle(200);
    }
    return 1;
}
