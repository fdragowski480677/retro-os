/* pack.c - files on the RETRO OS boot disk (see pack.h for the layout). */
#include "pack.h"
#include "blk.h"
#include "lib.h"

#ifdef HOST_SIM
#include <stdio.h>
#include <stdlib.h>
#else
#include "bootinfo.h"
extern const struct bootinfo bootinfo;      /* linker.ld puts it at BOOTINFO_ADDR */
#endif

#define SECTOR       512
#define TABLE_SECTORS 9
#define TABLE_BYTES  (32 + 32 * PACK_MAX_FILES)
#define DATA_START   (2 * TABLE_SECTORS * SECTOR)
#define MAX_SECTORS  ((15u << 20) / SECTOR)
#define IDLE_FRAMES  50                     /* a second after the last change */
#define FLUSH_SECTORS 64                    /* written per frame, so a frame stays short */

struct file {
    char name[13];
    uint8_t flags;
    uint32_t off, size;
};

static uint8_t *base;
static uint32_t total, first_lba;
static struct file tab[PACK_MAX_FILES];     /* the pack as it is now */
static struct file disk[PACK_MAX_FILES];    /* the table the disk has: its space is not reused yet */
static int count, disk_count;
static int disk_slot;                       /* which table on the disk is the valid one */
static uint32_t generation;
static int writable;                        /* a table was found: files can be saved */

static uint8_t dirty[MAX_SECTORS / 8];      /* data sectors that are not on the disk yet */
static unsigned dirty_n;
static int table_dirty;
static unsigned idle;                       /* frames since the last change */
static int disk_state;                      /* 0 not asked yet, 1 can write, -1 cannot */
static int failures;

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static void wr32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static uint32_t crc32(const uint8_t *p, uint32_t n, uint32_t crc)
{
    crc = ~crc;
    while (n--) {
        crc ^= *p++;
        for (int k = 0; k < 8; k++)
            crc = crc >> 1 ^ (crc & 1 ? 0xEDB88320u : 0);
    }
    return ~crc;
}

/* ---- the tables ----------------------------------------------------------------- */

/* The CRC of a table, with its CRC field taken as 0. */
static uint32_t table_crc(const uint8_t *t)
{
    static const uint8_t zero[4];
    uint32_t c = crc32(t, 20, 0);
    c = crc32(zero, 4, c);
    return crc32(t + 24, TABLE_BYTES - 24, c);
}

/* Is table s valid? If so, load its entries. */
static int read_table(int s, struct file *out, int *n, uint32_t *gen)
{
    const uint8_t *t = base + (uint32_t)s * TABLE_SECTORS * SECTOR;
    if (total < DATA_START || memcmp(t, "RETROPAK", 8) || t[14] != 2 || rd32(t + 20) != table_crc(t))
        return 0;
    int c = t[12] | t[13] << 8;
    if (c > PACK_MAX_FILES || rd32(t + 16) > total)
        return 0;
    for (int i = 0; i < c; i++) {
        const uint8_t *e = t + 32 + 32 * i;
        uint32_t off = rd32(e + 12), size = rd32(e + 16);
        if (off < DATA_START || off % SECTOR || off > total || size > total - off)
            return 0;
        memcpy(out[i].name, e, 12);
        out[i].name[12] = 0;
        out[i].off = off;
        out[i].size = size;
        out[i].flags = e[20];
    }
    *n = c;
    *gen = rd32(t + 8);
    return 1;
}

void pack_attach(uint8_t *ram, uint32_t bytes, uint32_t lba)
{
    static struct file other[PACK_MAX_FILES];
    int n0, n1, ok0, ok1;
    uint32_t g0 = 0, g1 = 0;
    base = ram;
    total = bytes;
    first_lba = lba;
    count = disk_count = 0;
    writable = 0;
    memset(dirty, 0, sizeof dirty);
    dirty_n = 0;
    table_dirty = 0;
    idle = 0;
    disk_state = 0;
    failures = 0;
    ok0 = read_table(0, tab, &n0, &g0);
    ok1 = read_table(1, other, &n1, &g1);
    if (!ok0 && !ok1)
        return;
    if (ok1 && (!ok0 || (int32_t)(g1 - g0) > 0)) {
        memcpy(tab, other, sizeof tab);
        count = n1;
        generation = g1;
        disk_slot = 1;
    } else {
        count = n0;
        generation = g0;
        disk_slot = 0;
    }
    memcpy(disk, tab, sizeof tab);
    disk_count = count;
    writable = 1;
}

void pack_init(void)
{
#ifdef HOST_SIM
    const char *path = getenv("RETRO_PACK");
    if (!path || !*path)
        return;
    FILE *f = fopen(path, "rb");
    if (!f) {
        perror(path);
        return;
    }
    fseek(f, 0, SEEK_END);
    uint32_t len = (uint32_t)ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *buf = malloc(len ? len : 1);
    if (fread(buf, 1, len, f) != len)
        len = 0;
    fclose(f);
    pack_attach(buf, len & ~(uint32_t)(SECTOR - 1), 0);
#else
    uint32_t sectors = bootinfo.pack_sectors;
    if (sectors > MAX_SECTORS)
        sectors = MAX_SECTORS;
    pack_attach((uint8_t *)PACK_ADDR, sectors * SECTOR, bootinfo.pack_lba);
#endif
}

/* ---- looking at the files ------------------------------------------------------------ */

int pack_present(void) { return writable; }
int pack_count(void) { return count; }
const char *pack_name(int i) { return tab[i].name; }

const uint8_t *pack_data(int i, uint32_t *len)
{
    *len = tab[i].size;
    return base + tab[i].off;
}

int pack_match(const char *pat, const char *s)
{
    for (;;) {
        if (*pat == '*') {
            pat++;
            if (*pat == '.' || !*pat) {      /* "*" eats up to the dot */
                while (*s && *s != '.') s++;
                continue;
            }
            for (; *s; s++)
                if (pack_match(pat, s))
                    return 1;
            return pack_match(pat, s);
        }
        if (!*pat) return !*s;
        if (*pat == '.' && !*s) { pat++; continue; }   /* "NAME." matches "NAME" */
        if (!*s) return *pat == '*' && !pat[1];
        if (*pat != '?' && *pat != *s) return 0;
        pat++;
        s++;
    }
}

int pack_find(const char *name)
{
    for (int i = 0; i < count; i++)
        if (pack_match(name, tab[i].name))
            return i;
    return -1;
}

int pack_getc(struct pack_file *f, uint8_t *c)
{
    if (f->pos >= f->len)
        return 136;
    *c = f->p[f->pos++];
    return 1;
}

int pack_locked(int i) { return (tab[i].flags & PACK_LOCKED) != 0; }

/* ---- free space ------------------------------------------------------------------------- */

static uint32_t round_up(uint32_t n) { return (n + SECTOR - 1) & ~(uint32_t)(SECTOR - 1); }

/* The used stretches of the pack, sorted: the files of both the current
 * table and the one on the disk (space freed since the disk was written is
 * not given out again before it is, or a crash would find files damaged). */
static int used_extents(uint32_t from[], uint32_t to[])
{
    int n = 0;
    for (int pass = 0; pass < 2; pass++) {
        const struct file *t = pass ? disk : tab;
        for (int i = 0, c = pass ? disk_count : count; i < c; i++) {
            if (!t[i].size)
                continue;
            int k = n++;
            while (k > 0 && from[k - 1] > t[i].off) {
                from[k] = from[k - 1];
                to[k] = to[k - 1];
                k--;
            }
            from[k] = t[i].off;
            to[k] = t[i].off + round_up(t[i].size);
        }
    }
    return n;
}

/* the first free stretch of at least `need` bytes (0: any); the sum of all free space */
static int find_gap(uint32_t need, uint32_t *at, uint32_t *sum)
{
    uint32_t from[2 * PACK_MAX_FILES], to[2 * PACK_MAX_FILES];
    int n = used_extents(from, to), found = 0;
    uint32_t pos = DATA_START;
    *sum = 0;
    for (int i = 0; i <= n; i++) {
        uint32_t end = i < n ? from[i] : total;
        if (end > pos) {
            *sum += end - pos;
            if (!found && end - pos >= need) {
                *at = pos;
                found = 1;
            }
        }
        if (i < n && to[i] > pos)
            pos = to[i];
    }
    return found;
}

uint32_t pack_free(void)
{
    uint32_t at, sum;
    if (!writable)
        return 0;
    find_gap(0, &at, &sum);
    return sum;
}

/* ---- changing files ------------------------------------------------------------------------ */

static void mark(uint32_t first, uint32_t last)      /* sectors, inclusive */
{
    for (uint32_t s = first; s <= last && s < MAX_SECTORS; s++)
        if (!(dirty[s >> 3] & (1 << (s & 7)))) {
            dirty[s >> 3] |= (uint8_t)(1 << (s & 7));
            dirty_n++;
        }
    idle = 0;
}

void pack_touch(const void *p, uint32_t len)
{
    const uint8_t *q = p;
    if (!writable || !len || q < base || q + len > base + total || q - base < DATA_START)
        return;
    mark((uint32_t)(q - base) / SECTOR, (uint32_t)(q - base + len - 1) / SECTOR);
}

static void changed(void)
{
    table_dirty = 1;
    idle = 0;
}

int pack_save(const char *name, const uint8_t *data, uint32_t len)
{
    uint32_t at = DATA_START, sum;
    int i, n = (int)strlen(name);
    if (!writable)
        return 162;
    for (i = 0; i < count && strcmp(tab[i].name, name); i++)
        ;
    if (i == count && count == PACK_MAX_FILES)
        return 169;
    if (len && !find_gap(round_up(len), &at, &sum))
        return 162;
    if (len) {
        memcpy(base + at, data, len);
        memset(base + at + len, 0, round_up(len) - len);
        mark(at / SECTOR, (at + round_up(len) - 1) / SECTOR);
    }
    if (i == count) {                        /* a new name: keep the table sorted */
        for (i = count; i > 0 && strcmp(tab[i - 1].name, name) > 0; i--)
            tab[i] = tab[i - 1];
        count++;
    }
    memset(&tab[i], 0, sizeof tab[i]);
    memcpy(tab[i].name, name, (size_t)n < 12 ? (size_t)n : 12);
    tab[i].off = len ? at : DATA_START;
    tab[i].size = len;
    tab[i].flags = PACK_SAVED;
    changed();
    return 1;
}

int pack_delete(int i)
{
    for (; i + 1 < count; i++)
        tab[i] = tab[i + 1];
    count--;
    changed();
    return 1;
}

int pack_rename(int i, const char *to)
{
    struct file f = tab[i];
    int j, n = (int)strlen(to);
    for (j = 0; j < count; j++)
        if (j != i && !strcmp(tab[j].name, to))
            return 165;
    pack_delete(i);
    memset(f.name, 0, sizeof f.name);
    memcpy(f.name, to, (size_t)n < 12 ? (size_t)n : 12);
    f.flags |= PACK_SAVED;
    for (j = count; j > 0 && strcmp(tab[j - 1].name, f.name) > 0; j--)
        tab[j] = tab[j - 1];
    tab[j] = f;
    count++;
    return 1;
}

void pack_lock(int i, int on)
{
    if (on)
        tab[i].flags |= PACK_LOCKED;
    else
        tab[i].flags &= (uint8_t)~PACK_LOCKED;
    changed();
}

/* ---- writing back ------------------------------------------------------------------------------ */

int pack_unsaved(void)
{
    return dirty_n || table_dirty;
}

/* the table that is not the valid one on the disk, filled in from the current files */
static void build_table(int s)
{
    uint8_t *t = base + (uint32_t)s * TABLE_SECTORS * SECTOR;
    memset(t, 0, TABLE_BYTES);
    memcpy(t, "RETROPAK", 8);
    wr32(t + 8, generation + 1);
    t[12] = (uint8_t)count;
    t[13] = (uint8_t)(count >> 8);
    t[14] = 2;
    wr32(t + 16, total);
    for (int i = 0; i < count; i++) {
        uint8_t *e = t + 32 + 32 * i;
        memcpy(e, tab[i].name, strlen(tab[i].name));
        wr32(e + 12, tab[i].off);
        wr32(e + 16, tab[i].size);
        e[20] = tab[i].flags;
    }
    wr32(t + 20, table_crc(t));
}

static void give_up(void)
{
    /* no disk to write to: what is in memory is all there is. The space of
     * deleted files is free for good, as no table on a disk refers to it. */
    memset(dirty, 0, sizeof dirty);
    dirty_n = 0;
    memcpy(disk, tab, sizeof tab);
    disk_count = count;
    table_dirty = 0;
    disk_state = -1;
}

static void flush(void)
{
    if (!disk_state) {
        disk_state = blk_ready() ? 1 : -1;
        if (disk_state > 0)
            blk_allow(first_lba, total / SECTOR);
    }
    if (disk_state < 0) {
        give_up();
        return;
    }
    unsigned budget = FLUSH_SECTORS;
    for (uint32_t s = DATA_START / SECTOR; dirty_n && budget && s < total / SECTOR; s++) {
        if (!(dirty[s >> 3] & (1 << (s & 7))))
            continue;
        uint32_t run = 1;                    /* a run of sectors, in one call */
        while (run < budget && s + run < total / SECTOR &&
               (dirty[(s + run) >> 3] & (1 << ((s + run) & 7))))
            run++;
        if (!blk_write(first_lba + s, base + s * SECTOR, run)) {
            if (++failures >= 5)
                give_up();
            return;
        }
        for (uint32_t k = s; k < s + run; k++)
            dirty[k >> 3] &= (uint8_t)~(1 << (k & 7));
        dirty_n -= run;
        budget -= run;
        s += run - 1;
    }
    if (dirty_n || !table_dirty)
        return;
    /* all the data is on the disk: now the table that makes it count */
    int s = 1 - disk_slot;
    build_table(s);
    if (!blk_write(first_lba + (uint32_t)s * TABLE_SECTORS, base + (uint32_t)s * TABLE_SECTORS * SECTOR,
                   TABLE_SECTORS)) {
        if (++failures >= 5)
            give_up();
        return;
    }
    failures = 0;
    disk_slot = s;
    generation++;
    memcpy(disk, tab, sizeof tab);
    disk_count = count;
    table_dirty = 0;
}

void pack_service(void)
{
    if (!dirty_n && !table_dirty)
        return;
    if (idle < IDLE_FRAMES) {
        idle++;
        return;
    }
    flush();
}
