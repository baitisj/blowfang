/* SPDX-License-Identifier: MIT */
#include "ac695n.h"
#include "platform.h"

void gpio_out(uint32_t port, uint32_t pin, int level)
{
    uint32_t m = 1u << pin;
    if (level)
        PORT_OUT(port) |= m;
    else
        PORT_OUT(port) &= ~m;
    PORT_DIR(port) &= ~m;
}

void gpio_in_pullup(uint32_t port, uint32_t pin)
{
    uint32_t m = 1u << pin;
    PORT_PD(port) &= ~m;
    PORT_PU(port) |= m;
    PORT_DIE(port) |= m;
    PORT_DIR(port) |= m;
}

int gpio_get(uint32_t port, uint32_t pin)
{
    return (PORT_IN(port) >> pin) & 1u;
}

/* The stock update-mode chord: PTT-A (PA4) and "=" (PC2 column, direct key) both low at power-on. */
int update_keys_held(void)
{
    gpio_in_pullup(PORTA_BASE, PIN_PTTA);
    gpio_in_pullup(PORTC_BASE, PIN_KEYCOL0);
    return !gpio_get(PORTA_BASE, PIN_PTTA) && !gpio_get(PORTC_BASE, PIN_KEYCOL0);
}
