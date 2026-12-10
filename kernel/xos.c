/* xos.c - the OS ROM of the 6502 machine.
 *
 * The ROM at $C000-$FFFF is built at run time: the character set at
 * $E000 (and a copy at $CC00), the keyboard table at $FEFE, the device
 * handler tables at $E400, the jump vectors at $E450, the math pack entry
 * points at $D800 and the NMI/RESET/IRQ vectors. Behind them sit small
 * 6502 stubs; the real work is done here in C, reached through trap
 * opcodes ($02 nn).
 *
 * OS variables, calling conventions and the order of events (vertical
 * blank stages, IRQ dispatch, CIO, SIO, booting, warm start) follow the
 * XL/XE OS, so programs written for the documented interfaces run - and
 * so do DOSes booted from a disk image, whose own D: handler is called by
 * CIO like any other. */
#include "xos.h"
#include "antic.h"
#include "atari.h"
#include "basic.h"
#include "cart.h"
#include "cio.h"
#include "cpu6502.h"
#include "editor.h"
#include "fp.h"
#include "keyboard.h"
#include "lib.h"
#include "machine.h"
#include "memmap.h"
#include "pack.h"
#include "pokey.h"
#include "dos.h"
#include "filekind.h"
#include "sio.h"
#include "tape.h"

uint8_t xos_rom[0x4000];
extern const uint8_t font8x8[128 * 8];      /* generated: build/gen/font.c */

/* ---- OS variables not already in atari.h --------------------------------- */
#define CASINI  0x02
#define DOSINI  0x0C
#define CASBUF  0x03FD
#define POKMSK  0x10
#define RTCLOK  0x12
#define ICHIDZ  0x20
#define ICDNOZ  0x21
#define ICCOMZ  0x22
#define ICSTAZ  0x23
#define ICBALZ  0x24
#define ICPTLZ  0x26
#define ICBLLZ  0x28
#define ICAX1Z  0x2A
#define ICAX2Z  0x2B
#define ICAX3Z  0x2C
#define ICIDNO  0x2E
#define CIOCHR  0x2F
#define CRITIC  0x42
#define ATRACT  0x4D
#define DRKMSK  0x4E
#define COLRSH  0x4F
#define PALNTS  0x62
#define KEYDEF  0x79
#define FR0     0xD4
#define FR1     0xE0
#define CIX     0xF2
#define INBUFF  0xF3
#define FLPTR   0xFC
#define VDSLST  0x0200
#define VPRCED  0x0202
#define VINTER  0x0204
#define VBREAK  0x0206
#define VKEYBD  0x0208
#define VSERIN  0x020A
#define VSEROR  0x020C
#define VSEOC   0x020E
#define VTIMR1  0x0210
#define VTIMR2  0x0212
#define VTIMR4  0x0214
#define VIMIRQ  0x0216
#define CDTMV1  0x0218
#define VVBLKI  0x0222
#define VVBLKD  0x0224
#define CDTMA1  0x0226
#define CDTMA2  0x0228
#define CDTMF3  0x022A
#define SRTIMR  0x022B
#define CDTMF4  0x022C
#define CDTMF5  0x022E
#define SDMCTL  0x022F
#define SDLSTL  0x0230
#define SSKCTL  0x0232
#define BRKKY   0x0236
#define DFLAGS  0x0240
#define DBSECT  0x0241
#define BOOTAD  0x0242
#define COLDST  0x0244
#define PADDL0  0x0270
#define STICK0  0x0278
#define PTRIG0  0x027C
#define STRIG0  0x0284
#define DSCTLN  0x02D5
#define KRPDEL  0x02D9
#define KEYREP  0x02DA
#define HELPFG  0x02DC
#define RUNAD   0x02E0
#define INITAD  0x02E2
#define RAMSIZ  0x02E4
#define MEMLO   0x02E7
#define DVSTAT  0x02EA
#define CRSINH  0x02F0
#define CH1     0x02F2
#define CHACT   0x02F3
#define CHBAS   0x02F4
#define CH      0x02FC
#define SSFLAG  0x02FF
#define DDEVIC  0x0300
#define DUNIT   0x0301
#define DCOMND  0x0302
#define DSTATS  0x0303
#define DBUFLO  0x0304
#define DTIMLO  0x0306
#define DBYTLO  0x0308
#define DAUX1   0x030A
#define DAUX2   0x030B
#define PUPBT1  0x033D
#define IOCB    0x0340
#define BASICF  0x03F8
#define GINTLK  0x03FA
#define PCOLR0  0x02C0

/* ---- traps --------------------------------------------------------------- */
enum {
    T_RESET = 1, T_COLDSV, T_WARMSV, T_EXIT, T_BOOT, T_LOAD,
    T_VBI1 = 0x10, T_VBI2, T_VBI3,
    T_IRQ = 0x18, T_KEYB, T_BRKKEY,
    T_CIO = 0x20, T_CIORET,
    T_SIO = 0x28, T_DSKINV, T_SETVBV,
    T_FP = 0x40,                    /* math pack: 0x40 + n */
    T_DEV = 0x80                    /* device handlers: 0x80 + dev * 8 + op */
};
enum { OP_OPEN, OP_CLOSE, OP_GET, OP_PUT, OP_STATUS, OP_SPECIAL };
enum { DEV_E, DEV_S, DEV_K, DEV_P, DEV_C, DEV_D, NDEV };
static const char dev_letter[NDEV] = { 'E', 'S', 'K', 'P', 'C', 'D' };
static const uint16_t dev_table[NDEV] = { 0xE400, 0xE410, 0xE420, 0xE430, 0xE440, 0xC100 };

/* math pack entry points (the same in every Atari OS) */
enum { FP_AFP, FP_FASC, FP_IFP, FP_FPI, FP_ZFR0, FP_ZF1, FP_FSUB, FP_FADD, FP_FMUL,
       FP_FDIV, FP_PLYEVL, FP_FLD0R, FP_FLD0P, FP_FLD1R, FP_FLD1P, FP_FST0R, FP_FST0P,
       FP_FMOVE, FP_EXP, FP_EXP10, FP_LOG, FP_LOG10, FP_N };
static const uint16_t fp_entry[FP_N] = {
    0xD800, 0xD8E6, 0xD9AA, 0xD9D2, 0xDA44, 0xDA46, 0xDA60, 0xDA66, 0xDADB,
    0xDB28, 0xDD40, 0xDD89, 0xDD8D, 0xDD98, 0xDD9C, 0xDDA7, 0xDDAB,
    0xDDB6, 0xDDC0, 0xDDCC, 0xDECD, 0xDED1 };

/* addresses of the ROM stubs, filled in by build_rom() */
static uint16_t a_rti, a_plarti, a_rts, a_nmi, a_irq, a_irqdisp, a_keyb, a_brkkey;
static uint16_t a_sysvbv, a_vbi2, a_vbi3, a_xitvbv, a_ciov, a_cioret, a_siov, a_dskinv;
static uint16_t a_setvbv, a_reset, a_coldsv, a_warmsv, a_loadret, a_bootret, a_exit, a_idle;

/* the medium that is in (-1: none), and whether BASIC may start with it */
static int media = -1;
static const uint8_t *media_data;
static uint32_t media_len;
static int media_basic = 1;
static int boot_phase;

void xos_medium(int kind, const uint8_t *data, uint32_t len, int with_basic)
{
    media = kind;
    media_data = data;
    media_len = len;
    media_basic = with_basic;
}

static uint16_t bus_w(uint16_t a)
{
    return (uint16_t)(bus_read(a) | bus_read((uint16_t)(a + 1)) << 8);
}

/* JSR to a 6502 routine; its RTS lands on ret (a trap stub) */
static void call6502(uint16_t target, uint16_t ret)
{
    uint16_t r = (uint16_t)(ret - 1);
    cpu_push((uint8_t)(r >> 8));
    cpu_push((uint8_t)r);
    cpu.pc = target;
}

static void set_y_status(uint8_t st)
{
    cpu.y = st;
    cpu.p = (uint8_t)((cpu.p & ~(FLAG_N | FLAG_Z)) | (st & 0x80) | (st ? 0 : FLAG_Z));
}

static void set_carry(int on)
{
    cpu.p = on ? (cpu.p | FLAG_C) : (cpu.p & ~FLAG_C);
}

/* ---- building the ROM ------------------------------------------------------ */

static uint16_t at;

static void emit(uint8_t b)
{
    xos_rom[at - 0xC000] = b;
    at++;
}

static void emit_w(uint16_t w)
{
    emit((uint8_t)w);
    emit((uint8_t)(w >> 8));
}

static uint16_t stub(uint8_t trap, int rts)
{
    uint16_t a = at;
    emit(0x02);
    emit(trap);
    if (rts)
        emit(0x60);
    return a;
}

static void jmp_at(uint16_t where, uint16_t target)
{
    at = where;
    emit(0x4C);
    emit_w(target);
}

static void build_rom(void)
{
    memset(xos_rom, 0, sizeof xos_rom);
    memset(xos_rom + 0x1800, 0x60, 0x800);  /* math pack area: RTS */
    memcpy(xos_rom + 0x2000, font8x8, 1024);
    memcpy(xos_rom + 0x0C00, font8x8, 1024);
    memcpy(xos_rom + 0x3EFE, kbd_keydef(), 192);

    at = 0xC000;
    a_rti = at;    emit(0x40);
    a_plarti = at; emit(0x68); emit(0x40);
    a_rts = at;    emit(0x60);

    /* NMI: display list interrupt or vertical blank */
    a_nmi = at;
    emit(0x2C); emit_w(0xD40F);             /* BIT NMIST */
    emit(0x10); emit(0x03);                 /* BPL vbi */
    emit(0x6C); emit_w(VDSLST);             /* JMP (VDSLST) */
    emit(0xD8);                             /* CLD */
    emit(0x48); emit(0x8A); emit(0x48);     /* PHA TXA PHA */
    emit(0x98); emit(0x48);                 /* TYA PHA */
    emit(0x8D); emit_w(0xD40F);             /* STA NMIRES */
    emit(0x6C); emit_w(VVBLKI);             /* JMP (VVBLKI) */

    a_irq = at;
    emit(0xD8);                             /* CLD */
    emit(0x6C); emit_w(VIMIRQ);             /* JMP (VIMIRQ) */
    a_irqdisp = at; emit(0x48); stub(T_IRQ, 0);         /* PHA, dispatch */
    a_keyb = at;    stub(T_KEYB, 0);   emit(0x68); emit(0x40);
    a_brkkey = at;  stub(T_BRKKEY, 0); emit(0x68); emit(0x40);
    a_sysvbv = stub(T_VBI1, 0);
    a_vbi2 = stub(T_VBI2, 0);
    a_vbi3 = stub(T_VBI3, 0);
    a_xitvbv = at;                          /* PLA TAY PLA TAX PLA RTI */
    emit(0x68); emit(0xA8); emit(0x68); emit(0xAA); emit(0x68); emit(0x40);
    a_ciov = stub(T_CIO, 1);
    a_cioret = stub(T_CIORET, 1);
    a_siov = stub(T_SIO, 1);
    a_dskinv = stub(T_DSKINV, 1);
    a_setvbv = stub(T_SETVBV, 1);
    a_reset = stub(T_RESET, 0);
    a_coldsv = stub(T_COLDSV, 0);
    a_warmsv = stub(T_WARMSV, 0);
    a_idle = at;                            /* nothing to run: wait for RESET */
    emit(0x4C); emit_w(a_idle);
    a_loadret = stub(T_LOAD, 0);
    a_bootret = stub(T_BOOT, 0);
    a_exit = stub(T_EXIT, 0);

    /* device handler stubs and tables */
    uint16_t dstub[NDEV][6];
    for (int d = 0; d < NDEV; d++)
        for (int op = 0; op < 6; op++)
            dstub[d][op] = stub((uint8_t)(T_DEV + d * 8 + op), 1);
    for (int d = 0; d < NDEV; d++) {
        at = dev_table[d];
        for (int op = 0; op < 6; op++)
            emit_w((uint16_t)(dstub[d][op] - 1));
        emit(0x4C);
        emit_w(a_rts);                      /* JMP init */
    }

    /* math pack */
    for (int i = 0; i < FP_N; i++) {
        at = fp_entry[i];
        if (i == FP_ZFR0) {                 /* LDX #FR0, then on into ZF1 as in the original */
            emit(0xA2);
            emit(FR0);
            continue;
        }
        stub((uint8_t)(T_FP + i), 1);
    }

    /* the jump vectors at $E450 */
    static const uint16_t vec_at[] = { 0xE450, 0xE453, 0xE456, 0xE459, 0xE45C, 0xE45F,
                                       0xE462, 0xE465, 0xE468, 0xE46B, 0xE46E, 0xE471,
                                       0xE474, 0xE477, 0xE47A, 0xE47D };
    const uint16_t vec_to[] = { a_rts, a_dskinv, a_ciov, a_siov, a_setvbv, a_sysvbv,
                                a_xitvbv, a_rts, a_rts, a_rts, a_rts, a_exit,
                                a_warmsv, a_coldsv, a_rts, a_rts };
    for (int i = 0; i < 16; i++)
        jmp_at(vec_at[i], vec_to[i]);

    xos_rom[0x3FF7] = 2;                    /* OS revision, like XL rev. 2 */

    /* BASIC's ROM looks like a cartridge: start, init, flags at $BFFA... */
    memset(basic_rom, 0, sizeof basic_rom);
    basic_rom[0] = 0x02;                    /* the trap, then RTS (also the init) */
    basic_rom[1] = BASIC_TRAP_START;
    basic_rom[2] = 0x60;
    basic_rom[0x1FFA] = 0x00;               /* $BFFA: start address $A000 */
    basic_rom[0x1FFB] = 0xA0;
    basic_rom[0x1FFD] = 0x04;               /* run the start address */
    basic_rom[0x1FFE] = 0x02;               /* $BFFE: init = the RTS at $A002 */
    basic_rom[0x1FFF] = 0xA0;
    at = 0xFFFA;
    emit_w(a_nmi);
    emit_w(a_reset);
    emit_w(a_irq);
}

/* ---- OS initialisation ----------------------------------------------------- */

static int any_disk(void)
{
    for (int u = 1; u <= 4; u++)
        if (disk_present(u))
            return 1;
    return 0;
}

static void hatabs_init(void)
{
    static const int order[] = { DEV_P, DEV_C, DEV_E, DEV_S, DEV_K, DEV_D };
    /* a booted disk brings its own D:; with no files there is none at all */
    int n = media == MEDIA_ATR || (!pack_present() && !any_disk()) ? 5 : 6;
    memset(vmem + HATABS, 0, 35);    /* up to $033C: PUPBT1 is next */
    for (int i = 0; i < n; i++) {
        vmem[HATABS + 3 * i] = (uint8_t)dev_letter[order[i]];
        pokew_raw((uint16_t)(HATABS + 3 * i + 1), dev_table[order[i]]);
    }
}

static void shadows_to_hardware(void)
{
    uint8_t mask = vmem[DRKMSK] ? vmem[DRKMSK] : 0xFE, sh = vmem[COLRSH];
    for (int i = 0; i < 9; i++)
        bus_write((uint16_t)(0xD012 + i), (uint8_t)((vmem[PCOLR0 + i] ^ sh) & mask));
    bus_write(0xD400, vmem[SDMCTL]);
    bus_write(0xD402, vmem[SDLSTL]);
    bus_write(0xD403, vmem[SDLSTL + 1]);
    bus_write(0xD401, vmem[CHACT]);
    bus_write(0xD409, vmem[CHBAS]);
    bus_write(0xD01B, vmem[GPRIOR]);
}

static int basic_on(void)       { return !vmem[BASICF] && media != MEDIA_CAR; }
static int cart_here(void)      { return media == MEDIA_CAR || basic_on(); }

/* The values the OS sets in RAM at every start: colours, margins, the
 * editor's tabs, the character set... */
static void os_defaults(void)
{
    static const uint8_t colors[9] = { 0x00, 0x00, 0x00, 0x00,
                                       0x28, 0xCA, 0x94, 0x46, 0x00 };
    memcpy(vmem + PCOLR0, colors, sizeof colors);
    vmem[RAMTOP] = vmem[RAMSIZ];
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
}

static void os_init(int cold)
{
    if (cold) {
        memset(vmem, 0, sizeof vmem);
        /* BASIC is on unless the medium or the OPTION key says no */
        int option = !(bus_read(0xD01F) & 4);
        vmem[BASICF] = !media_basic || option;
        uint8_t top = vmem[BASICF] ? 0xC0 : 0xA0;
        if (media == MEDIA_CAR)
            top = cart_start() >> 8;
        vmem[RAMSIZ] = top;
        vmem[COLDST] = 1;                   /* until the start is done */
    }
    os_defaults();
    vmem[WARMST] = cold ? 0 : 0xFF;
    pokew_raw(MEMLO, 0x0700);
    pokew_raw(VDSLST, a_rti);
    pokew_raw(VPRCED, a_plarti);
    pokew_raw(VINTER, a_plarti);
    pokew_raw(VBREAK, a_plarti);
    pokew_raw(VKEYBD, a_keyb);
    pokew_raw(VSERIN, a_plarti);
    pokew_raw(VSEROR, a_plarti);
    pokew_raw(VSEOC, a_plarti);
    pokew_raw(VTIMR1, a_plarti);
    pokew_raw(VTIMR2, a_plarti);
    pokew_raw(VTIMR4, a_plarti);
    pokew_raw(VIMIRQ, a_irqdisp);
    memset(vmem + CDTMV1, 0, 10);
    pokew_raw(VVBLKI, 0xE45F);
    pokew_raw(VVBLKD, 0xE462);
    pokew_raw(BRKKY, a_brkkey);
    pokew_raw(KEYDEF, 0xFEFE);
    vmem[POKMSK] = 0xC0;
    vmem[SSKCTL] = 0x03;
    vmem[SRTIMR] = 0;
    vmem[KRPDEL] = 40;                      /* PAL: 0.8 s before a key repeats */
    vmem[KEYREP] = 5;
    vmem[PALNTS] = 1;
    vmem[DSCTLN] = 128;
    vmem[CH1] = 0xFF;
    vmem[CRITIC] = 0;
    vmem[GPRIOR] = 0;
    vmem[PUPBT1] = 0x5C;
    vmem[PUPBT1 + 1] = 0x93;
    vmem[PUPBT1 + 2] = 0x25;
    vmem[GINTLK] = media == MEDIA_CAR;
    if (cold) {
        pokew_raw(DOSVEC, a_exit);
        pokew_raw(DOSINI, a_rts);
        pokew_raw(CASINI, a_rts);
    }
    hatabs_init();
    for (int i = 0; i < 8; i++)
        vmem[IOCB + 16 * i] = 0xFF;
    e_open();                               /* E: on IOCB #0, GRAPHICS 0 */
    vmem[IOCB + 0] = 6;                     /* HATABS offset of E: */
    vmem[IOCB + 1] = 1;
    vmem[IOCB + 10] = 0x0C;
    pokew_raw(IOCB + 6, bus_w(0xE406));     /* put vector, for fast output */

    bus_write(0xD303, 0x38);                /* PIA: port B all outputs, OS ROM on, */
    bus_write(0xD301, 0xFF);                /* self-test off, BASIC as chosen */
    bus_write(0xD303, 0x3C);
    bus_write(0xD301, basic_on() ? 0xFD : 0xFF);
    bus_write(0xD302, 0x3C);                /* port A all inputs, motor off */
    bus_write(0xD20E, 0xC0);                /* IRQEN: BREAK and keyboard */
    bus_write(0xD20F, 0x03);                /* SKCTL */
    shadows_to_hardware();
    bus_write(0xD40E, 0x40);                /* NMIEN: vertical blank */
}

/* ---- the D: device: dos.c; here the CIO side of it -------------------------- */

/* the file name or XIO text the program pointed ICBAL at */
static int spec_text(uint8_t *spec, int max)
{
    uint16_t p = peekw(ICBALZ);
    int len = 0;
    while (len < max) {
        uint8_t b = bus_read((uint16_t)(p + len));
        if (b == 0x9B || b == 0)
            break;
        spec[len++] = b;
    }
    return len;
}

static int d_status(int n)
{
    uint8_t st[4];
    int err = dos_status(n, st);
    for (int i = 0; i < 4; i++)
        vmem[DVSTAT + i] = st[i];
    return err;
}

static int d_special(int n)
{
    /* AUX3-AUX5 are read from the IOCB itself, as DOS's file manager does:
     * the zero-page copy of AUX5 is the channel number */
    uint8_t spec[40], *aux = vmem + IOCB + 16 * n + 12;
    int len = spec_text(spec, sizeof spec);
    return dos_special(n, vmem[ICCOMZ], spec, len, aux);
}

static int d_open(int n)
{
    uint8_t spec[40];
    int len = spec_text(spec, sizeof spec);
    return dos_open(n, spec, len, vmem[ICAX1Z]);
}

/* ---- SIO ------------------------------------------------------------------- */

/* DDEVIC $60 is the cassette recorder, which the OS handles itself: R reads
 * the next record's 128 bytes, W writes one, with DAUX1 the control byte. */
static uint8_t tape_sio(struct sio_req *r)
{
    uint8_t ctrl;
    if (r->cmd == 0x52 && r->len == 128) {
        int err = tape_read_record(&ctrl, r->data);
        r->got = 128;
        vmem[CASBUF + 2] = ctrl;
        return err ? (uint8_t)err : 1;
    }
    if (r->cmd == 0x57 && r->len == 128)
        return tape_write_record(r->aux1 ? r->aux1 : 0xFC, r->data, 250) ? 144 : 1;
    return 139;
}

static uint8_t sio(void)
{
    static uint8_t buf[65536];
    struct sio_req r;
    r.dev = (uint8_t)(vmem[DDEVIC] + vmem[DUNIT] - 1);
    r.cmd = vmem[DCOMND];
    r.aux1 = vmem[DAUX1];
    r.aux2 = vmem[DAUX2];
    r.dir = vmem[DSTATS];
    r.len = peekw(DBYTLO);
    r.data = buf;
    uint16_t at_ = peekw(DBUFLO);
    int out = r.cmd == 0x50 || r.cmd == 0x57;
    for (int i = 0; i < r.len; i++)
        buf[i] = out ? bus_read((uint16_t)(at_ + i)) : 0;
    uint8_t st = r.dev == 0x60 ? tape_sio(&r) : sio_command_frame(&r);
    if (st == 1 && !out)
        for (int i = 0; i < r.len && i < r.got; i++)
            bus_write((uint16_t)(at_ + i), buf[i]);
    return st;
}

static void sio_trap(void)
{
    uint8_t st = sio();
    vmem[DSTATS] = st;
    set_y_status(st);
}

static void dskinv_trap(void)
{
    uint8_t cmd = vmem[DCOMND];
    vmem[DDEVIC] = 0x31;
    vmem[DTIMLO] = 15;
    if (cmd == 0x53) {
        pokew_raw(DBUFLO, DVSTAT);
        pokew_raw(DBYTLO, 4);
    } else {
        unsigned s = peekw(DAUX1);
        pokew_raw(DBYTLO, (uint16_t)(s > 3 ? disk_sector_size(vmem[DUNIT]) : 128));
    }
    sio_trap();
}

/* ---- CIO ------------------------------------------------------------------- */

static struct {
    uint8_t x, cmd, op, last;
    uint16_t table, buf, len, count;
    int get, rec, single, implied, eol_sent, trunc;
} cs;

static int find_device(uint8_t *unit)
{
    uint16_t name = peekw(ICBALZ);
    uint8_t letter = bus_read(name) & 0x7F, c1 = bus_read((uint16_t)(name + 1));
    *unit = 1;
    if (c1 >= '1' && c1 <= '9')
        *unit = (uint8_t)(c1 - '0');
    for (int i = 33; i >= 0; i -= 3)        /* from the end, like the OS */
        if (vmem[HATABS + i] == letter)
            return i;
    return -1;
}

static void cio_done(uint8_t st)
{
    vmem[ICSTAZ] = st;
    memcpy(vmem + IOCB + cs.x, vmem + ICHIDZ, 12);
    cpu.x = cs.x;
    cpu.a = vmem[CIOCHR];
    set_y_status(st);
    cpu.pc = a_rts;
}

static void call_handler(int op, uint8_t a)
{
    cs.op = (uint8_t)op;
    cpu.x = cs.x;
    cpu.a = a;
    call6502((uint16_t)(bus_w((uint16_t)(cs.table + 2 * op)) + 1), a_cioret);
}

static void put_next(void)
{
    uint8_t c;
    if (cs.single)
        c = vmem[CIOCHR];
    else if (cs.eol_sent)
        c = 0x9B;
    else
        c = bus_read((uint16_t)(cs.buf + cs.count));
    cs.last = c;
    vmem[CIOCHR] = c;
    call_handler(OP_PUT, c);
}

static void transfer_done(uint8_t st)
{
    if (!cs.single)
        pokew_raw(ICBLLZ, cs.count);
    cio_done(st);
}

static void cio_entry(void)
{
    cs.x = cpu.x;
    vmem[CIOCHR] = cpu.a;
    if (cs.x & 0x8F) {
        cpu.pc = a_rts;
        set_y_status(134);
        return;
    }
    memcpy(vmem + ICHIDZ, vmem + IOCB + cs.x, 12);
    vmem[ICIDNO] = cs.x;
    cs.cmd = vmem[ICCOMZ];
    uint8_t hid = vmem[ICHIDZ], unit;
    cs.implied = 0;
    if (cs.cmd < 3) {
        cio_done(132);
        return;
    }
    if (cs.cmd == 3) {                      /* OPEN */
        if (hid != 0xFF) {
            cio_done(129);
            return;
        }
        int h = find_device(&unit);
        if (h < 0) {
            cio_done(130);
            return;
        }
        vmem[ICHIDZ] = (uint8_t)h;
        vmem[ICDNOZ] = unit;
        cs.table = peekw((uint16_t)(HATABS + h + 1));
        pokew_raw(ICPTLZ, bus_w((uint16_t)(cs.table + 6)));
        call_handler(OP_OPEN, cpu.a);
        return;
    }
    if (hid == 0xFF) {
        if (cs.cmd == 12) {                 /* closing a closed IOCB is fine */
            cio_done(1);
            return;
        }
        if (cs.cmd >= 13) {                 /* STATUS / XIO by name: implied open */
            int h = find_device(&unit);
            if (h < 0) {
                cio_done(130);
                return;
            }
            vmem[ICHIDZ] = (uint8_t)h;
            vmem[ICDNOZ] = unit;
            cs.table = peekw((uint16_t)(HATABS + h + 1));
            cs.implied = 1;
            call_handler(cs.cmd == 13 ? OP_STATUS : OP_SPECIAL, cpu.a);
            return;
        }
        cio_done(133);
        return;
    }
    cs.table = peekw((uint16_t)(HATABS + hid + 1));
    if (cs.cmd == 12) { call_handler(OP_CLOSE, cpu.a); return; }
    if (cs.cmd == 13) { call_handler(OP_STATUS, cpu.a); return; }
    if (cs.cmd >= 14) { call_handler(OP_SPECIAL, cpu.a); return; }

    cs.get = cs.cmd < 8;
    cs.rec = !(cs.cmd & 2);
    uint8_t aux1 = vmem[ICAX1Z];
    if (cs.get && !(aux1 & 4)) {
        cio_done(131);
        return;
    }
    if (!cs.get && !(aux1 & 8)) {
        cio_done(135);
        return;
    }
    cs.buf = peekw(ICBALZ);
    cs.len = peekw(ICBLLZ);
    cs.count = 0;
    cs.single = cs.len == 0;
    cs.eol_sent = cs.trunc = 0;
    if (cs.get)
        call_handler(OP_GET, cpu.a);
    else
        put_next();
}

static void cio_return(void)
{
    uint8_t st = cpu.y;
    switch (cs.op) {
    case OP_OPEN:
        if (st >= 128)
            vmem[ICHIDZ] = 0xFF;
        cio_done(st);
        return;
    case OP_CLOSE:
        vmem[ICHIDZ] = 0xFF;
        pokew_raw(ICPTLZ, (uint16_t)(a_rts - 1));
        cio_done(st);
        return;
    case OP_STATUS:
    case OP_SPECIAL:
        if (cs.implied)
            vmem[ICHIDZ] = 0xFF;
        cio_done(st);
        return;
    case OP_GET: {
        if (st >= 128) {
            transfer_done(st);
            return;
        }
        uint8_t c = cpu.a;
        vmem[CIOCHR] = c;
        if (cs.single) {
            transfer_done(st);
            return;
        }
        if (cs.rec) {
            if (cs.count < cs.len)
                bus_write((uint16_t)(cs.buf + cs.count++), c);
            else
                cs.trunc = 1;
            if (c == 0x9B) {
                transfer_done(cs.trunc ? 137 : st);
                return;
            }
        } else {
            bus_write((uint16_t)(cs.buf + cs.count++), c);
            if (cs.count >= cs.len) {
                transfer_done(st);
                return;
            }
        }
        call_handler(OP_GET, cpu.a);
        return;
    }
    case OP_PUT:
        if (st >= 128 || cs.single || cs.eol_sent) {
            transfer_done(st);
            return;
        }
        cs.count++;
        if (cs.rec && cs.last == 0x9B) {
            transfer_done(st);
            return;
        }
        if (cs.count >= cs.len) {
            if (!cs.rec) {
                transfer_done(st);
                return;
            }
            cs.eol_sent = 1;                /* a record always ends with EOL */
        }
        put_next();
        return;
    }
}

/* The handlers in C: E: S: K: P: C: (cio.c) and D:. */
#define WAIT_CYCLES 100             /* a handler that has nothing yet: try again after these */

static void dev_trap(int dev, int op)
{
    int n = (cpu.x >> 4) & 7, err;
    uint8_t c = cpu.a;
    if (dev == DEV_D) {
        int st;
        switch (op) {
        case OP_OPEN:    st = d_open(n); break;
        case OP_CLOSE:   st = dos_close(n); break;
        case OP_GET:     st = dos_get(n, &c); break;
        case OP_PUT:     st = dos_put(n, c); break;
        case OP_STATUS:  st = d_status(n); break;
        default:         st = d_special(n); break;
        }
        cpu.a = c;
        set_y_status((uint8_t)st);
        return;
    }
    char letter = dev_letter[dev];
    switch (op) {
    case OP_OPEN:   err = dev_open(letter, vmem[ICAX1Z], vmem[ICAX2Z]); break;
    case OP_CLOSE:  err = dev_close(letter); break;
    case OP_GET:    err = dev_get(letter, &c); break;
    case OP_PUT:    err = dev_put(letter, c); break;
    case OP_STATUS: err = dev_status(letter); break;
    default:        err = dev_special(letter, vmem[ICCOMZ]); break;
    }
    if (err == K_WOULD_BLOCK) {             /* no key yet: the program's interrupts */
        machine_spend(WAIT_CYCLES);         /* go on, and the trap is run again */
        cpu.pc = (uint16_t)(cpu.pc - 2);
        return;
    }
    cpu.a = c;
    set_y_status((uint8_t)(err ? err : 1));
}

/* ---- vertical blank ----------------------------------------------------- */

static void vbi_stage1_clock(void)
{
    if (++vmem[RTCLOK + 2] == 0) {
        if (++vmem[RTCLOK + 1] == 0)
            ++vmem[RTCLOK];
        if (!(vmem[ATRACT] & 0x80) && (++vmem[ATRACT] & 0x80))
            vmem[ATRACT] = 0xFE;
    }
    if (vmem[ATRACT] & 0x80) {
        vmem[COLRSH] = vmem[RTCLOK + 1];
        vmem[DRKMSK] = 0xF6;
    } else {
        vmem[COLRSH] = 0;
        vmem[DRKMSK] = 0xFE;
    }
}

/* the timer at CDTMV1 + 2 * i counts down; 1 when it just reached zero */
static int tick_timer(int i)
{
    uint16_t a = (uint16_t)(CDTMV1 + 2 * i);
    uint16_t v = peekw(a);
    if (!v)
        return 0;
    pokew_raw(a, (uint16_t)(v - 1));
    return v == 1;
}

static void vbi_stage2_work(void)
{
    shadows_to_hardware();
    bus_write(0xD01F, 0x08);                /* console speaker off */

    /* keyboard auto-repeat */
    if (kbd_key_down()) {
        if (vmem[SRTIMR] && --vmem[SRTIMR] == 0) {
            vmem[SRTIMR] = vmem[KEYREP];
            uint8_t code = pokey_kbcode;
            if ((code & 0x3F) != 0x11 && code != 0x9F)
                vmem[CH] = code;
        }
    } else
        vmem[SRTIMR] = 0;

    for (int i = 2; i < 5; i++)             /* CDTMV3-5 clear their flags */
        if (tick_timer(i))
            vmem[(uint16_t)(CDTMF3 + 2 * (i - 2))] = 0;

    uint8_t pa = bus_read(0xD300);
    vmem[STICK0] = pa & 15;
    vmem[STICK0 + 1] = pa >> 4;
    vmem[STICK0 + 2] = pa & 15;
    vmem[STICK0 + 3] = pa >> 4;
    for (int i = 0; i < 4; i++) {
        uint8_t t = (pa >> (i < 2 ? 2 + i : i)) & 1;
        vmem[PTRIG0 + i] = vmem[PTRIG0 + 4 + i] = t;
    }
    for (int i = 0; i < 8; i++)
        vmem[PADDL0 + i] = bus_read((uint16_t)(0xD200 + (i & 3)));
    for (int i = 0; i < 4; i++)
        vmem[STRIG0 + i] = bus_read((uint16_t)(0xD010 + (i & 1)));
}

/* ---- keyboard ------------------------------------------------------------- */

void xos_key_event(int code)
{
    vmem[ATRACT] = 0;
    if ((code & 0x3F) == 0x11) {            /* HELP */
        vmem[HELPFG] = (uint8_t)code;
        return;
    }
    if (code == 0x9F) {                     /* Ctrl+1: stop/start the screen */
        vmem[SSFLAG] ^= 0xFF;
        return;
    }
    vmem[CH] = (uint8_t)code;
    vmem[CH1] = (uint8_t)code;
    vmem[SRTIMR] = vmem[KRPDEL];
}

void xos_break_event(void)
{
    vmem[BRKKEY] = 0;
    vmem[SSFLAG] = 0;
    vmem[CRSINH] = 0;
    vmem[ATRACT] = 0;
}

static void irq_dispatch(void)
{
    static const struct { uint8_t bit; uint16_t vec; } order[] = {
        { 0x20, VSERIN }, { 0x10, VSEROR }, { 0x08, VSEOC }, { 0x01, VTIMR1 },
        { 0x02, VTIMR2 }, { 0x04, VTIMR4 }, { 0x40, VKEYBD }, { 0x80, BRKKY },
    };
    uint8_t pending = (uint8_t)(~pokey_irqst & pokey_irqen);
    for (unsigned i = 0; i < sizeof order / sizeof order[0]; i++)
        if (pending & order[i].bit) {
            bus_write(0xD20E, (uint8_t)(vmem[POKMSK] & ~order[i].bit));
            bus_write(0xD20E, vmem[POKMSK]);
            cpu.pc = peekw(order[i].vec);
            return;
        }
    uint8_t p = vmem[0x100 + (uint8_t)(cpu.s + 2)];   /* the stacked status */
    if (p & FLAG_B) {
        cpu.pc = peekw(VBREAK);
        return;
    }
    cpu.pc = a_plarti;
}

/* ---- math pack ------------------------------------------------------------ */

static void fp_get(uint16_t a, fp_t *f)
{
    for (int i = 0; i < 6; i++)
        f->b[i] = bus_read((uint16_t)(a + i));
}

static void fp_put(uint16_t a, const fp_t *f)
{
    for (int i = 0; i < 6; i++)
        bus_write((uint16_t)(a + i), f->b[i]);
}

static void math_trap(int fn)
{
    fp_t a, b, r;
    int err = 0;
    fp_get(FR0, &a);
    fp_get(FR1, &b);
    switch (fn) {
    case FP_AFP: {
        uint8_t s[64];
        uint16_t p = peekw(INBUFF);
        for (int i = 0; i < 64; i++)
            s[i] = bus_read((uint16_t)(p + i));
        int pos = vmem[CIX];
        if (fp_parse(s, 64, &pos, &r, 1)) {
            set_carry(1);
            return;
        }
        vmem[CIX] = (uint8_t)pos;
        fp_put(FR0, &r);
        set_carry(0);
        return;
    }
    case FP_FASC: {
        char out[16];
        int n = fp_format(&a, out);
        for (int i = 0; i < n; i++)
            vmem[LBUFF + i] = (uint8_t)(out[i] | (i == n - 1 ? 0x80 : 0));
        pokew_raw(INBUFF, LBUFF);
        return;
    }
    case FP_IFP:
        fp_from_uint(&r, peekw(FR0));
        fp_put(FR0, &r);
        return;
    case FP_FPI: {
        unsigned v;
        if (fp_fpi(&a, &v) < 0) {
            set_carry(1);
            return;
        }
        pokew_raw(FR0, (uint16_t)v);
        set_carry(0);
        return;
    }
    case FP_ZF1:                            /* six zero bytes at page 0 + X; leaves A=0, Y=0, X+6 */
        for (int i = 0; i < 6; i++)
            vmem[(uint8_t)(cpu.x + i)] = 0;
        cpu.a = 0;
        cpu.y = 0;
        cpu.x = (uint8_t)(cpu.x + 6);
        cpu.p = (uint8_t)((cpu.p | FLAG_Z) & ~FLAG_N);
        return;
    case FP_FSUB: err = fp_sub(&r, &a, &b); break;
    case FP_FADD: err = fp_add(&r, &a, &b); break;
    case FP_FMUL: err = fp_mul(&r, &a, &b); break;
    case FP_FDIV: err = fp_div(&r, &a, &b); break;
    case FP_PLYEVL: {                       /* FR0 = P(FR0), coefficients at X/Y */
        uint16_t p = (uint16_t)(cpu.x | cpu.y << 8);
        int n = cpu.a;
        fp_t x = a, c;
        fp_zero(&r);
        for (int i = 0; i < n && !err; i++) {
            fp_get((uint16_t)(p + 6 * i), &c);
            err = fp_mul(&r, &r, &x);
            if (!err)
                err = fp_add(&r, &r, &c);
        }
        break;
    }
    case FP_FLD0R: fp_get((uint16_t)(cpu.x | cpu.y << 8), &r); fp_put(FR0, &r); return;
    case FP_FLD0P: fp_get(peekw(FLPTR), &r); fp_put(FR0, &r); return;
    case FP_FLD1R: fp_get((uint16_t)(cpu.x | cpu.y << 8), &r); fp_put(FR1, &r); return;
    case FP_FLD1P: fp_get(peekw(FLPTR), &r); fp_put(FR1, &r); return;
    case FP_FST0R: fp_put((uint16_t)(cpu.x | cpu.y << 8), &a); return;
    case FP_FST0P: fp_put(peekw(FLPTR), &a); return;
    case FP_FMOVE: fp_put(FR1, &a); return;
    case FP_EXP:   err = fp_exp(&r, &a); break;
    case FP_EXP10: {
        fp_t ten;
        fp_from_uint(&ten, 10);
        err = fp_pow(&r, &ten, &a);
        break;
    }
    case FP_LOG:   err = fp_log(&r, &a); break;
    case FP_LOG10: err = fp_clog(&r, &a); break;
    }
    if (!err)
        fp_put(FR0, &r);
    set_carry(err != 0);
}

/* ---- loading and booting ---------------------------------------------------- */

static struct {
    int first;
    uint16_t first_start;
} xex;

static void nothing_to_run(void);

static int xex_byte(void)
{
    uint8_t c;
    return dos_get(1, &c) == 1 ? c : -1;
}

/* Binary load, like DOS: segments go to memory; an INITAD set by a segment
 * is called at once; at the end RUNAD (or the first segment) is run with
 * JSR, so a program that returns goes back to DOS. The file stays open on
 * IOCB #1 meanwhile, for loaders that read the rest themselves. */
static void xex_continue(void)
{
    for (;;) {
        int lo = xex_byte(), hi = xex_byte();
        if (lo < 0 || hi < 0)
            break;
        uint16_t start = (uint16_t)(lo | hi << 8);
        if (start == 0xFFFF) {
            lo = xex_byte();
            hi = xex_byte();
            if (lo < 0 || hi < 0)
                break;
            start = (uint16_t)(lo | hi << 8);
        }
        lo = xex_byte();
        hi = xex_byte();
        if (lo < 0 || hi < 0)
            break;
        uint16_t end = (uint16_t)(lo | hi << 8);
        if (end < start)
            break;
        if (xex.first) {
            xex.first = 0;
            xex.first_start = start;
        }
        pokew_raw(INITAD, 0);
        int ok = 1;
        for (uint32_t a = start; a <= end; a++) {
            int b = xex_byte();
            if (b < 0) {
                ok = 0;
                break;
            }
            bus_write((uint16_t)a, (uint8_t)b);
        }
        if (!ok)
            break;
        uint16_t init = peekw(INITAD);
        if (init) {
            call6502(init, a_loadret);
            return;
        }
    }
    dos_close(1);
    vmem[IOCB + 16] = 0xFF;
    uint16_t run = peekw(RUNAD);
    if (!run)
        run = xex.first_start;
    if (!run) {
        nothing_to_run();
        return;
    }
    vmem[COLDST] = 0;                       /* the start is done */
    call6502(run, a_exit);
}

static void start_xex(void)
{
    vmem[BOOTQ] = 1;                        /* as if DOS had been booted */
    dos_reset();
    dos_open_data(1, media_data, media_len);
    vmem[IOCB + 16] = 15;                   /* IOCB #1: D:, read */
    vmem[IOCB + 16 + 1] = 1;
    vmem[IOCB + 16 + 2] = 7;
    vmem[IOCB + 16 + 10] = 4;
    pokew_raw(RUNAD, 0);
    xex.first = 1;
    xex.first_start = 0;
    xex_continue();
}

static void start_atr(void)
{
    uint8_t s1[512], sec[512];
    if (!disk_read(1, 1, s1)) {
        nothing_to_run();
        return;
    }
    int nsec = s1[1] ? s1[1] : 256;
    uint16_t load = (uint16_t)(s1[2] | s1[3] << 8);
    vmem[DFLAGS] = s1[0];
    vmem[DBSECT] = s1[1];
    pokew_raw(BOOTAD, load);
    pokew_raw(DOSINI, (uint16_t)(s1[4] | s1[5] << 8));
    for (int i = 0; i < nsec; i++) {
        if (!disk_read(1, 1 + i, sec))
            break;
        for (int j = 0; j < 128; j++)
            bus_write((uint16_t)(load + 128 * i + j), sec[j]);
    }
    boot_phase = 1;
    call6502((uint16_t)(load + 6), a_bootret);
}

/* Boot from cassette, as the OS does with START held down: the first record
 * is a boot record (flags, number of records, load address, CASINI) and the
 * records are loaded one after the other. The tape is "already playing". */
static int start_tape(void)
{
    uint8_t ctrl, rec[128];
    tape_rewind();
    if (tape_read_record(&ctrl, rec))
        return 0;
    int n = rec[1] ? rec[1] : 256;
    uint16_t load = (uint16_t)(rec[2] | rec[3] << 8);
    pokew_raw(CASINI, (uint16_t)(rec[4] | rec[5] << 8));
    pokew_raw(BOOTAD, load);
    vmem[DFLAGS] = rec[0];
    vmem[DBSECT] = rec[1];
    for (int i = 0; i < n; i++) {
        for (int j = 0; j < 128; j++)
            bus_write((uint16_t)(load + 128 * i + j), rec[j]);
        if (i + 1 < n && tape_read_record(&ctrl, rec))
            return 0;
    }
    boot_phase = 30;
    call6502((uint16_t)(load + 6), a_bootret);
    return 1;
}

/* Nothing more to start: a medium is finished, with none in the machine
 * waits for RESET (BASIC switched off with OPTION). */
static void nothing_to_run(void)
{
    vmem[COLDST] = 0;                       /* the start is done */
    if (media >= 0)
        machine_stop(MACHINE_EXIT);
    else
        cpu.pc = a_idle;
}

static void start_car(void)
{
    if (!cart_here()) {
        nothing_to_run();
        return;
    }
    boot_phase = 10;
    call6502(bus_w(0xBFFE), a_bootret);     /* JSR (CARTINI) */
}

static void boot_continue(void)
{
    switch (boot_phase) {
    case 1:                                 /* boot code returned */
        if (cpu.p & FLAG_C) {               /* boot error */
            nothing_to_run();
            return;
        }
        vmem[BOOTQ] |= 1;
        boot_phase = 2;
        call6502(peekw(DOSINI), a_bootret);
        return;
    case 30:                                /* the tape's boot code returned */
        if (cpu.p & FLAG_C) {
            nothing_to_run();
            return;
        }
        vmem[BOOTQ] |= 2;
        boot_phase = 2;
        call6502(peekw(CASINI), a_bootret);
        return;
    case 2:
    case 22:
        vmem[COLDST] = 0;
        if (cart_here() && (bus_read(0xBFFD) & 4)) {
            cpu.pc = bus_w(0xBFFA);
            return;
        }
        cpu.pc = peekw(DOSVEC);             /* a_exit unless DOS set it */
        return;
    case 10:                                /* the cartridge's init returned */
        vmem[COLDST] = 0;
        if (bus_read(0xBFFD) & 4)
            cpu.pc = bus_w(0xBFFA);         /* JMP (CARTCS) */
        else
            nothing_to_run();
        return;
    case 20:                                /* warm start: after DOSINI */
        boot_phase = 21;
        if (cart_here()) {
            call6502(bus_w(0xBFFE), a_bootret);
            return;
        }
        /* fall through */
    case 21:
        boot_phase = 22;
        if (cart_here() && (bus_read(0xBFFD) & 4)) {
            cpu.pc = bus_w(0xBFFA);
            return;
        }
        if (vmem[BOOTQ] & 3) {
            cpu.pc = peekw(DOSVEC);
            return;
        }
        nothing_to_run();
        return;
    }
}

int xos_media_kind(const char *name, const uint8_t *data, uint32_t len)
{
    switch (file_kind(name, data, len)) {
    case FK_XEX:  return MEDIA_XEX;
    case FK_DISK: return MEDIA_ATR;
    case FK_CAR:
    case FK_ROM:  return MEDIA_CAR;
    case FK_CAS:  return MEDIA_CAS;
    default:      return -1;
    }
}

static void cpu_start_state(void)
{
    cpu.s = 0xFF;
    cpu.p = FLAG_U;                         /* interrupts on */
    cpu.a = cpu.x = cpu.y = 0;
    cpu.jammed = 0;
    cpu.nmi_pending = 0;
}

/* Power on, before the chips are reset: the ROM images, empty RAM, the
 * medium in its slot or drive. */
void xos_power_on(void)
{
    build_rom();
    memset(vmem, 0, 65536);
    cart_remove();
    if (media == MEDIA_CAR) {
        if (!memcmp(media_data, "CART", 4))
            cart_insert(media_data + 16, media_len - 16, media_data[7]);
        else
            cart_insert(media_data, media_len, cart_raw_type(media_len));
    }
    if (media == MEDIA_CAS)
        tape_insert(media_data, media_len);
    disk_eject_boot();
    if (media == MEDIA_ATR)
        disk_mount_boot((uint8_t *)media_data, media_len);
}

/* What the OS does after the CPU's RESET: like the XL/XE, it starts cold if
 * the power-up bytes are not as it left them (or the last start did not
 * finish), and warm otherwise. */
static void reset_trap(void)
{
    cpu_start_state();
    int cold = vmem[PUPBT1] != 0x5C || vmem[PUPBT1 + 1] != 0x93 || vmem[PUPBT1 + 2] != 0x25 ||
               vmem[COLDST];
    dos_reset();
    os_init(cold);
    if (!cold) {
        boot_phase = 20;
        if (vmem[BOOTQ] & 1)
            call6502(peekw(DOSINI), a_bootret);
        else if (vmem[BOOTQ] & 2)
            call6502(peekw(CASINI), a_bootret);
        else
            boot_continue();
        return;
    }
    /* START held down at power on: a boot from the tape, if one is in */
    int start = !(bus_read(0xD01F) & 1);
    if (((media == -1 && start) || (media == MEDIA_CAS && tape_is_boot())) && tape_present() && start_tape())
        return;
    switch (media) {
    case MEDIA_XEX: start_xex(); break;
    case MEDIA_ATR: start_atr(); break;
    default:        start_car(); break;
    }
}

/* ---- the trap dispatcher -------------------------------------------------- */

void xos_trap(uint8_t n)
{
    if (n >= T_DEV && n < T_DEV + NDEV * 8) {
        dev_trap((n - T_DEV) >> 3, (n - T_DEV) & 7);
        return;
    }
    if (n >= T_FP && n < T_FP + FP_N) {
        math_trap(n - T_FP);
        return;
    }
    switch (n) {
    case T_RESET:
        reset_trap();
        return;
    case T_COLDSV:                          /* X=USR(58487): the power-up bytes go */
        vmem[PUPBT1] = 0;
        machine_reset(1);
    case T_WARMSV:
        machine_reset(1);
    case T_EXIT:
        machine_stop(MACHINE_EXIT);
        return;
    case T_BOOT:
        boot_continue();
        return;
    case T_LOAD:
        xex_continue();
        return;
    case T_VBI1:
        vbi_stage1_clock();
        if (tick_timer(0)) {
            call6502(peekw(CDTMA1), a_vbi2);
            return;
        }
        cpu.pc = a_vbi2;
        return;
    case T_VBI2: {
        uint8_t p = vmem[0x100 + (uint8_t)(cpu.s + 4)];
        if (vmem[CRITIC] || (p & FLAG_I)) { /* interrupted critical code */
            cpu.pc = a_xitvbv;
            return;
        }
        vbi_stage2_work();
        if (tick_timer(1)) {
            call6502(peekw(CDTMA2), a_vbi3);
            return;
        }
        cpu.pc = a_vbi3;
        return;
    }
    case T_VBI3:
        cpu.pc = peekw(VVBLKD);
        return;
    case T_IRQ:
        irq_dispatch();
        return;
    case T_KEYB:
        xos_key_event(pokey_kbcode);
        return;
    case T_BRKKEY:
        xos_break_event();
        return;
    case T_CIO:
        cio_entry();
        return;
    case T_CIORET:
        cio_return();
        return;
    case T_SIO:
        sio_trap();
        return;
    case T_DSKINV:
        dskinv_trap();
        return;
    case T_SETVBV: {
        int which = cpu.a;
        if (which >= 1 && which <= 7)
            pokew_raw((uint16_t)(CDTMV1 + 2 * (which - 1)), (uint16_t)(cpu.y | cpu.x << 8));
        return;
    }
    default:                                /* not ours: behave like a JAM */
        cpu.jammed = 1;
        cpu.pc = (uint16_t)(cpu.pc - 2);
        return;
    }
}
