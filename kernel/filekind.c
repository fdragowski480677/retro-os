/* filekind.c - see filekind.h. */
#include "filekind.h"
#include "cart.h"
#include "lib.h"

/* lines of printable text, each starting with a number and ending in EOL */
static int looks_like_listing(const uint8_t *d, uint32_t len)
{
    if (len < 3 || d[0] < '0' || d[0] > '9')
        return 0;
    int eols = 0, line_start = 1;
    for (uint32_t i = 0; i < len; i++) {
        if (d[i] == 0x9B) {
            eols++;
            line_start = 1;
            continue;
        }
        if (d[i] < 0x20 || d[i] > 0x7E)
            return 0;
        if (line_start && (d[i] < '0' || d[i] > '9'))
            return 0;
        line_start = 0;
    }
    return eols > 0 && d[len - 1] == 0x9B;
}

int file_kind(const char *name, const uint8_t *d, uint32_t len)
{
    const char *dot = strchr(name, '.');
    const char *ext = dot ? dot + 1 : "";
    if (len >= 8 && !memcmp(d, "FUJI", 4))
        return FK_CAS;
    if (len >= 16 && d[0] == 0x96 && d[1] == 0x02)
        return FK_DISK;
    if (len == 92160 || len == 133120 || len == 184320)     /* XFD: 90K, 130K, 180K */
        return FK_DISK;
    if (len >= 16 && !memcmp(d, "CART", 4))
        return cart_type_supported(d[7], len - 16) ? FK_CAR : FK_UNKNOWN;
    if (len >= 6 && d[0] == 0xFF && d[1] == 0xFF)
        return FK_XEX;
    if (!strcmp(ext, "ROM") && cart_raw_type(len))
        return FK_ROM;
    if (len >= 14 && !d[0] && !d[1] && !d[2] && d[3] == 1)  /* SAVE: LOMEM 0, VNTP $100 */
        return FK_BASIC;
    if (looks_like_listing(d, len))
        return FK_LISTING;
    return FK_UNKNOWN;
}

const char *file_kind_text(int kind)
{
    switch (kind) {
    case FK_XEX:     return "BINARY FILE";
    case FK_DISK:    return "BOOT DISK";
    case FK_CAR:
    case FK_ROM:     return "CARTRIDGE";
    case FK_CAS:     return "CASSETTE TAPE";
    case FK_BASIC:   return "BASIC PROGRAM";
    case FK_LISTING: return "BASIC LISTING";
    default:         return "";
    }
}
