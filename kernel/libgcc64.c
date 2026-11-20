/* libgcc64.c - 64-bit division for a 32-bit kernel.
 *
 * On i386, GCC turns `uint64_t / uint64_t` into calls to helper functions
 * that normally come from libgcc. Rather than depend on a 32-bit libgcc
 * being installed, the kernel brings its own (simple shift-and-subtract
 * long division; fast enough for the BCD maths that needs it). */
#include <stdint.h>

#ifndef HOST_SIM
uint64_t __udivmoddi4(uint64_t n, uint64_t d, uint64_t *rem);
uint64_t __udivdi3(uint64_t n, uint64_t d);
uint64_t __umoddi3(uint64_t n, uint64_t d);
int64_t __divdi3(int64_t a, int64_t b);
int64_t __moddi3(int64_t a, int64_t b);

uint64_t __udivmoddi4(uint64_t n, uint64_t d, uint64_t *rem)
{
    uint64_t q = 0;
    if (d == 0) {                           /* like the CPU: divide error */
        __asm__ volatile ("ud2");
    }
    if ((n >> 32) == 0 && (d >> 32) == 0) {   /* the common, quick case */
        uint32_t nn = (uint32_t)n, dd = (uint32_t)d;
        if (rem)
            *rem = nn % dd;
        return nn / dd;
    }
    uint64_t bit = 1;
    while (d < n && !(d >> 63)) {
        d <<= 1;
        bit <<= 1;
    }
    while (bit) {
        if (n >= d) {
            n -= d;
            q |= bit;
        }
        d >>= 1;
        bit >>= 1;
    }
    if (rem)
        *rem = n;
    return q;
}

uint64_t __udivdi3(uint64_t n, uint64_t d)
{
    return __udivmoddi4(n, d, 0);
}

uint64_t __umoddi3(uint64_t n, uint64_t d)
{
    uint64_t r;
    __udivmoddi4(n, d, &r);
    return r;
}

int64_t __divdi3(int64_t a, int64_t b)
{
    int neg = (a < 0) != (b < 0);
    uint64_t q = __udivmoddi4(a < 0 ? 0 - (uint64_t)a : (uint64_t)a,
                              b < 0 ? 0 - (uint64_t)b : (uint64_t)b, 0);
    return neg ? -(int64_t)q : (int64_t)q;
}

int64_t __moddi3(int64_t a, int64_t b)
{
    uint64_t r;
    __udivmoddi4(a < 0 ? 0 - (uint64_t)a : (uint64_t)a,
                 b < 0 ? 0 - (uint64_t)b : (uint64_t)b, &r);
    return a < 0 ? -(int64_t)r : (int64_t)r;
}
#endif
