/* shell.c - the READY prompt.
 *
 * A small direct-mode interpreter in the spirit of Atari BASIC (with a
 * few Turbo-BASIC XL extras like $hex numbers, DPOKE and CLS). Numbers
 * are 32-bit integers for now. Statements can be chained with ':'.
 *
 * Like Atari BASIC, a line is first checked for syntax errors and only
 * then executed: we run the parser twice, first with `dry` set (nothing
 * happens, only syntax is checked) and then for real.
 *
 * Adding a command: add it to the enum and keywords[] (keep Atari's
 * order - abbreviations like "SE." pick the FIRST keyword that matches),
 * then handle it in statement().
 */
#include "shell.h"
#include "arch.h"
#include "editor.h"
#include "lib.h"
#include "memmap.h"
#include "sound.h"

#define LINE_MAX 128     /* a logical line is at most 3 rows = 120 characters */
#define END     (-1)

typedef struct {
    const uint8_t *s;
    int len, pos;
    int err;        /* 0 = ok, 1 = syntax error, otherwise an Atari error number */
    int errpos;
    int dry;        /* 1 = only check syntax, change nothing */
} parser_t;

/* Atari BASIC error numbers we use */
#define ERR_SYNTAX   1
#define ERR_VALUE    3      /* value out of range */
#define ERR_DIVZERO  11     /* Atari: "floating point overflow" */
#define ERR_NOT_IMPL 146    /* "function not implemented" */

enum { K_REM, K_END, K_POKE, K_PRINT, K_GRAPHICS, K_SETCOLOR, K_SOUND,
       K_CLS, K_DPOKE, K_COLD, K_HELP, K_COUNT };
static const char *const keywords[K_COUNT] = {
    "REM", "END", "POKE", "PRINT", "GRAPHICS", "SETCOLOR", "SOUND",
    "CLS", "DPOKE", "COLD", "HELP",
};

/* ---- little parsing helpers ------------------------------------------- */

static int at(parser_t *p)          { return p->pos < p->len ? p->s[p->pos] : END; }
static int is_digit(int c)          { return c >= '0' && c <= '9'; }
static int is_upper(int c)          { return c >= 'A' && c <= 'Z'; }
static void skip(parser_t *p)       { while (at(p) == ' ') p->pos++; }
static int look(parser_t *p)        { skip(p); return at(p); }

static void error_at(parser_t *p, int code)
{
    if (!p->err) {
        p->err = code;
        p->errpos = p->pos;
    }
}
static void syntax(parser_t *p)     { error_at(p, ERR_SYNTAX); }

static int accept(parser_t *p, int c)
{
    if (look(p) != c)
        return 0;
    p->pos++;
    return 1;
}

static void expect(parser_t *p, int c)
{
    if (!accept(p, c))
        syntax(p);
}

static int accept_word(parser_t *p, const char *w)
{
    int n = (int)strlen(w);
    skip(p);
    if (p->pos + n > p->len || memcmp(p->s + p->pos, w, n) != 0)
        return 0;
    p->pos += n;
    return 1;
}

/* Read a run of letters into w (max 15). Returns its length. */
static int read_word(parser_t *p, char *w)
{
    int n = 0;
    skip(p);
    while (is_upper(at(p))) {
        if (n < 15)
            w[n] = (char)at(p);
        n++;
        p->pos++;
    }
    w[n < 15 ? n : 15] = 0;
    return n;
}

/* ---- expressions --------------------------------------------------------
 * Precedence, lowest first (as in Atari BASIC):
 *   OR, AND, NOT, relations (= <> < > <= >=), + -, * /, ^, unary -
 */
static int32_t expr(parser_t *p);

static uint32_t rng_state;

static int32_t number(parser_t *p)
{
    uint32_t v = 0;
    if (at(p) == '$') {                 /* Turbo-BASIC style hex: $9C40 */
        int digits = 0;
        p->pos++;
        for (;; p->pos++, digits++) {
            int c = at(p);
            if (is_digit(c))                v = v * 16 + (uint32_t)(c - '0');
            else if (c >= 'A' && c <= 'F')  v = v * 16 + (uint32_t)(c - 'A' + 10);
            else break;
        }
        if (!digits)
            syntax(p);
        return (int32_t)v;
    }
    while (is_digit(at(p)))
        v = v * 10 + (uint32_t)(at(p) - '0'), p->pos++;
    return (int32_t)v;
}

static int32_t function(parser_t *p, const char *name)
{
    expect(p, '(');
    if (!strcmp(name, "ASC")) {         /* ASC("A") = 65 */
        expect(p, '"');
        int c = at(p);
        if (p->err || c == END || c == '"') {
            syntax(p);
            return 0;
        }
        while (at(p) != END && at(p) != '"')
            p->pos++;
        expect(p, '"');
        expect(p, ')');
        return c;
    }

    int32_t a = expr(p);
    expect(p, ')');
    if (p->err || p->dry)
        return 0;

    if (!strcmp(name, "PEEK") || !strcmp(name, "DPEEK")) {
        if (a < 0 || a > 65535) {
            error_at(p, ERR_VALUE);
            return 0;
        }
        return name[0] == 'D' ? peek((uint32_t)a) + 256 * peek((uint32_t)a + 1)
                              : peek((uint32_t)a);
    }
    if (!strcmp(name, "FRE"))
        return (int32_t)mem_free_bytes();
    if (!strcmp(name, "ABS"))
        return a < 0 ? (int32_t)(0u - (uint32_t)a) : a;
    /* RAND */
    if (!rng_state)
        rng_state = timer_ticks() | 1;
    rng_state = rng_state * 1103515245u + 12345u;
    return a > 0 ? (int32_t)((rng_state >> 8) % (uint32_t)a) : 0;
}

static int32_t primary(parser_t *p)
{
    int c = look(p);
    if (c == '(') {
        p->pos++;
        int32_t v = expr(p);
        expect(p, ')');
        return v;
    }
    if (is_digit(c) || c == '$')
        return number(p);
    if (is_upper(c)) {
        static const char *const names[] = { "PEEK", "DPEEK", "FRE", "ABS", "ASC", "RAND" };
        int start = p->pos;
        char w[16];
        read_word(p, w);
        for (unsigned i = 0; i < sizeof names / sizeof names[0]; i++)
            if (!strcmp(w, names[i]))
                return function(p, names[i]);
        p->pos = start;                 /* no variables yet */
    }
    syntax(p);
    return 0;
}

static int32_t unary(parser_t *p)
{
    if (accept(p, '-'))
        return (int32_t)(0u - (uint32_t)unary(p));
    if (accept(p, '+'))
        return unary(p);
    return primary(p);
}

static int32_t ipow(int32_t base, int32_t exp)
{
    uint32_t result = 1, b = (uint32_t)base;
    if (exp < 0)
        return 0;
    for (; exp; exp >>= 1, b *= b)
        if (exp & 1)
            result *= b;
    return (int32_t)result;
}

static int32_t power(parser_t *p)
{
    int32_t a = unary(p);
    while (!p->err && accept(p, '^'))
        a = ipow(a, unary(p));
    return a;
}

static int32_t term(parser_t *p)
{
    int32_t a = power(p);
    while (!p->err) {
        if (accept(p, '*')) {
            a = (int32_t)((uint32_t)a * (uint32_t)power(p));
        } else if (accept(p, '/')) {
            int32_t b = power(p);
            if (b == 0) {
                if (!p->dry)
                    error_at(p, ERR_DIVZERO);
                a = 0;
            } else if (b == -1) {
                a = (int32_t)(0u - (uint32_t)a);   /* INT_MIN / -1 would crash the CPU */
            } else {
                a /= b;
            }
        } else {
            break;
        }
    }
    return a;
}

static int32_t sum(parser_t *p)
{
    int32_t a = term(p);
    while (!p->err) {
        if (accept(p, '+'))
            a = (int32_t)((uint32_t)a + (uint32_t)term(p));
        else if (accept(p, '-'))
            a = (int32_t)((uint32_t)a - (uint32_t)term(p));
        else
            break;
    }
    return a;
}

static int32_t relation(parser_t *p)
{
    int32_t a = sum(p);
    while (!p->err) {
        if      (accept_word(p, "<=")) a = a <= sum(p);
        else if (accept_word(p, ">=")) a = a >= sum(p);
        else if (accept_word(p, "<>")) a = a != sum(p);
        else if (accept(p, '<'))       a = a <  sum(p);
        else if (accept(p, '>'))       a = a >  sum(p);
        else if (accept(p, '='))       a = a == sum(p);
        else break;
    }
    return a;
}

static int32_t not_expr(parser_t *p)
{
    if (accept_word(p, "NOT"))
        return !not_expr(p);
    return relation(p);
}

static int32_t and_expr(parser_t *p)
{
    int32_t a = not_expr(p);
    while (!p->err && accept_word(p, "AND")) {
        int32_t b = not_expr(p);
        a = a && b;
    }
    return a;
}

static int32_t expr(parser_t *p)
{
    int32_t a = and_expr(p);
    while (!p->err && accept_word(p, "OR")) {
        int32_t b = and_expr(p);
        a = a || b;
    }
    return a;
}

/* Parse "expr, expr, ..." into v[]; check each is within [lo[i], hi[i]]. */
static int args(parser_t *p, int n, int32_t *v, const int32_t *lo, const int32_t *hi)
{
    for (int i = 0; i < n; i++) {
        if (i)
            expect(p, ',');
        v[i] = expr(p);
    }
    if (p->err || p->dry)
        return 0;
    for (int i = 0; i < n; i++)
        if (v[i] < lo[i] || v[i] > hi[i]) {
            error_at(p, ERR_VALUE);
            return 0;
        }
    return 1;
}

/* ---- statements -------------------------------------------------------- */

static void print_int(int32_t v)
{
    char buf[12];
    e_puts(fmt_int(buf, v));
}

static void print_tab(void)               /* ',' in PRINT: next 10-column stop */
{
    int next = (e_column() / 10 + 1) * 10;
    while (e_column() < next) {
        e_putc(' ');
        if (e_column() == 0)
            break;                        /* wrapped to a new line */
    }
}

static void st_print(parser_t *p)
{
    int newline = 1, need_separator = 0;
    while (!p->err) {
        int c = look(p);
        if (c == END || c == ':')
            break;
        if (c == ';' || c == ',') {
            p->pos++;
            if (c == ',' && !p->dry)
                print_tab();
            newline = need_separator = 0;
            continue;
        }
        if (need_separator) {
            syntax(p);
            return;
        }
        need_separator = newline = 1;
        if (c == '"') {
            for (p->pos++; at(p) != END && at(p) != '"'; p->pos++)
                if (!p->dry)
                    e_putc((uint8_t)at(p));
            accept(p, '"');
        } else if (accept_word(p, "CHR$")) {
            expect(p, '(');
            int32_t v = expr(p);
            expect(p, ')');
            if (!p->err && !p->dry)
                e_putc((uint8_t)v);
        } else {
            int32_t v = expr(p);
            if (!p->err && !p->dry)
                print_int(v);
        }
    }
    if (newline && !p->err && !p->dry)
        e_putc(A_EOL);
}

static void st_help(void)
{
    e_puts("COMMANDS (\"PR.\", \"SE.\" etc. work too)\n"
           " PRINT or ?  POKE a,v   DPOKE a,v\n"
           " SETCOLOR reg,hue,lum   GRAPHICS 0\n"
           " SOUND v,pitch,dist,vol END\n"
           " CLS  REM  COLD (reboot)  HELP\n"
           "FUNCTIONS\n"
           " PEEK DPEEK FRE ABS ASC RAND CHR$\n"
           "TRY\n"
           " SETCOLOR 2,3,4     POKE 82,0\n"
           " ? PEEK(20)         POKE 752,1\n"
           " SOUND 0,121,10,8   ? CHR$(125)\n");
}

static int lookup_statement(parser_t *p)
{
    char w[16];
    int start;

    skip(p);
    start = p->pos;
    if (at(p) == '?') {
        p->pos++;
        return K_PRINT;
    }
    int n = read_word(p, w);
    if (n == 0 || n > 15) {
        p->pos = start;
        syntax(p);
        return -1;
    }
    if (at(p) == '.') {                   /* abbreviation: first match wins */
        p->pos++;
        for (int k = 0; k < K_COUNT; k++)
            if (!strncmp(keywords[k], w, n))
                return k;
    } else {                              /* exact, or keyword glued to more: "PRINTX" */
        int best = -1, best_len = 0;
        for (int k = 0; k < K_COUNT; k++) {
            int len = (int)strlen(keywords[k]);
            if (len <= n && len > best_len && !strncmp(keywords[k], w, len))
                best = k, best_len = len;
        }
        if (best >= 0) {
            p->pos = start + best_len;
            return best;
        }
    }
    p->pos = start;
    syntax(p);
    return -1;
}

static void statement(parser_t *p)
{
    int32_t v[4];
    int k = lookup_statement(p);
    if (p->err)
        return;

    switch (k) {
    case K_REM:                           /* a comment: ignore the rest, even ':' */
        p->pos = p->len;
        break;
    case K_PRINT:
        st_print(p);
        break;
    case K_POKE: {
        static const int32_t lo[] = { 0, 0 }, hi[] = { 65535, 255 };
        if (args(p, 2, v, lo, hi))
            poke((uint32_t)v[0], (uint8_t)v[1]);
        break;
    }
    case K_DPOKE: {
        static const int32_t lo[] = { 0, 0 }, hi[] = { 65535, 65535 };
        if (args(p, 2, v, lo, hi)) {
            poke((uint32_t)v[0], (uint8_t)(v[1] & 0xFF));
            poke((uint32_t)v[0] + 1, (uint8_t)(v[1] >> 8));
        }
        break;
    }
    case K_SETCOLOR: {                    /* SETCOLOR 2,0,0 = black background */
        static const int32_t lo[] = { 0, 0, 0 }, hi[] = { 4, 15, 15 };
        if (args(p, 3, v, lo, hi))
            poke(COLOR0 + (uint32_t)v[0], (uint8_t)(v[1] * 16 + (v[2] & 14)));
        break;
    }
    case K_SOUND: {                       /* SOUND voice,pitch,distortion,volume */
        static const int32_t lo[] = { 0, 0, 0, 0 }, hi[] = { 3, 255, 14, 15 };
        if (args(p, 4, v, lo, hi))
            sound_set(v[0], v[1], v[2], v[3]);
        break;
    }
    case K_GRAPHICS: {
        static const int32_t lo[] = { 0 }, hi[] = { 255 };
        if (args(p, 1, v, lo, hi)) {
            if (v[0] & 15)                /* only text mode exists so far */
                error_at(p, ERR_NOT_IMPL);
            else
                e_putc(A_CLEAR);
        }
        break;
    }
    case K_END:
        if (!p->dry)
            sound_off();
        break;
    case K_CLS:
        if (!p->dry)
            e_putc(A_CLEAR);
        break;
    case K_COLD:
        if (!p->dry)
            system_reboot();
        break;
    case K_HELP:
        if (!p->dry)
            st_help();
        break;
    }
}

static int run_line(parser_t *p)
{
    for (;;) {
        statement(p);
        if (p->err)
            return p->err;
        if (accept(p, ':')) {
            if (look(p) == END)
                return 0;
            continue;
        }
        if (look(p) == END)
            return 0;
        syntax(p);
        return p->err;
    }
}

/* Atari style: "ERROR-" and the line again, with the bad spot in inverse. */
static void show_syntax_error(const uint8_t *line, int len, int errpos)
{
    e_puts("ERROR-  ");
    for (int i = 0; i < len; i++)
        e_putglyph(i == errpos ? (uint8_t)(line[i] ^ 0x80) : line[i]);
    if (errpos >= len)
        e_putglyph(' ' | 0x80);
    e_putc(A_EOL);
}

static void exec_line(const uint8_t *line, int len)
{
    uint8_t work[LINE_MAX];
    int in_string = 0;

    for (int i = 0; i < len; i++) {       /* upper-case everything outside "..." */
        uint8_t c = line[i];
        if (c == '"')
            in_string = !in_string;
        work[i] = (!in_string && c >= 'a' && c <= 'z') ? (uint8_t)(c - 32) : c;
    }

    parser_t check = { work, len, 0, 0, 0, 1 };
    if (run_line(&check) == ERR_SYNTAX) {
        show_syntax_error(line, len, check.errpos);
        return;
    }

    parser_t run = { work, len, 0, 0, 0, 0 };
    int err = run_line(&run);
    if (err == ERR_SYNTAX) {
        show_syntax_error(line, len, run.errpos);
        return;
    }
    if (err) {
        e_puts("ERROR-  ");
        print_int(err);
        e_putc(A_EOL);
    }
    if (!e_at_home())
        e_putc(A_EOL);
    e_puts("READY\n");
}

void shell_run(void)
{
    uint8_t line[LINE_MAX];

    e_puts(OS_NAME "   32-BIT   TYPE HELP\n\nREADY\n");
    for (;;) {
        int len = e_getline(line, 120);
        if (len > 0)
            exec_line(line, len);
    }
}
