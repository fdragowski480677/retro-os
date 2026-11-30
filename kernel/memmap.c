/* memmap.c - the Atari address space.
 *
 * vmem[] is the 64 KiB a 65XE program sees. Writes to ROM are ignored,
 * the hardware area ($D000-$D7FF) is partly emulated (CONSOL keys, RANDOM,
 * joystick, POKEY sound), and writes to colour registers, screen memory
 * and the character set update the picture.
 */
#include "memmap.h"
#include "display.h"
#include "keyboard.h"
#include "sound.h"
#include "lib.h"
#include "arch.h"
#include "machine.h"

uint8_t vmem[65536];
extern const uint8_t font8x8[128 * 8];      /* generated: build/gen/font.c */

static volatile uint8_t colors_dirty;
static uint32_t rng = 0x2545F491;

uint8_t atari_random(void)
{
    rng ^= rng << 13;
    rng ^= rng >> 17;
    rng ^= rng << 5;
    return (uint8_t)(rng >> 11);
}

void memmap_cold(void)
{
    memset(vmem, 0, sizeof vmem);
    memcpy(vmem + FONT_ROM, font8x8, sizeof font8x8);
    vmem[0x02E4] = 0xA0;                    /* RAMSIZ: 40 KiB RAM below BASIC */
    pokew_raw(MEMLO, 0x0700);
    rng ^= timer_ticks() * 2654435761u;
    memmap_warm();
}

void memmap_warm(void)
{
    static const uint8_t colors[9] = { 0x00, 0x00, 0x00, 0x00,
                                       0x28, 0xCA, 0x94, 0x46, 0x00 };
    memcpy(vmem + PCOLR0, colors, sizeof colors);
    vmem[RAMTOP] = vmem[0x02E4];
    vmem[LMARGN] = 2;
    vmem[RMARGN] = 39;
    vmem[SHFLOK] = 0x40;                    /* the Atari powers up in caps */
    vmem[INVFLG] = 0;
    vmem[CRSINH] = 0;
    vmem[NOCLIK] = 0;
    vmem[HELPFG] = 0;
    vmem[CHBAS] = FONT_ROM >> 8;
    vmem[CHACT] = 2;
    vmem[SDMCTL] = 0x22;
    vmem[CH] = 0xFF;
    vmem[BRKKEY] = 0x80;
    vmem[SSFLAG] = 0;
    vmem[DSPFLG] = 0;
    vmem[ESCFLG] = 0;
    vmem[ATRACT] = 0;
    vmem[DRKMSK] = 0xFE;
    vmem[COLRSH] = 0;
    pokew_raw(APPMHI, 0);
    for (int i = 0; i < 15; i++)
        vmem[TABMAP + i] = 0x01;            /* tab stops at 7, 15, 23, ... */
    for (int i = 0; i < 8; i++)
        vmem[PADDL0 + i] = 228;
    for (int i = 0; i < 4; i++) {
        vmem[STICK0 + i] = 15;
        vmem[PTRIG0 + i] = 1;
        vmem[STRIG0 + i] = 1;
    }
    sound_reset();
}

static uint8_t hardware_read(uint16_t a)
{
    switch (a) {
    case CONSOL: return (uint8_t)kbd_consol();
    case RANDOM: return atari_random();
    case KBCODE: return kbd_last_code();
    case SKSTAT: return kbd_key_down() ? 0xFB : 0xFF;
    case TRIG0:  return kbd_trigger() ? 0 : 1;
    case PAL:    return 0x01;               /* a PAL machine, like the Polish 65XE */
    case PORTA:  return (uint8_t)(0xF0 | kbd_stick());
    case PORTB:  return 0xFD;               /* OS ROM on, BASIC on */
    case VCOUNT: return (uint8_t)((timer_ticks() % 20) * 156 / 20);
    default:     return 0xFF;
    }
}

uint8_t peek(uint16_t a)
{
    if (machine_active)                     /* the 6502's view, banking included */
        return bus_read(a);
    if (a >= 0xD000 && a < 0xD800)
        return hardware_read(a);
    return vmem[a];
}

void poke(uint16_t a, uint8_t v)
{
    if (machine_active) {
        bus_write(a, v);
        return;
    }
    if (a >= 0xA000 && a < 0xD000)          /* BASIC ROM and OS ROM */
        return;
    if (a >= 0xD800)                        /* OS ROM, including the font */
        return;
    if (a >= 0xD000) {
        if (a >= AUDF1 && a <= AUDCTL)
            sound_poke(a - AUDF1, v);
        return;
    }
    vmem[a] = v;
    if (a >= PCOLR0 && a <= COLOR4)
        display_colors();
    else if (a == CHBAS || a == CHACT || a == SDMCTL)
        display_config();
    else if (a == SHFLOK)
        kbd_update_leds();
    else if (a == ATRACT && !(v & 0x80)) {
        vmem[COLRSH] = 0;
        vmem[DRKMSK] = 0xFE;
        display_colors();
    }
    display_write(a);
}

/* The vertical blank: 50 times a second on a PAL Atari. Runs in the timer
 * interrupt, so it only touches memory and flags. */
void memmap_vbi(void)
{
    if (machine_active)                     /* the 6502 OS has its own VBI */
        return;
    if (++vmem[RTCLOK + 2] == 0) {
        if (++vmem[RTCLOK + 1] == 0)
            ++vmem[RTCLOK];
        /* ATRACT counts every ~5 s; at 128 (about 11 minutes without a
         * key) the colours start cycling so the TV picture doesn't burn in */
        if (!(vmem[ATRACT] & 0x80) && (++vmem[ATRACT] & 0x80))
            vmem[ATRACT] = 0xFE;
        if (vmem[ATRACT] & 0x80) {
            vmem[COLRSH] = vmem[RTCLOK + 1];
            vmem[DRKMSK] = 0xF6;
            colors_dirty = 1;
        }
    }
    if (!(vmem[ATRACT] & 0x80) && vmem[DRKMSK] != 0xFE) {
        vmem[COLRSH] = 0;                   /* a key was pressed: normal colours */
        vmem[DRKMSK] = 0xFE;
        colors_dirty = 1;
    }
    vmem[STICK0] = (uint8_t)kbd_stick();
    vmem[STRIG0] = kbd_trigger() ? 0 : 1;
}

void memmap_service(void)
{
    if (machine_active)
        return;
    if (colors_dirty) {
        colors_dirty = 0;
        display_colors();
    }
    display_service();
}
