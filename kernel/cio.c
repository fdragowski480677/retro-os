/* cio.c - CIO for C code, and the handlers of E: S: K: P: and C:.
 *
 * The functions at the top do what a 6502 program does: fill an IOCB in
 * Atari memory, put the channel number times 16 in X, the byte in A, and
 * call CIOV; the status comes back in Y. The CIO itself is in xos.c.
 * The handlers below are called by CIO through the device tables. */
#include "cio.h"
#include "arch.h"
#include "atari.h"
#include "cpu6502.h"
#include "editor.h"
#include "keyboard.h"
#include "lib.h"
#include "machine.h"
#include "screen.h"
#include "sound.h"

#define ERR_BADIOCB    134
#define ERR_RDONLY     135     /* read-only: can't write */
#define ERR_EOF        136
#define ERR_TIMEOUT    138
#define ERR_NOTIMPL    146

#define CIOV     0xE456
#define IOCB(n)  (IOCB0 + 16 * (n))
enum { ICHID, ICDNO, ICCOM, ICSTA, ICBAL, ICBAH, ICPTL, ICPTH, ICBLL, ICBLH, ICAX1, ICAX2 };

/* ---- C code calling CIO -------------------------------------------------- */

/* Where a file name or a record goes: the OS's line buffer. */
#define BUF LBUFF

static int call(int n, uint8_t cmd, uint8_t a)
{
    if (n < 0 || n > 7)
        return ERR_BADIOCB;
    vmem[IOCB(n) + ICCOM] = cmd;
    cpu.a = a;
    cpu.x = (uint8_t)(16 * n);
    machine_call(CIOV);
    return cpu.y >= 128 ? cpu.y : 0;
}

static void set_buffer(int n, uint16_t addr, uint16_t len)
{
    pokew_raw((uint16_t)(IOCB(n) + ICBAL), addr);
    pokew_raw((uint16_t)(IOCB(n) + ICBLL), len);
}

static void set_name(int n, const uint8_t *spec, int len)
{
    memcpy(vmem + BUF, spec, (size_t)len);
    vmem[BUF + len] = 0x9B;
    set_buffer(n, BUF, 0);
}

int cio_device(int n)
{
    if (n < 0 || n > 7 || vmem[IOCB(n) + ICHID] == 0xFF)
        return 0;
    return vmem[HATABS + vmem[IOCB(n) + ICHID]];
}

int cio_open(int n, uint8_t aux1, uint8_t aux2, const uint8_t *spec, int len)
{
    if (n < 0 || n > 7)
        return ERR_BADIOCB;
    set_name(n, spec, len);
    vmem[IOCB(n) + ICAX1] = aux1;
    vmem[IOCB(n) + ICAX2] = aux2;
    return call(n, 3, 0);
}

int cio_close(int n)
{
    return call(n, 12, 0);
}

int cio_put(int n, uint8_t c)
{
    if (n >= 0 && n < 8)
        set_buffer(n, 0, 0);
    return call(n, 11, c);
}

int cio_get(int n, uint8_t *c)
{
    if (n >= 0 && n < 8)
        set_buffer(n, 0, 0);
    int err = call(n, 7, 0);
    *c = cpu.a;
    return err;
}

int cio_get_record(int n, uint8_t *buf, int max, int *len)
{
    *len = 0;
    if (n < 0 || n > 7)
        return ERR_BADIOCB;
    set_buffer(n, BUF, (uint16_t)(max < 128 ? max : 128));
    int err = call(n, 5, 0);
    int got = peekw((uint16_t)(IOCB(n) + ICBLL));
    if (got > max)
        got = max;
    if (got && vmem[BUF + got - 1] == 0x9B)
        got--;
    memcpy(buf, vmem + BUF, (size_t)got);
    *len = got;
    return err;
}

int cio_status(int n)
{
    return call(n, 13, 0);
}

int cio_xio(int n, int cmd, uint8_t aux1, uint8_t aux2, const uint8_t *spec, int len)
{
    if (n < 0 || n > 7)
        return ERR_BADIOCB;
    set_name(n, spec, len);
    vmem[IOCB(n) + ICAX1] = aux1;
    vmem[IOCB(n) + ICAX2] = aux2;
    return call(n, (uint8_t)cmd, 0);
}

/* NOTE and POINT: the sector goes in AUX3/4, the byte in AUX5 */
int cio_note(int n, unsigned *sector, unsigned *byte)
{
    int err = call(n, 38, 0);
    *sector = vmem[IOCB(n) + 12] | vmem[IOCB(n) + 13] << 8;
    *byte = vmem[IOCB(n) + 14];
    return err;
}

int cio_point(int n, unsigned sector, unsigned byte)
{
    if (n < 0 || n > 7)
        return ERR_BADIOCB;
    vmem[IOCB(n) + 12] = (uint8_t)sector;
    vmem[IOCB(n) + 13] = (uint8_t)(sector >> 8);
    vmem[IOCB(n) + 14] = (uint8_t)byte;
    return call(n, 37, 0);
}

/* ---- the handlers ----------------------------------------------------------- */

/* The cassette: 64 KiB of "tape" that survives RESET (but not power-off). */
static uint8_t tape[65536];
static unsigned tape_len, tape_pos;

/* "Press PLAY (and RECORD), then any key": one or two beeps, then
 * K_WOULD_BLOCK until the key comes (the OS asks again). */
static int tape_prompt(int beeps)
{
    static int asked;
    if (!asked) {
        asked = 1;
        for (int i = 0; i < beeps; i++) {
            sound_bell();
            delay_ms(400);
        }
    }
    uint8_t c;
    int err = k_get(&c);
    if (err != K_WOULD_BLOCK)
        asked = 0;
    return err;
}

int dev_open(char dev, uint8_t aux1, uint8_t aux2)
{
    switch (dev) {
    case 'E':
        e_open();
        return 0;
    case 'S':
        return s_open(aux1, aux2);
    case 'C':
        if (aux1 & 8) {
            int err = tape_prompt(2);
            if (!err)
                tape_len = 0;
            return err;
        }
        int err = tape_prompt(1);
        if (!err)
            tape_pos = 0;
        return err;
    default:                            /* K: and P: */
        return 0;
    }
}

int dev_close(char dev)
{
    (void)dev;
    return 0;
}

int dev_put(char dev, uint8_t c)
{
    switch (dev) {
    case 'E': return e_put(c);
    case 'S': return s_put(c);
    case 'P':
        delay_ms(1500);                     /* nobody answers... */
        return ERR_TIMEOUT;
    case 'C':
        if (tape_len >= sizeof tape)
            return 163;
        tape[tape_len++] = c;
        return 0;
    default:
        return ERR_RDONLY;
    }
}

int dev_get(char dev, uint8_t *c)
{
    switch (dev) {
    case 'E': return e_get_byte(c);
    case 'S': return s_get(c);
    case 'K': return k_get(c);
    case 'C':
        if (tape_pos >= tape_len)
            return ERR_EOF;
        *c = tape[tape_pos++];
        return 0;
    default:
        return ERR_NOTIMPL;
    }
}

int dev_status(char dev)
{
    return dev == 'P' ? ERR_TIMEOUT : 0;
}

int dev_special(char dev, int cmd)
{
    if (dev == 'S' && (cmd == 17 || cmd == 18))
        return s_draw(cmd == 18);
    return ERR_NOTIMPL;
}
