/* fptest.c - checks kernel/fp.c against outputs an Atari would print.
 * Build and run: make fptest */
#include <stdio.h>
#include <string.h>
#include "fp.h"

static int failures, checks;

static fp_t num(const char *s)
{
    fp_t r;
    int pos = 0;
    if (fp_parse((const uint8_t *)s, (int)strlen(s), &pos, &r, 1) != 0)
        printf("parse failed: %s\n", s);
    return r;
}

static void expect(const char *what, const fp_t *v, int err, const char *want)
{
    char buf[32];
    checks++;
    if (err)
        snprintf(buf, sizeof buf, "ERROR %d", err);
    else
        fp_format(v, buf);
    if (strcmp(buf, want)) {
        printf("FAIL %-24s got %-16s want %s\n", what, buf, want);
        failures++;
    }
}

typedef int (*op2)(fp_t *, const fp_t *, const fp_t *);
static void bin(const char *a, const char *op, const char *b, const char *want)
{
    fp_t x = num(a), y = num(b), r;
    op2 f = op[0] == '+' ? fp_add : op[0] == '-' ? fp_sub : op[0] == '*' ? fp_mul
          : op[0] == '/' ? fp_div : fp_pow;
    char what[64];
    snprintf(what, sizeof what, "%s%s%s", a, op, b);
    int e = f(&r, &x, &y);
    expect(what, &r, e, want);
}

typedef int (*op1)(fp_t *, const fp_t *);
static void fn(const char *name, op1 f, const char *a, const char *want)
{
    fp_t x = num(a), r;
    char what[64];
    snprintf(what, sizeof what, "%s(%s)", name, a);
    int e = f(&r, &x);
    expect(what, &r, e, want);
}

static int sin_rad(fp_t *r, const fp_t *a) { return fp_sin(r, a, 0); }
static int cos_deg(fp_t *r, const fp_t *a) { return fp_cos(r, a, 1); }
static int atn_rad(fp_t *r, const fp_t *a) { return fp_atn(r, a, 0); }

int main(void)
{
    /* FASC formatting */
    const char *fmt[][2] = {
        { "0", "0" }, { "1", "1" }, { "-0.5", "-0.5" }, { "0.01", "0.01" },
        { "0.001", "1.0E-03" }, { "0.0001", "1E-04" }, { "1E10", "1E+10" },
        { "1E11", "1.0E+11" }, { "1234567890", "1234567890" },
        { "123456789012", "1.23456789E+11" }, { "99.999", "99.999" },
        { "3.14159265358979", "3.14159265" }, { "1E97", "1.0E+97" },
        { "9.99999999E97", "9.99999999E+97" }, { "1E-98", "1E-98" },
        { ".5", "0.5" }, { "100", "100" }, { "65535", "65535" },
    };
    for (unsigned i = 0; i < sizeof fmt / sizeof fmt[0]; i++) {
        fp_t v = num(fmt[i][0]);
        expect(fmt[i][0], &v, 0, fmt[i][1]);
    }

    bin("1", "/", "3", "0.3333333333");
    bin("2", "/", "3", "0.6666666666");
    bin("0.3333333333", "*", "3", "0.9999999999");
    bin("7", "/", "2", "3.5");
    bin("10", "/", "3", "3.33333333");
    bin("2", "+", "2", "4");
    bin("0.1", "+", "0.2", "0.3");
    bin("100", "-", "0.001", "99.999");
    bin("1", "-", "1E-9", "1");
    bin("1", "-", "1", "0");
    bin("5", "-", "7", "-2");
    bin("-3", "*", "-4", "12");
    bin("1E50", "*", "1E50", "ERROR 11");
    bin("1", "/", "0", "ERROR 11");
    bin("1E-50", "*", "1E-50", "0");
    bin("2", "^", "10", "1024");
    bin("2", "^", "0.5", "1.41421356");
    bin("-2", "^", "3", "-8");
    bin("-2", "^", "0.5", "ERROR 3");
    bin("123456789", "*", "1000", "1.23456789E+11");

    fn("SQR", fp_sqr, "2", "1.41421356");
    fn("SQR", fp_sqr, "16", "4");
    fn("SQR", fp_sqr, "-1", "ERROR 3");
    fn("INT", fp_int, "3.7", "3");
    fn("INT", fp_int, "-1.5", "-2");
    fn("INT", fp_int, "-0.5", "-1");
    fn("INT", fp_int, "123456.999", "123456");
    fn("EXP", fp_exp, "1", "2.71828183");
    fn("LOG", fp_log, "10", "2.30258509");
    fn("LOG", fp_log, "0", "ERROR 3");
    fn("CLOG", fp_clog, "1000", "3");
    fn("SIN", sin_rad, "1", "0.8414709848");
    fn("COS", cos_deg, "60", "0.5");
    fn("ATN", atn_rad, "1", "0.7853981634");

    unsigned u;
    fp_t v = num("2.5");
    checks++;
    if (fp_fpi(&v, &u) || u != 3) { printf("FAIL FPI(2.5) = %u\n", u); failures++; }
    v = num("65535.5");
    checks++;
    if (fp_fpi(&v, &u) != -1) { printf("FAIL FPI(65535.5) should fail\n"); failures++; }
    v = num("-1");
    checks++;
    if (fp_fpi(&v, &u) != -1) { printf("FAIL FPI(-1) should fail\n"); failures++; }

    printf("fptest: %d checks, %d failed\n", checks, failures);
    return failures != 0;
}
