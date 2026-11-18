/* memmap.h - a 64 KiB "virtual Atari" memory map.
 *
 * The real kernel runs in flat 32-bit memory, but to keep the Atari feel
 * PEEK and POKE work on this 64 KiB array. Some addresses mean the same
 * thing as on a real Atari XL/XE, so the classic magazine tricks work:
 *
 *   POKE 710,0      black background        POKE 752,1    hide cursor
 *   POKE 82,0       use all 40 columns      POKE 702,0    lower case
 *   ? PEEK(20)      jiffy clock (50/s)      POKE 40000,33 'A' in corner
 *
 * The editor keeps its state (cursor, margins) right here too, exactly
 * like the Atari OS keeps it in page zero.
 */
#ifndef MEMMAP_H
#define MEMMAP_H
#include <stdint.h>

extern uint8_t vmem[65536];

#define RTCLOK       18     /* 18-20 jiffy clock, +1 every 1/50 s (PAL), big-endian */
#define ATRACT       77     /* attract mode: >= 128 makes the colours cycle          */
#define LMARGN       82     /* left margin, default 2                                */
#define RMARGN       83     /* right margin, default 39                              */
#define ROWCRS       84     /* cursor row 0..23                                      */
#define COLCRS       85     /* cursor column (85-86, 16 bit)                         */
#define SAVMSC       88     /* 88-89 address of screen memory                        */
#define INVFLG       694    /* 128 = typed characters come out in inverse video      */
#define SHFLOK       702    /* 64 = CAPS (the Atari boots in caps), 0 = lower case   */
#define COLOR0       708    /* 708-712 colour shadow registers                       */
#define COLOR1       709    /* text luminance                                        */
#define COLOR2       710    /* text background                                       */
#define COLOR3       711
#define COLOR4       712    /* border                                                */
#define NOCLIK       731    /* non-zero = no key click                               */
#define CRSINH       752    /* non-zero = cursor hidden                              */

#define SCREEN_ADDR  40000  /* $9C40, where a 48K+ Atari keeps GRAPHICS 0 screen RAM */
#define SCREEN_SIZE  (40 * 24)

void memmap_init(void);
uint8_t peek(uint32_t addr);
void poke(uint32_t addr, uint8_t value);

void memmap_apply_colors(void);   /* shadow registers -> VGA DAC          */
void memmap_vbi(void);            /* 50 Hz "vertical blank", timer IRQ    */
void memmap_idle(void);           /* called while waiting for a key       */
void memmap_key_pressed(void);    /* resets attract mode                  */

uint32_t mem_free_bytes(void);    /* for FRE(0)                           */

#endif
