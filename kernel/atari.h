/* atari.h - the Atari 65XE memory map.
 *
 * RETRO OS keeps a 64 KiB "Atari memory" (vmem). Programs see exactly the
 * addresses a real 65XE has, so PEEK/POKE tricks from books and magazines
 * work. Names follow the Atari OS manuals ("Mapping the Atari").
 *
 *   $0000-$00FF  page zero: OS ($00-$7F) and BASIC ($80-$FF) variables
 *   $0100-$01FF  6502 stack (unused here)
 *   $0200-$047F  OS variables, IOCBs ($0340)
 *   $0480-$06FF  BASIC / user area, LBUFF ($0580)
 *   $0700-$9FFF  free RAM: BASIC program, then screen memory at the top
 *   $A000-$BFFF  BASIC ROM (read-only)
 *   $C000-$CFFF  OS ROM
 *   $D000-$D7FF  hardware: GTIA $D000, POKEY $D200, PIA $D300, ANTIC $D400
 *   $D800-$FFFF  OS ROM: math pack $D800, character set $E000
 */
#ifndef ATARI_H
#define ATARI_H
#include <stdint.h>

extern uint8_t vmem[65536];

static inline uint16_t peekw(uint16_t a) { return (uint16_t)(vmem[a] | vmem[(uint16_t)(a + 1)] << 8); }
static inline void pokew_raw(uint16_t a, uint16_t v) { vmem[a] = (uint8_t)v; vmem[(uint16_t)(a + 1)] = (uint8_t)(v >> 8); }

/* ---- page zero (OS) ---- */
#define WARMST   0x08
#define BOOTQ    0x09
#define DOSVEC   0x0A
#define APPMHI   0x0E   /* lowest address screen memory may use (BASIC's top) */
#define BRKKEY   0x11   /* 0 = BREAK pressed */
#define RTCLOK   0x12   /* $12-$14 jiffy clock, big-endian, 50 Hz on PAL */
#define ATRACT   0x4D
#define DRKMSK   0x4E
#define COLRSH   0x4F
#define LMARGN   0x52
#define RMARGN   0x53
#define ROWCRS   0x54
#define COLCRS   0x55   /* 2 bytes */
#define DINDEX   0x57
#define SAVMSC   0x58   /* 2 bytes */
#define OLDROW   0x5A
#define OLDCOL   0x5B   /* 2 bytes */
#define OLDCHR   0x5D
#define OLDADR   0x5E   /* 2 bytes */
#define RAMTOP   0x6A
#define SWPFLG   0x7B

/* ---- page zero (BASIC) ---- */
#define LOMEM    0x80
#define VNTP     0x82
#define VNTD     0x84
#define VVTP     0x86
#define STMTAB   0x88
#define STMCUR   0x8A
#define STARP    0x8C
#define RUNSTK   0x8E
#define BMEMTOP  0x90   /* BASIC's MEMTOP: top of its runtime stack */
#define STOPLN   0xBA
#define ERRSAVE  0xC3
#define PTABW    0xC9
#define FR0      0xD4

/* ---- pages 2-3 ---- */
#define SDMCTL   0x022F
#define SDLSTL   0x0230
#define GPRIOR   0x026F
#define PADDL0   0x0270
#define STICK0   0x0278
#define PTRIG0   0x027C
#define STRIG0   0x0284
#define TXTROW   0x0290
#define TXTCOL   0x0291
#define TINDEX   0x0293
#define TXTMSC   0x0294
#define TXTOLD   0x0296
#define ESCFLG   0x02A2
#define TABMAP   0x02A3   /* 15 bytes: 120 tab positions */
#define LOGMAP   0x02B2   /* 4 bytes: logical line starts */
#define INVFLG   0x02B6
#define SHFLOK   0x02BE
#define BOTSCR   0x02BF
#define PCOLR0   0x02C0
#define COLOR0   0x02C4
#define COLOR1   0x02C5
#define COLOR2   0x02C6
#define COLOR3   0x02C7
#define COLOR4   0x02C8
#define NOCLIK   0x02DB
#define HELPFG   0x02DC
#define MEMTOP   0x02E5
#define MEMLO    0x02E7
#define CRSINH   0x02F0
#define CHACT    0x02F3
#define CHBAS    0x02F4
#define ATACHR   0x02FB
#define CH       0x02FC
#define FILDAT   0x02FD
#define DSPFLG   0x02FE
#define SSFLAG   0x02FF
#define HATABS   0x031A   /* device handler table: 3 bytes per entry */
#define IOCB0    0x0340   /* 8 x 16 bytes */
#define LBUFF    0x0580

/* ---- hardware ---- */
#define TRIG0    0xD010
#define PAL      0xD014
#define CONSOL   0xD01F
#define AUDF1    0xD200
#define AUDCTL   0xD208
#define KBCODE   0xD209
#define RANDOM   0xD20A
#define SKSTAT   0xD20F
#define PORTA    0xD300
#define PORTB    0xD301
#define VCOUNT   0xD40B

#define FONT_ROM 0xE000

/* OS entry points that BASIC programs call with USR() */
#define WARMSV   0xE474
#define COLDSV   0xE477

#endif
