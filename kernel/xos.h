/* xos.h - the OS ROM of the 6502 machine.
 *
 * A 16 KiB ROM image at $C000-$FFFF holds the character set, the device
 * handler tables, the jump vectors at $E450 and small 6502 stubs. The
 * work behind them - CIO, SIO, the vertical blank, the IRQ dispatcher,
 * booting - is done in C through trap opcodes ($02 nn). Addresses and
 * calling conventions are those of the XL/XE OS, so programs that use
 * the documented entry points and OS variables run. */
#ifndef XOS_H
#define XOS_H
#include <stdint.h>

enum { MEDIA_XEX, MEDIA_ATR, MEDIA_CAR, MEDIA_CAS };

extern uint8_t xos_rom[0x4000];

int  xos_media_kind(const char *name, const uint8_t *data, uint32_t len);
void xos_medium(int kind, const uint8_t *data, uint32_t len, int with_basic);
                                      /* what is in the slot/drive; kind -1: nothing */
void xos_power_on(void);              /* ROM images, RAM cleared, medium inserted */
void xos_trap(uint8_t n);
void xos_key_event(int code);         /* what the keyboard handler does with a key */
void xos_break_event(void);           /* ... and with the BREAK key */

#endif
