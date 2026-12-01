/* cart.c - cartridges (see cart.h).
 *
 * CAR header types: 1/2 standard 8K/16K; 12-14, 23-25 XEGS; 33-38 XEGS
 * with a switch-off bit; 26-32 MegaCart; 8/22 Williams; 41 Atarimax 128K */
#include "cart.h"
#include "lib.h"

enum { CK_NONE, CK_STD, CK_XEGS, CK_MEGA, CK_WILLIAMS, CK_MAX128 };
static struct {
    int kind, banks, bank, off, switchable;
    const uint8_t *data;
    uint32_t len;
    uint16_t start;
} cart;

static int car_kind(int type, uint32_t len, int *banksize)
{
    *banksize = 8192;
    switch (type) {
    case 1:  return len == 8192 ? CK_STD : CK_NONE;
    case 2:  return len == 16384 ? CK_STD : CK_NONE;
    case 12: case 13: case 14: case 23: case 24: case 25:
    case 33: case 34: case 35: case 36: case 37: case 38:
        return CK_XEGS;
    case 26: case 27: case 28: case 29: case 30: case 31: case 32:
        *banksize = 16384;
        return CK_MEGA;
    case 8: case 22:
        return CK_WILLIAMS;
    case 41:
        return CK_MAX128;
    default:
        return CK_NONE;
    }
}

int cart_type_supported(int type, uint32_t len)
{
    int bs, k = car_kind(type, len, &bs);
    return k != CK_NONE && len >= (uint32_t)bs && len % (uint32_t)bs == 0;
}

void cart_remove(void)
{
    memset(&cart, 0, sizeof cart);
}

void cart_insert(const uint8_t *data, uint32_t len, int type)
{
    int bs;
    cart_remove();
    cart.kind = car_kind(type, len, &bs);
    if (cart.kind == CK_NONE)
        return;
    cart.data = data;
    cart.len = len;
    cart.banks = (int)(len / (uint32_t)bs);
    cart.switchable = type >= 33 && type <= 38;
    switch (cart.kind) {
    case CK_STD:  cart.start = (uint16_t)(0xC000 - len); break;
    case CK_XEGS:
    case CK_MEGA: cart.start = 0x8000; break;
    default:      cart.start = 0xA000; break;
    }
}

int cart_present(void)
{
    return cart.kind && !cart.off;
}

uint16_t cart_start(void)
{
    return cart.kind ? cart.start : 0xC000;
}

int cart_read(uint16_t a, uint8_t *v)
{
    if (!cart.kind || cart.off || a < cart.start || a >= 0xC000)
        return 0;
    uint32_t off;
    switch (cart.kind) {
    case CK_STD:
        off = (uint32_t)(a - cart.start);
        break;
    case CK_XEGS:                           /* $8000 switchable, $A000 last bank */
        off = a >= 0xA000 ? (uint32_t)(cart.banks - 1) * 8192 + (a & 0x1FFF)
                          : (uint32_t)(cart.bank % cart.banks) * 8192 + (a & 0x1FFF);
        break;
    case CK_MEGA:
        off = (uint32_t)(cart.bank % cart.banks) * 16384 + (uint32_t)(a - 0x8000);
        break;
    default:
        off = (uint32_t)(cart.bank % cart.banks) * 8192 + (a & 0x1FFF);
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
    switch (cart.kind) {
    case CK_XEGS:
        if (write) {
            cart.bank = v & 0x7F;
            if (cart.switchable)
                cart.off = (v & 0x80) != 0;
        }
        break;
    case CK_MEGA:
        if (write) {
            cart.bank = v & 0x7F;
            cart.off = (v & 0x80) != 0;
        }
        break;
    case CK_WILLIAMS:                       /* any access to $D500-$D50F */
        if ((a & 0xF0) == 0) {
            cart.off = (a & 8) != 0;
            if (!cart.off)
                cart.bank = a & 7;
        }
        break;
    case CK_MAX128:
        if ((a & 0xE0) == 0) {
            cart.off = (a & 0x10) != 0;
            if (!cart.off)
                cart.bank = a & 15;
        }
        break;
    }
    return 0xFF;
}
