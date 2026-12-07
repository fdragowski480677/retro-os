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

/* ---- reading a file --------------------------------------------------------- */

int pack_getc(struct pack_file *f, uint8_t *c)
{
    if (f->pos >= f->len)
        return 136;
    *c = f->p[f->pos++];
    return 1;
}
