/* bexpr.c - evaluating expressions straight from the tokens.
 *
 * Precedence, highest first, as in Atari BASIC:
 *   ( )   string comparisons   unary -   ^   * /   + -
 *   numeric comparisons   NOT   AND   OR
 * (so -2^2 is 4 and NOT A=B means NOT (A=B)). Comparisons give 1 or 0.
 */
#include "basic.h"
#include "atari.h"
#include "arch.h"
#include "cpu6502.h"
#include "machine.h"
#include "memmap.h"
#include "lib.h"

uint16_t tp;
int deg_mode;

/* STR$ and CHR$ results live in BASIC's scratch area at $0480. */
#define TEMP_BASE 0x0480
#define MAX_USR_ARGS 32
static unsigned temp_next;

void expr_reset_temps(void)
{
    temp_next = 0;
}

static uint16_t temp_alloc(unsigned n)
{
    if (temp_next + n > 256)
        temp_next = 0;
    uint16_t a = (uint16_t)(TEMP_BASE + temp_next);
    temp_next += n;
    return a;
}

void expect(int token)
{
    if (vmem[tp] != token)
        basic_throw(E_GARBAGE);
    tp++;
}

fp_t fp_load(uint16_t a)
{
    fp_t r;
    memcpy(r.b, vmem + a, 6);
    return r;
}

void fp_store(uint16_t a, const fp_t *v)
{
    memcpy(vmem + a, v->b, 6);
}

static void check(int err)
{
    if (err)
        basic_throw(err);
}

static fp_t truth(int b)
{
    fp_t r;
    fp_from_uint(&r, b ? 1 : 0);
    return r;
}

int token_starts_string(void)
{
    int t = vmem[tp];
    if (t == T_STR || t == F_STR || t == F_CHR)
        return 1;
    return t >= 0x80 && (vmem[var_entry(t & 0x7F)] & 0xC0) == 0x80;
}

unsigned eval_int(void)
{
    fp_t v = eval_num();
    unsigned u;
    basic_cost(C_FPI, 1);
    if (fp_fpi(&v, &u))
        basic_throw(E_VALUE);
    return u;
}

/* Address of a numeric variable's value, or of an array element. */
uint16_t eval_numvar_addr(int *is_array)
{
    int var = vmem[tp] & 0x7F;
    tp++;
    uint16_t e = var_entry(var);
    if (is_array)
        *is_array = 0;
    basic_cost(C_VAR, 1);
    if (!(vmem[e] & 0x40))
        return (uint16_t)(e + 2);
    if (!(vmem[e] & 1))
        basic_throw(E_DIM);
    basic_cost(C_INDEX, 1);
    tp++;                                   /* the '(' */
    unsigned i = eval_int(), j = 0;
    if (vmem[tp] == T_ACOMMA) {
        tp++;
        j = eval_int();
    }
    expect(T_RPAR);
    unsigned d1 = peekw((uint16_t)(e + 4)), d2 = peekw((uint16_t)(e + 6));
    if (i >= d1 || j >= d2)
        basic_throw(E_DIM);
    if (is_array)
        *is_array = 1;
    return (uint16_t)(bptr(STARP) + peekw((uint16_t)(e + 2)) + 6 * (i * d2 + j));
}

bstr_t eval_str(void)
{
    bstr_t s = { 0, 0, 0 };
    int t = vmem[tp];
    if (t == T_STR) {
        s.len = vmem[tp + 1];
        s.addr = (uint16_t)(tp + 2);
        basic_cost(C_CONST, 1);
        tp = (uint16_t)(tp + 2 + s.len);
        return s;
    }
    if (t == F_STR || t == F_CHR) {
        tp++;
        expect(T_FLPAR);
        if (t == F_STR) {
            fp_t v = eval_num();
            char buf[16];
            int n = fp_format(&v, buf);
            basic_cost(C_FASC, 1);
            s.addr = temp_alloc((unsigned)n);
            memcpy(vmem + s.addr, buf, (size_t)n);
            s.len = (uint16_t)n;
        } else {
            unsigned c = eval_int();
            if (c > 255)
                basic_throw(E_VALUE);
            basic_cost(C_FUNC, 1);
            s.addr = temp_alloc(1);
            vmem[s.addr] = (uint8_t)c;
            s.len = 1;
        }
        expect(T_RPAR);
        s.temp = 1;
        return s;
    }
    if (t < 0x80)
        basic_throw(E_GARBAGE);
    tp++;
    uint16_t e = var_entry(t & 0x7F);
    if ((vmem[e] & 0xC0) != 0x80)
        basic_throw(E_GARBAGE);
    if (!(vmem[e] & 1))
        basic_throw(E_DIM);
    uint16_t base = (uint16_t)(bptr(STARP) + peekw((uint16_t)(e + 2)));
    unsigned len = peekw((uint16_t)(e + 4));
    basic_cost(C_VAR, 1);
    s.addr = base;
    s.len = (uint16_t)len;
    if (vmem[tp] == T_SLPAR) {             /* A$(i) or A$(i,j) */
        tp++;
        unsigned i = eval_int(), j = len;
        int two = 0;
        if (vmem[tp] == T_ACOMMA) {
            tp++;
            j = eval_int();
            two = 1;
        }
        expect(T_RPAR);
        if (i == 0 || j > len || (two ? i > j : i > len + 1))
            basic_throw(E_STRLEN);
        basic_cost(C_STRING, 1);
        s.addr = (uint16_t)(base + i - 1);
        s.len = (uint16_t)(j + 1 - i);
    }
    return s;
}

static int str_compare(const bstr_t *a, const bstr_t *b)
{
    unsigned n = a->len < b->len ? a->len : b->len;
    basic_cost(C_STRING, 1);
    for (unsigned i = 0; i < n; i++) {
        basic_cost(C_STRBYTE, 1);
        uint8_t x = vmem[a->addr + i], y = vmem[b->addr + i];
        if (x != y)
            return x < y ? -1 : 1;
    }
    return (a->len > b->len) - (a->len < b->len);
}

static fp_t expr_or(void);

static fp_t function(int f)
{
    tp++;
    expect(T_FLPAR);
    fp_t r;
    if (f == F_ASC || f == F_VAL || f == F_LEN || f == F_ADR) {
        bstr_t s = eval_str();
        expect(T_RPAR);
        basic_cost(C_FUNC, 1);
        switch (f) {
        case F_ASC:
            if (!s.len)
                basic_throw(E_STRLEN);
            fp_from_uint(&r, vmem[s.addr]);
            break;
        case F_VAL: {
            int p = 0;
            basic_cost(C_AFP, 1);
            if (fp_parse(vmem + s.addr, s.len, &p, &r, 1) != 0)
                basic_throw(E_BADSTR);
            break;
        }
        case F_LEN:
            fp_from_uint(&r, s.len);
            break;
        default:
            fp_from_uint(&r, s.addr);
            break;
        }
        return r;
    }
    if (f == F_USR) {
        unsigned addr = eval_int(), v[MAX_USR_ARGS];
        int k = 0;
        while (vmem[tp] == T_COMMA) {
            tp++;
            unsigned x = eval_int();
            if (k == MAX_USR_ARGS)
                basic_throw(E_STACK);
            v[k++] = x;
        }
        expect(T_RPAR);
        /* the routine pulls the count, then each argument's high and low
         * byte, first to last, and RTS */
        uint8_t stack[2 * MAX_USR_ARGS + 1];
        int n = 0;
        for (int i = k - 1; i >= 0; i--) {
            stack[n++] = (uint8_t)v[i];
            stack[n++] = (uint8_t)(v[i] >> 8);
        }
        stack[n++] = (uint8_t)k;
        cpu.p &= (uint8_t)~FLAG_D;
        machine_call_with((uint16_t)addr, stack, n);
        basic_cost(C_FUNC, 1);
        fp_from_uint(&r, peekw(FR0));
        return r;
    }

    fp_t a = expr_or();
    expect(T_RPAR);
    unsigned n;
    static const uint8_t fcost[F_LAST + 1] = {
        [F_ATN] = C_ATN, [F_COS] = C_SIN, [F_SIN] = C_SIN, [F_EXP] = C_EXP,
        [F_LOG] = C_LOG, [F_CLOG] = C_LOG, [F_SQR] = C_SQR, [F_INT] = C_INT,
        [F_RND] = C_RND,
    };
    basic_cost(fcost[f] ? fcost[f] : C_FUNC, 1);
    switch (f) {
    case F_ATN:  check(fp_atn(&r, &a, deg_mode)); break;
    case F_COS:  check(fp_cos(&r, &a, deg_mode)); break;
    case F_SIN:  check(fp_sin(&r, &a, deg_mode)); break;
    case F_EXP:  check(fp_exp(&r, &a) ? E_VALUE : 0); break;    /* a function: too big is error 3 */
    case F_LOG:  check(fp_log(&r, &a)); break;
    case F_CLOG: check(fp_clog(&r, &a)); break;
    case F_SQR:  check(fp_sqr(&r, &a)); break;
    case F_INT:  check(fp_int(&r, &a)); break;
    case F_ABS:  fp_abs(&r, &a); break;
    case F_SGN:  fp_from_int(&r, fp_sgn(&a)); break;
    case F_RND:  fp_rnd(&r, atari_random); break;
    case F_FRE:  fp_from_uint(&r, (uint16_t)(peekw(MEMTOP) - bptr(BMEMTOP))); break;
    case F_PEEK:
        if (fp_fpi(&a, &n))
            basic_throw(E_VALUE);
        fp_from_uint(&r, bus_read((uint16_t)n));
        break;
    default: {                              /* PADDLE, STICK, PTRIG, STRIG */
        static const uint16_t base[] = { PADDL0, STICK0, PTRIG0, STRIG0 };
        static const unsigned count[] = { 8, 4, 8, 4 };
        int k = f - F_PADDLE;
        if (fp_fpi(&a, &n) || n >= count[k])
            basic_throw(E_VALUE);
        fp_from_uint(&r, vmem[base[k] + n]);
        break;
    }
    }
    return r;
}

static fp_t primary(void)
{
    int t = vmem[tp];
    fp_t r;
    if (t == T_NUM) {
        r = fp_load((uint16_t)(tp + 1));
        tp = (uint16_t)(tp + 7);
        basic_cost(C_CONST, 1);
        return r;
    }
    if (t == T_LPAR) {
        tp++;
        r = expr_or();
        expect(T_RPAR);
        return r;
    }
    if (token_starts_string()) {            /* A$ < B$ */
        bstr_t a = eval_str();
        int op = vmem[tp];
        if (op < T_SLE || op > T_SEQ)
            basic_throw(E_GARBAGE);
        tp++;
        bstr_t b = eval_str();
        int c = str_compare(&a, &b);
        switch (op) {
        case T_SLE: return truth(c <= 0);
        case T_SNE: return truth(c != 0);
        case T_SGE: return truth(c >= 0);
        case T_SLT: return truth(c < 0);
        case T_SGT: return truth(c > 0);
        default:    return truth(c == 0);
        }
    }
    if (t >= 0x80)
        return fp_load(eval_numvar_addr(0));
    if (t >= F_STR && t <= F_LAST)
        return function(t);
    basic_throw(E_GARBAGE);
}

static fp_t expr_not(void);

static fp_t expr_unary(void)
{
    int t = vmem[tp];
    if (t == T_UMINUS) {
        tp++;
        fp_t v = expr_unary(), r;
        fp_neg(&r, &v);
        basic_cost(C_NEG, 1);
        return r;
    }
    if (t == T_UPLUS) {
        tp++;
        return expr_unary();
    }
    if (t == T_NOT) {                       /* e.g. A=NOT B */
        tp++;
        fp_t v = expr_not();
        basic_cost(C_LOGIC, 1);
        return truth(fp_is_zero(&v));
    }
    return primary();
}

static fp_t expr_pow(void)
{
    fp_t a = expr_unary();
    while (vmem[tp] == T_POW) {
        tp++;
        fp_t b = expr_unary();
        basic_cost(C_POW, 1);
        check(fp_pow(&a, &a, &b));
    }
    return a;
}

static fp_t expr_mul(void)
{
    fp_t a = expr_pow();
    for (;;) {
        int t = vmem[tp];
        if (t != T_MUL && t != T_DIV)
            return a;
        tp++;
        fp_t b = expr_pow();
        basic_cost(t == T_MUL ? C_MUL : C_DIV, 1);
        check(t == T_MUL ? fp_mul(&a, &a, &b) : fp_div(&a, &a, &b));
    }
}

static fp_t expr_add(void)
{
    fp_t a = expr_mul();
    for (;;) {
        int t = vmem[tp];
        if (t != T_ADD && t != T_SUB)
            return a;
        tp++;
        fp_t b = expr_mul();
        basic_cost(C_ADD, 1);
        check(t == T_ADD ? fp_add(&a, &a, &b) : fp_sub(&a, &a, &b));
    }
}

static fp_t expr_rel(void)
{
    fp_t a = expr_add();
    for (;;) {
        int t = vmem[tp];
        if (t < T_LE || t > T_EQ)
            return a;
        tp++;
        fp_t b = expr_add();
        int c = fp_cmp(&a, &b);
        basic_cost(C_CMP, 1);
        switch (t) {
        case T_LE: a = truth(c <= 0); break;
        case T_NE: a = truth(c != 0); break;
        case T_GE: a = truth(c >= 0); break;
        case T_LT: a = truth(c < 0); break;
        case T_GT: a = truth(c > 0); break;
        default:   a = truth(c == 0); break;
        }
    }
}

static fp_t expr_not(void)
{
    if (vmem[tp] == T_NOT) {
        tp++;
        fp_t v = expr_not();
        basic_cost(C_LOGIC, 1);
        return truth(fp_is_zero(&v));
    }
    return expr_rel();
}

static fp_t expr_and(void)
{
    fp_t a = expr_not();
    while (vmem[tp] == T_AND) {
        tp++;
        fp_t b = expr_not();
        basic_cost(C_LOGIC, 1);
        a = truth(!fp_is_zero(&a) && !fp_is_zero(&b));
    }
    return a;
}

static fp_t expr_or(void)
{
    fp_t a = expr_and();
    while (vmem[tp] == T_OR) {
        tp++;
        fp_t b = expr_and();
        basic_cost(C_LOGIC, 1);
        a = truth(!fp_is_zero(&a) || !fp_is_zero(&b));
    }
    return a;
}

fp_t eval_num(void)
{
    return expr_or();
}

/* A PRINT item: a string, or a number (which may be a string comparison). */
int eval_any(fp_t *num, bstr_t *str)
{
    if (token_starts_string()) {
        uint16_t save = tp;
        bstr_t s = eval_str();
        if (vmem[tp] < T_SLE || vmem[tp] > T_SEQ) {
            *str = s;
            return 1;
        }
        tp = save;
    }
    *num = eval_num();
    return 0;
}
