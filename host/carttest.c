/* carttest.c - every cartridge type of kernel/cart.c: where it appears, how it
 * is banked, how it is switched off. The expectations are written out here
 * type by type, not taken from the table in cart.c. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cart.h"

static int checks, failed;

#define expect(ok, ...) do { checks++; if (!(ok)) { failed++; \
    printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static uint8_t rom[1 << 20];

/* page k of `size` bytes, in pages of `page`, is filled with k+1 */
static void fill(uint32_t size, uint32_t page)
{
    for (uint32_t i = 0; i < size; i++)
        rom[i] = (uint8_t)(i / page + 1);
}

static int peek(uint16_t a)
{
    uint8_t v;
    return cart_read(a, &v) ? v : -1;
}

enum { PLAIN, XEGS, MEGA, WILLIAMS_LIKE, ATARIMAX, ONESHOT };
static const struct {
    int type;
    uint32_t kb;
    int kind;
    uint16_t start;                     /* where the window begins */
    uint16_t regs;                      /* WILLIAMS_LIKE: the first of 16 register addresses */
    const char *name;
} spec[] = {
    { 1, 8, PLAIN, 0xA000, 0, "Standard 8K" },
    { 2, 16, PLAIN, 0x8000, 0, "Standard 16K" },
    { CART_RAW_2K, 2, PLAIN, 0xB800, 0, "Raw ROM 2K" },
    { CART_RAW_4K, 4, PLAIN, 0xB000, 0, "Raw ROM 4K" },
    { 8, 64, WILLIAMS_LIKE, 0xA000, 0xD500, "Williams 64K" },
    { 22, 32, WILLIAMS_LIKE, 0xA000, 0xD500, "Williams 32K" },
    { 9, 64, WILLIAMS_LIKE, 0xA000, 0xD570, "Express 64K" },
    { 10, 64, WILLIAMS_LIKE, 0xA000, 0xD5D0, "Diamond GOS 64K" },
    { 11, 64, WILLIAMS_LIKE, 0xA000, 0xD5E0, "SpartaDOS X 64K" },
    { 41, 128, ATARIMAX, 0xA000, 0, "Atarimax 128K" },
    { 42, 1024, ATARIMAX, 0xA000, 0, "Atarimax 1M" },
    { 12, 32, XEGS, 0x8000, 0, "XEGS 32K" },   { 13, 64, XEGS, 0x8000, 0, "XEGS 64K" },
    { 14, 128, XEGS, 0x8000, 0, "XEGS 128K" }, { 23, 256, XEGS, 0x8000, 0, "XEGS 256K" },
    { 24, 512, XEGS, 0x8000, 0, "XEGS 512K" }, { 25, 1024, XEGS, 0x8000, 0, "XEGS 1M" },
    { 33, 32, XEGS, 0x8000, 1, "Switchable XEGS 32K" },   { 34, 64, XEGS, 0x8000, 1, "Switchable XEGS 64K" },
    { 35, 128, XEGS, 0x8000, 1, "Switchable XEGS 128K" }, { 36, 256, XEGS, 0x8000, 1, "Switchable XEGS 256K" },
    { 37, 512, XEGS, 0x8000, 1, "Switchable XEGS 512K" }, { 38, 1024, XEGS, 0x8000, 1, "Switchable XEGS 1M" },
    { 26, 16, MEGA, 0x8000, 0, "MegaCart 16K" },   { 27, 32, MEGA, 0x8000, 0, "MegaCart 32K" },
    { 28, 64, MEGA, 0x8000, 0, "MegaCart 64K" },   { 29, 128, MEGA, 0x8000, 0, "MegaCart 128K" },
    { 30, 256, MEGA, 0x8000, 0, "MegaCart 256K" }, { 31, 512, MEGA, 0x8000, 0, "MegaCart 512K" },
    { 32, 1024, MEGA, 0x8000, 0, "MegaCart 1M" },
    { 39, 8, ONESHOT, 0xA000, 0, "Phoenix 8K" },
    { 40, 16, ONESHOT, 0x8000, 0, "Blizzard 16K" },
};

int main(void)
{
    for (unsigned t = 0; t < sizeof spec / sizeof spec[0]; t++) {
        uint32_t size = spec[t].kb * 1024;
        int type = spec[t].type, banks;
        const char *n = spec[t].name;
        uint32_t page = spec[t].kind == MEGA ? 16384 : spec[t].kind == PLAIN ? size : 8192;
        fill(size, page);
        banks = (int)(size / page);
        expect(cart_type_supported(type, size), "%s: supported", n);
        expect(!cart_type_supported(type, size + 8192) && !cart_type_supported(type, size / 2 + 1), "%s: only its own size", n);
        expect(!strcmp(cart_type_name(type), n), "%s: name is '%s'", n, cart_type_name(type));
        cart_insert(rom, size, type);
        expect(cart_present() && cart_start() == spec[t].start, "%s: starts at $%04X (is $%04X)", n, spec[t].start, cart_start());
        expect(peek(spec[t].start - 1) == -1 || spec[t].start == 0x8000, "%s: nothing below its window", n);
        expect(peek(0xBFFF) >= 1, "%s: reads at $BFFF", n);

        switch (spec[t].kind) {
        case PLAIN:
            expect(peek(spec[t].start) == 1 && peek(0xBFFF) == 1, "%s: contents", n);
            expect(cart_control(0xD500, 0x81, 1) == 0xFF && peek(spec[t].start) == 1 && cart_present(),
                   "%s: no banking registers", n);
            break;
        case XEGS:
            expect(peek(0x8000) == 1 && peek(0xA000) == banks, "%s: power-up: bank 0 at $8000, the last at $A000", n);
            for (int b = 0; b < banks && b < 12; b++) {
                cart_control(0xD500 + b * 5, (uint8_t)b, 1);        /* any $D5xx address */
                expect(peek(0x8000) == b + 1 && peek(0x9FFF) == b + 1 && peek(0xA000) == banks && peek(0xBFFF) == banks,
                       "%s: bank %d", n, b);
            }
            cart_control(0xD5FF, (uint8_t)(banks - 1), 1);
            expect(peek(0x8000) == banks, "%s: the last bank at $8000", n);
            cart_control(0xD500, 0x80, 1);
            if (spec[t].regs) {
                expect(!cart_present() && peek(0xA000) == -1, "%s: bit 7 switches it off", n);
                cart_control(0xD500, 0, 1);
                expect(cart_present() && peek(0x8000) == 1, "%s: and on again", n);
            } else {
                expect(cart_present(), "%s: bit 7 does nothing", n);
            }
            break;
        case MEGA:
            expect(peek(0x8000) == 1 && peek(0xBFFF) == 1, "%s: power-up bank 0", n);
            for (int b = 0; b < banks && b < 12; b++) {
                cart_control(0xD5A0 + b, (uint8_t)b, 1);
                expect(peek(0x8000) == b + 1 && peek(0xA000) == b + 1 && peek(0xBFFF) == b + 1, "%s: bank %d is 16K", n, b);
            }
            cart_control(0xD500, 0x80, 1);
            expect(!cart_present(), "%s: bit 7 switches it off", n);
            cart_control(0xD500, 0x01, 1);
            expect(cart_present(), "%s: and on again", n);
            break;
        case WILLIAMS_LIKE: {
            uint16_t r = spec[t].regs;
            expect(peek(0xA000) == 1, "%s: power-up bank 0", n);
            for (int b = 0; b < banks && b < 8; b++) {
                cart_control((uint16_t)(r + b), 0, 0);              /* a read does it as well */
                expect(peek(0xA000) == b + 1 && peek(0xBFFF) == b + 1, "%s: bank %d by address $%04X", n, b, r + b);
            }
            cart_control(r - 1, 0, 1);                              /* outside the registers */
            cart_control((uint16_t)(r + 16), 0, 1);
            expect(cart_present() && peek(0xA000) == banks, "%s: addresses next to the registers do nothing", n);
            cart_control((uint16_t)(r + 8), 0, 1);
            expect(!cart_present() && peek(0xA000) == -1, "%s: bit 3 switches it off", n);
            cart_control((uint16_t)(r + 2), 0, 1);
            expect(cart_present() && peek(0xA000) == 3, "%s: and on again, bank 2", n);
            break;
        }
        case ATARIMAX: {
            int nb = (int)(size / 8192), last = nb - 1;
            uint16_t off_at = size == 131072 ? 0xD510 : 0xD580;     /* the switch-off addresses follow the bank ones */
            expect(peek(0xA000) == 1, "%s: power-up bank 0", n);
            cart_control(0xD500 + (uint16_t)last, 0, 0);
            expect(peek(0xA000) == last + 1, "%s: the last bank", n);
            cart_control(0xD500 + 3, 0, 1);
            expect(peek(0xA000) == 4 && peek(0xBFFF) == 4, "%s: bank 3", n);
            if (size == 131072) {
                cart_control(0xD520, 0, 1);
                expect(cart_present() && peek(0xA000) == 4, "%s: $D520 is not one of its addresses", n);
            }
            cart_control(off_at, 0, 1);
            expect(!cart_present(), "%s: $%04X switches it off", n, off_at);
            cart_control(0xD500 + 5, 0, 0);
            expect(cart_present() && peek(0xA000) == 6, "%s: on again, bank 5", n);
            break;
        }
        case ONESHOT:
            expect(peek(spec[t].start) == 1 && cart_present(), "%s: visible at first", n);
            cart_control(0xD5F3, 0, 0);                             /* a read is enough */
            expect(!cart_present() && peek(0xA000) == -1, "%s: switched off by any access", n);
            cart_control(0xD500, 0, 1);
            expect(!cart_present(), "%s: and stays off", n);
            break;
        }
        cart_remove();
        expect(!cart_present() && cart_start() == 0xC000 && peek(0xA000) == -1, "%s: removed", n);
    }

    expect(!cart_type_supported(3, 16384) && !cart_type_supported(0, 8192) && !cart_type_supported(1, 16384) &&
           !cart_type_supported(200, 8192), "unknown types and wrong sizes are refused");
    expect(!strcmp(cart_type_name(999), ""), "unknown name");
    expect(cart_raw_type(2048) == CART_RAW_2K && cart_raw_type(4096) == CART_RAW_4K &&
           cart_raw_type(8192) == 1 && cart_raw_type(16384) == 2 && cart_raw_type(3000) == 0 && cart_raw_type(32768) == 0,
           "raw ROM sizes 2K to 16K");
    cart_insert(rom, 8192, 77);
    expect(!cart_present(), "inserting an unknown type puts nothing in");

    printf("cart: %d passed, %d failed\n", checks - failed, failed);
    return failed != 0;
}
