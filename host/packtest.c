/* packtest.c - the writable disk pack (kernel/pack.c): saving, replacing,
 * deleting and renaming files, and what is on the "disk" if the power fails
 * after any sector that is written. The disk is an array; blk_write()
 * stops working (and may stop in the middle of a call) after N sectors.
 *
 * Usage: packtest PACK, where PACK was made by
 *   mkpack.py -o PACK --free 65536 A.TXT B.BIN C.DAT   (the test makes the
 * contents of the files itself, see main()). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "blk.h"
#include "../kernel/pack.c"

static int checks, failed;

#define expect(ok, ...) do { checks++; if (!(ok)) { failed++; \
    printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

/* ---- the disk ---------------------------------------------------------------- */

static uint8_t *dsk;
static uint32_t dsk_sectors;
static long power_sectors = -1;             /* sectors still written before the power goes; -1: never */
static long written;
static int ready = 1;
static uint32_t allowed_first, allowed_count;

int blk_ready(void) { return ready; }

int blk_read(uint32_t lba, void *buf, unsigned n)
{
    if (lba + n > dsk_sectors)
        return 0;
    memcpy(buf, dsk + (size_t)lba * 512, (size_t)n * 512);
    return 1;
}

int blk_write(uint32_t lba, const void *buf, unsigned n)
{
    expect(lba >= allowed_first && lba + n <= allowed_first + allowed_count,
           "write of sectors %u..%u outside the allowed range", lba, lba + n);
    for (unsigned i = 0; i < n; i++) {
        if (power_sectors == 0)
            return 0;
        if (power_sectors > 0)
            power_sectors--;
        memcpy(dsk + (size_t)(lba + i) * 512, (const uint8_t *)buf + (size_t)i * 512, 512);
        written++;
    }
    return 1;
}

void blk_allow(uint32_t first, uint32_t count)
{
    allowed_first = first;
    allowed_count = count;
}

/* ---- files to compare with -------------------------------------------------------- */

static uint8_t content[8][8192];
static void fill(int k, int len)
{
    for (int i = 0; i < len; i++)
        content[k][i] = (uint8_t)(i * 31 + k * 7 + i / 251);
}

struct exp { const char *name; int k, len; };

static int is(const struct exp *e, int n)
{
    if (pack_count() != n)
        return 0;
    for (int i = 0; i < n; i++) {
        int j = pack_find(e[i].name);
        uint32_t len;
        if (j < 0)
            return 0;
        const uint8_t *d = pack_data(j, &len);
        if (len != (uint32_t)e[i].len || memcmp(d, content[e[i].k], len))
            return 0;
    }
    return 1;
}

static uint8_t *ram;

static void load(const uint8_t *image, uint32_t bytes)
{
    free(ram);
    ram = malloc(bytes);
    memcpy(ram, image, bytes);
    pack_attach(ram, bytes, 100);               /* the pack is at sector 100 of the disk */
}

static void run_service(void)
{
    for (int i = 0; i < 5000 && pack_unsaved(); i++)
        pack_service();
}

/* the changes of round 1 and round 2 */
static void round1(void)
{
    expect(pack_save("NEW.TXT", content[3], 700) == 1, "save a new file");
    expect(pack_save("A.TXT", content[4], 2000) == 1, "replace a file with a longer one");
    pack_delete(pack_find("B.BIN"));
    expect(pack_rename(pack_find("C.DAT"), "D.DAT") == 1, "rename");
    expect(pack_save("B.BIN", content[5], 1500) == 1, "a file of the name just deleted");
}

static void round2(void)
{
    expect(pack_save("NEW.TXT", content[6], 40) == 1, "replace a file with a shorter one");
    pack_delete(pack_find("A.TXT"));
    expect(pack_save("Z.DAT", content[7], 5000) == 1, "a new file reuses freed space");
}

int main(int argc, char **argv)
{
    FILE *f = fopen(argc > 1 ? argv[1] : "", "rb");
    if (!f) {
        printf("usage: packtest PACK\n");
        return 2;
    }
    fseek(f, 0, SEEK_END);
    uint32_t bytes = (uint32_t)ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *initial = malloc(bytes);
    if (fread(initial, 1, bytes, f) != bytes)
        return 2;
    fclose(f);
    for (int k = 0; k < 8; k++)
        fill(k, 8192);

    /* what mkpack made: A.TXT 100 bytes of content[0], B.BIN 1500 of [1], C.DAT 3000 of [2] */
    const struct exp s0[] = { { "A.TXT", 0, 100 }, { "B.BIN", 1, 1500 }, { "C.DAT", 2, 3000 } };
    const struct exp s1[] = { { "A.TXT", 4, 2000 }, { "B.BIN", 5, 1500 }, { "D.DAT", 2, 3000 },
                              { "NEW.TXT", 3, 700 } };
    const struct exp s2[] = { { "B.BIN", 5, 1500 }, { "D.DAT", 2, 3000 }, { "NEW.TXT", 6, 40 },
                              { "Z.DAT", 7, 5000 } };

    dsk_sectors = 100 + bytes / 512 + 10;
    dsk = calloc(dsk_sectors, 512);
    memcpy(dsk + 100 * 512, initial, bytes);
    uint8_t *start_disk = malloc((size_t)dsk_sectors * 512);
    memcpy(start_disk, dsk, (size_t)dsk_sectors * 512);

    load(initial, bytes);
    expect(pack_present() && is(s0, 3), "the pack mkpack made is read");
    expect(!pack_unsaved(), "nothing to save yet");
    uint32_t free0 = pack_free();
    expect(free0 >= 65536, "free space: %u", free0);

    /* ---- no crash: the disk ends up as the pack in memory ---- */
    round1();
    expect(is(s1, 4), "round 1 in memory");
    expect(pack_unsaved(), "changes wait for the disk");
    for (int i = 0; i < 49; i++)
        pack_service();
    expect(written == 0, "nothing is written in the first second");
    run_service();
    expect(!pack_unsaved() && written > 0, "everything is written after a second");
    load(dsk + 100 * 512, bytes);
    expect(is(s1, 4), "after restarting, the files of round 1 are there");
    uint32_t gen1 = generation;

    round2();
    run_service();
    load(dsk + 100 * 512, bytes);
    expect(is(s2, 4), "after restarting, the files of round 2 are there");
    expect(generation == gen1 + 1, "generation counts up");
    expect(disk_slot == 0, "the two tables take turns");

    /* ---- the power fails after every possible sector ---- */
    long total_writes = 0;
    int crash_points = 0, old_ok = 0, new_ok = 0;
    for (long n = 0;; n++) {
        memcpy(dsk, start_disk, (size_t)dsk_sectors * 512);
        written = 0;
        power_sectors = n;
        load(dsk + 100 * 512, bytes);
        round1();
        run_service();
        int state_round1_done = !pack_unsaved();
        if (state_round1_done) {
            round2();
            run_service();
        }
        long used = written;
        power_sectors = -1;
        load(dsk + 100 * 512, bytes);
        crash_points++;
        int a = is(s0, 3), b = is(s1, 4), c = is(s2, 4);
        expect(pack_present() && (a || b || c), "power failed after %ld sectors: the pack is neither the old nor the new one", n);
        old_ok += a;
        new_ok += b || c;
        if (!pack_unsaved() && power_sectors < 0 && used < n) {     /* the writes ran out before the power did */
            expect(c, "all done: the final state");
            total_writes = used;
            break;
        }
        if (n > 5000)
            break;
    }
    expect(total_writes > 20, "the whole job is more than 20 sectors (%ld)", total_writes);
    expect(old_ok > 3 && new_ok > 3, "crash points on both sides of the commit (%d before, %d after)", old_ok, new_ok);

    /* ---- limits and the other operations ---- */
    memcpy(dsk, start_disk, (size_t)dsk_sectors * 512);
    power_sectors = -1;
    load(dsk + 100 * 512, bytes);
    uint32_t big = pack_free();
    expect(pack_save("HUGE.BIN", content[0], 0) == 1 && pack_find("HUGE.BIN") >= 0, "an empty file");
    static uint8_t chunk[1 << 17];
    expect(pack_save("TOOBIG.BIN", chunk, big + 1) == 162, "a file bigger than the free space is 162");
    expect(pack_save("EXACT.BIN", chunk, big) == 1 && pack_free() == 0, "a file as long as the free space fits");
    expect(pack_save("MORE.BIN", content[0], 1) == 162, "nothing is left");
    run_service();
    pack_delete(pack_find("EXACT.BIN"));
    expect(pack_free() == 0, "space of a deleted file is only free once the table is on the disk");
    run_service();
    expect(pack_free() == big, "...and then it is");
    pack_lock(pack_find("A.TXT"), 1);
    expect(pack_locked(pack_find("A.TXT")), "lock");
    run_service();
    load(dsk + 100 * 512, bytes);
    expect(pack_locked(pack_find("A.TXT")) && !pack_locked(pack_find("B.BIN")), "the lock is kept on the disk");
    expect(pack_rename(pack_find("B.BIN"), "A.TXT") == 165, "a name that is taken");
    expect(pack_save("A.TXT", content[0], 5) == 1 && !pack_locked(pack_find("A.TXT")), "saving replaces (locking is dos.c's job)");
    expect(strcmp(pack_name(0), "A.TXT") == 0 && strcmp(pack_name(1), "B.BIN") == 0, "names stay sorted");
    char name[13];
    for (int i = 0; i < PACK_MAX_FILES; i++) {
        snprintf(name, sizeof name, "F%d", i);
        int r = pack_save(name, content[0], 0);
        if (r != 1) {
            expect(r == 169 && pack_count() == PACK_MAX_FILES, "the directory is full at %d files", pack_count());
            break;
        }
    }
    run_service();
    load(dsk + 100 * 512, bytes);
    expect(pack_count() == PACK_MAX_FILES, "128 files are read back");

    /* ---- a disk that cannot be written: the pack still works in memory ---- */
    memcpy(dsk, start_disk, (size_t)dsk_sectors * 512);
    ready = 0;
    written = 0;
    load(dsk + 100 * 512, bytes);
    round1();
    run_service();
    expect(is(s1, 4) && !pack_unsaved() && written == 0, "no disk: memory only, nothing written");
    ready = 1;
    /* a failing disk is given up after a few tries */
    memcpy(dsk, start_disk, (size_t)dsk_sectors * 512);
    load(dsk + 100 * 512, bytes);
    power_sectors = 0;
    round1();
    run_service();
    expect(!pack_unsaved() && is(s1, 4), "a disk that always fails is given up");

    /* ---- a damaged table is not used ---- */
    power_sectors = -1;
    memcpy(dsk, start_disk, (size_t)dsk_sectors * 512);
    dsk[100 * 512 + 40] ^= 1;                  /* a bit of table A */
    load(dsk + 100 * 512, bytes);
    expect(!pack_present(), "a table with a bad CRC is not valid, and there is no other");

    free(ram);
    free(initial);
    free(start_disk);
    free(dsk);
    printf("pack: %d passed, %d failed (%d crash points)\n", checks - failed, failed, crash_points);
    return failed != 0;
}
