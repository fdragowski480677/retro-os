/* pia.h - the 6520 PIA: joysticks (port A), memory banking (port B), and
 * the SIO bus lines (CA1 proceed, CB1 interrupt, CA2 motor, CB2 command). */
#ifndef PIA_H
#define PIA_H
#include <stdint.h>

void pia_reset(void);
uint8_t pia_read(int reg);              /* 0 PORTA, 1 PORTB, 2 PACTL, 3 PBCTL */
void pia_write(int reg, uint8_t v);
uint8_t pia_portb(void);                /* the port B pins: banking bits */
void pia_ca1(int level);                /* SIO proceed line */
void pia_cb1(int level);                /* SIO interrupt line */

#endif
