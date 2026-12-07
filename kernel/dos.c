/* dos.c - the D: device (see dos.h).
 *
 * The file system is the one of Atari DOS 2.0 and 2.5, so disks made here
 * work in a real DOS and the other way round:
 *
 *   sectors 1-3      boot sectors
 *   sector 360       VTOC: byte 0 = 2, 1-2 total sectors, 3-4 free sectors,
 *                    10-99 a bitmap of sectors 0-719 (bit 7 of byte 10 is
 *                    sector 0; 1 = free)
 *   sectors 361-368  the directory: 64 entries of 16 bytes: flags (bit 7
 *                    deleted, 6 in use, 5 locked, 0 open for output),
 *                    sector count, first sector, NAME (8) and EXT (3)
 *   sector 1024      enhanced density (1040 sectors): the bitmap of sectors
 *                    48-1023 (bytes 0-121; the free count above 719 in 122-123)
 *   a file           a chain of sectors: 125 data bytes, then the file's
 *                    directory number (6 bits) and the next sector (10 bits),
 *                    then the number of data bytes
 *
 * Reading and writing go sector by sector through disk_read/disk_write;
 * the VTOC is read and written back at every change, so a disk is always
 * consistent between two calls. */
#include "dos.h"
#include "lib.h"
#include "pack.h"
#include "sio.h"

#define VTOC        360
#define VTOC2       1024
#define DIR_SECTOR  361
#define ENTRIES     64
#define DATA        125                 /* data bytes in a sector */

#define E_DEVICE    144
#define E_NODRIVE   138
#define E_BADDRIVE  160
#define E_FULL      162
#define E_MISMATCH  164
#define E_BADNAME   165
#define E_POINTLEN  166
#define E_LOCKED    167
#define E_BADCMD    168
#define E_DIRFULL   169
#define E_NOFILE    170
#define E_BADPOINT  171
#define E_FORMAT    148                 /* not a disk this DOS understands */
#define E_EOF       136
#define E_NOTOPEN   133

enum { F_OPEN = 1, F_DOS2 = 2, F_USED = 0x40, F_LOCKED = 0x20, F_DELETED = 0x80 };

/* ---- the open files ---------------------------------------------------------- */

enum { K_NONE, K_DOS, K_STAGE, K_TEXT };      /* a DOS 2 file; a pack file being written; text in memory */

struct dfile {
    uint8_t kind, mode, unit, entry;
    uint8_t writing, dirty, len, pos;
    uint16_t first, cur, next, nsect;
    uint8_t buf[128];
    struct pack_file pf;                /* a pack file, or text in memory */
    uint8_t stage;                      /* K_STAGE: which buffer holds the file */
    uint32_t slen, spos;
    char pname[13];
};
static struct dfile ch[8];

/* A file written to the pack is made in memory and put in the pack when it
 * is closed, so the pack never holds a half-written file. */
#define STAGE_MAX (256 * 1024)
#define E_TOOMANY 161
static uint8_t stage[2][STAGE_MAX];
static uint8_t stage_busy[2];
static uint8_t listing[8][PACK_MAX_FILES * 20 + 24];   /* a line is 17 bytes */

void dos_reset(void)
{
    memset(ch, 0, sizeof ch);
    memset(stage_busy, 0, sizeof stage_busy);
}

/* ---- file names ------------------------------------------------------------- */

/* "D1:NAME.EXT,NEW.EXT" -> unit 1, name "NAME.EXT", name2 "NEW.EXT" (upper case).
 * The prefix may be left out. */
static int parse_spec(const uint8_t *spec, int len, int *unit, char *name, char *name2, int max)
{
    int i = 0, k = 0;
    *unit = 1;
    if (len > 0 && (spec[0] & 0x5F) == 'D') {
        int j = 1, u = 1;
        if (j < len && spec[j] >= '0' && spec[j] <= '9')
            u = spec[j++] - '0';
        if (j < len && spec[j] == ':') {
            *unit = u;
            i = j + 1;
        }
    }
    char *out = name;
    name2[0] = 0;
    for (; i < len; i++) {
        uint8_t c = spec[i] & 0x7F;
        if (c == 0x1B || c == ' ' || c < 32)
            break;
        if (c == ',' && out == name) {
            out[k] = 0;
            out = name2;
            k = 0;
            continue;
        }
        if (k < max - 1)
            out[k++] = (char)(c >= 'a' && c <= 'z' ? c - 32 : c);
    }
    out[k] = 0;
    return 0;
}

/* NAME.EXT (or a pattern with * and ?): 8 letters or digits, a dot, 3 more */
static int valid_name(const char *s, int wild)
{
    int base = 0, ext = 0, dot = 0;
    if (!*s)
        return 0;
    for (; *s; s++) {
        char c = *s;
        if (c == '.') {
            if (dot++)
                return 0;
            continue;
        }
        if (c == '*' || c == '?') {
            if (!wild)
                return 0;
        } else if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_')) {
            return 0;
        }
        if (dot ? ++ext > 3 : ++base > 8)
            return 0;
        if (c == '*') {                  /* nothing but the dot after a star */
            while (s[1] && s[1] != '.')
                s++;
        }
    }
    return 1;
}

/* the 11 bytes of a directory entry -> "NAME.EXT" */
static void entry_name(const uint8_t *e, char *out)
{
    int k = 0;
    for (int i = 0; i < 8 && e[5 + i] != ' ' && e[5 + i]; i++)
        out[k++] = (char)e[5 + i];
    if (e[13] != ' ' && e[13]) {
        out[k++] = '.';
        for (int i = 0; i < 3 && e[13 + i] != ' ' && e[13 + i]; i++)
            out[k++] = (char)e[13 + i];
    }
    out[k] = 0;
}

static void set_entry_name(uint8_t *e, const char *name)
{
    const char *dot = strchr(name, '.');
    int nl = dot ? (int)(dot - name) : (int)strlen(name);
    for (int i = 0; i < 8; i++)
        e[5 + i] = (uint8_t)(i < nl ? name[i] : ' ');
    for (int i = 0; i < 3; i++)
        e[13 + i] = (uint8_t)(dot && dot[1 + i] && i < (int)strlen(dot + 1) ? dot[1 + i] : ' ');
}

/* ---- the VTOC ---------------------------------------------------------------- */

struct vtoc {
    int unit, ed, max;                  /* enhanced density; the highest sector number */
    uint8_t a[128], b[128];             /* sector 360 and (enhanced density) 1024 */
};

static int vtoc_load(struct vtoc *v, int unit)
{
    int secs = disk_sectors(unit);
    v->unit = unit;
    v->ed = secs > 720;
    v->max = v->ed ? 1023 : 719;
    if (v->max > secs)
        v->max = secs;
    if (disk_read(unit, VTOC, v->a) != 128)
        return E_DEVICE;
    if (v->ed && disk_read(unit, VTOC2, v->b) != 128)
        return E_DEVICE;
    return 0;
}

static int vtoc_save(struct vtoc *v)
{
    if (!disk_write(v->unit, VTOC, v->a))
        return E_DEVICE;
    if (v->ed && !disk_write(v->unit, VTOC2, v->b))
        return E_DEVICE;
    return 0;
}

static int bit_free(const struct vtoc *v, int s)
{
    if (s < 720)
        return v->a[10 + (s >> 3)] >> (7 - (s & 7)) & 1;
    return v->b[(s - 48) >> 3] >> (7 - ((s - 48) & 7)) & 1;
}

static void set_bit(uint8_t *p, int i, int on)
{
    if (on)
        p[i >> 3] |= (uint8_t)(0x80 >> (i & 7));
    else
        p[i >> 3] &= (uint8_t)~(0x80 >> (i & 7));
}

/* the free counts follow the bitmap, which is the truth */
static void vtoc_mark(struct vtoc *v, int s, int on)
{
    if (s < 720)
        set_bit(v->a + 10, s, on);
    if (v->ed && s >= 48)
        set_bit(v->b, s - 48, on);
    int lo = 0, hi = 0;
    for (int i = 1; i <= v->max; i++)
        if (bit_free(v, i))
            i < 720 ? lo++ : hi++;
    v->a[3] = (uint8_t)lo;
    v->a[4] = (uint8_t)(lo >> 8);
    if (v->ed) {
        v->b[122] = (uint8_t)hi;
        v->b[123] = (uint8_t)(hi >> 8);
    }
}

static int vtoc_free_count(const struct vtoc *v)
{
    int n = 0;
    for (int i = 1; i <= v->max; i++)
        n += bit_free(v, i);
    return n;
}

/* the lowest free sector, taken; 0 if the disk is full */
static int vtoc_alloc(struct vtoc *v)
{
    for (int s = 1; s <= v->max; s++)
        if (bit_free(v, s)) {
            vtoc_mark(v, s, 0);
            return s;
        }
    return 0;
}

/* A disk with nothing on it: boot sectors that fail to boot, the VTOC and an empty directory. */
int dos_format(int unit)
{
    int secs = disk_sectors(unit);
    uint8_t z[128] = { 0 };
    if (!disk_present(unit) || disk_sector_size(unit) != 128 || secs < 369)
        return E_FORMAT;
    if (disk_protected(unit))
        return E_DEVICE;
    for (int s = 1; s <= secs; s++)
        disk_write(unit, s, z);
    static const uint8_t boot[8] = { 0, 1, 0x00, 0x07, 0x77, 0xE4, 0x38, 0x60 };  /* SEC, RTS: "boot error" */
    memcpy(z, boot, sizeof boot);
    disk_write(unit, 1, z);
    struct vtoc v;
    memset(&v, 0, sizeof v);
    v.unit = unit;
    v.ed = secs > 720;
    v.max = v.ed ? 1023 : 719;
    if (v.max > secs)
        v.max = secs;
    v.a[0] = 2;
    for (int s = 1; s <= v.max; s++) {
        if (s < 720)
            set_bit(v.a + 10, s, 1);
        if (v.ed && s >= 48)
            set_bit(v.b, s - 48, 1);
    }
    for (int s = 1; s <= 3; s++)
        vtoc_mark(&v, s, 0);
    for (int s = VTOC; s < DIR_SECTOR + 8; s++)
        vtoc_mark(&v, s, 0);
    if (v.ed) {
        vtoc_mark(&v, VTOC2, 0);
        vtoc_mark(&v, 720, 0);          /* DOS 2.5 leaves sector 720 alone */
    }
    int n = vtoc_free_count(&v);
    v.a[1] = (uint8_t)n;
    v.a[2] = (uint8_t)(n >> 8);
    return vtoc_save(&v);
}

/* ---- the directory ------------------------------------------------------------- */

static int read_entry(int unit, int i, uint8_t e[16])
{
    uint8_t sec[128];
    if (disk_read(unit, DIR_SECTOR + i / 8, sec) != 128)
        return E_DEVICE;
    memcpy(e, sec + 16 * (i % 8), 16);
    return 0;
}

static int write_entry(int unit, int i, const uint8_t e[16])
{
    uint8_t sec[128];
    if (disk_read(unit, DIR_SECTOR + i / 8, sec) != 128)
        return E_DEVICE;
    memcpy(sec + 16 * (i % 8), e, 16);
    return disk_write(unit, DIR_SECTOR + i / 8, sec) ? 0 : E_DEVICE;
}

/* the next file at or after entry `from` whose name fits the pattern;
 * -1 if there is none (e is filled in) */
static int dir_next(int unit, int from, const char *pattern, uint8_t e[16])
{
    char name[16];
    for (int i = from; i < ENTRIES; i++) {
        if (read_entry(unit, i, e))
            return -1;
        if ((e[0] & F_USED) && !(e[0] & F_DELETED)) {
            entry_name(e, name);
            if (pack_match(pattern, name))
                return i;
        }
    }
    return -1;
}

/* ---- sectors of a file -------------------------------------------------------- */

static int file_sector(struct dfile *f, int s)
{
    if (disk_read(f->unit, s, f->buf) != 128)
        return E_DEVICE;
    if ((f->buf[125] >> 2) != f->entry)
        return E_MISMATCH;
    f->cur = (uint16_t)s;
    f->next = (uint16_t)((f->buf[125] & 3) << 8 | f->buf[126]);
    f->len = f->buf[127] & 0x7F;
    if (f->len > DATA)
        f->len = DATA;
    f->pos = 0;
    f->dirty = 0;
    return 0;
}

/* write the sector in the buffer, pointing at f->next */
static int flush(struct dfile *f)
{
    if (!f->dirty)
        return 0;
    f->buf[125] = (uint8_t)(f->entry << 2 | f->next >> 8);
    f->buf[126] = (uint8_t)f->next;
    f->buf[127] = f->len;
    f->dirty = 0;
    return disk_write(f->unit, f->cur, f->buf) ? 0 : E_DEVICE;
}

/* give back the sectors of a chain; stops at a damaged link */
static int free_chain(int unit, int start, int entry)
{
    struct vtoc v;
    uint8_t sec[128];
    int err = vtoc_load(&v, unit);
    if (err)
        return err;
    for (int s = start, n = 0; s >= 1 && s <= v.max && n < 1100; n++) {
        if (disk_read(unit, s, sec) != 128 || (sec[125] >> 2) != entry)
            break;
        vtoc_mark(&v, s, 1);
        s = (sec[125] & 3) << 8 | sec[126];
    }
    return vtoc_save(&v);
}

/* ---- directory text -------------------------------------------------------------- */

static void text_line(uint8_t *out, uint32_t *n, const char *name, unsigned sectors, int locked)
{
    const char *dot = strchr(name, '.');
    const char *ext = dot ? dot + 1 : "";
    int nl = dot ? (int)(dot - name) : (int)strlen(name), el = (int)strlen(ext);
    out[(*n)++] = locked ? '*' : ' ';
    out[(*n)++] = ' ';
    for (int k = 0; k < 8; k++)
        out[(*n)++] = (uint8_t)(k < nl ? name[k] : ' ');
    for (int k = 0; k < 3; k++)
        out[(*n)++] = (uint8_t)(k < el ? ext[k] : ' ');
    out[(*n)++] = ' ';
    if (sectors > 999)
        sectors = 999;
    out[(*n)++] = (uint8_t)('0' + sectors / 100);
    out[(*n)++] = (uint8_t)('0' + sectors / 10 % 10);
    out[(*n)++] = (uint8_t)('0' + sectors % 10);
    out[(*n)++] = 0x9B;
}

static void text_end(uint8_t *out, uint32_t *n, unsigned free_sectors)
{
    char digits[12];
    int d = 0;
    do {
        digits[d++] = (char)('0' + free_sectors % 10);
        free_sectors /= 10;
    } while (free_sectors);
    for (int k = d; k < 3; k++)         /* at least three digits */
        out[(*n)++] = '0';
    while (d)
        out[(*n)++] = (uint8_t)digits[--d];
    memcpy(out + *n, " FREE SECTORS\x9b", 14);
    *n += 14;
}

static void open_text(struct dfile *f, uint8_t *text, uint32_t len)
{
    f->kind = K_TEXT;
    f->pf.p = text;
    f->pf.len = len;
    f->pf.pos = 0;
    f->pf.open = 1;
}

/* ---- opening ----------------------------------------------------------------------- */

static int open_dir(struct dfile *f, int n, const char *pattern)
{
    uint8_t e[16], *out = listing[n];
    uint32_t len = 0;
    struct vtoc v;
    int err = vtoc_load(&v, f->unit);
    if (err)
        return err;
    if (!*pattern)
        pattern = "*.*";
    for (int i = 0; (i = dir_next(f->unit, i, pattern, e)) >= 0; i++) {
        char name[16];
        entry_name(e, name);
        text_line(out, &len, name, e[1] | e[2] << 8, (e[0] & F_LOCKED) != 0);
    }
    text_end(out, &len, (unsigned)vtoc_free_count(&v));
    open_text(f, out, len);
    return 1;
}

/* a new, empty file: its directory entry (slot i) and first sector */
static int create_file(struct dfile *f, int slot, const char *name)
{
    struct vtoc v;
    uint8_t e[16] = { 0 };
    int err = vtoc_load(&v, f->unit);
    if (err)
        return err;
    int s = vtoc_alloc(&v);
    if (!s)
        return E_FULL;
    err = vtoc_save(&v);
    if (err)
        return err;
    e[0] = F_USED | F_DOS2 | F_OPEN;
    e[1] = 1;
    e[3] = (uint8_t)s;
    e[4] = (uint8_t)(s >> 8);
    set_entry_name(e, name);
    err = write_entry(f->unit, slot, e);
    if (err)
        return err;
    f->entry = (uint8_t)slot;
    f->first = f->cur = (uint16_t)s;
    f->next = 0;
    f->len = f->pos = 0;
    f->nsect = 1;
    f->dirty = 1;
    f->writing = 1;
    return 0;
}

static int open_dos(struct dfile *f, int n, const char *name, uint8_t aux1)
{
    uint8_t e[16];
    int mode = aux1 & 15, err, i;
    f->kind = K_DOS;
    f->mode = (uint8_t)mode;
    if (disk_sector_size(f->unit) != 128)
        return E_FORMAT;
    if (mode == 6)
        return open_dir(f, n, name);
    if (mode != 4 && mode != 8 && mode != 9 && mode != 12)
        return E_BADCMD;
    if (!valid_name(name, mode == 4))
        return E_BADNAME;
    i = dir_next(f->unit, 0, name, e);
    if (mode == 4 || mode == 9 || mode == 12) {
        if (i < 0)
            return E_NOFILE;
        if (mode != 4 && (e[0] & F_LOCKED))
            return E_LOCKED;
        if (mode != 4 && disk_protected(f->unit))
            return E_DEVICE;
        f->entry = (uint8_t)i;
        f->first = (uint16_t)(e[3] | e[4] << 8);
        f->nsect = (uint16_t)(e[1] | e[2] << 8);
        err = file_sector(f, f->first);
        if (err)
            return err;
        if (mode == 9) {                /* go to the end */
            while (f->next && !(err = file_sector(f, f->next)))
                ;
            if (err)
                return err;
            f->pos = f->len;
        }
        f->writing = mode != 4;
        return 1;
    }
    /* write: a new file, an old one of the name is replaced */
    if (disk_protected(f->unit))
        return E_DEVICE;
    if (i >= 0) {
        if (e[0] & F_LOCKED)
            return E_LOCKED;
        err = free_chain(f->unit, e[3] | e[4] << 8, i);
        if (err)
            return err;
    } else {
        for (i = 0; i < ENTRIES; i++) {
            if (read_entry(f->unit, i, e))
                return E_DEVICE;
            if (!(e[0] & F_USED) || (e[0] & F_DELETED))
                break;
        }
        if (i == ENTRIES)
            return E_DIRFULL;
    }
    err = create_file(f, i, name);
    return err ? err : 1;
}

/* ---- the pack: D1: with no disk in the drive ---------------------------------------------- */

static int open_pack(struct dfile *f, int n, const char *name, uint8_t aux1)
{
    int mode = aux1 & 15, i;
    f->mode = (uint8_t)mode;
    if (mode == 6) {
        uint8_t *out = listing[n];
        uint32_t l = 0;
        for (i = 0; i < pack_count(); i++) {
            if (!pack_match(*name ? name : "*.*", pack_name(i)))
                continue;
            uint32_t sz;
            pack_data(i, &sz);
            text_line(out, &l, pack_name(i), (sz + DATA - 1) / DATA, pack_locked(i));
        }
        text_end(out, &l, pack_free() / DATA);
        open_text(f, out, l);
        return 1;
    }
    if (mode != 4 && mode != 8 && mode != 9 && mode != 12)
        return E_BADCMD;
    if (!valid_name(name, mode == 4))
        return E_BADNAME;
    i = pack_find(name);
    if (mode == 4) {
        if (i < 0)
            return E_NOFILE;
        f->pf.p = pack_data(i, &f->pf.len);
        f->pf.pos = 0;
        f->pf.open = 1;
        f->kind = K_TEXT;
        return 1;
    }
    if (i >= 0 && pack_locked(i))
        return E_LOCKED;
    if (i < 0 && mode != 8)
        return E_NOFILE;
    if (i < 0 && pack_count() >= PACK_MAX_FILES)
        return E_DIRFULL;
    int b = stage_busy[0] ? 1 : 0;
    if (stage_busy[b])
        return E_TOOMANY;
    f->slen = 0;
    if (i >= 0 && mode != 8) {          /* the old contents come along */
        uint32_t len;
        const uint8_t *old = pack_data(i, &len);
        if (len > STAGE_MAX)
            return E_FULL;
        memcpy(stage[b], old, len);
        f->slen = len;
    }
    stage_busy[b] = 1;
    f->stage = (uint8_t)b;
    f->spos = mode == 9 ? f->slen : 0;
    f->kind = K_STAGE;
    memcpy(f->pname, name, strlen(name) + 1);
    return 1;
}

int dos_open_data(int n, const uint8_t *data, uint32_t len)
{
    struct dfile *f = &ch[n & 7];
    memset(f, 0, sizeof *f);
    open_text(f, (uint8_t *)data, len);
    return 1;
}

int dos_open(int n, const uint8_t *spec, int len, uint8_t aux1)
{
    struct dfile *f = &ch[n & 7];
    char name[24], name2[24];
    int unit;
    dos_close(n);
    memset(f, 0, sizeof *f);
    parse_spec(spec, len, &unit, name, name2, sizeof name);
    if (unit < 1 || unit > 8)
        return E_BADDRIVE;
    f->unit = (uint8_t)unit;
    if (disk_present(unit))
        return open_dos(f, n & 7, name, aux1);
    if (unit != 1 || !pack_present())
        return E_NODRIVE;
    return open_pack(f, n & 7, name, aux1);
}

/* ---- reading and writing -------------------------------------------------------------- */

int dos_get(int n, uint8_t *c)
{
    struct dfile *f = &ch[n & 7];
    int err;
    switch (f->kind) {
    case K_TEXT:
        return pack_getc(&f->pf, c);
    case K_STAGE:
        if (f->spos >= f->slen)
            return E_EOF;
        *c = stage[f->stage][f->spos++];
        return 1;
    case K_DOS:
        break;
    default:
        return E_NOTOPEN;
    }
    while (f->pos >= f->len) {
        if (!f->next)
            return E_EOF;
        if ((err = flush(f)) || (err = file_sector(f, f->next)))
            return err;
    }
    *c = f->buf[f->pos++];
    return 1;
}

int dos_put(int n, uint8_t c)
{
    struct dfile *f = &ch[n & 7];
    int err;
    if (f->kind == K_NONE)
        return E_NOTOPEN;
    if (f->kind == K_STAGE) {
        if (f->spos >= STAGE_MAX || (f->spos == f->slen && f->slen % 512 == 0 &&
                                     f->slen + 512 > pack_free()))
            return E_FULL;
        stage[f->stage][f->spos++] = c;
        if (f->spos > f->slen)
            f->slen = f->spos;
        return 1;
    }
    if (f->kind != K_DOS || !f->writing)
        return E_DEVICE;
    /* in the middle of a file (update): on to the next sector */
    while (f->pos >= f->len && f->next) {
        if ((err = flush(f)) || (err = file_sector(f, f->next)))
            return err;
    }
    if (f->pos >= DATA) {               /* the last sector is full: chain a new one */
        struct vtoc v;
        if ((err = vtoc_load(&v, f->unit)))
            return err;
        int s = vtoc_alloc(&v);
        if (!s)
            return E_FULL;
        f->next = (uint16_t)s;
        f->dirty = 1;
        if ((err = flush(f)) || (err = vtoc_save(&v)))
            return err;
        f->cur = (uint16_t)s;
        f->next = 0;
        f->len = f->pos = 0;
        f->nsect++;
    }
    f->buf[f->pos++] = c;
    if (f->pos > f->len)
        f->len = f->pos;
    f->dirty = 1;
    return 1;
}

int dos_close(int n)
{
    struct dfile *f = &ch[n & 7];
    int err = 0;
    if (f->kind == K_DOS && f->writing) {
        uint8_t e[16];
        err = flush(f);
        if (!err && !(err = read_entry(f->unit, f->entry, e))) {
            e[0] &= (uint8_t)~F_OPEN;
            e[1] = (uint8_t)f->nsect;
            e[2] = (uint8_t)(f->nsect >> 8);
            e[3] = (uint8_t)f->first;
            e[4] = (uint8_t)(f->first >> 8);
            err = write_entry(f->unit, f->entry, e);
        }
    }
    if (f->kind == K_STAGE) {
        err = pack_save(f->pname, stage[f->stage], f->slen);
        stage_busy[f->stage] = 0;
        err = err == 1 ? 0 : err;
    }
    memset(f, 0, sizeof *f);
    return err ? err : 1;
}

int dos_status(int n, uint8_t st[4])
{
    struct dfile *f = &ch[n & 7];
    struct sio_req r = { .dev = (uint8_t)(0x30 + f->unit), .cmd = 0x53, .dir = 0x40, .len = 4, .data = st };
    if (f->kind == K_NONE)
        return E_NOTOPEN;
    uint8_t s = sio_command_frame(&r);
    return s;
}

/* ---- NOTE and POINT ---------------------------------------------------------------------- */

static int note_point(struct dfile *f, int point, uint8_t aux[3])
{
    int err;
    switch (f->kind) {
    case K_NONE:
        return E_NOTOPEN;
    case K_TEXT:                        /* "sectors" of 125 bytes, as DOS would count them */
    case K_STAGE: {
        uint32_t *pos = f->kind == K_TEXT ? &f->pf.pos : &f->spos;
        uint32_t len = f->kind == K_TEXT ? f->pf.len : f->slen;
        if (point) {
            *pos = (uint32_t)((aux[0] | aux[1] << 8) * DATA + aux[2]);
            if (*pos > len)
                *pos = len;
        } else {
            aux[0] = (uint8_t)(*pos / DATA);
            aux[1] = (uint8_t)(*pos / DATA >> 8);
            aux[2] = (uint8_t)(*pos % DATA);
        }
        return 1;
    }
    case K_DOS:
        break;
    default:
        return E_BADCMD;
    }
    if (f->mode == 6)
        return E_BADCMD;
    if (!point) {
        aux[0] = (uint8_t)f->cur;
        aux[1] = (uint8_t)(f->cur >> 8);
        aux[2] = f->pos;
        return 1;
    }
    int s = aux[0] | aux[1] << 8;
    /* the sector must belong to the file */
    struct dfile t = *f;
    int found = 0;
    err = flush(f);
    if (err)
        return err;
    t.dirty = 0;
    for (int k = 0, at = f->first; at && k < 1100 && !found; k++) {
        if (file_sector(&t, at))
            return E_MISMATCH;
        found = at == s;
        at = t.next;
    }
    if (!found)
        return E_BADPOINT;
    if (file_sector(f, s))
        return E_MISMATCH;
    if (aux[2] > f->len)
        return E_POINTLEN;
    f->pos = aux[2];
    return 1;
}

/* ---- rename, delete, lock, unlock, format ---------------------------------------------------- */

/* the name a file gets when `mask` ("*.BAK", "NEW.EXT", "?B*.TXT") is applied to `old` */
static int apply_mask(const char *mask, const char *old, char *out)
{
    char o[9] = "        ", oe[4] = "   ", m[9] = "        ", me[4] = "   ";
    const char *odot = strchr(old, '.'), *mdot = strchr(mask, '.');
    int i, k;
    for (i = 0; old[i] && old + i != odot && i < 8; i++)
        o[i] = old[i];
    for (i = 0; odot && odot[1 + i] && i < 3; i++)
        oe[i] = odot[1 + i];
    for (i = 0; mask[i] && mask + i != mdot && i < 8; i++)
        m[i] = mask[i];
    for (i = 0; mdot && mdot[1 + i] && i < 3; i++)
        me[i] = mdot[1 + i];
    char r[9], re[4];
    for (int part = 0; part < 2; part++) {
        const char *m_ = part ? me : m, *o_ = part ? oe : o;
        char *r_ = part ? re : r;
        int n = part ? 3 : 8, star = 0;
        for (i = 0; i < n; i++) {
            if (m_[i] == '*')
                star = 1;
            r_[i] = star || m_[i] == '?' ? o_[i] : m_[i];
        }
        r_[n] = 0;
    }
    k = 0;
    for (i = 0; i < 8 && r[i] != ' '; i++)
        out[k++] = r[i];
    if (re[0] != ' ') {
        out[k++] = '.';
        for (i = 0; i < 3 && re[i] != ' '; i++)
            out[k++] = re[i];
    }
    out[k] = 0;
    return k > 0;
}

static int change_files(int cmd, int unit, const char *pattern, const char *to)
{
    uint8_t e[16];
    int done = 0, err;
    if (!valid_name(pattern, 1) || (cmd == 32 && !valid_name(to, 1)))
        return E_BADNAME;
    if (disk_protected(unit))
        return E_DEVICE;
    for (int i = 0; (i = dir_next(unit, i, pattern, e)) >= 0; i++) {
        done++;
        if (cmd == 36) {
            e[0] &= (uint8_t)~F_LOCKED;
        } else if (cmd == 35) {
            e[0] |= F_LOCKED;
        } else if (e[0] & F_LOCKED) {
            return E_LOCKED;
        } else if (cmd == 33) {
            if ((err = free_chain(unit, e[3] | e[4] << 8, i)))
                return err;
            e[0] = F_DELETED;
        } else {
            char old[16], now[16];
            uint8_t e2[16];
            entry_name(e, old);
            if (!apply_mask(to, old, now) || !valid_name(now, 0))
                return E_BADNAME;
            if (strcmp(old, now) && dir_next(unit, 0, now, e2) >= 0)
                return E_BADNAME;       /* the new name is taken */
            set_entry_name(e, now);
        }
        if ((err = write_entry(unit, i, e)))
            return err;
    }
    return done ? 1 : E_NOFILE;
}

/* the same for the pack; the files are picked out first, as the table shifts under us */
static int change_pack(int cmd, const char *pattern, const char *to)
{
    static char picked[PACK_MAX_FILES][13];
    int n = 0, err;
    if (!valid_name(pattern, 1) || (cmd == 32 && !valid_name(to, 1)))
        return E_BADNAME;
    for (int i = 0; i < pack_count(); i++)
        if (pack_match(pattern, pack_name(i)))
            memcpy(picked[n++], pack_name(i), strlen(pack_name(i)) + 1);
    for (int k = 0; k < n; k++) {
        int i = pack_find(picked[k]);
        char now[16];
        if (cmd == 35 || cmd == 36) {
            pack_lock(i, cmd == 35);
        } else if (pack_locked(i)) {
            return E_LOCKED;
        } else if (cmd == 33) {
            pack_delete(i);
        } else {
            if (!apply_mask(to, picked[k], now) || !valid_name(now, 0))
                return E_BADNAME;
            if (strcmp(now, picked[k]) && (err = pack_rename(i, now)) != 1)
                return err;
        }
    }
    return n ? 1 : E_NOFILE;
}

int dos_special(int n, uint8_t cmd, const uint8_t *spec, int len, uint8_t aux[3])
{
    struct dfile *f = &ch[n & 7];
    char name[24], name2[24];
    int unit;
    switch (cmd) {
    case 37: case 38:
        return note_point(f, cmd == 37, aux);
    case 32: case 33: case 35: case 36: case 254:
        break;
    default:
        return 146;
    }
    parse_spec(spec, len, &unit, name, name2, sizeof name);
    if (unit < 1 || unit > 8)
        return E_BADDRIVE;
    if (!disk_present(unit))
        return unit == 1 && pack_present() ? (cmd == 254 ? E_DEVICE : change_pack(cmd, name, name2)) : E_NODRIVE;
    if (disk_sector_size(unit) != 128)
        return E_FORMAT;
    if (cmd == 254) {
        uint8_t buf[128];
        struct sio_req r = { .dev = (uint8_t)(0x30 + unit), .cmd = (uint8_t)(disk_sectors(unit) == 1040 ? 0x22 : 0x21),
                             .dir = 0x40, .len = 128, .data = buf };
        uint8_t st = sio_command_frame(&r);
        if (st != 1)
            return st;
        return dos_format(unit) ? E_DEVICE : 1;
    }
    return change_files(cmd, unit, name, name2);
}
