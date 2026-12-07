/* diskmenu.c - the disk drive menu.
 *
 * A 65XE with a disk drive boots DOS, and BASIC's DOS statement then shows
 * the DOS menu. RETRO OS's boot disk holds program files instead; this
 * menu lists them and runs one with a single key:
 *   binary files (.XEX .COM ...), boot disks (.ATR .XFD), cartridges
 *   (.CAR .ROM) and boot tapes (.CAS) run on the 6502; BASIC programs (saved
 *   with SAVE) and listings (saved with LIST) go back to BASIC to be run.
 * A digit 1-4 before the letter puts a disk image in that drive instead
 * (D: then works on it), 0 empties the drives, and any other tape is put in
 * the recorder for CLOAD. What a file is, filekind.c says. */
#include "diskmenu.h"
#include "arch.h"
#include "cio.h"
#include "filekind.h"
#include "keyboard.h"
#include "machine.h"
#include "pack.h"
#include "sio.h"
#include "tape.h"
#include "xos.h"
#include "lib.h"

#define PER_PAGE 16

/* A key from K: through CIO (which waits for it); BREAK is an error. */
static int key(uint8_t *c)
{
    cio_close(7);
    int err = cio_open(7, 4, 0, (const uint8_t *)"K:", 2);
    if (!err)
        err = cio_get(7, c);
    cio_close(7);
    return err;
}

static void print(const char *s)
{
    while (*s)
        cio_put(0, (uint8_t)*s++);
}

static void print_num(unsigned v, int width)
{
    char buf[12];
    int n = 0;
    do {
        buf[n++] = (char)('0' + v % 10);
        v /= 10;
    } while (v);
    for (int i = n; i < width; i++)
        cio_put(0, ' ');
    while (n)
        cio_put(0, (uint8_t)buf[--n]);
}

static const char *ext_of(const char *name)
{
    const char *dot = strchr(name, '.');
    return dot ? dot + 1 : "";
}

static int kind_of(int i)
{
    uint32_t len;
    const uint8_t *data = pack_data(i, &len);
    return file_kind(pack_name(i), data, len);
}

static void show_page(int first)
{
    int n = pack_count();
    cio_put(0, 0x7D);                       /* clear the screen */
    print("DISK DRIVE D1:  ");
    print_num((unsigned)n, 0);
    print(n == 1 ? " FILE\x9b\x9b" : " FILES\x9b\x9b");
    for (int i = first; i < n && i < first + PER_PAGE; i++) {
        const char *name = pack_name(i), *dot = strchr(name, '.');
        int nl = dot ? (int)(dot - name) : (int)strlen(name);
        uint32_t len;
        pack_data(i, &len);
        cio_put(0, ' ');
        cio_put(0, (uint8_t)('A' + i - first));
        print("  ");
        for (int k = 0; k < 8; k++)
            cio_put(0, (uint8_t)(k < nl ? name[k] : ' '));
        cio_put(0, ' ');
        const char *ext = ext_of(name);
        for (int k = 0; k < 3; k++)
            cio_put(0, (uint8_t)(ext[k] && k < (int)strlen(ext) ? ext[k] : ' '));
        print("  ");
        const char *kind = file_kind_text(kind_of(i));
        print(kind);
        for (int k = (int)strlen(kind); k < 13; k++)
            cio_put(0, ' ');
        print_num((unsigned)((len + 1023) / 1024), 4);
        print("K\x9b");
    }
    cio_put(0, 0x9B);
    if (n > PER_PAGE)
        print("SPACE: MORE FILES\x9b");
    print("LETTER: RUN IT     RETURN: BASIC\x9b");
    print("1-4 + LETTER: IN DRIVE   0: EMPTY\x9b");
    print("WHILE IT RUNS: F5 RESET, SHIFT+F5 OFF");
}

static void message(const char *s)
{
    cio_put(0, 0x9B);
    cio_put(0, 0x9B);
    print(s);
    print("\x9bPRESS A KEY");
    uint8_t c;
    key(&c);
}

/* an image of a disk file goes in drive `unit` */
static void mount(int unit, int i)
{
    uint32_t len;
    const uint8_t *data = pack_data(i, &len);
    if (kind_of(i) == FK_DISK && disk_mount(unit, (uint8_t *)data, len)) {
        char text[] = "IN DRIVE D1:";
        text[10] = (char)('0' + unit);
        message(text);
        return;
    }
    message("THAT IS NOT A DISK.");
}

int disk_menu(char name[20])
{
    int first = 0;
    for (;;) {
        int n = pack_count();
        show_page(first);
        uint8_t c;
        if (key(&c) || c == 0x9B || c == 0x1B) {
            cio_put(0, 0x7D);
            return MENU_BASIC;
        }
        if (c == ' ' && n > PER_PAGE) {
            first = first + PER_PAGE < n ? first + PER_PAGE : 0;
            continue;
        }
        int unit = 0;
        if (c == '0') {
            for (int u = 1; u <= 4; u++)
                disk_eject(u);
            message("THE DRIVES ARE EMPTY.");
            continue;
        }
        if (c >= '1' && c <= '4') {         /* a drive number, then the file */
            unit = c - '0';
            if (key(&c))
                continue;
        }
        if (c >= 'a' && c <= 'z')
            c = (uint8_t)(c - 32);
        int i = first + (c - 'A');
        if (c < 'A' || c > 'Z' || i >= n || i >= first + PER_PAGE)
            continue;
        if (unit) {
            mount(unit, i);
            continue;
        }

        uint32_t len;
        const uint8_t *data = pack_data(i, &len);
        int kind = kind_of(i);
        if (kind == FK_BASIC || kind == FK_LISTING) {
            memcpy(name, "D:", 2);
            memcpy(name + 2, pack_name(i), strlen(pack_name(i)) + 1);
            cio_put(0, 0x7D);
            return kind == FK_BASIC ? MENU_RUN_BAS : MENU_ENTER_LST;
        }
        if (kind == FK_CAS && tape_insert(data, len) && !tape_is_boot()) {
            message("TAPE IN THE RECORDER. USE CLOAD.");
            continue;
        }
        /* with SHIFT, a DOS disk boots to BASIC's READY; does not return */
        if (machine_run(pack_name(i), data, len, kind == FK_DISK && kbd_shift()) < 0) {
            show_page(first);
            message("THAT IS NOT A PROGRAM.");
        }
    }
}
