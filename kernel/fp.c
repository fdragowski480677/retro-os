/* fp.c - the Atari floating point package, rewritten in C.
 *
 * The basic operations (+ - * / and conversions) work on the BCD digits
 * exactly like the 6502 math pack in the OS ROM: numbers are aligned and
 * shifted by whole bytes (two decimal digits), and digits that do not fit
 * into the ten available are chopped off, not rounded. That is why
 * PRINT 1/3*3 shows 0.9999999999 on an Atari - and here.
 *
 * The scientific functions (SIN, LOG, ...) are computed in double
 * precision with our own series and then stored back as ten digits.
 * This file is compiled with the FPU enabled; nothing else in the kernel
 * uses floating point registers, so interrupts never disturb them.
 */
#include "fp.h"

#define E8   100000000ULL
#define E10  10000000000ULL

typedef struct {
    int neg;
    int exp;        /* power of 100, unbiased */
    uint64_t m;     /* 10 digits: value = m / 10^8 * 100^exp */
} unpacked;

static int bcd2bin(uint8_t b) { return (b >> 4) * 10 + (b & 15); }
static uint8_t bin2bcd(int v) { return (uint8_t)(((v / 10) << 4) | (v % 10)); }

void fp_zero(fp_t *r)
{
    for (int i = 0; i < 6; i++)
        r->b[i] = 0;
}

static void unpack(const fp_t *a, unpacked *u)
{
    u->neg = (a->b[0] & 0x80) != 0;
    u->exp = (a->b[0] & 0x7F) - 64;
    u->m = 0;
    for (int i = 1; i <= 5; i++)
        u->m = u->m * 100 + (uint64_t)bcd2bin(a->b[i]);
    if (a->b[0] == 0 || u->m == 0) {
        u->m = 0;
        u->neg = 0;
    }
}

/* Normalise (chopping), range-check and store. */
static int pack(fp_t *r, unpacked *u)
{
    if (u->m == 0) {
        fp_zero(r);
        return 0;
    }
    while (u->m >= E10) {
        u->m /= 100;
        u->exp++;
    }
    while (u->m < E8) {
        u->m *= 100;
        u->exp--;
    }
    if (u->exp > 48)
        return FP_ERR_FP;                    /* >= 1E+98 */
    if (u->exp < -49) {
        fp_zero(r);                         /* < 1E-98 underflows to zero */
        return 0;
    }
    uint64_t m = u->m;
    for (int i = 5; i >= 1; i--) {
        r->b[i] = bin2bcd((int)(m % 100));
        m /= 100;
    }
    r->b[0] = (uint8_t)((u->exp + 64) | (u->neg ? 0x80 : 0));
    return 0;
}

int fp_is_zero(const fp_t *a)
{
    unpacked u;
    unpack(a, &u);
    return u.m == 0;
}

int fp_is_neg(const fp_t *a)
{
    return !fp_is_zero(a) && (a->b[0] & 0x80);
}

void fp_from_uint(fp_t *r, uint32_t v)
{
    unpacked u = { 0, 4, v };               /* m / 10^8 * 100^4 = m */
    pack(r, &u);
}

void fp_from_int(fp_t *r, int32_t v)
{
    unpacked u = { v < 0, 4, v < 0 ? 0u - (uint32_t)v : (uint32_t)v };
    pack(r, &u);
}

/* FPI: round to nearest (halves up) into 0..65535. */
int fp_fpi(const fp_t *a, unsigned *out)
{
    unpacked u;
    unpack(a, &u);
    if (u.m == 0) {
        *out = 0;
        return 0;
    }
    if (u.neg || u.exp > 2)                 /* negative, or >= 1000000 */
        return -1;
    if (u.exp < -1) {                       /* < 0.01 */
        *out = 0;
        return 0;
    }
    static const uint64_t div[] = { E8, 1000000, 10000, 100 };
    uint64_t hundredths = u.m / div[u.exp + 1];
    uint64_t v = (hundredths + 50) / 100;
    if (v > 65535)
        return -1;
    *out = (unsigned)v;
    return 0;
}

int fp_add(fp_t *r, const fp_t *a, const fp_t *b)
{
    unpacked x, y;
    unpack(a, &x);
    unpack(b, &y);
    if (y.m == 0)
        return pack(r, &x);
    if (x.m == 0)
        return pack(r, &y);
    if (y.exp > x.exp) {                    /* make x the one with the bigger exponent */
        unpacked t = x;
        x = y;
        y = t;
    }
    int shift = x.exp - y.exp;
    if (shift >= 5)
        return pack(r, &x);                 /* y is entirely shifted out */
    while (shift--)
        y.m /= 100;                         /* whole bytes; low digits are lost */

    if (x.neg == y.neg) {
        x.m += y.m;                         /* a carry out is chopped by pack() */
    } else if (x.m >= y.m) {
        x.m -= y.m;
    } else {
        x.m = y.m - x.m;
        x.neg = y.neg;
    }
    return pack(r, &x);
}

int fp_sub(fp_t *r, const fp_t *a, const fp_t *b)
{
    fp_t nb;
    fp_neg(&nb, b);
    return fp_add(r, a, &nb);
}

int fp_mul(fp_t *r, const fp_t *a, const fp_t *b)
{
    unpacked x, y;
    unpack(a, &x);
    unpack(b, &y);
    if (x.m == 0 || y.m == 0) {
        fp_zero(r);
        return 0;
    }
    /* 10 x 10 digits = up to 20 digits: split into 5-digit halves so
     * everything fits in 64 bits, giving product = hi * 10^10 + lo. */
    uint64_t a1 = x.m / 100000, a0 = x.m % 100000;
    uint64_t b1 = y.m / 100000, b0 = y.m % 100000;
    uint64_t mid = a1 * b0 + a0 * b1;
    uint64_t lo = a0 * b0 + (mid % 100000) * 100000;
    uint64_t hi = a1 * b1 + mid / 100000 + lo / E10;
    lo %= E10;

    unpacked p = { x.neg != y.neg, x.exp + y.exp, 0 };
    if (hi >= E8) {                         /* product >= 100: keep top 10 digits */
        p.m = hi;
        p.exp++;
    } else {
        p.m = hi * 100 + lo / E8;
    }
    return pack(r, &p);
}

int fp_div(fp_t *r, const fp_t *a, const fp_t *b)
{
    unpacked x, y;
    unpack(a, &x);
    unpack(b, &y);
    if (y.m == 0)
        return FP_ERR_FP;
    if (x.m == 0) {
        fp_zero(r);
        return 0;
    }
    unpacked q = { x.neg != y.neg, x.exp - y.exp, 0 };
    int digits = 8;                         /* quotient digits after the first base-100 one */
    if (x.m < y.m) {                        /* quotient < 1: one more base-100 digit */
        digits = 10;
        q.exp--;
    }
    uint64_t quo = x.m / y.m, rem = x.m % y.m;
    while (digits--) {                      /* long division, chopping */
        rem *= 10;
        quo = quo * 10 + rem / y.m;
        rem %= y.m;
    }
    q.m = quo;
    return pack(r, &q);
}

int fp_cmp(const fp_t *a, const fp_t *b)
{
    unpacked x, y;
    unpack(a, &x);
    unpack(b, &y);
    if (x.m == 0 || y.m == 0) {
        if (x.m == 0 && y.m == 0)
            return 0;
        if (x.m == 0)
            return y.neg ? 1 : -1;
        return x.neg ? -1 : 1;
    }
    if (x.neg != y.neg)
        return x.neg ? -1 : 1;
    int mag = x.exp != y.exp ? (x.exp > y.exp ? 1 : -1)
                             : (x.m > y.m) - (x.m < y.m);
    return x.neg ? -mag : mag;
}

void fp_neg(fp_t *r, const fp_t *a)
{
    *r = *a;
    if (!fp_is_zero(a))
        r->b[0] ^= 0x80;
}

void fp_abs(fp_t *r, const fp_t *a)
{
    *r = *a;
    r->b[0] &= 0x7F;
}

int fp_sgn(const fp_t *a)
{
    return fp_is_zero(a) ? 0 : (a->b[0] & 0x80) ? -1 : 1;
}

int fp_int(fp_t *r, const fp_t *a)
{
    unpacked u;
    unpack(a, &u);
    if (u.m == 0 || u.exp >= 4)             /* zero, or no fraction digits */
        return pack(r, &u);
    if (u.exp < 0) {                        /* |a| < 1 */
        if (u.neg)
            fp_from_int(r, -1);
        else
            fp_zero(r);
        return 0;
    }
    uint64_t unit = 1;                      /* m-value of 1.0 at this exponent */
    for (int i = u.exp; i < 4; i++)
        unit *= 100;
    uint64_t whole = u.m / unit * unit;
    int had_fraction = whole != u.m;
    u.m = whole;
    if (u.neg && had_fraction)
        u.m += unit;                        /* floor: -1.5 -> -2 */
    return pack(r, &u);
}

/* ---- AFP ---------------------------------------------------------------- */

int fp_parse(const uint8_t *s, int len, int *pos, fp_t *r, int allow_sign)
{
    int p = *pos, neg = 0, any = 0, dot = 0, digits = 0, exp10 = 0;
    uint64_t m = 0;

    while (p < len && s[p] == ' ')
        p++;
    if (allow_sign && p < len && (s[p] == '-' || s[p] == '+'))
        neg = s[p++] == '-';
    for (; p < len; p++) {
        int c = s[p];
        if (c >= '0' && c <= '9') {
            any = 1;
            if (m == 0 && c == '0') {       /* leading zero */
                if (dot)
                    exp10--;
                continue;
            }
            if (digits < 10) {
                m = m * 10 + (uint64_t)(c - '0');
                digits++;
                if (dot)
                    exp10--;
            } else if (!dot) {
                exp10++;                    /* digit beyond precision: chopped */
            }
        } else if (c == '.' && !dot) {
            dot = 1;
        } else {
            break;
        }
    }
    if (!any)
        return -1;
    if (p < len && s[p] == 'E') {
        int q = p + 1, eneg = 0, e = 0, edigits = 0;
        if (q < len && (s[q] == '-' || s[q] == '+'))
            eneg = s[q++] == '-';
        while (q < len && s[q] >= '0' && s[q] <= '9' && edigits < 2) {
            e = e * 10 + (s[q++] - '0');
            edigits++;
        }
        if (e) {                            /* an exponent of zero is not taken as one */
            exp10 += eneg ? -e : e;
            p = q;
        }
    }
    *pos = p;
    if (m == 0) {
        fp_zero(r);
        return 0;
    }
    while (m < 1000000000ULL) {             /* exactly 10 digits */
        m *= 10;
        exp10--;
    }
    /* value = m * 10^exp10 = d.ddddddddd * 10^lead */
    int lead = exp10 + 9;
    unpacked u = { neg, 0, 0 };
    if (((lead % 2) + 2) % 2 == 0) {        /* even: first byte holds one digit */
        u.exp = lead / 2;
        u.m = m / 10;
    } else {
        u.exp = (lead - 1) / 2;
        u.m = m;
    }
    return pack(r, &u);
}

/* ---- FASC ----------------------------------------------------------------
 * Fixed notation for 0.01 <= |x| < 1E+10, otherwise m.mmmmmmmmE+nn.
 * Trailing zeros (and a bare '.') are trimmed. Quirk kept from the ROM: in
 * E notation one decimal is kept when the first digit pair is two digits,
 * so 1E+10 but 1.0E+11, and 0.001 prints as 1.0E-03. */
int fp_format(const fp_t *a, char *out)
{
    unpacked u;
    unpack(a, &u);
    char *p = out;
    if (u.m == 0) {
        out[0] = '0';
        out[1] = 0;
        return 1;
    }
    if (u.neg)
        *p++ = '-';
    char *base = p;

    char d[10];
    uint64_t m = u.m;
    for (int i = 9; i >= 0; i--) {
        d[i] = (char)('0' + m % 10);
        m /= 10;
    }

    int e = u.exp;
    if (e >= -1 && e <= 4) {
        int dot_written = 0;
        if (e == -1) {
            *p++ = '0';
            *p++ = '.';
            dot_written = 1;
            for (int i = 0; i < 10; i++)
                *p++ = d[i];
        } else {
            int int_digits = 2 * e + 2;
            for (int i = d[0] == '0' ? 1 : 0; i < 10; i++) {
                if (i == int_digits) {
                    *p++ = '.';
                    dot_written = 1;
                }
                *p++ = d[i];
            }
        }
        if (dot_written) {
            while (p[-1] == '0')
                p--;
            if (p[-1] == '.')
                p--;
        }
    } else {
        int first = d[0] != '0' ? 0 : 1;
        int exponent = 2 * e + 1 - first;
        *p++ = d[first];
        *p++ = '.';
        for (int i = first + 1; i < 10; i++)
            *p++ = d[i];
        int keep = first == 0 ? 3 : 2;
        while (p - base > keep && p[-1] == '0')
            p--;
        if (p[-1] == '.')
            p--;
        *p++ = 'E';
        *p++ = exponent < 0 ? '-' : '+';
        if (exponent < 0)
            exponent = -exponent;
        *p++ = (char)('0' + exponent / 10);
        *p++ = (char)('0' + exponent % 10);
    }
    *p = 0;
    return (int)(p - out);
}

/* ---- scientific functions, via double precision ---------------------- */

#define PI     3.14159265358979323846
#define PIO2   1.57079632679489661923
#define LN2    0.69314718055994530942
#define LN10   2.30258509299404568402
#define SQRT3  1.73205080756887729353

static double pow10i(int n)
{
    double r = 1, b = 10;
    int neg = n < 0;
    if (neg)
        n = -n;
    for (; n; n >>= 1, b *= b)
        if (n & 1)
            r *= b;
    return neg ? 1 / r : r;
}

static double to_double(const fp_t *a)
{
    unpacked u;
    unpack(a, &u);
    double v = (double)(int64_t)u.m * pow10i(2 * u.exp - 8);
    return u.neg ? -v : v;
}

/* Store a double, rounded to the 9 or 10 digits the format can hold. */
static int from_double(fp_t *r, double v)
{
    if (v != v)
        return FP_ERR_FP;
    int neg = v < 0;
    if (neg)
        v = -v;
    if (v < 0.99999999995e-98) {          /* rounds to 1E-98 or more */
        fp_zero(r);
        return 0;
    }
    if (v >= 9.9999999995e97)
        return FP_ERR_FP;

    int lead = 0;                           /* 10^lead <= v < 10^(lead+1) */
    double t = v;
    while (t >= 10)  { t /= 10; lead++; }
    while (t < 1)    { t *= 10; lead--; }

    for (int tries = 0; tries < 4; tries++) {
        int nd = ((lead % 2) + 2) % 2 == 0 ? 9 : 10;
        double top = pow10i(nd), scaled = v * pow10i(nd - 1 - lead);
        if (scaled >= top)             { lead++; continue; }
        if (scaled < top / 10)         { lead--; continue; }
        uint64_t m = (uint64_t)(int64_t)(scaled + 0.5);
        if ((double)(int64_t)m >= top) {             /* rounded up to the next power of ten */
            lead++;
            nd = ((lead % 2) + 2) % 2 == 0 ? 9 : 10;
            m = 1;
            for (int i = 1; i < nd; i++)
                m *= 10;
        }
        unpacked u = { neg, 0, m };
        u.exp = nd == 9 ? lead / 2 : (lead - 1) / 2;
        return pack(r, &u);
    }
    return FP_ERR_FP;
}

static double d_floor(double x)
{
    if (x >= 9.2e18 || x <= -9.2e18)
        return x;
    double t = (double)(long long)x;
    return t > x ? t - 1 : t;
}

static double d_exp(double x)
{
    double k = d_floor(x / LN2 + 0.5);
    double rr = x - k * LN2, term = 1, sum = 1;
    for (int n = 1; n < 22; n++) {
        term *= rr / n;
        sum += term;
    }
    for (; k > 0; k--) sum *= 2;
    for (; k < 0; k++) sum *= 0.5;
    return sum;
}

static double d_log(double x)                /* x > 0 */
{
    int e = 0;
    while (x >= 2) { x *= 0.5; e++; }
    while (x < 1)  { x *= 2;   e--; }
    if (x > 1.41421356237309504880) {
        x *= 0.5;
        e++;
    }
    double z = (x - 1) / (x + 1), z2 = z * z, term = z, sum = 0;
    for (int n = 1; n < 41; n += 2) {
        sum += term / n;
        term *= z2;
    }
    return 2 * sum + e * LN2;
}

static double d_sqrt(double x)               /* x >= 0 */
{
    if (x == 0)
        return 0;
    double t = x, y = 1;
    while (t >= 4) { t *= 0.25; y *= 2; }
    while (t < 1)  { t *= 4;    y *= 0.5; }
    y *= (1 + t) / 2;                        /* rough guess */
    for (int i = 0; i < 8; i++)
        y = (y + x / y) / 2;
    return y;
}

static double sin_kernel(double x)           /* |x| <= pi/4 */
{
    double x2 = x * x, term = x, sum = x;
    for (int n = 3; n < 22; n += 2) {
        term *= -x2 / ((n - 1) * n);
        sum += term;
    }
    return sum;
}

static double cos_kernel(double x)
{
    double x2 = x * x, term = 1, sum = 1;
    for (int n = 2; n < 22; n += 2) {
        term *= -x2 / ((n - 1) * n);
        sum += term;
    }
    return sum;
}

static double d_sincos(double x, int want_cos)
{
    if (x > 1e17 || x < -1e17)
        return 0;
    double n = d_floor(x / PIO2 + 0.5);
    double rr = (x - n * 1.5707963267341256) - n * 6.077100506506192e-11;
    long long q = ((long long)n + want_cos) & 3;
    switch (q) {
    case 0:  return sin_kernel(rr);
    case 1:  return cos_kernel(rr);
    case 2:  return -sin_kernel(rr);
    default: return -cos_kernel(rr);
    }
}

static double d_atan(double x)
{
    int neg = x < 0, inv = 0, shifted = 0;
    if (neg)
        x = -x;
    if (x > 1) {
        x = 1 / x;
        inv = 1;
    }
    if (x > 0.26794919243112270647) {        /* tan(pi/12) */
        x = (x * SQRT3 - 1) / (x + SQRT3);
        shifted = 1;
    }
    double x2 = x * x, term = x, sum = 0;
    for (int n = 1; n < 61; n += 2) {
        sum += term / n;
        term *= -x2;
    }
    if (shifted)
        sum += PI / 6;
    if (inv)
        sum = PIO2 - sum;
    return neg ? -sum : sum;
}

int fp_sqr(fp_t *r, const fp_t *a)
{
    double x = to_double(a);
    if (x < 0)
        return FP_ERR_VALUE;
    return from_double(r, d_sqrt(x));
}

int fp_exp(fp_t *r, const fp_t *a)
{
    double x = to_double(a);
    if (x > 225.6)
        return FP_ERR_FP;
    if (x < -227)
        x = -227;
    return from_double(r, d_exp(x));
}

int fp_log(fp_t *r, const fp_t *a)
{
    double x = to_double(a);
    if (x <= 0)
        return FP_ERR_VALUE;
    return from_double(r, d_log(x));
}

int fp_clog(fp_t *r, const fp_t *a)
{
    double x = to_double(a);
    if (x <= 0)
        return FP_ERR_VALUE;
    return from_double(r, d_log(x) / LN10);
}

int fp_sin(fp_t *r, const fp_t *a, int degrees)
{
    double x = to_double(a);
    return from_double(r, d_sincos(degrees ? x * (PI / 180) : x, 0));
}

int fp_cos(fp_t *r, const fp_t *a, int degrees)
{
    double x = to_double(a);
    return from_double(r, d_sincos(degrees ? x * (PI / 180) : x, 1));
}

int fp_atn(fp_t *r, const fp_t *a, int degrees)
{
    double v = d_atan(to_double(a));
    return from_double(r, degrees ? v * (180 / PI) : v);
}

int fp_pow(fp_t *r, const fp_t *a, const fp_t *b)
{
    double x = to_double(a), y = to_double(b);
    if (x == 0) {
        if (y < 0)
            return FP_ERR_FP;
        if (y == 0)
            fp_from_uint(r, 1);
        else
            fp_zero(r);
        return 0;
    }
    if (y == d_floor(y) && y <= 1e6 && y >= -1e6) {
        long long n = (long long)(y < 0 ? -y : y);
        double result = 1, base = x;
        double big = y < 0 ? 1e150 : 1e99;      /* x^-y that is too big just underflows */
        for (; n; n >>= 1) {
            if (n & 1)
                result *= base;
            base *= base;
            if (result > big || result < -big) {
                if (y < 0) {
                    fp_zero(r);
                    return 0;
                }
                return FP_ERR_FP;
            }
            if (base > big || base < -big)
                base = big * (base < 0 ? -1 : 1);
        }
        return from_double(r, y < 0 ? 1 / result : result);
    }
    if (x < 0)
        return FP_ERR_VALUE;
    double l = y * d_log(x);
    if (l > 225.6)
        return FP_ERR_FP;
    return from_double(r, l < -227 ? 0 : d_exp(l));
}

/* RND: 0 <= x < 1, ten random BCD digits, like Atari BASIC. */
void fp_rnd(fp_t *r, uint8_t (*random_byte)(void))
{
    unpacked u = { 0, -1, 0 };
    for (int i = 0; i < 5; i++) {
        unsigned v;
        do
            v = random_byte();
        while ((v & 0x0F) > 9 || (v >> 4) > 9);   /* only valid BCD pairs */
        u.m = u.m * 100 + (uint64_t)bcd2bin((uint8_t)v);
    }
    pack(r, &u);
}
