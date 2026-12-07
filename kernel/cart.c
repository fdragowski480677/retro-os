/* cart.c - cartridges (see cart.h).
 *
 * Every cartridge the machine knows is one line of the table below: its
 * CAR header type, size and how it is banked. The window of the cartridge
 * is $A000-$BFFF (8K), or $8000-$BFFF for the 16K ones; banked cartridges
 * are switched by what the program reads or writes in $D500-$D5FF.
 *
 *   plain    fixed, at the top of the window
 *   xegs     8K bank at $8000 chosen by a write to any $D5xx address, the last
 *            bank fixed at $A000; "switchable": bit 7 of the value switches the
 *            cartridge off
 *   mega     16K bank at $8000-$BFFF chosen by a write (low 7 bits); bit 7 off
 *   banked   8K banks at $A000: an access to the register addresses (a window
 *            at $D500+first, `span` long) picks bank = address & bank_mask,
 *            and switches the cartridge off if the address has the bit off_bit
 *   oneshot  fixed, and switched off for good by any access to $D5xx
 */
#include "cart.h"
#include "lib.h"

enum { PLAIN, XEGS, MEGA, BANKED, ONESHOT };

struct cart_def {
    uint16_t type;
    const char *name;
    uint32_t size;
    uint8_t kind, switchable;
    uint8_t first, span, bank_mask, off_bit;    /* banked: see above */
};

#define X(id, nm, kb, sw)  { id, nm, (kb) * 1024u, XEGS, sw, 0, 0, 0, 0 }
#define M(id, nm, kb)      { id, nm, (kb) * 1024u, MEGA, 0, 0, 0, 0, 0 }
#define B(id, nm, kb, first, span, mask, off) { id, nm, (kb) * 1024u, BANKED, 0, first, span, mask, off }

static const struct cart_def defs[] = {
    { 1,    "Standard 8K",       8192,  PLAIN,   0, 0, 0, 0, 0 },
    { 2,    "Standard 16K",      16384, PLAIN,   0, 0, 0, 0, 0 },
    /* raw ROM files of 2K and 4K have no CAR type: these numbers are ours */
    { CART_RAW_2K, "Raw ROM 2K", 2048,  PLAIN,   0, 0, 0, 0, 0 },
    { CART_RAW_4K, "Raw ROM 4K", 4096,  PLAIN,   0, 0, 0, 0, 0 },
    B(8,  "Williams 64K",        64,  0x00, 0x10, 0x07, 0x08),
    B(22, "Williams 32K",        32,  0x00, 0x10, 0x07, 0x08),
    B(9,  "Express 64K",         64,  0x70, 0x10, 0x07, 0x08),
    B(10, "Diamond GOS 64K",     64,  0xD0, 0x10, 0x07, 0x08),
    B(11, "SpartaDOS X 64K",     64,  0xE0, 0x10, 0x07, 0x08),
    B(41, "Atarimax 128K",       128, 0x00, 0x20, 0x0F, 0x10),
    B(42, "Atarimax 1M",         1024, 0x00, 0x00, 0x7F, 0x80),     /* span 0 = 256 */
    X(12, "XEGS 32K", 32, 0),   X(13, "XEGS 64K", 64, 0),   X(14, "XEGS 128K", 128, 0),
    X(23, "XEGS 256K", 256, 0), X(24, "XEGS 512K", 512, 0), X(25, "XEGS 1M", 1024, 0),
    X(33, "Switchable XEGS 32K", 32, 1),   X(34, "Switchable XEGS 64K", 64, 1),
    X(35, "Switchable XEGS 128K", 128, 1), X(36, "Switchable XEGS 256K", 256, 1),
    X(37, "Switchable XEGS 512K", 512, 1), X(38, "Switchable XEGS 1M", 1024, 1),
    M(26, "MegaCart 16K", 16),   M(27, "MegaCart 32K", 32),   M(28, "MegaCart 64K", 64),
    M(29, "MegaCart 128K", 128), M(30, "MegaCart 256K", 256), M(31, "MegaCart 512K", 512),
    M(32, "MegaCart 1M", 1024),
    { 39,   "Phoenix 8K",        8192,  ONESHOT, 0, 0, 0, 0, 0 },
    { 40,   "Blizzard 16K",      16384, ONESHOT, 0, 0, 0, 0, 0 },
};

static const struct cart_def *find(int type)
{
    for (unsigned i = 0; i < sizeof defs / sizeof defs[0]; i++)
        if (defs[i].type == type)
            return &defs[i];
    return 0;
}

static struct {
    const struct cart_def *def;
    int banks, bank, off;
    const uint8_t *data;
    uint16_t start;
} cart;

int cart_type_supported(int type, uint32_t len)
{
    const struct cart_def *d = find(type);
    return d && d->size == len;
}

const char *cart_type_name(int type)
{
    const struct cart_def *d = find(type);
    return d ? d->name : "";
}

int cart_raw_type(uint32_t len)
{
    switch (len) {
    case 2048:  return CART_RAW_2K;
    case 4096:  return CART_RAW_4K;
    case 8192:  return 1;
    case 16384: return 2;
    default:    return 0;
    }
}

void cart_remove(void)
{
    memset(&cart, 0, sizeof cart);
}

void cart_insert(const uint8_t *data, uint32_t len, int type)
{
    const struct cart_def *d = find(type);
    cart_remove();
    if (!d || !cart_type_supported(type, len))
        return;
    cart.def = d;
    cart.data = data;
    switch (d->kind) {
    case XEGS:
    case BANKED: cart.banks = (int)(len / 8192); break;
    case MEGA:   cart.banks = (int)(len / 16384); break;
    default:     cart.banks = 1; break;
    }
    switch (d->kind) {
    case PLAIN:
    case ONESHOT: cart.start = (uint16_t)(0xC000 - len); break;
    case XEGS:
    case MEGA:    cart.start = 0x8000; break;
    default:      cart.start = 0xA000; break;
    }
}

int cart_present(void)
{
    return cart.def && !cart.off;
}

uint16_t cart_start(void)
{
    return cart.def ? cart.start : 0xC000;
}

int cart_read(uint16_t a, uint8_t *v)
{
    if (!cart.def || cart.off || a < cart.start || a >= 0xC000)
        return 0;
    uint32_t off;
    switch (cart.def->kind) {
    case XEGS:                              /* $8000 switchable, $A000 last bank */
        off = a >= 0xA000 ? (uint32_t)(cart.banks - 1) * 8192 + (a & 0x1FFF)
                          : (uint32_t)(cart.bank % cart.banks) * 8192 + (a & 0x1FFF);
        break;
    case MEGA:
        off = (uint32_t)(cart.bank % cart.banks) * 16384 + (uint32_t)(a - 0x8000);
        break;
    case BANKED:
        off = (uint32_t)(cart.bank % cart.banks) * 8192 + (a & 0x1FFF);
        break;
    default:
        off = (uint32_t)(a - cart.start);
        break;
    }
    *v = cart.data[off];
    return 1;
}

int cart_write(uint16_t a, uint8_t v)
{
    uint8_t dummy;
    (void)v;
    return cart_read(a, &dummy);
}

uint8_t cart_control(uint16_t a, uint8_t v, int write)
{
    const struct cart_def *d = cart.def;
    if (!d)
        return 0xFF;
    unsigned lo = a & 0xFF;
    switch (d->kind) {
    case XEGS:
        if (write) {
            cart.bank = v & 0x7F;
            if (d->switchable)
                cart.off = (v & 0x80) != 0;
        }
        break;
    case MEGA:
        if (write) {
            cart.bank = v & 0x7F;
            cart.off = (v & 0x80) != 0;
        }
        break;
    case BANKED:                            /* a read does it too */
        if (lo >= d->first && lo < d->first + (d->span ? d->span : 256u)) {
            cart.off = (lo & d->off_bit) != 0;
            if (!cart.off)
                cart.bank = (int)(lo & d->bank_mask);
        }
        break;
    case ONESHOT:
        cart.off = 1;
        break;
    }
    return 0xFF;
}
