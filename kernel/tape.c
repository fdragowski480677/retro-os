/* tape.c - the cassette recorder (see tape.h). */
#include "tape.h"
#include "lib.h"
#include "machine.h"
#include "pack.h"
#include "pokey.h"

#define MAX_RECORDS 4096
#define CPU_HZ      1773447u
#define RECORD      132             /* 55 55 control data[128] checksum */

static struct rec {
    uint32_t off;                   /* in the file */
    uint16_t len, gap_ms, baud;
} recs[MAX_RECORDS];
static int nrecs;
static const uint8_t *cas;
static uint32_t cas_len;
static int pos;                     /* the next record to read or play */

static uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }

int tape_insert(const uint8_t *data, uint32_t len)
{
    uint32_t at = 0;
    unsigned baud = 600;
    if (len < 8 || memcmp(data, "FUJI", 4))
        return 0;
    mach_cancel(EV_TAPE);
    nrecs = 0;
    while (at + 8 <= len && nrecs < MAX_RECORDS) {
        uint32_t n = rd16(data + at + 4), aux = rd16(data + at + 6);
        if (at + 8 + n > len)
            break;
        if (!memcmp(data + at, "baud", 4))
            baud = aux ? aux : 600;
        else if (!memcmp(data + at, "data", 4)) {
            recs[nrecs].off = at + 8;
            recs[nrecs].len = (uint16_t)n;
            recs[nrecs].gap_ms = (uint16_t)aux;
            recs[nrecs++].baud = (uint16_t)baud;
        }                           /* fsk and the turbo chunks: not played */
        at += 8 + n;
    }
    cas = data;
    cas_len = len;
    pos = 0;
    return 1;
}

void tape_eject(void)
{
    mach_cancel(EV_TAPE);
    cas = 0;
    nrecs = 0;
}

int tape_present(void) { return cas != 0; }
void tape_rewind(void) { pos = 0; }

static uint8_t checksum(const uint8_t *p, int n)
{
    unsigned sum = 0;
    for (int i = 0; i < n; i++) {
        sum += p[i];
        sum = (sum & 0xFF) + (sum >> 8);
    }
    return (uint8_t)sum;
}

/* a record is sound: the sync bytes, the checksum, the length */
static int record_ok(const struct rec *r)
{
    const uint8_t *p = cas + r->off;
    return r->len == RECORD && p[0] == 0x55 && p[1] == 0x55 && p[RECORD - 1] == checksum(p, RECORD - 1);
}

int tape_is_boot(void)
{
    if (!cas || !nrecs || !record_ok(&recs[0]))
        return 0;
    const uint8_t *d = cas + recs[0].off + 3;
    return d[0] == 0 && d[1] != 0 && d[1] <= nrecs;
}

int tape_read_record(uint8_t *ctrl, uint8_t data[128])
{
    if (!cas)
        return 138;
    if (pos >= nrecs)
        return 136;
    const struct rec *r = &recs[pos++];
    if (!record_ok(r))
        return 143;
    const uint8_t *p = cas + r->off;
    *ctrl = p[2];
    memcpy(data, p + 3, 128);
    return 0;
}

/* ---- recording ------------------------------------------------------------------- */

static uint8_t made[256 * 1024];    /* the tape being recorded, as a .CAS file */
static uint32_t made_len;
static int recording;

static void chunk(const char *id, unsigned aux, const uint8_t *data, unsigned n)
{
    memcpy(made + made_len, id, 4);
    made[made_len + 4] = (uint8_t)n;
    made[made_len + 5] = (uint8_t)(n >> 8);
    made[made_len + 6] = (uint8_t)aux;
    made[made_len + 7] = (uint8_t)(aux >> 8);
    if (n)
        memcpy(made + made_len + 8, data, n);
    made_len += 8 + n;
}

int tape_write_record(uint8_t ctrl, const uint8_t data[128], unsigned gap_ms)
{
    uint8_t r[RECORD];
    if (!recording) {
        made_len = 0;
        chunk("FUJI", 0, 0, 0);
        chunk("baud", 600, 0, 0);
        recording = 1;
    }
    if (made_len + 8 + RECORD > sizeof made)
        return 163;
    r[0] = r[1] = 0x55;
    r[2] = ctrl;
    memcpy(r + 3, data, 128);
    r[RECORD - 1] = checksum(r, RECORD - 1);
    chunk("data", gap_ms, r, RECORD);
    return 0;
}

/* The finished recording becomes a file TAPEnnn.CAS in the pack, if there is
 * room, and is the tape in the recorder, ready to be played back. */
int tape_finish(void)
{
    static uint8_t kept[sizeof made];
    char name[13];
    if (!recording)
        return 0;
    recording = 0;
    memcpy(kept, made, made_len);
    for (int n = 1; n < 1000; n++) {
        memcpy(name, "TAPE000.CAS", 12);
        name[4] = (char)('0' + n / 100);
        name[5] = (char)('0' + n / 10 % 10);
        name[6] = (char)('0' + n % 10);
        if (pack_find(name) < 0) {
            int i = pack_save(name, kept, made_len) == 1 ? pack_find(name) : -1;
            uint32_t len;
            const uint8_t *p = i >= 0 ? pack_data(i, &len) : 0;
            if (p)
                tape_insert(p, len);
            else
                tape_insert(kept, made_len);    /* no room in the pack: kept in memory */
            return 0;
        }
    }
    tape_insert(kept, made_len);
    return 0;
}

/* ---- the C: device ---------------------------------------------------------------- */

static struct {
    int open, write, short_gap;
    uint8_t buf[128];
    unsigned len, at;               /* bytes in buf: waiting to be written, or read */
    int eof, first;
} dev;

int tape_open(int write, uint8_t aux2)
{
    dev.open = 1;
    dev.write = write;
    dev.short_gap = (aux2 & 0x80) != 0;
    dev.len = dev.at = 0;
    dev.eof = 0;
    dev.first = 1;
    if (!write)
        tape_rewind();
    return 0;
}

static int write_out(uint8_t ctrl)
{
    /* the first record follows a long silence, the others a short one */
    unsigned gap = dev.first ? (dev.short_gap ? 250 : 3000) : (dev.short_gap ? 20 : 250);
    memset(dev.buf + dev.len, 0, 128 - dev.len);
    if (ctrl == 0xFA)
        dev.buf[127] = (uint8_t)dev.len;
    dev.first = 0;
    dev.len = 0;
    return tape_write_record(ctrl, dev.buf, gap);
}

int tape_put(uint8_t c)
{
    dev.buf[dev.len++] = c;
    return dev.len == 128 ? write_out(0xFC) : 0;
}

int tape_close(void)
{
    int err = 0;
    if (dev.open && dev.write) {
        if (dev.len)
            err = write_out(0xFA);
        if (!err) {
            dev.len = 0;
            err = write_out(0xFE);
        }
        tape_finish();
    }
    dev.open = 0;
    return err;
}

int tape_get(uint8_t *c)
{
    while (dev.at >= dev.len) {
        uint8_t ctrl;
        if (dev.eof)
            return 136;
        int err = tape_read_record(&ctrl, dev.buf);
        if (err)
            return err;
        dev.at = 0;
        dev.len = ctrl == 0xFC ? 128 : ctrl == 0xFA ? (dev.buf[127] > 127 ? 127 : dev.buf[127]) : 0;
        if (ctrl == 0xFE)
            dev.eof = 1;
    }
    *c = dev.buf[dev.at++];
    return 0;
}

/* ---- playing the tape to POKEY ----------------------------------------------------------- */

static struct {
    int on, byte, gap_done;
    unsigned fraction;              /* the spare cycles of a byte at this speed */
} play;

static void play_event(void)
{
    if (!play.on || pos >= nrecs)
        return;
    const struct rec *r = &recs[pos];
    if (!play.byte && !play.gap_done) {         /* the silence before the record */
        play.gap_done = 1;
        mach_schedule(EV_TAPE, mach_clock + r->gap_ms * (CPU_HZ / 1000) + 1, play_event);
        return;
    }
    unsigned bit = CPU_HZ / r->baud;
    pokey_serial_in(cas[r->off + (unsigned)play.byte], bit);
    unsigned per_byte = 10 * CPU_HZ / r->baud;      /* a byte is ten bit times */
    play.fraction += 10 * CPU_HZ % r->baud;
    if (play.fraction >= r->baud) {
        play.fraction -= r->baud;
        per_byte++;
    }
    if (++play.byte >= r->len) {
        play.byte = 0;
        play.gap_done = 0;
        pos++;
    }
    mach_schedule(EV_TAPE, mach_clock + per_byte, play_event);
}

void tape_motor(int on)
{
    if (on == play.on)
        return;
    play.on = on;
    if (on && cas && pos < nrecs)
        mach_schedule(EV_TAPE, mach_clock + 1, play_event);
    else
        mach_cancel(EV_TAPE);
}
