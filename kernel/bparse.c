/* bparse.c - the tokenizer: a typed line -> Atari BASIC tokens.
 *
 * Like Atari BASIC it works top-down with backtracking and writes the
 * tokens into the 256-byte buffer at LOMEM. A line is stored as
 *   [line# lo][line# hi][line length] then per statement
 *   [offset of next statement][statement token][expression tokens][$14 or $16]
 * Keywords must be in capitals and can be abbreviated with a '.', where
 * the first statement in table order wins ("PR." = PRINT, "P." = POINT).
 * Variables are created as soon as they are seen - even if the line then
 * turns out to have a syntax error, which is an Atari BASIC quirk too.
 */
#include "basic.h"
#include "atari.h"
#include "lib.h"

static const uint8_t *in;
static int inlen, pos, maxpos;
static uint8_t *out;
static int outn;

typedef struct { int pos, outn; } mark_t;
static mark_t mark(void)      { mark_t m = { pos, outn }; return m; }
static void back(mark_t m)    { pos = m.pos; outn = m.outn; }

static int at(void)           { return pos < inlen ? in[pos] : -1; }
static int is_upper(int c)    { return c >= 'A' && c <= 'Z'; }
static int is_digit(int c)    { return c >= '0' && c <= '9'; }
static void reach(void)       { if (pos > maxpos) maxpos = pos; }

static void skip(void)
{
    while (pos < inlen && in[pos] == ' ')
        pos++;
}

static void emit(int b)
{
    if (outn >= 255)
        basic_throw(E_TOOLONG);
    out[outn++] = (uint8_t)b;
}

static int ch(int c)
{
    skip();
    if (at() != c)
        return 0;
    pos++;
    reach();
    return 1;
}

static int word(const char *w)
{
    skip();
    int n = (int)strlen(w);
    if (pos + n > inlen || memcmp(in + pos, w, (size_t)n) != 0)
        return 0;
    pos += n;
    reach();
    return 1;
}

static int at_end(void)
{
    skip();
    return pos >= inlen || in[pos] == ':';
}

static int ident(uint8_t *name)
{
    skip();
    if (!is_upper(at()))
        return 0;
    int n = 0;
    while (pos < inlen && (is_upper(in[pos]) || is_digit(in[pos]))) {
        if (n < 100)
            name[n++] = in[pos];
        pos++;
    }
    reach();
    return n;
}

static void emit_var(const uint8_t *name, int n)
{
    int index = var_find(name, n);
    if (index < 0)
        index = var_add(name, n);
    emit(0x80 | index);
}

/* ---- expressions ---------------------------------------------------------- */

static int aexp(void);
static int sexp(void);

static int number(void)
{
    skip();
    if (!is_digit(at()) && at() != '.')
        return 0;
    int p = pos;
    fp_t v;
    if (fp_parse(in, inlen, &p, &v, 0) != 0)
        return 0;
    pos = p;
    reach();
    emit(T_NUM);
    for (int i = 0; i < 6; i++)
        emit(v.b[i]);
    return 1;
}

static int string_constant(void)
{
    skip();
    if (at() != '"')
        return 0;
    int start = ++pos;
    while (pos < inlen && in[pos] != '"')
        pos++;
    int n = pos - start;
    if (pos < inlen)
        pos++;
    reach();
    emit(T_STR);
    emit(n);
    for (int i = 0; i < n; i++)
        emit(in[start + i]);
    return 1;
}

/* ( aexp [, aexp] ) after an array or string variable */
static int subscripts(int open_token)
{
    if (!ch('('))
        return 0;
    emit(open_token);
    if (!aexp())
        return 0;
    if (ch(',')) {
        emit(T_ACOMMA);
        if (!aexp())
            return 0;
    }
    if (!ch(')'))
        return 0;
    emit(T_RPAR);
    return 1;
}

static int sexp(void)
{
    mark_t m = mark();
    uint8_t name[104];
    if (string_constant())
        return 1;
    int n = ident(name);
    if (!n || at() != '$') {
        back(m);
        return 0;
    }
    pos++;
    reach();
    if (n == 3 && (!memcmp(name, "STR", 3) || !memcmp(name, "CHR", 3))) {
        skip();
        if (at() == '(') {
            emit(name[0] == 'S' ? F_STR : F_CHR);
            pos++;
            reach();
            emit(T_FLPAR);
            if (!aexp() || !ch(')')) {
                back(m);
                return 0;
            }
            emit(T_RPAR);
            return 1;
        }
    }
    name[n++] = '$';
    emit_var(name, n);
    skip();
    if (at() == '(' && !subscripts(T_SLPAR)) {
        back(m);
        return 0;
    }
    return 1;
}

static int string_relop(void)
{
    static const struct { const char *s; uint8_t t; } ops[] = {
        { "<=", T_SLE }, { "<>", T_SNE }, { ">=", T_SGE },
        { "<", T_SLT }, { ">", T_SGT }, { "=", T_SEQ },
    };
    for (unsigned i = 0; i < sizeof ops / sizeof ops[0]; i++)
        if (word(ops[i].s))
            return ops[i].t;
    return 0;
}

static const struct { const char *name; uint8_t token, arg; } functions[] = {
    /* arg: 0 = number, 1 = string, 2 = list of numbers */
    { "USR", F_USR, 2 },  { "ASC", F_ASC, 1 },   { "VAL", F_VAL, 1 },
    { "LEN", F_LEN, 1 },  { "ADR", F_ADR, 1 },   { "ATN", F_ATN, 0 },
    { "COS", F_COS, 0 },  { "PEEK", F_PEEK, 0 }, { "SIN", F_SIN, 0 },
    { "RND", F_RND, 0 },  { "FRE", F_FRE, 0 },   { "EXP", F_EXP, 0 },
    { "LOG", F_LOG, 0 },  { "CLOG", F_CLOG, 0 }, { "SQR", F_SQR, 0 },
    { "SGN", F_SGN, 0 },  { "ABS", F_ABS, 0 },   { "INT", F_INT, 0 },
    { "PADDLE", F_PADDLE, 0 }, { "STICK", F_STICK, 0 },
    { "PTRIG", F_PTRIG, 0 },   { "STRIG", F_STRIG, 0 },
};

static int primary(void)
{
    skip();
    mark_t m = mark();
    if (at() == '(') {
        pos++;
        reach();
        emit(T_LPAR);
        if (!aexp() || !ch(')')) {
            back(m);
            return 0;
        }
        emit(T_RPAR);
        return 1;
    }
    if (number())
        return 1;
    if (sexp()) {                           /* string comparison gives a number */
        int op = string_relop();
        if (op) {
            emit(op);
            if (sexp())
                return 1;
        }
        back(m);
        return 0;
    }
    uint8_t name[104];
    int n = ident(name);
    if (!n || at() == '$') {
        back(m);
        return 0;
    }
    for (unsigned i = 0; i < sizeof functions / sizeof functions[0]; i++) {
        if ((int)strlen(functions[i].name) != n || memcmp(name, functions[i].name, (size_t)n))
            continue;
        skip();
        if (at() != '(')
            break;
        pos++;
        reach();
        emit(functions[i].token);
        emit(T_FLPAR);
        int ok = functions[i].arg == 1 ? sexp() : aexp();
        while (ok && functions[i].arg == 2 && ch(',')) {
            emit(T_COMMA);
            ok = aexp();
        }
        if (!ok || !ch(')')) {
            back(m);
            return 0;
        }
        emit(T_RPAR);
        return 1;
    }
    skip();
    if (at() == '(') {
        name[n++] = '(';
        emit_var(name, n);
        if (!subscripts(T_ALPAR)) {
            back(m);
            return 0;
        }
        return 1;
    }
    emit_var(name, n);
    return 1;
}

static int operand(void)
{
    for (;;) {
        skip();
        if (at() == '-') { pos++; reach(); emit(T_UMINUS); continue; }
        if (at() == '+') { pos++; reach(); emit(T_UPLUS); continue; }
        if (word("NOT")) { emit(T_NOT); continue; }
        break;
    }
    return primary();
}

static int binary_op(void)
{
    static const struct { const char *s; uint8_t t; } ops[] = {
        { "<=", T_LE }, { "<>", T_NE }, { ">=", T_GE }, { "<", T_LT },
        { ">", T_GT },  { "=", T_EQ },  { "^", T_POW }, { "*", T_MUL },
        { "+", T_ADD }, { "-", T_SUB }, { "/", T_DIV }, { "AND", T_AND },
        { "OR", T_OR },
    };
    for (unsigned i = 0; i < sizeof ops / sizeof ops[0]; i++)
        if (word(ops[i].s))
            return ops[i].t;
    return 0;
}

static int aexp(void)
{
    mark_t m = mark();
    if (!operand()) {
        back(m);
        return 0;
    }
    for (;;) {
        mark_t before = mark();
        int op = binary_op();
        if (!op)
            break;
        emit(op);
        if (!operand()) {
            back(before);
            break;
        }
    }
    return 1;
}

/* ---- statement pieces ------------------------------------------------------ */

static int comma(void)
{
    if (!ch(','))
        return 0;
    emit(T_COMMA);
    return 1;
}

static int iocb(void)                       /* #aexp */
{
    if (!ch('#'))
        return 0;
    emit(T_HASH);
    return aexp();
}

static int numvar(int allow_array)
{
    mark_t m = mark();
    uint8_t name[104];
    int n = ident(name);
    if (!n || at() == '$') {
        back(m);
        return 0;
    }
    skip();
    if (at() == '(') {
        if (!allow_array) {
            back(m);
            return 0;
        }
        name[n++] = '(';
        emit_var(name, n);
        if (!subscripts(T_ALPAR)) {
            back(m);
            return 0;
        }
        return 1;
    }
    emit_var(name, n);
    return 1;
}

static int strvar(int allow_substring)
{
    mark_t m = mark();
    uint8_t name[104];
    int n = ident(name);
    if (!n || at() != '$') {
        back(m);
        return 0;
    }
    pos++;
    reach();
    name[n++] = '$';
    emit_var(name, n);
    skip();
    if (allow_substring && at() == '(' && !subscripts(T_SLPAR)) {
        back(m);
        return 0;
    }
    return 1;
}

static int anyvar(void)
{
    return strvar(0) || numvar(1);
}

static int var_list(void)
{
    if (!anyvar())
        return 0;
    while (comma())
        if (!anyvar())
            return 0;
    return 1;
}

static int args(int n)
{
    for (int i = 0; i < n; i++)
        if ((i && !comma()) || !aexp())
            return 0;
    return 1;
}

static int st_print(int allow_iocb)
{
    skip();
    if (allow_iocb && at() == '#') {
        if (!iocb())
            return 0;
        if (!at_end() && at() != ',' && at() != ';')
            return 0;
    }
    int after_item = 0;                     /* two items need a separator between them */
    for (;;) {
        if (at_end())
            return 1;
        if (ch(',')) { emit(T_COMMA); after_item = 0; continue; }
        if (ch(';')) { emit(T_SEMI); after_item = 0; continue; }
        if (after_item)
            return 0;
        mark_t m = mark();
        if (aexp() || (back(m), sexp())) {
            after_item = 1;
            continue;
        }
        return 0;
    }
}

static int st_input(void)
{
    skip();
    if (at() == '#') {
        if (!iocb())
            return 0;
        if (ch(','))
            emit(T_COMMA);
        else if (ch(';'))
            emit(T_SEMI);
        else
            return 0;
    }
    return var_list();
}

static int st_let(void)
{
    mark_t m = mark();
    if (strvar(1) && ch('=')) {
        emit(T_SASSIGN);
        if (sexp())
            return 1;
    }
    back(m);
    if (numvar(1) && ch('=')) {
        emit(T_ASSIGN);
        if (aexp())
            return 1;
    }
    back(m);
    return 0;
}

static int st_if(int *then_statements)
{
    if (!aexp() || !word("THEN"))
        return 0;
    emit(T_THEN);
    skip();
    if (is_digit(at()))
        return number();                    /* IF ... THEN line */
    *then_statements = 1;                   /* the statement stops right here */
    return 1;
}

static int st_for(void)
{
    if (!numvar(0) || !ch('='))
        return 0;
    emit(T_ASSIGN);
    if (!aexp() || !word("TO"))
        return 0;
    emit(T_TO);
    if (!aexp())
        return 0;
    if (word("STEP")) {
        emit(T_STEP);
        return aexp();
    }
    return 1;
}

static int st_on(void)
{
    if (!aexp())
        return 0;
    if (word("GOTO"))
        emit(T_GOTO);
    else if (word("GOSUB"))
        emit(T_GOSUB);
    else
        return 0;
    if (!aexp())
        return 0;
    while (comma())
        if (!aexp())
            return 0;
    return 1;
}

static int dim_item(void)
{
    mark_t m = mark();
    uint8_t name[104];
    int n = ident(name);
    if (!n)
        return 0;
    if (at() == '$') {
        pos++;
        name[n++] = '$';
        emit_var(name, n);
        if (!ch('('))
            goto fail;
        emit(T_DSLPAR);
        if (!aexp() || !ch(')'))
            goto fail;
        emit(T_RPAR);
        return 1;
    }
    skip();
    if (at() != '(')
        goto fail;
    name[n++] = '(';
    emit_var(name, n);
    pos++;
    reach();
    emit(T_DALPAR);
    if (!aexp())
        goto fail;
    if (ch(',')) {
        emit(T_ACOMMA);
        if (!aexp())
            goto fail;
    }
    if (!ch(')'))
        goto fail;
    emit(T_RPAR);
    return 1;
fail:
    back(m);
    return 0;
}

static int st_dim(void)
{
    if (!dim_item())
        return 0;
    while (comma())
        if (!dim_item())
            return 0;
    return 1;
}

static int st_list(void)
{
    if (at_end())
        return 1;
    mark_t m = mark();
    if (sexp()) {
        if (comma() && (!aexp() || (comma() && !aexp())))
            return 0;
        return 1;
    }
    back(m);
    if (!aexp())
        return 0;
    if (comma())
        return aexp();
    return 1;
}

/* ---- statements ---------------------------------------------------------- */

static int match_statement(void)
{
    skip();
    for (int s = 0; s < S_ILET; s++) {
        const char *kw = statement_names[s];
        int i = 0, p = pos;
        while (kw[i] && p < inlen && in[p] == kw[i]) {
            i++;
            p++;
        }
        if (!kw[i] || (i > 0 && p < inlen && in[p] == '.')) {
            pos = kw[i] ? p + 1 : p;
            reach();
            return s;
        }
    }
    return -1;
}

static int statement(int *then_statements, int *raw)
{
    int s = match_statement();
    if (s < 0) {
        emit(S_ILET);
        return st_let();
    }
    emit(s);
    switch (s) {
    case S_REM:
    case S_DATA:
        skip();
        while (pos < inlen)
            emit(in[pos++]);
        emit(0x9B);
        *raw = 1;
        return 1;
    case S_INPUT:    return st_input();
    case S_READ:     return var_list();
    case S_COLOR: case S_GOTO: case S_GO_TO: case S_GOSUB: case S_TRAP:
    case S_GRAPHICS:
        return aexp();
    case S_LIST:     return st_list();
    case S_ENTER: case S_LOAD: case S_SAVE:
        return sexp();
    case S_RUN:      return at_end() || sexp();
    case S_LET:      return st_let();
    case S_IF:       return st_if(then_statements);
    case S_FOR:      return st_for();
    case S_NEXT:     return numvar(0);
    case S_COM: case S_DIM:
        return st_dim();
    case S_CLOSE:    return iocb();
    case S_OPEN:     return iocb() && comma() && args(2) && comma() && sexp();
    case S_STATUS:   return iocb() && comma() && numvar(1);
    case S_NOTE:     return iocb() && comma() && numvar(1) && comma() && numvar(1);
    case S_POINT:    return iocb() && comma() && args(2);
    case S_XIO:      return aexp() && comma() && iocb() && comma() && args(2) && comma() && sexp();
    case S_ON:       return st_on();
    case S_POKE: case S_PLOT: case S_POSITION: case S_DRAWTO:
        return args(2);
    case S_PRINT: case S_QPRINT:
        return st_print(1);
    case S_LPRINT:   return st_print(0);
    case S_RESTORE:  return at_end() || aexp();
    case S_GET:      return iocb() && comma() && numvar(1);
    case S_PUT:      return iocb() && comma() && aexp();
    case S_SETCOLOR: return args(3);
    case S_LOCATE:   return args(2) && comma() && numvar(1);
    case S_SOUND:    return args(4);
    default:         return 1;              /* no arguments: BYE, CONT, END, ... */
    }
}

int parse_line(const uint8_t *text, int len, unsigned *number, int *toklen)
{
    in = text;
    inlen = len;
    pos = maxpos = 0;
    out = vmem + bptr(LOMEM);
    outn = 0;

    skip();
    unsigned num = DIRECT_LINE;
    if (is_digit(at())) {
        int p = pos;
        fp_t v;
        unsigned u;
        if (fp_parse(in, inlen, &p, &v, 0) != 0)
            return pos + 1;
        if (fp_fpi(&v, &u) != 0)
            basic_throw(E_VALUE);
        if (u >= DIRECT_LINE)
            return pos + 1;
        pos = p;
        num = u;
    }
    *number = num;
    emit(num & 0xFF);
    emit(num >> 8);
    emit(0);
    skip();
    if (pos >= inlen) {                     /* just a line number: delete it */
        out[2] = 3;
        *toklen = 3;
        return 0;
    }
    for (;;) {
        int start = outn, then_statements = 0, raw = 0;
        emit(0);
        reach();
        if (!statement(&then_statements, &raw))
            return maxpos + 1;
        if (raw) {
            out[start] = (uint8_t)outn;
            break;
        }
        if (then_statements) {
            out[start] = (uint8_t)outn;
            skip();
            if (pos >= inlen)
                break;
            continue;
        }
        skip();
        if (pos < inlen && in[pos] == ':') {
            pos++;
            reach();
            skip();
            if (pos >= inlen)               /* a colon must be followed by a statement */
                return maxpos + 1;
            emit(T_EOS);
            out[start] = (uint8_t)outn;
            continue;
        }
        if (pos >= inlen) {
            emit(T_EOL);
            out[start] = (uint8_t)outn;
            break;
        }
        if (pos > maxpos)
            maxpos = pos;
        return maxpos + 1;
    }
    out[2] = (uint8_t)outn;
    *toklen = outn;
    return 0;
}

/* A numbered line with a syntax error is kept anyway, as an "ERROR-"
 * statement holding the raw text, so it can be LISTed and fixed. Running
 * it gives ERROR- 17. */
void parse_error_line(const uint8_t *text, int len, unsigned number, int *toklen)
{
    out = vmem + bptr(LOMEM);
    outn = 0;
    int p = 0;
    while (p < len && text[p] == ' ')
        p++;
    while (p < len && (is_digit(text[p]) || text[p] == '.'))
        p++;
    while (p < len && text[p] == ' ')
        p++;
    emit(number & 0xFF);
    emit(number >> 8);
    emit(0);
    int start = outn;
    emit(0);
    emit(S_ERROR);
    while (p < len && outn < 250)
        emit(text[p++]);
    emit(0x9B);
    out[start] = (uint8_t)outn;
    out[2] = (uint8_t)outn;
    *toklen = outn;
}
