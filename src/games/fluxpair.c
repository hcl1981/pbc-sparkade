/* fluxpair.c -- FLUXPAIR: ASYNC PAIR MATRIX.
 *
 * A grid of face-down cards (4x4 / 4x5 / 4x6). Found pairs implode and their
 * two slots refill later, one after the other, with symbols that never form
 * an instant pair ("async refill"). A charge bar drains all the time; pairs
 * recharge it, misses cost charge and the combo (up to x8). Empty = over.
 * Port of sparkade.de/fluxpair: the pointer became a cursor on the grid.
 */
#include "../sp.h"
#include <math.h>

#define K 0.65f                 /* lengths of the page (360 wide) -> this screen */
#define NSYM 16
#define MAXCARDS 24
#define NSPARK 112
#define NPOP 4
#define NBOLT 2
#define NMOTE 18

enum { PH_READY, PH_VANISH, PH_EMPTY, PH_SPAWN };
enum { RES_NONE, RES_MATCH, RES_MISS };

typedef struct {
    int8_t sym, pend;
    uint8_t phase, target;      /* target: 1 = wants to be face up */
    float prog, delay, flip, flash, glow, miss;
} card_t;

typedef struct { float x, y, vx, vy, life, size; px_t col; } spark_t;
typedef struct { float x, y, life; char txt[12]; } pop_t;
typedef struct { int16_t x1, y1, x2, y2; float life, max; px_t col; } bolt_t;
typedef struct { float x, y, vx, vy, ph; } mote_t;

typedef struct { float max_energy, drain_base, drain_ramp, gain, miss; float jag; int bolt_rate; uint8_t rows; } diff_t;
static const diff_t DIFFS[3] = {
    { 46, 1.00f, 0.025f, 6.2f, 1.4f, 1.00f, 12, 4 },
    { 42, 1.25f, 0.032f, 5.5f, 2.0f, 1.48f, 18, 5 },
    { 40, 1.45f, 0.038f, 5.0f, 2.4f, 1.95f, 24, 6 },
};

static const px_t SYM_COL[NSYM] = {
    RGB(0xff, 0xe1, 0x4d), RGB(0x00, 0xe5, 0xff), RGB(0xff, 0x3b, 0xd4), RGB(0x38, 0xff, 0x8c),
    RGB(0xff, 0x6b, 0x2b), RGB(0x59, 0xa6, 0xff), RGB(0xff, 0x36, 0x58), RGB(0xc0, 0x6b, 0xff),
    RGB(0x26, 0xff, 0xd4), RGB(0xff, 0xb8, 0x00), RGB(0xff, 0x52, 0xa8), RGB(0x66, 0xd9, 0xff),
    RGB(0xff, 0xe6, 0x80), RGB(0x96, 0xff, 0x47), RGB(0xff, 0x70, 0x70), RGB(0xa8, 0x82, 0xff),
};

static const diff_t *df;
static card_t cards[MAXCARDS];
static int cols, rows, ncards, csize, cgap, gx0, gy0;
static int cur;                         /* the cursor's card */
static int8_t waiting[8];
static int nwait;
static int8_t sel[2], res_pair[2];
static int nsel, res_type;
static float res_timer;
static int pts, pairs, combo;
static float energy, gtime, shake, flash_a, intro, dying;
static px_t flash_col;
static int shx, shy, seed_tick;
static bool over;
static spark_t *sparks;                 /* sp_alloc */
static pop_t pops[NPOP];
static bolt_t bolts[NBOLT];
static mote_t motes[NMOTE];

/* ---- layout ------------------------------------------------------------------ */
static void card_centre(int i, int *cx, int *cy)
{
    *cx = gx0 + (i % cols) * (csize + cgap) + csize / 2;
    *cy = gy0 + (i / cols) * (csize + cgap) + csize / 2;
}

/* ---- effects ----------------------------------------------------------------- */
static void spawn_sparks(int x, int y, px_t col, int count, float speed)
{
    if (!sparks)
        return;
    for (int i = 0; i < NSPARK && count > 0; i++) {
        spark_t *s = &sparks[i];
        if (s->life > 0)
            continue;
        float a = sp_rndf() * SP_TAU;
        float v = speed * K * (0.28f + sp_rndf() * 0.85f);
        s->x = (float)x; s->y = (float)y;
        s->vx = sp_cos(a) * v; s->vy = sp_sin(a) * v;
        s->life = 0.24f + sp_rndf() * 0.34f;
        s->size = 1.0f + sp_rndf() * 1.6f;
        s->col = col;
        count--;
    }
}

static void spawn_bolt(int slot, int x1, int y1, int x2, int y2, px_t col, float life)
{
    bolt_t *b = &bolts[slot];
    b->x1 = (int16_t)x1; b->y1 = (int16_t)y1; b->x2 = (int16_t)x2; b->y2 = (int16_t)y2;
    b->col = col; b->life = b->max = life;
}

static void spawn_popup(int x, int y, const char *txt)
{
    pop_t *best = &pops[0];
    for (int i = 0; i < NPOP; i++)
        if (pops[i].life < best->life)
            best = &pops[i];
    best->x = (float)x; best->y = (float)y; best->life = 0.95f;
    int k = 0;
    for (; txt[k] && k < (int)sizeof best->txt - 1; k++)
        best->txt[k] = txt[k];
    best->txt[k] = 0;
}

/* ---- the board --------------------------------------------------------------- */
/* a symbol that is not on the board (nor on its way), and not in `excl` */
static int pick_fresh(uint32_t excl)
{
    uint8_t cnt[NSYM] = { 0 };
    for (int i = 0; i < ncards; i++) {
        int s = cards[i].phase == PH_EMPTY ? cards[i].pend : cards[i].sym;
        if (s >= 0)
            cnt[s]++;
    }
    int8_t cand[NSYM];
    for (int limit = 1; limit <= 2; limit++) {
        int n = 0;
        for (int s = 0; s < NSYM; s++)
            if (!(excl >> s & 1) && cnt[s] < limit)
                cand[n++] = (int8_t)s;
        if (n)
            return cand[sp_rnd(n)];
    }
    return sp_rnd(NSYM);
}

static void init_board(void)
{
    int8_t pool[NSYM], deck[MAXCARDS];
    for (int i = 0; i < NSYM; i++)
        pool[i] = (int8_t)i;
    for (int i = NSYM - 1; i > 0; i--) {
        int j = sp_rnd(i + 1);
        int8_t t = pool[i]; pool[i] = pool[j]; pool[j] = t;
    }
    for (int i = 0; i < ncards / 2; i++)
        deck[2 * i] = deck[2 * i + 1] = pool[i % NSYM];
    for (int i = ncards - 1; i > 0; i--) {
        int j = sp_rnd(i + 1);
        int8_t t = deck[i]; deck[i] = deck[j]; deck[j] = t;
    }
    nwait = 0;
    for (int i = 0; i < ncards; i++) {
        card_t *c = &cards[i];
        c->sym = deck[i]; c->pend = -1;
        c->phase = PH_SPAWN; c->target = 0;
        c->prog = 0; c->delay = 0; c->flip = 0;
        c->flash = 0.75f; c->glow = 0; c->miss = 0;
    }
}

static int on_board(int s, int ia, int ib)
{
    int n = 0;
    for (int i = 0; i < ncards; i++) {
        if (i == ia || i == ib)
            continue;
        int cs = cards[i].phase == PH_EMPTY ? cards[i].pend : cards[i].sym;
        if (cs == s)
            n++;
    }
    return n;
}

/* The heart of the game: the two matched slots get two DIFFERENT symbols,
 * one of them usually the partner of a single that is already waiting, and
 * they arrive at different times. */
static void schedule_refill(int ia, int ib, int matched)
{
    int n = 0;
    for (int i = 0; i < nwait; i++)
        if (on_board(waiting[i], ia, ib) == 1)
            waiting[n++] = waiting[i];
    nwait = n;

    int a, b;
    int max_singles = ncards / 2 - 3;
    if (max_singles > 4)
        max_singles = 4;
    if (nwait == 0) {
        a = pick_fresh(1u << matched);
        b = pick_fresh(1u << matched | 1u << a);
        waiting[nwait++] = (int8_t)a;
        waiting[nwait++] = (int8_t)b;
    } else if (nwait >= max_singles && nwait >= 2) {
        a = waiting[0]; b = waiting[1];
        for (int i = 2; i < nwait; i++)
            waiting[i - 2] = waiting[i];
        nwait -= 2;
    } else {
        a = waiting[0];
        for (int i = 1; i < nwait; i++)
            waiting[i - 1] = waiting[i];
        nwait--;
        uint32_t excl = 1u << matched | 1u << a;
        for (int i = 0; i < nwait; i++)
            excl |= 1u << waiting[i];
        b = pick_fresh(excl);
        waiting[nwait++] = (int8_t)b;
    }
    if (sp_rnd(2)) { int t = a; a = b; b = t; }
    float early = 0.85f + sp_rndf() * 0.55f;
    float late = early + 0.95f + sp_rndf() * 0.95f;
    float da = early, db = late;
    if (sp_rnd(2)) { da = late; db = early; }

    card_t *ca = &cards[ia], *cb = &cards[ib];
    ca->phase = PH_VANISH; ca->prog = 0; ca->pend = (int8_t)a; ca->delay = da; ca->glow = 1;
    cb->phase = PH_VANISH; cb->prog = 0; cb->pend = (int8_t)b; cb->delay = db; cb->glow = 1;
}

static void click(int idx)
{
    /* a miss still on show: close it at once, so play stays quick */
    if (res_timer > 0 && res_type == RES_MISS) {
        cards[res_pair[0]].target = 0;
        cards[res_pair[1]].target = 0;
        res_timer = 0; res_type = RES_NONE; nsel = 0;
    }
    if (res_timer > 0 && res_type == RES_MATCH)
        return;
    card_t *c = &cards[idx];
    if (c->phase != PH_READY || c->target)
        return;

    c->target = 1;
    sel[nsel++] = (int8_t)idx;
    int x, y;
    card_centre(idx, &x, &y);
    spawn_sparks(x, y, SYM_COL[c->sym], 7, 100);
    if (nsel < 2) {
        sp_sweep(420, 540, 75);
        return;
    }

    int ia = sel[0], ib = sel[1], xa, ya, xb, yb;
    card_t *ca = &cards[ia], *cb = &cards[ib];
    card_centre(ia, &xa, &ya);
    card_centre(ib, &xb, &yb);
    if (ca->sym == cb->sym) {
        pairs++;
        int gain = 150 * combo;
        pts += gain;
        if (combo < 8)
            combo++;
        energy += df->gain;
        if (energy > df->max_energy)
            energy = df->max_energy;
        ca->glow = cb->glow = 1;
        px_t col = SYM_COL[ca->sym];
        spawn_bolt(0, xa, ya, xb, yb, col, 0.42f);
        spawn_bolt(1, xa, ya, xb, yb, SP_WHITE, 0.34f);
        spawn_sparks(xa, ya, col, 18, 190);
        spawn_sparks(xb, yb, col, 18, 190);
        spawn_popup((xa + xb) / 2, (ya + yb) / 2 - 12,
                    combo > 2 ? sp_fmt("+%d x%d", gain, combo - 1) : sp_fmt("+%d", gain));
        shake = 6.5f * K;
        flash_a = 0.16f; flash_col = col;
        unsigned base = 360u + (unsigned)(combo - 2 > 7 ? 7 : combo - 2) * 65u;
        sp_snd_flush();
        sp_sweep(base, base * 3 / 2, 70);
        sp_sweep(base * 3 / 2, base * 2, 130);
        res_type = RES_MATCH; res_timer = 0.42f;
    } else {
        combo = 1;
        energy -= df->miss;
        if (energy < 0.2f)
            energy = 0.2f;
        ca->miss = cb->miss = 1;
        sp_snd_flush();
        sp_sweep(210, 125, 180);
        res_type = RES_MISS; res_timer = 0.62f;
    }
    res_pair[0] = (int8_t)ia; res_pair[1] = (int8_t)ib;
}

/* ---- start, update ----------------------------------------------------------- */
static void start(int mode)
{
    df = &DIFFS[mode < 0 || mode > 2 ? 0 : mode];
    cols = 4; rows = df->rows; ncards = cols * rows;
    /* the field: y = 62 .. 272, clear of the round corners at the bottom */
    cgap = rows == 4 ? 6 : rows == 5 ? 5 : 4;
    csize = (210 - cgap * (rows - 1)) / rows;
    if (csize > 46)
        csize = 46;
    gx0 = (SP_W - (cols * csize + (cols - 1) * cgap)) / 2;
    gy0 = 62 + (210 - (rows * csize + (rows - 1) * cgap)) / 2;

    sparks = sp_alloc(NSPARK * sizeof *sparks);
    for (int i = 0; i < NPOP; i++) pops[i].life = 0;
    for (int i = 0; i < NBOLT; i++) bolts[i].life = 0;
    for (int i = 0; i < NMOTE; i++) {
        motes[i].x = sp_rndf(); motes[i].y = sp_rndf();
        motes[i].vx = (sp_rndf() - 0.5f) * 0.018f;
        motes[i].vy = -0.006f - sp_rndf() * 0.016f;
        motes[i].ph = sp_rndf() * SP_TAU;
    }
    pts = 0; pairs = 0; combo = 1;
    energy = df->max_energy;
    nsel = 0; res_timer = 0; res_type = RES_NONE;
    gtime = 0; shake = 0; flash_a = 0; flash_col = SP_WHITE; shx = shy = 0; seed_tick = 0;
    intro = 1.1f; dying = 0; over = false;
    cur = cols + 1;
    init_board();
    sp_sweep(260, 680, 200);
}

static void animate(float dt)
{
    gtime += dt;
    seed_tick = (int)(gtime * (float)df->bolt_rate);
    if (intro > 0) intro -= dt;
    if (shake > 0) { shake -= dt * 28 * K; if (shake < 0) shake = 0; }
    if (flash_a > 0) { flash_a -= dt * 1.9f; if (flash_a < 0) flash_a = 0; }
    if (shake > 0.2f) {
        shx = (int)floorf((sp_rndf() - 0.5f) * shake + 0.5f);
        shy = (int)floorf((sp_rndf() - 0.5f) * shake + 0.5f);
    } else {
        shx = shy = 0;
    }

    for (int i = 0; i < NMOTE; i++) {
        mote_t *m = &motes[i];
        m->x += m->vx * dt; m->y += m->vy * dt;
        if (m->y < -0.02f) { m->y = 1.02f; m->x = sp_rndf(); }
        if (m->x < -0.02f) m->x = 1.02f; else if (m->x > 1.02f) m->x = -0.02f;
    }

    for (int i = 0; i < ncards; i++) {
        card_t *c = &cards[i];
        int x, y;
        if (c->phase == PH_VANISH) {
            c->prog += dt * 4.6f;
            if (c->prog >= 1) {
                c->phase = PH_EMPTY; c->prog = 0; c->flip = 0; c->target = 0; c->sym = -1;
                card_centre(i, &x, &y);
                spawn_sparks(x, y, sp_th.bright, 8, 110);
            }
            continue;
        }
        if (c->phase == PH_EMPTY) {
            if (!over) {
                c->delay -= dt;
                if (c->delay <= 0) {
                    c->sym = c->pend; c->pend = -1;
                    c->phase = PH_SPAWN; c->prog = 0; c->flip = 0; c->target = 0;
                    c->flash = 1; c->glow = 0; c->miss = 0;
                    card_centre(i, &x, &y);
                    spawn_sparks(x, y, sp_th.bright, 14, 155);
                    unsigned p = 92u + (unsigned)sp_rnd(29);    /* pitch, percent */
                    sp_sweep(540u * p / 100u, 1040u * p / 100u, 60);
                }
            }
            continue;
        }
        if (c->phase == PH_SPAWN) {
            c->prog += dt * 3.1f;
            if (c->prog >= 1) { c->phase = PH_READY; c->prog = 1; }
        }
        float tgt = (float)c->target;
        if (c->flip != tgt) {
            float step = dt * 8.5f;
            if (fabsf(tgt - c->flip) <= step) c->flip = tgt;
            else c->flip += tgt > c->flip ? step : -step;
        }
        if (c->flash > 0) { c->flash -= dt * 1.9f; if (c->flash < 0) c->flash = 0; }
        if (c->glow > 0) { c->glow -= dt * 2.2f; if (c->glow < 0) c->glow = 0; }
        if (c->miss > 0) { c->miss -= dt * 2.6f; if (c->miss < 0) c->miss = 0; }
    }

    if (sparks) {
        float damp = expf(-4.354f * dt);        /* 0.93 per 1/60 s */
        for (int i = 0; i < NSPARK; i++) {
            spark_t *s = &sparks[i];
            if (s->life <= 0)
                continue;
            s->x += s->vx * dt; s->y += s->vy * dt;
            s->vx *= damp; s->vy *= damp;
            s->life -= dt;
        }
    }
    for (int i = 0; i < NBOLT; i++)
        if (bolts[i].life > 0)
            bolts[i].life -= dt;
    for (int i = 0; i < NPOP; i++)
        if (pops[i].life > 0) {
            pops[i].y -= dt * 34 * K;
            pops[i].life -= dt;
        }
}

static bool update(const sp_in_t *in, float dt)
{
    if (over) {                         /* let the red flash and the shake play out */
        animate(dt);
        dying -= dt;
        return dying > 0;
    }

    /* the cursor: wraps around the grid */
    int cx = cur % cols, cy = cur / cols, old = cur;
    if (in->repeat & SP_LEFT)  cx = (cx + cols - 1) % cols;
    if (in->repeat & SP_RIGHT) cx = (cx + 1) % cols;
    if (in->repeat & SP_UP)    cy = (cy + rows - 1) % rows;
    if (in->repeat & SP_DOWN)  cy = (cy + 1) % rows;
    cur = cy * cols + cx;
    if (cur != old && !(in->pressed & (SP_B | SP_C)))
        sp_tone(1500, 6);
    if (in->pressed & (SP_B | SP_C))
        click(cur);

    animate(dt);

    if (res_timer > 0) {
        res_timer -= dt;
        if (res_timer <= 0) {
            if (res_type == RES_MATCH) {
                schedule_refill(res_pair[0], res_pair[1], cards[res_pair[0]].sym);
            } else if (res_type == RES_MISS) {
                cards[res_pair[0]].target = 0;
                cards[res_pair[1]].target = 0;
            }
            res_type = RES_NONE; nsel = 0; res_timer = 0;
        }
    }

    float ramp = (float)pairs * df->drain_ramp;
    if (ramp > 1.6f)
        ramp = 1.6f;
    energy -= (df->drain_base + ramp) * dt;
    if (energy <= 0) {
        energy = 0;
        over = true;
        dying = 0.6f;
        flash_a = 0.45f; flash_col = SP_RED;
        shake = 12 * K;
        sp_snd_flush();
        sp_sweep(210, 125, 180);
    }
    return true;
}

/* ---- drawing: the symbols ----------------------------------------------------- */
static float s_cx, s_cy, s_rx, s_ry;    /* where and how big the symbol is */
static px_t s_col;
static bool s_bold;

static int rnd_i(float v) { return (int)floorf(v + 0.5f); }

static void s_seg(float x0, float y0, float x1, float y1)
{
    int a = rnd_i(s_cx + x0 * s_rx), b = rnd_i(s_cy + y0 * s_ry);
    int c = rnd_i(s_cx + x1 * s_rx), d = rnd_i(s_cy + y1 * s_ry);
    sp_glow_line(a, b, c, d, s_col);
    if (s_bold)
        sp_line(a + 1, b, c + 1, d, s_col);
}

static void s_path(const float *p, int n, bool closed)
{
    for (int i = 0; i + 1 < n; i++)
        s_seg(p[2 * i], p[2 * i + 1], p[2 * i + 2], p[2 * i + 3]);
    if (closed)
        s_seg(p[2 * n - 2], p[2 * n - 1], p[0], p[1]);
}

/* part of an ellipse (radii rx, ry, turned by rot) from angle a0 to a1 */
static void s_arc(float rx, float ry, float rot, float a0, float a1, int n)
{
    float cr = sp_cos(rot), sr = sp_sin(rot), px = 0, py = 0;
    for (int i = 0; i <= n; i++) {
        float a = a0 + (a1 - a0) * (float)i / (float)n;
        float ex = rx * sp_cos(a), ey = ry * sp_sin(a);
        float x = ex * cr - ey * sr, y = ex * sr + ey * cr;
        if (i)
            s_seg(px, py, x, y);
        px = x; py = y;
    }
}

static void s_fill(const float *p, int n)       /* convex */
{
    int16_t xy[16];
    for (int i = 0; i < n; i++) {
        xy[2 * i] = (int16_t)rnd_i(s_cx + p[2 * i] * s_rx);
        xy[2 * i + 1] = (int16_t)rnd_i(s_cy + p[2 * i + 1] * s_ry);
    }
    sp_poly_fill(xy, n, sp_scale(s_col, 48));
}

static void s_tri(const float *p)
{
    sp_tri(rnd_i(s_cx + p[0] * s_rx), rnd_i(s_cy + p[1] * s_ry),
           rnd_i(s_cx + p[2] * s_rx), rnd_i(s_cy + p[3] * s_ry),
           rnd_i(s_cx + p[4] * s_rx), rnd_i(s_cy + p[5] * s_ry), sp_scale(s_col, 48));
}

static const float P_BOLT[] = { 0.18f, -0.85f, -0.45f, 0.05f, 0.08f, 0.05f, -0.18f, 0.85f, 0.48f, -0.08f, -0.05f, -0.08f };
static const float P_HEX[] = { 0, -0.78f, 0.675f, -0.39f, 0.675f, 0.39f, 0, 0.78f, -0.675f, 0.39f, -0.675f, -0.39f };
static const float P_DIAMOND[] = { 0, -0.82f, 0.68f, 0, 0, 0.82f, -0.68f, 0 };
static const float P_STAR[] = { 0, -0.84f, 0.226f, -0.226f, 0.84f, 0, 0.226f, 0.226f, 0, 0.84f, -0.226f, 0.226f, -0.84f, 0, -0.226f, -0.226f };
static const float P_TRI[] = { 0, -0.78f, 0.76f, 0.62f, -0.76f, 0.62f };
static const float P_SHIELD[] = { 0, -0.8f, 0.68f, -0.45f, 0.52f, 0.35f, 0, 0.84f, -0.52f, 0.35f, -0.68f, -0.45f };
static const float P_HOUR[] = { -0.62f, -0.72f, 0.62f, -0.72f, -0.62f, 0.72f, 0.62f, 0.72f };
static const float P_HOUR_A[] = { -0.62f, -0.72f, 0.62f, -0.72f, 0, 0 };
static const float P_HOUR_B[] = { -0.62f, 0.72f, 0.62f, 0.72f, 0, 0 };
static const float P_WAVE[] = { -0.78f, 0, -0.42f, -0.52f, -0.08f, 0.52f, 0.26f, -0.52f, 0.6f, 0.52f, 0.82f, 0 };
static const float P_CROWN[] = { -0.72f, 0.52f, -0.72f, -0.42f, -0.26f, 0.05f, 0, -0.66f, 0.26f, 0.05f, 0.72f, -0.42f, 0.72f, 0.52f };
static const float P_PRISM[] = { -0.72f, -0.62f, 0.72f, -0.62f, 0, 0.78f };
static const float P_CORE[] = { -0.62f, -0.62f, 0.62f, -0.62f, 0.62f, 0.62f, -0.62f, 0.62f };

/* symbol `id` around (cx, cy), half sizes rx (squeezed while a card turns) and ry */
static void draw_symbol(int id, float cx, float cy, float rx, float ry, px_t col)
{
    s_cx = cx; s_cy = cy; s_rx = rx; s_ry = ry; s_col = col;
    s_bold = ry >= 11.5f && rx >= ry * 0.6f;
    int big = ry >= 13 ? 10 : 8;        /* segments of a full circle */
    switch (id) {
    case 0:
        s_tri(P_BOLT); s_tri(P_BOLT + 6);
        s_path(P_BOLT, 6, true);
        break;
    case 1: s_fill(P_HEX, 6); s_path(P_HEX, 6, true); break;
    case 2: s_fill(P_DIAMOND, 4); s_path(P_DIAMOND, 4, true); break;
    case 3: s_path(P_STAR, 8, true); break;
    case 4:
        s_arc(0.82f, 0.34f, SP_PI / 4, 0, SP_TAU, big);
        s_arc(0.82f, 0.34f, -SP_PI / 4, 0, SP_TAU, big);
        break;
    case 5: s_fill(P_TRI, 3); s_path(P_TRI, 3, true); break;
    case 6:
        s_seg(-0.65f, -0.65f, 0.65f, 0.65f);
        s_seg(0.65f, -0.65f, -0.65f, 0.65f);
        break;
    case 7:
        s_arc(0.75f, 0.75f, 0, 0, SP_TAU, big + 2);
        s_arc(0.36f, 0.36f, 0, 0, SP_TAU, 6);
        break;
    case 8: s_fill(P_SHIELD, 6); s_path(P_SHIELD, 6, true); break;
    case 9:
        s_tri(P_HOUR_A); s_tri(P_HOUR_B);
        s_path(P_HOUR, 4, true);
        break;
    case 10:
        s_arc(0.82f, 0.40f, 0, 0, SP_TAU, big);      /* the lids (the page: two curves) */
        s_arc(0.28f, 0.28f, 0, 0, SP_TAU, 6);
        break;
    case 11: s_path(P_WAVE, 6, false); break;
    case 12: s_path(P_CROWN, 7, true); break;
    case 13:
        s_arc(0.72f, 0.72f, 0, 0, SP_PI * 1.35f, 7);
        s_arc(0.40f, 0.40f, 0, SP_PI, SP_PI * 2.35f, 5);
        break;
    case 14:
        s_fill(P_PRISM, 3); s_path(P_PRISM, 3, true);
        s_seg(-0.42f, 0, 0.42f, 0);
        break;
    default: s_fill(P_CORE, 4); s_path(P_CORE, 4, true); break;
    }
    if (id == 4 || id == 15) {
        int r = rnd_i(ry * 0.18f);
        if (rx > ry * 0.5f)
            sp_disc(rnd_i(cx), rnd_i(cy), r < 1 ? 1 : r, SP_WHITE);
    }
}

/* ---- drawing: cards ------------------------------------------------------------ */
/* a thin jagged line that changes with the seed: the live edge of a card */
static void zig(int x0, int y0, int x1, int y1, float jag, uint32_t seed, px_t c)
{
    static const float ENV[5] = { 0, 0.707f, 1, 0.707f, 0 };
    float dx = (float)(x1 - x0), dy = (float)(y1 - y0);
    float len = sqrtf(dx * dx + dy * dy);
    if (len < 2)
        return;
    float nx = -dy / len, ny = dx / len;
    int px = x0, py = y0;
    for (int i = 1; i <= 4; i++) {
        float t = (float)i * 0.25f;
        float n = ((float)(sp_hash(seed * 31u + (uint32_t)i) & 1023) / 511.5f - 1) * jag * ENV[i];
        int x = rnd_i((float)x0 + dx * t + nx * n), y = rnd_i((float)y0 + dy * t + ny * n);
        sp_line_add(px, py, x, y, c);
        px = x; py = y;
    }
}

static void dashed_frame(int x, int y, int w, int h, px_t c)
{
    for (int i = 0; i < w; i += 6) {
        int l = i + 3 > w ? w - i : 3;
        sp_fill_add(x + i, y, l, 1, c);
        sp_fill_add(x + i, y + h - 1, l, 1, c);
    }
    for (int i = 0; i < h; i += 6) {
        int l = i + 3 > h ? h - i : 3;
        sp_fill_add(x, y + i, 1, l, c);
        sp_fill_add(x + w - 1, y + i, 1, l, c);
    }
}

/* One card, centred on (cx, cy). `hover`: the cursor is on it. Also used by
 * the icon, hence everything comes in as arguments. */
static void draw_card(const card_t *c, int cx, int cy, int size, bool hover, uint32_t seed, float jagged, float time)
{
    int hs = size / 2;
    if (c->phase == PH_EMPTY) {
        sp_dim_rect(cx - hs + 2, cy - hs + 2, size - 4, size - 4, 150);
        dashed_frame(cx - hs + 2, cy - hs + 2, size - 4, size - 4, sp_scale(sp_th.accent, 90));
        if (c->delay < 0.45f) {         /* the charge gathers before the card appears */
            float ch = 1 - (c->delay < 0 ? 0 : c->delay) / 0.45f;
            int rr = rnd_i((float)hs * 0.95f * (1 - ch * 0.65f));
            if (rr < 3) rr = 3;
            px_t rc = sp_scale(sp_th.bright, (int)(64 + ch * 180));
            sp_circle_add(cx, cy, rr, rc);
            if (ch > 0.5f)
                sp_circle_add(cx, cy, rr - 1, rc);
            if (ch > 0.35f) {
                float ang = time * 9 + (float)(seed & 15);
                zig(cx + rnd_i(sp_cos(ang) * (float)rr), cy + rnd_i(sp_sin(ang) * (float)rr), cx, cy,
                    2.5f * jagged * K, seed, sp_scale(SP_WHITE, (int)(ch * 255)));
            }
            sp_disc(cx, cy, 1 + rnd_i(ch * 2.2f), SP_WHITE);
        }
        return;
    }

    bool up = c->flip >= 0.5f;
    float fsx = fabsf(c->flip - 0.5f) * 2;
    if (fsx < 0.05f) fsx = 0.05f;
    float sc = 1, al = 1;
    if (c->phase == PH_VANISH) {
        float p = c->prog > 1 ? 1 : c->prog;
        sc = 1 - p * p; if (sc < 0.05f) sc = 0.05f;
        al = 1 - p;
    } else if (c->phase == PH_SPAWN) {
        float p = c->prog > 1 ? 1 : c->prog;
        sc = p < 0.65f ? 0.1f + p / 0.65f * 1.02f : 1.12f - (p - 0.65f) / 0.35f * 0.12f;
        al = p * 2.2f; if (al > 1) al = 1;
    }
    int a = (int)(al * 256);
    if (c->miss > 0)
        cx += rnd_i(sp_sin(c->miss * 28) * 5 * K * c->miss);

    float fw = (float)hs * fsx * sc, fh = (float)hs * sc;
    int hw = rnd_i(fw), hh = rnd_i(fh);
    if (hw < 1) hw = 1;
    if (hh < 1) hh = 1;
    int x = cx - hw, y = cy - hh, w = 2 * hw, h = 2 * hh;
    px_t scol = c->sym >= 0 ? SYM_COL[c->sym & 15] : sp_th.accent;
    px_t edge = up ? scol : sp_th.accent;

    if (up) {
        if (a > 100)
            sp_fill(x, y, w, h, RGB(7, 14, 30));
        if (w > 4 && h > 4)
            sp_fill_add(x + 2, y + 2, w - 4, h - 4, sp_scale(scol, (int)((0.10f + c->glow * 0.35f) * al * 256)));
    } else {
        if (a > 100)
            sp_fill(x, y, w, h, hover ? RGB(14, 28, 56) : RGB(6, 12, 26));
        int in = size > 36 ? 5 : 4;
        if (hw > in + 1 && hh > in + 1) {
            px_t dc = sp_scale(sp_th.accent, (hover ? 62 : 28) * a >> 8);
            sp_line_add(x + in, y + in, x + w - 1 - in, y + h - 1 - in, dc);
            sp_line_add(x + w - 1 - in, y + in, x + in, y + h - 1 - in, dc);
        }
        /* the small bolt on the back: two triangles */
        float gk = (float)size / 62.0f * sc, gkx = gk * fsx;
        px_t gc = sp_scale(sp_th.accent, (hover ? 200 : 100) * a >> 8);
        sp_tri(cx + rnd_i(2 * gkx), cy + rnd_i(-9 * gk), cx + rnd_i(-6 * gkx), cy + rnd_i(1 * gk),
               cx + rnd_i(1 * gkx), cy + rnd_i(1 * gk), gc);
        sp_tri(cx + rnd_i(-2 * gkx), cy + rnd_i(9 * gk), cx + rnd_i(6 * gkx), cy + rnd_i(-1 * gk),
               cx + rnd_i(-1 * gkx), cy + rnd_i(-1 * gk), gc);
    }

    if (up || hover)
        sp_glow_frame(x, y, w, h, sp_scale(edge, a));
    else
        sp_frame(x, y, w, h, sp_scale(edge, 123 * a >> 8));

    if ((up || hover || c->flash > 0.15f) && w > 8 && h > 8) {
        float jag = (up ? 2.4f : 1.7f) * jagged * K;
        float ba = c->flash > (up ? 0.85f : 0.6f) ? c->flash : up ? 0.85f : 0.6f;
        px_t bc = sp_scale(c->flash > 0.25f ? SP_WHITE : sp_mix(edge, SP_WHITE, 110), (int)(ba * al * 200));
        uint32_t sb = seed * 17u;
        zig(x, y, x + w - 1, y, jag, sb + 1, bc);
        zig(x + w - 1, y + h - 1, x, y + h - 1, jag, sb + 2, bc);
        if (up || c->flash > 0.25f) {
            zig(x + w - 1, y, x + w - 1, y + h - 1, jag, sb + 3, bc);
            zig(x, y + h - 1, x, y, jag, sb + 4, bc);
        }
    }

    if (up && c->sym >= 0 && hw >= 2)
        draw_symbol(c->sym, (float)cx, (float)cy, (float)size * 0.34f * fsx * sc, (float)size * 0.34f * sc,
                    sp_scale(scol, a));

    if (c->flash > 0.02f)
        sp_fill_add(x, y, w, h, sp_scale(sp_th.bright, (int)(c->flash * 0.45f * 256)));
}

/* ---- drawing: the frame -------------------------------------------------------- */
static void draw(void)
{
    sp_backdrop(0);

    for (int i = 0; i < NMOTE; i++) {
        const mote_t *m = &motes[i];
        float tw = 0.3f + 0.7f * fabsf(sp_sin(gtime * 2 + m->ph));
        px_t c = sp_scale(sp_th.bright, (int)(tw * 0.3f * 256));
        int x = (int)(m->x * SP_W), y = 44 + (int)(m->y * (SP_H - 44));
        sp_px_add(x, y, c);
        if (i & 1)
            sp_px_add(x + 1, y, c);
    }

    sp_hud_row("SCORE", sp_fmt("%d", pts), "PAIRS", sp_fmt("%d", pairs), NULL, NULL);

    /* the charge and the combo */
    float ratio = df ? energy / df->max_energy : 0;
    px_t bc = sp_th.accent;
    if (ratio < 0.28f)
        bc = sp_mix(SP_RED, SP_GOLD, (int)(128 + 127 * sp_sin(gtime * 12)));
    sp_text(SP_F_S, 20, 47, "CHARGE", sp_th.bright);
    sp_bar(68, 49, 124, 6, ratio, bc);
    int fw = (int)(124 * ratio);
    if (fw > 2 && ratio >= 0.28f)       /* the page's bar runs from the accent to white */
        sp_fill_add(68 + fw * 2 / 3, 49, fw - fw * 2 / 3, 6, sp_scale(SP_WHITE, 110));
    sp_text_r(SP_F_M, 220, 44, sp_fmt("x%d", combo), SP_GOLD);

    float jagged = df ? df->jag : 1;
    for (int i = 0; i < ncards; i++) {
        int cx, cy;
        card_centre(i, &cx, &cy);
        const card_t *c = &cards[i];
        bool hover = !over && i == cur && c->phase == PH_READY && !c->target;
        draw_card(c, cx + shx, cy + shy, csize, hover, (uint32_t)(seed_tick + i * 7), jagged, gtime);
    }

    /* the cursor: a bright frame in the gap around its card, seen on every kind of slot */
    if (!over && ncards) {
        int cx, cy, hs = csize / 2 + 2;
        card_centre(cur, &cx, &cy);
        cx += shx; cy += shy;
        px_t cc = sp_mix(sp_th.bright, SP_WHITE, (int)(128 + 127 * sp_sin(gtime * 9)));
        int l = csize / 4, x0 = cx - hs, y0 = cy - hs, x1 = cx - hs + 2 * hs - 1 + (csize & 1), y1 = cy - hs + 2 * hs - 1 + (csize & 1);
        sp_frame(x0, y0, x1 - x0 + 1, y1 - y0 + 1, sp_scale(cc, 150));
        /* corner brackets, two pixels thick */
        for (int k = 0; k < 2; k++) {
            sp_fill(x0 - k, y0 - k, l, 1, cc);       sp_fill(x0 - k, y0 - k, 1, l, cc);
            sp_fill(x1 - l + 1 + k, y0 - k, l, 1, cc); sp_fill(x1 + k, y0 - k, 1, l, cc);
            sp_fill(x0 - k, y1 + k, l, 1, cc);       sp_fill(x0 - k, y1 - l + 1 + k, 1, l, cc);
            sp_fill(x1 - l + 1 + k, y1 + k, l, 1, cc); sp_fill(x1 + k, y1 - l + 1 + k, 1, l, cc);
        }
    }

    /* chain lightning between a matched pair */
    for (int i = 0; i < NBOLT; i++) {
        const bolt_t *b = &bolts[i];
        if (b->life <= 0)
            continue;
        int a = (int)(b->life / b->max * 256);
        uint32_t seed = (uint32_t)(seed_tick + (int)(b->life * 40));
        int jag = rnd_i((i ? 9.0f : 14.0f) * jagged * K);
        if (i == 0) {
            sp_bolt(b->x1 + shx, b->y1 + shy, b->x2 + shx, b->y2 + shy, jag, seed, sp_scale(b->col, a));
        } else {                        /* the white one: thin */
            enum { N = 7 };
            float dx = (float)(b->x2 - b->x1), dy = (float)(b->y2 - b->y1);
            float len = sqrtf(dx * dx + dy * dy);
            if (len < 1)
                continue;
            int px = b->x1, py = b->y1;
            for (int k = 1; k <= N; k++) {
                float t = (float)k / N;
                float n = k < N ? ((float)(sp_hash(seed * 13u + (uint32_t)k) & 1023) / 511.5f - 1) * (float)jag * sp_sin(t * SP_PI) : 0;
                int x = rnd_i((float)b->x1 + dx * t - dy / len * n), y = rnd_i((float)b->y1 + dy * t + dx / len * n);
                sp_line_add(px + shx, py + shy, x + shx, y + shy, sp_scale(SP_WHITE, a));
                px = x; py = y;
            }
        }
    }

    if (sparks)
        for (int i = 0; i < NSPARK; i++) {
            const spark_t *s = &sparks[i];
            if (s->life <= 0)
                continue;
            int a = (int)(s->life / 0.58f * 256);
            px_t c = sp_scale(s->col, a > 256 ? 256 : a);
            int sz = s->size >= 1.8f ? 2 : 1;
            sp_fill_add((int)s->x + shx, (int)s->y + shy, sz, sz, c);
        }

    for (int i = 0; i < NPOP; i++) {
        const pop_t *p = &pops[i];
        if (p->life <= 0)
            continue;
        int a = (int)(p->life / 0.95f * 1.4f * 256);
        int w = sp_text_w(SP_F_M, p->txt);
        int x = sp_clampi((int)p->x - w / 2, 16, SP_W - 16 - w), y = (int)p->y - 7;
        if (y < 58) y = 58;
        sp_text(SP_F_M, x + shx, y + shy, p->txt, sp_scale(SP_GOLD, a > 256 ? 256 : a));
    }

    if (intro > 0 && !over)
        sp_banner(SP_W / 2, gy0 + (rows * (csize + cgap) - cgap) / 2 - 10, "FIND THE PAIRS", sp_th.bright);

    if (flash_a > 0.01f)
        sp_fill_add(0, 0, SP_W, SP_H, sp_scale(flash_col, (int)(flash_a * 256)));
}

static int32_t score(void) { return pts; }
static const char *verdict(void) { return "POWER DEPLETED"; }

/* ---- the card in the launcher -------------------------------------------------- */
/* A 6 x 3 matrix: two cards turn up, match, flash, vanish, and come back
 * one after the other. */
static void icon(int cx, int cy, float t)
{
    enum { C = 6, R = 3, S = 26, G = 4 };
    float cyc = t / 3.6f;
    int n = (int)cyc;
    float p = (cyc - (float)n) * 3.6f;          /* seconds into this round */
    uint32_t h = sp_hash((uint32_t)n * 2654435761u + 7u);
    int ia = (int)(h % (C * R)), ib = (int)((h >> 8) % (C * R - 1));
    if (ib >= ia)
        ib++;
    int sym = (int)(h >> 16 & 15);
    int x0 = cx - (C * S + (C - 1) * G) / 2 + S / 2, y0 = cy - (R * S + (R - 1) * G) / 2 + S / 2;
    int ax = 0, ay = 0, bx = 0, by = 0;

    for (int i = 0; i < C * R; i++) {
        card_t c = { .sym = (int8_t)sym, .pend = -1, .phase = PH_READY };
        int x = x0 + (i % C) * (S + G), y = y0 + (i / C) * (S + G);
        if (i == ia || i == ib) {
            float t0 = i == ia ? 0.3f : 0.8f;            /* turns up */
            float back = i == ia ? 2.5f : 3.1f;          /* comes back */
            if (i == ia) { ax = x; ay = y; } else { bx = x; by = y; }
            if (p < 1.5f) {
                c.flip = sp_clampf((p - t0) * 8.5f, 0, 1);
                c.glow = p > 1.0f ? 1 - (p - 1.0f) * 2 : 0;
            } else if (p < 1.72f) {
                c.phase = PH_VANISH; c.flip = 1; c.prog = (p - 1.5f) * 4.6f;
            } else if (p < back) {
                c.phase = PH_EMPTY; c.delay = back - p;
            } else if (p < back + 0.32f) {
                c.phase = PH_SPAWN; c.prog = (p - back) * 3.1f; c.flash = 1 - (p - back) * 1.9f;
            } else {
                c.flash = sp_clampf(1 - (p - back) * 1.9f, 0, 1);
            }
        }
        draw_card(&c, x, y, S, false, (uint32_t)((int)(t * 12) + i * 7), 1, t);
    }
    if (p > 1.0f && p < 1.4f)
        sp_bolt(ax, ay, bx, by, 6, (uint32_t)(t * 30), sp_scale(SYM_COL[sym], (int)((1.4f - p) * 2.5f * 256)));
}

#ifdef SP_HOST
/* for the test player: what = 0 cursor, 1 number of cards, 2 columns,
 * 3 phase of card i, 4 symbol of card i, 5 card i is (turning) face up,
 * 6 a match is being resolved */
int fluxpair_peek(int what, int i);
int fluxpair_peek(int what, int i)
{
    switch (what) {
    case 0: return cur;
    case 1: return ncards;
    case 2: return cols;
    case 3: return cards[i].phase;
    case 4: return cards[i].sym;
    case 5: return cards[i].target;
    case 6: return res_timer > 0 && res_type == RES_MATCH;
    case 7: return (int)(energy * 100);
    }
    return 0;
}
#endif

const sp_game_t game_fluxpair = {
    .name = "FLUXPAIR", .sub = "ASYNC PAIR MATRIX",
    .help = { "STICK: MOVE THE FRAME", "B: FLIP THE CARD", "FIND PAIRS, KEEP THE CHARGE" },
    .unit = "", .decimals = 0,
    .start = start, .update = update, .draw = draw, .score = score,
    .verdict = verdict, .icon = icon,
};
