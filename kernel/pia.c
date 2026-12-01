/* pia.c - the PIA (see pia.h).
 *
 * Two 8-bit ports that work alike. Each has a data direction register and
 * an output latch behind one address (control bit 2 chooses), an input
 * line C1 that can interrupt, and a line C2 that is an input of the same
 * kind or an output:
 *
 *   control  7    6    5 4 3               2     1 0
 *            C1   C2   C2: 0 edge irq      DDR/  C1: edge, irq enabled
 *            flag flag     100 handshake   latch
 *                          101 pulse
 *                          110 low, 111 high
 *
 * Nobody drives the C2 lines from outside, but the chip sees edges of its
 * own when one is switched from output to input; programs fall over that. */
#include "pia.h"
#include "cpu6502.h"
#include "keyboard.h"
#include "machine.h"
#include "sio.h"

enum { DDR_OFF = 0x04, C2_OUTPUT = 0x20, C2_FLAG = 0x40, C1_FLAG = 0x80 };
enum { HANDSHAKE = 4, PULSE, LOW, HIGH };   /* C2 as output: control bits 3-5 */

static struct port {
    uint8_t ddr, latch, ctl, flags;
    uint8_t c1;                         /* level of the C1 line */
    uint8_t low;                        /* C2 is held low */
    uint8_t edge;                       /* an edge that counts when C2 becomes an input */
} port[2];                              /* A, B */
enum { A, B };

static void update_irq(struct port *p)
{
    int c1 = (p->flags & C1_FLAG) && (p->ctl & 0x01);
    int c2 = (p->flags & C2_FLAG) && (p->ctl & 0x08) && !(p->ctl & C2_OUTPUT);
    cpu_irq(p == &port[A] ? IRQ_PIA_A : IRQ_PIA_B, c1 || c2);
}

/* the level of the C2 line, for the SIO bus */
static void set_low(struct port *p, int low)
{
    if (p->low == low)
        return;
    p->low = (uint8_t)low;
    if (p == &port[A])
        sio_line_motor(low);
    else
        sio_line_command(low);
}

static void write_control(struct port *p, uint8_t v)
{
    int c2 = (v >> 3) & 7, was_low = p->low;
    p->ctl = v & 0x3F;
    if (c2 >= HANDSHAKE)
        p->flags &= (uint8_t)~C2_FLAG;
    /* The edges it catches itself at. CA2: having been low, if the input
     * wants a rising edge. CB2: a change from low to high. */
    switch (c2) {
    case LOW:
        p->edge = p == &port[A];
        set_low(p, 1);
        break;
    case HIGH:
        if (p == &port[B] && was_low)
            p->edge = 1;
        set_low(p, 0);
        break;
    case HANDSHAKE:                         /* as it was */
        break;
    case PULSE:
        p->edge = 0;
        set_low(p, 0);
        break;
    default:
        if (p->edge && (p == &port[B] || (c2 & 2)))
            p->flags |= C2_FLAG;
        p->edge = 0;
        set_low(p, 0);
        break;
    }
    update_irq(p);
}

static uint8_t read_port(struct port *p)
{
    if (!(p->ctl & DDR_OFF))
        return p->ddr;
    p->flags = 0;                           /* acknowledges both interrupts */
    update_irq(p);
    if (p == &port[B])
        return pia_portb();
    /* port A pins are pulled down by either side */
    uint8_t sticks = (uint8_t)((kbd_stick() & 15) | (kbd_stick2() & 15) << 4);
    return sticks & (p->latch | (uint8_t)~p->ddr);
}

/* pins that are inputs are pulled up */
uint8_t pia_portb(void)
{
    return port[B].latch | (uint8_t)~port[B].ddr;
}

uint8_t pia_read(int reg)
{
    struct port *p = &port[reg & 1];
    return reg & 2 ? p->ctl | p->flags : read_port(p);
}

void pia_write(int reg, uint8_t v)
{
    struct port *p = &port[reg & 1];
    if (reg & 2)
        write_control(p, v);
    else if (p->ctl & DDR_OFF)
        p->latch = v;
    else
        p->ddr = v;
}

static void c1_line(struct port *p, int level)
{
    level = level != 0;
    if (p->c1 == level)
        return;
    p->c1 = (uint8_t)level;
    if (level == ((p->ctl >> 1) & 1)) {
        p->flags |= C1_FLAG;
        update_irq(p);
    }
}

void pia_ca1(int level) { c1_line(&port[A], level); }
void pia_cb1(int level) { c1_line(&port[B], level); }

/* all registers are cleared; the C1 lines are idle (high) */
void pia_reset(void)
{
    for (int i = 0; i < 2; i++) {
        struct port *p = &port[i];
        p->ddr = p->latch = p->ctl = p->flags = p->edge = 0;
        p->c1 = 1;
        set_low(p, 0);
        update_irq(p);
    }
}
