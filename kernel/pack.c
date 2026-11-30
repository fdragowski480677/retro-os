/* pack.c - files on the RETRO OS boot disk. */
#include "pack.h"
#include "lib.h"

#ifdef HOST_SIM
#include <stdio.h>
#include <stdlib.h>
static uint8_t *base;
static uint32_t base_len;
#else
static const uint8_t *base;
static uint32_t base_len = 15u << 20;
#endif

#define MAX_FILES 128
static char names[MAX_FILES][13];
static int count;

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

void pack_init(void)
{
    count = 0;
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
    base_len = (uint32_t)ftell(f);
    fseek(f, 0, SEEK_SET);
    base = malloc(base_len ? base_len : 1);
    if (fread(base, 1, base_len, f) != base_len)
        base_len = 0;
    fclose(f);
#else
    base = (const uint8_t *)PACK_ADDR;
#endif
    if (base_len < 16 || memcmp(base, "RETROPAK", 8))
        return;
    int n = base[8] | base[9] << 8;
    if (n > MAX_FILES)
        n = MAX_FILES;
    for (int i = 0; i < n; i++) {
        const uint8_t *e = base + 16 + 32 * i;
        if (rd32(e + 12) + rd32(e + 16) > base_len)
            break;
        memcpy(names[i], e, 12);
        names[i][12] = 0;
        count = i + 1;
    }
}

int pack_count(void) { return count; }
const char *pack_name(int i) { return names[i]; }

const uint8_t *pack_data(int i, uint32_t *len)
{
    const uint8_t *e = base + 16 + 32 * i;
    *len = rd32(e + 16);
    return base + rd32(e + 12);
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
        if (pack_match(name, names[i]))
            return i;
    return -1;
}

/* ---- the D: device -------------------------------------------------------- */

void pack_spec_name(const uint8_t *spec, int len, char *name, int max)
{
    int i = 0, k = 0;
    for (int j = 0; j < len && j < 4; j++)
        if (spec[j] == ':') {
            i = j + 1;
            break;
        }
    for (; i < len && k < max - 1; i++) {
        uint8_t c = spec[i] & 0x7F;
        if (c == 0x1B || c == ' ' || c < 32)
            break;
        name[k++] = (char)(c >= 'a' && c <= 'z' ? c - 32 : c);
    }
    name[k] = 0;
}

static uint8_t dirbuf[4096];

/* the directory, as DOS 2 lists it: "  NAME    EXT 012" */
static uint32_t build_dir(const char *pattern)
{
    uint32_t n = 0;
    if (!*pattern)
        pattern = "*.*";
    for (int i = 0; i < count && n < sizeof dirbuf - 40; i++) {
        const char *fn = names[i];
        if (!pack_match(pattern, fn))
            continue;
        uint32_t len;
        pack_data(i, &len);
        const char *dot = strchr(fn, '.');
        const char *ext = dot ? dot + 1 : "";
        int nl = dot ? (int)(dot - fn) : (int)strlen(fn), el = (int)strlen(ext);
        dirbuf[n++] = ' ';
        dirbuf[n++] = ' ';
        for (int k = 0; k < 8; k++)
            dirbuf[n++] = (uint8_t)(k < nl ? fn[k] : ' ');
        for (int k = 0; k < 3; k++)
            dirbuf[n++] = (uint8_t)(k < el ? ext[k] : ' ');
        dirbuf[n++] = ' ';
        unsigned sectors = (unsigned)((len + 124) / 125);
        if (sectors > 999)
            sectors = 999;
        dirbuf[n++] = (uint8_t)('0' + sectors / 100);
        dirbuf[n++] = (uint8_t)('0' + sectors / 10 % 10);
        dirbuf[n++] = (uint8_t)('0' + sectors % 10);
        dirbuf[n++] = 0x9B;
    }
    memcpy(dirbuf + n, "000 FREE SECTORS\x9b", 17);
    return n + 17;
}

int pack_open(struct pack_file *f, const char *name, int aux1)
{
    memset(f, 0, sizeof *f);
    if ((aux1 & 0x0F) == 6) {
        f->p = dirbuf;
        f->len = build_dir(name);
        f->open = 1;
        return 1;
    }
    if (aux1 & 8)
        return 144;
    int i = pack_find(*name ? name : "*.*");
    if (i < 0)
        return 170;
    f->p = pack_data(i, &f->len);
    f->open = 1;
    return 1;
}

int pack_getc(struct pack_file *f, uint8_t *c)
{
    if (f->pos >= f->len)
        return 136;
    *c = f->p[f->pos++];
    return 1;
}
