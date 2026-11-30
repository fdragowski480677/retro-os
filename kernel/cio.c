/* cio.c - Central I/O: IOCBs and device handlers. */
#include "cio.h"
#include "atari.h"
#include "arch.h"
#include "editor.h"
#include "keyboard.h"
#include "screen.h"
#include "sound.h"
#include "lib.h"
#include "machine.h"
#include "pack.h"

#define ERR_OPEN       129     /* IOCB already open */
#define ERR_NODEV      130     /* nonexistent device */
#define ERR_WRONLY     131     /* write-only: can't read */
#define ERR_BADCMD     132
#define ERR_NOTOPEN    133
#define ERR_BADIOCB    134
#define ERR_RDONLY     135     /* read-only: can't write */
#define ERR_EOF        136
#define ERR_TIMEOUT    138
#define ERR_NOTIMPL    146

#define ICHID(n)  (IOCB0 + 16 * (n) + 0)
#define ICSTA(n)  (IOCB0 + 16 * (n) + 3)
#define ICAX1(n)  (IOCB0 + 16 * (n) + 10)
#define ICAX2(n)  (IOCB0 + 16 * (n) + 11)

static uint8_t device[8];              /* 'E', 'S', ... or 0 = closed */
static struct pack_file dfile[8];      /* D: files */

/* The cassette: 64 KiB of "tape" that survives RESET and power-off/on. */
static uint8_t tape[65536];
static unsigned tape_len, tape_pos;

static int status(int n, int err)
{
    vmem[ICSTA(n)] = err ? (uint8_t)err : 1;
    return err;
}

int cio_device(int n)
{
    return n >= 0 && n < 8 ? device[n] : 0;
}

void cio_reset(void)
{
    for (int n = 0; n < 8; n++) {
        device[n] = 0;
        vmem[ICHID(n)] = 0xFF;
    }
    device[0] = 'E';
    vmem[ICHID(0)] = 0;
    vmem[ICAX1(0)] = 12;
    e_open();
}

/* "Press PLAY (and RECORD), then any key": one or two beeps. */
static int tape_prompt(int beeps)
{
    if (machine_active)                     /* a 6502 program: the tape is ready */
        return 0;
    for (int i = 0; i < beeps; i++) {
        sound_bell();
        delay_ms(400);
    }
    uint8_t c;
    return k_get(&c);
}

int cio_open(int n, uint8_t aux1, uint8_t aux2, const uint8_t *spec, int len)
{
    if (n < 0 || n > 7)
        return ERR_BADIOCB;
    if (device[n])
        return status(n, ERR_OPEN);
    if (len < 2 || (spec[1] != ':' && !(len >= 3 && spec[2] == ':')))
        return status(n, ERR_NODEV);
    uint8_t dev = spec[0];
    int err = 0;
    switch (dev) {
    case 'E':
        e_open();
        break;
    case 'S':
        err = s_open(aux1, aux2);
        break;
    case 'K':
    case 'P':
        break;
    case 'D': {                         /* the boot disk, read-only */
        if (!pack_count())
            return status(n, ERR_NODEV);
        char name[16];
        pack_spec_name(spec, len, name, sizeof name);
        int st = pack_open(&dfile[n], name, aux1);
        if (st != 1)
            return status(n, st);
        break;
    }
    case 'C':
        if (aux1 & 8) {
            err = tape_prompt(2);
            tape_len = 0;
        } else {
            err = tape_prompt(1);
            tape_pos = 0;
        }
        break;
    default:
        return status(n, ERR_NODEV);
    }
    if (err && err != 147)
        return status(n, err);
    device[n] = dev;
    vmem[ICHID(n)] = (uint8_t)n;
    vmem[ICAX1(n)] = aux1;
    vmem[ICAX2(n)] = aux2;
    return status(n, err);
}

int cio_close(int n)
{
    if (n < 0 || n > 7)
        return ERR_BADIOCB;
    device[n] = 0;
    dfile[n].open = 0;
    vmem[ICHID(n)] = 0xFF;
    return status(n, 0);
}

int cio_put(int n, uint8_t c)
{
    if (n < 0 || n > 7)
        return ERR_BADIOCB;
    if (!device[n])
        return status(n, ERR_NOTOPEN);
    if (!(vmem[ICAX1(n)] & 8) && device[n] != 'E')
        return status(n, ERR_RDONLY);
    switch (device[n]) {
    case 'E': return status(n, e_put(c));
    case 'S': return status(n, s_put(c));
    case 'P':
        delay_ms(1500);                     /* nobody answers... */
        return status(n, ERR_TIMEOUT);
    case 'C':
        if (tape_len >= sizeof tape)
            return status(n, 163);
        tape[tape_len++] = c;
        return status(n, 0);
    default:
        return status(n, ERR_RDONLY);
    }
}

int cio_get(int n, uint8_t *c)
{
    if (n < 0 || n > 7)
        return ERR_BADIOCB;
    if (!device[n])
        return status(n, ERR_NOTOPEN);
    if (!(vmem[ICAX1(n)] & 4) && device[n] != 'E')
        return status(n, ERR_WRONLY);
    switch (device[n]) {
    case 'E': return status(n, e_get_byte(c));
    case 'S': return status(n, s_get(c));
    case 'K': return status(n, k_get(c));
    case 'D': {
        int st = pack_getc(&dfile[n], c);
        return status(n, st == 1 ? 0 : st);
    }
    case 'C':
        if (tape_pos >= tape_len)
            return status(n, ERR_EOF);
        *c = tape[tape_pos++];
        return status(n, 0);
    default:
        return status(n, ERR_WRONLY);
    }
}

int cio_get_record(int n, uint8_t *buf, int max, int *len)
{
    if (n >= 0 && n < 8 && device[n] == 'E')
        return status(n, e_get_record(buf, max, len));
    int i = 0;
    for (;;) {
        uint8_t c;
        int err = cio_get(n, &c);
        if (err) {
            *len = i;
            return err;
        }
        if (c == A_EOL)
            break;
        if (i < max)
            buf[i++] = c;
    }
    *len = i;
    return 0;
}

int cio_status(int n)
{
    if (n < 0 || n > 7)
        return ERR_BADIOCB;
    if (!device[n])
        return ERR_NOTOPEN;
    if (device[n] == 'P')
        return status(n, ERR_TIMEOUT);
    return status(n, 0);
}

int cio_xio(int n, int cmd, uint8_t aux1, uint8_t aux2, const uint8_t *spec, int len)
{
    if (n < 0 || n > 7)
        return ERR_BADIOCB;
    if (cmd == 3)
        return cio_open(n, aux1, aux2, spec, len);
    if (cmd == 12)
        return cio_close(n);
    if (cmd == 13)
        return cio_status(n);
    if (!device[n])
        return status(n, ERR_NOTOPEN);
    if (device[n] == 'S' && (cmd == 17 || cmd == 18))
        return status(n, s_draw(cmd == 18));
    return status(n, ERR_NOTIMPL);
}
