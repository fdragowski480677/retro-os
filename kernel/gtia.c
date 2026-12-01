/* gtia.c - GTIA (see gtia.h).
 *
 * Nothing is drawn while the beam moves. A register write is noted down
 * with the colour clock from which it counts (each kind of register has
 * its own delay), and the line is drawn when it is complete, or up to the
 * beam when a program reads the collision registers. The pieces between
 * two changes are drawn in one go.
 *
 * Players and missiles are shift registers. When the beam reaches HPOS the
 * register is loaded (the new image is ORed to what is left of an old one)
 * and starts to shift; a two-bit state machine stretches the bits. They
 * run all the time, so moving an object in mid-line shows it twice, and
 * changing its size in mid-image gives the same odd shapes as the chip.
 *
 * The PRIOR register is evaluated with the enable equations of the GTIA
 * itself, so the "illegal" combinations mix colours (OR them) as it does. */
#include "gtia.h"
#include "antic.h"
#include "atari.h"
#include "cart.h"
#include "keyboard.h"
#include "machine.h"
#include "sound.h"
#include "video.h"
#include "lib.h"

uint8_t gtia_gractl, gtia_border;

static uint8_t grafm, vdelay, prior, consol_out;
static uint8_t new_prior;           /* as written; `prior` is what the beam sees */
static uint8_t col[9];              /* COLPM0-3, COLPF0-3, COLBK */
enum { PM0 = 0, PF0 = 4, PF1, PF2, PF3, BAK };
static uint8_t trig_latch[4];
static uint8_t coll[16];            /* M0PF.., P0PF.., M0PL.., P0PL.. */

/* players 0-3, then missiles 0-3 */
static struct object {
    uint8_t hpos, size, graf;       /* registers */
    uint8_t shift, state;           /* the shift register and its stretcher */
} obj[8];

static int drawn;                   /* the line is drawn up to this cc */
static int window, delay;           /* DMACTL width, HSCROL bit 0 */
static int hires_on;                /* the flip-flop for hi-res pixels */
/* the line's picture, two hi-res pixels per entry */
static uint16_t out[SCR_W / 2] __attribute__((aligned(4)));

/* ---- colours --------------------------------------------------------------- */

static int colors_changed = 1;
static uint16_t lores[8], hires[8], pseudo[8];  /* playfield code -> two pixels */

#define TWICE(c) ((uint16_t)((c) * 0x0101))
#define LUM(c)   ((uint8_t)(((c) & 0xF0) | (col[PF1] & 0x0F)))

static void make_colors(void)
{
    colors_changed = 0;
    lores[0] = TWICE(col[BAK]);
    for (int i = 1; i < 8; i++)
        lores[i] = TWICE(col[i < 4 ? PF0 + i - 1 : PF3]);
    uint8_t dark = col[PF2], lit = LUM(dark);
    for (int i = 0; i < 8; i++) {
        hires[i] = (uint16_t)((i & 2 ? lit : dark) | (i & 1 ? lit : dark) << 8);
        pseudo[i] = TWICE(col[PF0 + (i & 3)]);
    }
}

/* The priority logic: which colour registers are enabled for a combination
 * of playfields and players, one bit per register in the order of col[].
 * The colours of all enabled registers are ORed. There is one table for
 * every value of the PRIOR bits it depends on. */
static uint16_t tables[32][16][16];
static const uint16_t (*enabled)[16];

static void choose_table(void)
{
    uint16_t (*t)[16] = tables[(prior & 15) | (prior & 0x20) >> 1];
    enabled = t;
    if (t[0][0])                        /* (the background) it is already made */
        return;
    int pri0 = prior & 1, pri1 = (prior >> 1) & 1, pri2 = (prior >> 2) & 1, pri3 = (prior >> 3) & 1;
    int multi = (prior >> 5) & 1;
    int pri01 = pri0 | pri1, pri12 = pri1 | pri2, pri23 = pri2 | pri3, pri03 = pri0 | pri3;
    for (int pf = 0; pf < 16; pf++)
        for (int p = 0; p < 16; p++) {
            int p0 = p & 1, p1 = (p >> 1) & 1, p2 = (p >> 2) & 1, p3 = (p >> 3) & 1;
            int f0 = pf & 1, f1 = (pf >> 1) & 1, f2 = (pf >> 2) & 1, f3 = (pf >> 3) & 1;
            int p01 = p0 | p1, p23 = p2 | p3, f01 = f0 | f1, f23 = f2 | f3;
            int sp0 = p0 && !(f01 && pri23) && !(pri2 && f23);
            int sp1 = p1 && !(f01 && pri23) && !(pri2 && f23) && (!p0 || multi);
            int sp2 = p2 && !p01 && !(f23 && pri12) && !(f01 && !pri0);
            int sp3 = p3 && !p01 && !(f23 && pri12) && !(f01 && !pri0) && (!p2 || multi);
            int sf3 = f3 && !(p23 && pri03) && !(p01 && !pri2);
            int sf0 = f0 && !(p23 && pri0) && !(p01 && pri01) && !sf3;
            int sf1 = f1 && !(p23 && pri0) && !(p01 && pri01) && !sf3;
            int sf2 = f2 && !(p23 && pri03) && !(p01 && !pri2) && !sf3;
            int sb = !p01 && !p23 && !f01 && !f23;
            t[pf][p] = (uint16_t)(sp0 | sp1 << 1 | sp2 << 2 | sp3 << 3 | sf0 << 4 |
                                  sf1 << 5 | sf2 << 6 | sf3 << 7 | sb << 8);
        }
}

static uint8_t mix(int pf, int p)
{
    uint8_t c = 0;
    uint16_t s = enabled[pf][p];
    for (int i = 0; s; i++, s >>= 1)
        if (s & 1)
            c |= col[i];
    return c;
}

/* ---- players and missiles -------------------------------------------------- */

static uint8_t pm[LINE_CC];             /* objects on the line: bit 0-3 players, 4-7 missiles */

/* Run one shift register over colour clocks a to b - 1; 1 if it showed. */
static int run_object(struct object *o, uint8_t bit, int a, int b)
{
    int shown = 0;
    for (int t = a; t < b; t++) {
        if (!o->shift) {                /* empty: go to the next trigger point */
            if (o->hpos < t || o->hpos >= b || !o->graf)
                break;
            t = o->hpos;
        }
        if (t == o->hpos) {
            o->shift = (uint8_t)(o->shift << 1 | o->graf);
            o->state = 0;
        } else {
            o->state = (o->state + 1) & o->size;
            if (!o->state)
                o->shift <<= 1;
        }
        if (o->shift & 0x80) {
            pm[t] |= bit;
            shown = 1;
        }
    }
    return shown;
}

static int run_objects(int a, int b)
{
    int shown = 0;
    for (int i = 0; i < 8; i++)
        if (obj[i].shift || (obj[i].graf && obj[i].hpos >= a && obj[i].hpos < b))
            shown |= run_object(&obj[i], (uint8_t)(1 << i), a, b);
    return shown;
}

/* pf: the playfields (bits 0-3) under these objects */
static int last_hit = -1;               /* nothing new if it is the same again */

static void collide(uint8_t m, int pf)
{
    int players = m & 15, missiles = m >> 4, hit = m << 4 | pf;
    if (hit == last_hit)
        return;
    last_hit = hit;
    for (int i = 0; i < 4; i++) {
        if (missiles & (1 << i)) {
            coll[i] |= (uint8_t)pf;
            coll[8 + i] |= (uint8_t)players;
        }
        if (players & (1 << i)) {
            coll[4 + i] |= (uint8_t)pf;
            coll[12 + i] |= (uint8_t)(players & ~(1 << i));
        }
    }
}

/* ---- pixels ---------------------------------------------------------------- */

/* playfield codes (see antic.h) as playfield bits, and as the two bits that
 * the GTIA modes make their pixels of */
static const uint8_t lores_pf[8] = { 0, 1, 2, 4, 8, 8, 8, 8 };
static const uint8_t lores_an[8] = { 0, 0, 1, 2, 3, 3, 3, 3 };

/* the colour of an object pixel (or of a playfield under it) */
static uint8_t object_color(uint8_t m, int pf)
{
    int players = m & 15, missiles = m >> 4;
    if (prior & 0x10) {                 /* fifth player: the missiles are PF3 */
        if (missiles)
            pf |= 8;
    } else
        players |= missiles;
    return mix(pf, players);
}

/* Colour clocks a to b - 1 of the playfield, or of the border around it,
 * without a GTIA mode. */
static void draw_normal(int a, int b, int border, int objects)
{
    const uint8_t *code = playfield.code + 8 - (playfield.scrolled & delay);
    const uint16_t *tab = !playfield.hires ? lores : hires_on ? hires : pseudo;
    int collide_lit = playfield.hires && hires_on;

    if (playfield.visible) {
        if (border)
            for (int cc = a; cc < b; cc++)
                out[cc - 32] = lores[0];
        else
            for (int cc = a; cc < b; cc++)
                out[cc - 32] = tab[code[cc] & 7];
    }
    if (!objects)
        return;
    for (int cc = a; cc < b; cc++) {
        uint8_t m = pm[cc];
        if (!m)
            continue;
        int c = code[cc] & 7, pf, lit = 0;
        if (border) {
            pf = 0;
            collide(m, 0);
        } else if (collide_lit) {
            pf = 4;                         /* PF2 for the priorities, */
            lit = c & 3;                    /* but only lit pixels collide */
            collide(m, lit ? 4 : 0);
        } else {
            pf = playfield.hires ? 1 << (c & 3) : lores_pf[c];
            collide(m, pf);
        }
        if (playfield.visible) {
            uint8_t o = object_color(m, pf);
            out[cc - 32] = (uint16_t)((lit & 2 ? LUM(o) : o) | (lit & 1 ? LUM(o) : o) << 8);
        }
    }
}

/* A pixel of a GTIA mode: the two bits ANTIC sends in colour clock cc, and
 * those of the next one. */
static int gtia_pixel(int cc, int left, int right)
{
    const uint8_t *code = playfield.code + 8 - (playfield.scrolled & delay);
    int v[2];
    for (int i = 0; i < 2; i++) {
        int c = cc + i >= left && cc + i < right ? code[cc + i] & 7 : 0;
        v[i] = playfield.hires ? c & 3 : lores_an[c];
        /* in mode 10 a lo-res background in the second half mutes the first */
        if (i && !c && !playfield.hires && prior >> 6 == 2 && cc + 1 >= left && cc + 1 < right && v[0] & 1)
            return 8;
    }
    return v[0] << 2 | v[1];
}

/* ... its colour, under objects m */
static uint8_t gtia_color(int v, uint8_t m)
{
    int players = m & 15, missiles = m >> 4, pf = 0;
    if (prior & 0x10)                   /* fifth player: the missiles are PF3 */
        pf = missiles ? 8 : 0;
    else
        players |= missiles;
    if (prior >> 6 == 2) {              /* mode 10: nine colour registers */
        if (v & 4)
            pf |= 1 << (v & 3);
        else if (v < 4)
            players |= 1 << v;          /* they count as players, but do not collide */
        return mix(pf, players);
    }
    if (players)
        return mix(pf, players);
    uint8_t c = col[pf ? PF3 : BAK];
    if (prior >> 6 == 1)                /* mode 9: 16 luminances */
        return (uint8_t)(c | v);
    return (uint8_t)(v ? c | v << 4 : c & 0xF0);    /* mode 11: 16 hues */
}

/* GTIA modes 9, 10 and 11: two colour clocks make a pixel of four bits.
 * Mode 10 shows it one colour clock later. */
static uint16_t gtia_plain[16];         /* the 16 pixels without an object */
static int gtia_changed = 1;

static void draw_gtia(int a, int b, int left, int right)
{
    const uint8_t *code = playfield.code + 8 - (playfield.scrolled & delay);
    int late = prior >> 6 == 2, pair = -1, v = 0;
    uint16_t plain = 0;
    if (gtia_changed) {
        gtia_changed = 0;
        for (int i = 0; i < 16; i++)
            gtia_plain[i] = TWICE(gtia_color(i, 0));
    }
    for (int cc = a; cc < b; cc++) {
        int first = (cc - late) & ~1;
        if (first != pair) {
            pair = first;
            if (playfield.hires && first >= left && first + 1 < right)
                v = (code[first] & 3) << 2 | (code[first + 1] & 3);
            else
                v = gtia_pixel(first, left, right);
            plain = gtia_plain[v];
        }
        uint8_t m = pm[cc];
        if (m)
            collide(m, late && (v & 4) ? 1 << (v & 3) : 0);
        if (playfield.visible)
            out[cc - 32] = m ? TWICE(gtia_color(v, m)) : plain;
    }
}

/* Draw colour clocks drawn to b - 1 with the registers as they are now. */
static void draw_piece(int b)
{
    int a = drawn;
    if (b <= a)
        return;
    drawn = b;
    int objects = run_objects(a, b);
    /* the playfield may be open in lines that should be blank (see antic.c) */
    static const uint8_t edge[4][2] = { { 34, 34 }, { 64, 192 }, { 48, 208 }, { 44, 222 } };
    int left = edge[window][0], right = edge[window][1];
    int lo = 34, hi = 222;                  /* end and start of horizontal blank */
    if (!playfield.visible) {
        if (!playfield.unblanked)
            lo = hi = 0;
        else
            lo = left, hi = right;
    }
    if (playfield.visible) {                /* what is blanked shows the border */
        for (int cc = a < 32 ? 32 : a; cc < b && cc < 34; cc++)
            out[cc - 32] = TWICE(col[BAK]);
        for (int cc = a < 222 ? 222 : a; cc < b && cc < 224; cc++)
            out[cc - 32] = TWICE(col[BAK]);
    }
    int from = a < lo ? lo : a, to = b > hi ? hi : b;
    if (from < to) {
        if (colors_changed)
            make_colors();
        if (prior >> 6) {
            hires_on = 0;
            draw_gtia(from, to, left, right);
        } else {
            if (from == lo)
                hires_on = 1;
            int l = left < from ? from : left > to ? to : left;
            int r = right < l ? l : right > to ? to : right;
            draw_normal(from, l, 1, objects);
            draw_normal(l, r, 0, objects);
            draw_normal(r, to, 1, objects);
        }
    }
    if (objects)
        memset(pm + a, 0, (size_t)(b - a));
}

/* ---- register changes waiting for the beam ---------------------------------- */

#define QUEUE 64
enum { PRIOR_MODE = PF_DELAY + 1 };         /* bits 6 and 7, which come later */
static struct change { uint8_t cc, reg, v; } queue[QUEUE];
static int queued;

static void apply(int reg, uint8_t v)
{
    if (reg < 8)
        obj[reg].hpos = v;
    else if (reg < 12)
        obj[reg - 8].size = v & 3;
    else if (reg == 12)
        for (int i = 0; i < 4; i++)
            obj[4 + i].size = (v >> (2 * i)) & 3;
    else if (reg < 17)
        obj[reg - 13].graf = v;
    else if (reg == 17)
        for (int i = 0; i < 4; i++)
            obj[4 + i].graf = (uint8_t)((v >> (2 * i)) << 6);
    else if (reg < 27) {
        col[reg - 18] = v & 0xFE;
        colors_changed = gtia_changed = 1;
        gtia_border = col[BAK];
    } else if (reg == 27) {
        prior = (uint8_t)((prior & 0xC0) | (v & 0x3F));
        gtia_changed = 1;
        choose_table();
    } else if (reg == PRIOR_MODE) {
        prior = (uint8_t)((prior & 0x3F) | v);
        gtia_changed = 1;
    } else if (reg == 30) {
        memset(coll, 0, sizeof coll);
        last_hit = -1;
    } else if (reg == PF_WIDTH)
        window = v;
    else
        delay = v;
}

/* draw up to colour clock b, with the changes that count from there on */
static void draw_to(int b)
{
    int i = 0;
    while (i < queued && queue[i].cc <= b) {
        draw_piece(queue[i].cc);
        apply(queue[i].reg, queue[i].v);
        i++;
    }
    draw_piece(b);
    queued -= i;
    for (int k = 0; k < queued; k++)
        queue[k] = queue[k + i];
}

static void change(int reg, uint8_t v, int after)
{
    int cc = 2 * machine_cycle_x() + after;
    if (queued == QUEUE)
        draw_to(2 * machine_cycle_x());
    int i = queued++;
    for (; i > 0 && queue[i - 1].cc > cc; i--)
        queue[i] = queue[i - 1];
    queue[i].cc = (uint8_t)cc;
    queue[i].reg = (uint8_t)reg;
    queue[i].v = v;
}

void gtia_playfield(int what, int v) { change(what, (uint8_t)v, 4); }

/* VDELAY: on even lines the DMA data for these objects is not taken over.
 * A player's byte is reported one cycle after it was on the bus. */
void gtia_dma(int what, uint8_t v)
{
    int odd = machine_line() & 1;
    if (what < 4) {
        if (!odd && (vdelay & (0x10 << what)))
            return;
    } else {
        for (int i = 0; i < 4; i++)
            if (!odd && (vdelay & (1 << i)))
                v = (uint8_t)((v & ~(3 << (2 * i))) | (grafm & (3 << (2 * i))));
        grafm = v;
    }
    change(13 + what, v, what < 4 ? 1 : 3);
}

void gtia_line_end(void)
{
    draw_to(LINE_CC);
    if (playfield.visible)
        video_machine_line(machine_line() - FIRST_LINE, (const uint8_t *)out);
    drawn = 0;
    for (int i = 0; i < queued; i++)
        queue[i].cc = (uint8_t)(queue[i].cc - LINE_CC);
    if (gtia_gractl & 4) {                  /* latched triggers */
        trig_latch[0] |= (uint8_t)kbd_trigger();
        trig_latch[1] |= (uint8_t)kbd_trigger2();
    }
}

/* ---- registers --------------------------------------------------------------- */

void gtia_reset(void)
{
    memset(col, 0, sizeof col);
    memset(coll, 0, sizeof coll);
    memset(obj, 0, sizeof obj);
    memset(pm, 0, sizeof pm);
    memset(trig_latch, 0, sizeof trig_latch);
    grafm = vdelay = prior = new_prior = consol_out = 0;
    gtia_gractl = gtia_border = 0;
    drawn = queued = window = delay = hires_on = 0;
    colors_changed = gtia_changed = 1;
    choose_table();
    sound_console(0);
}

void gtia_write(int reg, uint8_t v)
{
    if (reg < 8)                            /* HPOS */
        change(reg, v, 5);
    else if (reg < 13)                      /* SIZE */
        change(reg, v, 4);
    else if (reg < 17)                      /* GRAFP */
        change(reg, v, 3);
    else if (reg == 17) {                   /* GRAFM */
        grafm = v;
        change(reg, v, 3);
    } else if (reg < 27)                    /* colours */
        change(reg, v, 1);
    else if (reg == 27) {                   /* PRIOR */
        change(reg, v, 2);
        if ((v ^ new_prior) & 0xC0)
            change(PRIOR_MODE, v & 0xC0, (v & 0xC0) == 0x80 ? 3 : 4);
        new_prior = v;
    } else if (reg == 28)
        vdelay = v;
    else if (reg == 29) {
        gtia_gractl = v & 7;
        if (!(v & 4))
            memset(trig_latch, 0, sizeof trig_latch);
    } else if (reg == 30)                   /* HITCLR */
        change(reg, v, 1);
    else {
        if ((consol_out ^ v) & 8)
            sound_console((v >> 3) & 1);
        consol_out = v;
    }
}

static uint8_t trigger(int i)
{
    int pressed = i == 0 ? kbd_trigger() : i == 1 ? kbd_trigger2() : i == 3 ? !cart_present() : 0;
    if (gtia_gractl & 4) {
        trig_latch[i] |= (uint8_t)pressed;
        pressed = trig_latch[i];
    }
    return !pressed;
}

uint8_t gtia_read(int reg)
{
    if (reg < 16) {
        draw_to(2 * machine_cycle_x());
        return coll[reg];
    }
    if (reg < 20)
        return trigger(reg - 16);
    if (reg == 20)
        return machine_ntsc() ? 0x0F : 0x01;
    if (reg == 31)
        return (uint8_t)(kbd_consol() & 7 & ~consol_out);
    return 0x0F;
}
