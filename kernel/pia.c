/* pia.c - the PIA (see pia.h). */
#include "pia.h"
#include "keyboard.h"

static uint8_t portb, pactl, pbctl;

void pia_reset(void)
{
    pactl = pbctl = 0x3C;
    portb = 0xFF;
}

uint8_t pia_portb(void) { return portb; }

uint8_t pia_read(int reg)
{
    switch (reg & 3) {
    case 0:  return (pactl & 4) ? (uint8_t)(0xF0 | kbd_stick()) : 0;
    case 1:  return (pbctl & 4) ? portb : 0;
    case 2:  return pactl;
    default: return pbctl;
    }
}

void pia_write(int reg, uint8_t v)
{
    switch (reg & 3) {
    case 1: if (pbctl & 4) portb = v; break;
    case 2: pactl = v; break;
    case 3: pbctl = v; break;
    }
}

void pia_ca1(int level) { (void)level; }
void pia_cb1(int level) { (void)level; }
