/* serpex.c -- SERPEX: NEON SNAKE.
 *
 * A glowing viper on a 22 x 22 grid inside an electric fence. Cores eaten
 * quickly one after the other build a surge (x2 .. x8); every fifth core a
 * golden orb appears for a while: a big bonus, and it trims the tail.
 */
#include <math.h>
#include <stdlib.h>
#include "../sp.h"

#define GRID  22
#define CELLS (GRID * GRID)
#define CS    10                    /* pixels per cell */
#define AX    10                    /* the arena: 220 x 220 */
#define AY    44
#define ASZ   (GRID * CS)
#define CAP   512                   /* ring of segments, a power of two */

#define C_CORE  RGB(89, 240, 255)
#define C_GOLD  RGB(255, 225, 77)
#define C_MINT  RGB(89, 255, 158)
#define C_CRASH RGB(255, 42, 70)

#define NSPARK 128
#define NRING  8
#define NBOLT  6
#define NPOP   6
#define NPULSE 6
#define NCIRC  6
#define NMOTE  30

/* 0 up, 1 right, 2 down, 3 left */
static const int8_t DX[4] = { 0, 1, 0, -1 }, DY[4] = { -1, 0, 1, 0 };
#define OPP(d) (((d) + 2) & 3)

typedef struct {
    float base_hz, max_hz, accel, window, jag;
    int bolt_rate, bpm;
} diff_t;
static const diff_t DIFFS[3] = {
    {  7.4f, 13.5f, 0.14f, 5.5f, 1.00f, 12, 122 },
    { 10.2f, 17.5f, 0.19f, 4.5f, 1.38f, 16, 142 },
    { 13.4f, 21.5f, 0.23f, 3.8f, 1.78f, 21, 164 },
};

typedef struct { float x, y, vx, vy, life; px_t col; uint8_t big; } spark_t;
typedef struct { float x, y, max_r, life; px_t col; } ring_t;
typedef struct { int16_t x0, y0, x1, y1; float life, max; } bolt_t;
typedef struct { float x, y, life, max; px_t col; char text[16]; } pop_t;
typedef struct { float pos; px_t col; bool on; } pulse_t;
typedef struct { float pos, speed, len; int8_t dir; uint8_t horiz, line; } circ_t;
typedef struct { float x, y, vx, vy, phase; uint8_t big; } mote_t;

enum { ST_READY, ST_PLAY, ST_DYING, ST_OVER };

typedef struct {
    uint8_t sx[CAP], sy[CAP];       /* the snake, head first, from hd on */
    uint8_t mark[CELLS];            /* scratch: finding a free cell */
    float glow[CELLS];              /* afterglow of the cells passed */
    spark_t sparks[NSPARK];
    ring_t rings[NRING];
    bolt_t bolts[NBOLT];
    pop_t pops[NPOP];
    pulse_t pulses[NPULSE];
    circ_t circ[NCIRC];
    mote_t motes[NMOTE];
} big_t;

static big_t *B;
static const diff_t *df;
static int state;
static float state_t;
static int hd, n;                   /* ring: head index, length */
static int dir, grow;
static int8_t q[2];
static int qn;
static int tpx, tpy;                /* the cell the tail is leaving */
static bool fresh;                  /* no step yet: nothing to interpolate */
static float acc, step_time;
static int food_x, food_y;
static bool bonus_on;
static int bonus_x, bonus_y;
static float bonus_t;
#define BONUS_TIME 7.2f
static int combo;
static float combo_t;
static int32_t pts;
static int cores;
static bool conquered;
static float shake, flash, beat, beat_acc, gtime;
static px_t flash_col;
static int beat_step;
static int ox, oy;                  /* this frame's shake */

#define SX(i) (B->sx[(hd + (i)) & (CAP - 1)])
#define SY(i) (B->sy[(hd + (i)) & (CAP - 1)])
static inline int cpx(int cx) { return AX + cx * CS + CS / 2; }
static inline int cpy(int cy) { return AY + cy * CS + CS / 2; }

/* ---- effects ------------------------------------------------------------------ */
static void sparks_add(float x, float y, px_t col, int count, float speed)
{
    for (int i = 0, k = 0; i < count && k < NSPARK; k++) {
        spark_t *s = &B->sparks[k];
        if (s->life > 0)
            continue;
        float a = sp_rndf() * SP_TAU, v = speed * (0.28f + sp_rndf() * 0.85f);
        s->x = x; s->y = y;
        s->vx = sp_cos(a) * v; s->vy = sp_sin(a) * v;
        s->life = 0.25f + sp_rndf() * 0.38f;
        s->col = col;
        s->big = sp_rnd(3) == 0;
        i++;
    }
}

static void ring_add(float x, float y, px_t col, float max_r)
{
    ring_t *best = &B->rings[0];
    for (int i = 0; i < NRING; i++)
        if (B->rings[i].life < best->life)
            best = &B->rings[i];
    best->x = x; best->y = y; best->col = col; best->max_r = max_r; best->life = 0.38f;
}

static void pop_add(float x, float y, const char *text, px_t col, float life)
{
    pop_t *best = &B->pops[0];
    for (int i = 0; i < NPOP; i++)
        if (B->pops[i].life < best->life)
            best = &B->pops[i];
    best->x = x; best->y = y; best->col = col; best->life = best->max = life;
    int k = 0;
    for (; text[k] && k < (int)sizeof best->text - 1; k++)
        best->text[k] = text[k];
    best->text[k] = 0;
}

static void pulse_add(px_t col)
{
    for (int i = 0; i < NPULSE; i++)
        if (!B->pulses[i].on) {
            B->pulses[i].on = true; B->pulses[i].pos = 0; B->pulses[i].col = col;
            return;
        }
}

static void circ_new(circ_t *c, bool anywhere)
{
    c->dir = sp_rnd(2) ? 1 : -1;
    c->horiz = (uint8_t)sp_rnd(2);
    c->line = (uint8_t)(1 + sp_rnd(GRID - 1));
    c->pos = anywhere ? sp_rndf() : (c->dir > 0 ? -0.15f : 1.15f);
    c->speed = 0.24f + sp_rndf() * 0.36f;
    c->len = 0.14f + sp_rndf() * 0.18f;
}

static void add_score(int p, float x, float y, px_t col)
{
    pts += p;
    pop_add(x, y, sp_fmt("+%d", p), col, 0.95f);
}

/* ---- the rules ---------------------------------------------------------------- */
static bool free_cell(int *x, int *y)
{
    for (int i = 0; i < CELLS; i++)
        B->mark[i] = 0;
    for (int i = 0; i < n; i++)
        B->mark[SY(i) * GRID + SX(i)] = 1;
    B->mark[food_y * GRID + food_x] = 1;
    if (bonus_on)
        B->mark[bonus_y * GRID + bonus_x] = 1;
    int cnt = 0;
    for (int i = 0; i < CELLS; i++)
        cnt += !B->mark[i];
    if (!cnt)
        return false;
    int k = sp_rnd(cnt);
    for (int i = 0; i < CELLS; i++)
        if (!B->mark[i] && k-- == 0) {
            *x = i % GRID; *y = i / GRID;
            return true;
        }
    return false;
}

static void die(bool won)
{
    state = ST_DYING;
    state_t = 0.95f;
    conquered = won;
    float hx = (float)cpx(SX(0)), hy = (float)cpy(SY(0));
    sparks_add(hx, hy, sp_th.bright, 34, 160);
    sparks_add(hx, hy, C_CRASH, 20, 127);
    ring_add(hx, hy, C_CRASH, CS * 5.2f);
    for (int i = 0; i < 4 && i < NBOLT; i++) {
        float a = sp_rndf() * SP_TAU;
        bolt_t *b = &B->bolts[i];
        b->x0 = (int16_t)hx; b->y0 = (int16_t)hy;
        b->x1 = (int16_t)(hx + sp_cos(a) * CS * 5); b->y1 = (int16_t)(hy + sp_sin(a) * CS * 5);
        b->life = b->max = 0.4f;
    }
    shake = 9;
    flash = 0.5f;
    flash_col = C_CRASH;
    sp_snd_flush();
    sp_noise(30);
    sp_sweep(360, 60, 380);
}

static void spawn_food(void)
{
    int x, y;
    if (!free_cell(&x, &y)) {       /* the board is full */
        pts += 10000;
        die(true);
        return;
    }
    food_x = x; food_y = y;
    ring_add((float)cpx(x), (float)cpy(y), C_CORE, CS * 2.4f);
}

static void spawn_bonus(void)
{
    int x, y;
    if (!free_cell(&x, &y))
        return;
    bonus_on = true;
    bonus_x = x; bonus_y = y;
    bonus_t = BONUS_TIME;
    ring_add((float)cpx(x), (float)cpy(y), C_GOLD, CS * 3.2f);
}

static void step(void)
{
    fresh = false;
    if (qn) {
        int d = q[0];
        q[0] = q[1];
        qn--;
        if (d != OPP(dir) && d != dir) {
            dir = d;
            sp_sweep(920, 480, 28);
            sparks_add((float)cpx(SX(0)), (float)cpy(SY(0)), sp_th.bright, 5, 57);
        }
    }
    int nx = SX(0) + DX[dir], ny = SY(0) + DY[dir];
    tpx = SX(n - 1); tpy = SY(n - 1);   /* stays there if nothing moves */
    if (nx < 0 || nx >= GRID || ny < 0 || ny >= GRID) {
        die(false);
        return;
    }
    /* the tip of the tail gets out of the way, unless the snake grows */
    int check = grow > 0 ? n : n - 1;
    for (int i = 0; i < check; i++)
        if (SX(i) == nx && SY(i) == ny) {
            die(false);
            return;
        }

    hd = (hd - 1) & (CAP - 1);
    B->sx[hd] = (uint8_t)nx; B->sy[hd] = (uint8_t)ny;
    n++;
    B->glow[ny * GRID + nx] = 1.0f;
    if (grow > 0)
        grow--;
    else
        n--;

    float px = (float)cpx(nx), py = (float)cpy(ny);
    if (nx == food_x && ny == food_y) {
        cores++;
        grow++;
        combo = combo_t > 0 ? (combo < 8 ? combo + 1 : 8) : 1;
        combo_t = df->window;
        add_score(100 * combo, px, py - 8, combo >= 3 ? C_GOLD : sp_th.bright);
        sparks_add(px, py, C_CORE, 18, 117);
        ring_add(px, py, C_CORE, CS * 2.8f);
        pulse_add(SP_WHITE);
        if (shake < 3) shake = 3;
        unsigned base = 360u + (unsigned)(combo - 1) * 75u;
        sp_snd_flush();
        sp_sweep(base * 2, base * 33 / 10, 70);
        sp_sweep(base * 3, base * 42 / 10, 40);

        float hz = df->base_hz + (float)cores * df->accel;
        if (hz > df->max_hz) hz = df->max_hz;
        step_time = 1.0f / hz;

        spawn_food();
        if (!bonus_on && cores % 5 == 0)
            spawn_bonus();
    }

    if (bonus_on && nx == bonus_x && ny == bonus_y) {
        bonus_on = false;
        add_score(400 * combo, px, py - 9, C_GOLD);
        sparks_add(px, py, C_GOLD, 28, 147);
        ring_add(px, py, C_GOLD, CS * 4.2f);
        pulse_add(C_GOLD);
        if (combo_t < df->window) combo_t = df->window;
        flash = 0.24f;
        flash_col = C_GOLD;
        shake = 5;
        sp_snd_flush();
        sp_tone(1046, 50); sp_tone(1318, 50); sp_tone(1568, 50); sp_tone(2093, 90);

        if (n > 11) {               /* the overcharge burns three segments off the tail */
            for (int k = 0; k < 3; k++) {
                n--;
                tpx = SX(n); tpy = SY(n);
                sparks_add((float)cpx(tpx), (float)cpy(tpy), C_GOLD, 8, 80);
            }
            pop_add(px, py + 9, "TAIL TRIM -3!", C_MINT, 1.0f);
        }
    }
}

static void queue_turn(int d)
{
    int last = qn ? q[qn - 1] : dir;
    if (d == last || d == OPP(last))
        return;
    if (qn < 2) q[qn++] = (int8_t)d;
    else q[1] = (int8_t)d;
}

static void start(int mode)
{
    df = &DIFFS[sp_clampi(mode, 0, 2)];
    B = sp_alloc(sizeof *B);
    state = ST_READY;
    state_t = 0.8f;
    pts = 0; cores = 0; combo = 1; combo_t = 0;
    conquered = false;
    dir = 1; qn = 0; grow = 0; acc = 0; fresh = true;
    step_time = 1.0f / df->base_hz;
    bonus_on = false;
    shake = 0; flash = 0; beat = 0; beat_acc = 0; beat_step = 0; gtime = 0;
    ox = oy = 0;
    hd = 0; n = 4;
    food_x = GRID / 2 + 5; food_y = GRID / 2;
    if (!B)
        return;
    for (int i = 0; i < 4; i++) {
        B->sx[i] = (uint8_t)(GRID / 2 - 1 - i);
        B->sy[i] = GRID / 2;
    }
    tpx = SX(3); tpy = SY(3);
    for (int i = 0; i < NMOTE; i++) {
        mote_t *m = &B->motes[i];
        m->x = sp_rndf(); m->y = sp_rndf();
        m->vx = (sp_rndf() - 0.5f) * 0.025f;
        m->vy = -0.008f - sp_rndf() * 0.022f;
        m->big = sp_rnd(3) == 0;
        m->phase = sp_rndf() * SP_TAU;
    }
    for (int i = 0; i < NCIRC; i++)
        circ_new(&B->circ[i], true);
    sp_sweep(440, 1320, 120);
}

static bool update(const sp_in_t *in, float dt)
{
    if (!B)
        return false;
    gtime += dt;
    if (shake > 0) { shake -= dt * 19; if (shake < 0) shake = 0; }
    if (flash > 0) { flash -= dt * 1.8f; if (flash < 0) flash = 0; }
    if (beat > 0) { beat -= dt * 3.4f; if (beat < 0) beat = 0; }
    ox = oy = 0;
    if (shake > 0.2f) {
        ox = (int)lroundf((sp_rndf() - 0.5f) * shake);
        oy = (int)lroundf((sp_rndf() - 0.5f) * shake);
    }

    for (int i = 0; i < NMOTE; i++) {
        mote_t *m = &B->motes[i];
        m->x += m->vx * dt; m->y += m->vy * dt;
        if (m->y < -0.02f) { m->y = 1.02f; m->x = sp_rndf(); }
        if (m->x < -0.02f) m->x = 1.02f;
        else if (m->x > 1.02f) m->x = -0.02f;
    }
    float cmul = 1.0f + (float)(combo - 1) * 0.14f;
    for (int i = 0; i < NCIRC; i++) {
        circ_t *c = &B->circ[i];
        c->pos += (float)c->dir * c->speed * cmul * dt;
        if (c->pos < -0.35f || c->pos > 1.35f)
            circ_new(c, false);
    }
    for (int i = 0; i < CELLS; i++)
        if (B->glow[i] > 0) {
            B->glow[i] -= dt * 1.15f;
            if (B->glow[i] < 0) B->glow[i] = 0;
        }
    float fr = expf(-3.71f * dt);   /* 0.94 per 1/60 s */
    for (int i = 0; i < NSPARK; i++) {
        spark_t *s = &B->sparks[i];
        if (s->life <= 0)
            continue;
        s->x += s->vx * dt; s->y += s->vy * dt;
        s->vx *= fr; s->vy *= fr;
        s->life -= dt;
    }
    for (int i = 0; i < NRING; i++)
        if (B->rings[i].life > 0) B->rings[i].life -= dt;
    for (int i = 0; i < NBOLT; i++)
        if (B->bolts[i].life > 0) B->bolts[i].life -= dt;
    for (int i = 0; i < NPOP; i++)
        if (B->pops[i].life > 0) { B->pops[i].y -= dt * 21; B->pops[i].life -= dt; }
    for (int i = 0; i < NPULSE; i++)
        if (B->pulses[i].on) {
            B->pulses[i].pos += dt * 18;
            if (B->pulses[i].pos >= (float)(n - 1)) B->pulses[i].on = false;
        }

    if (state == ST_READY || state == ST_PLAY) {
        /* two passes, so that two directions in one frame queue in the order that works */
        for (int pass = 0; pass < 2; pass++)
            for (int d = 0; d < 4; d++) {
                static const uint8_t bit[4] = { SP_UP, SP_RIGHT, SP_DOWN, SP_LEFT };
                if (in->pressed & bit[d])
                    queue_turn(d);
            }
    }

    if (state == ST_READY) {
        state_t -= dt;
        if (state_t <= 0)
            state = ST_PLAY;
    } else if (state == ST_PLAY) {
        float bpm = (float)df->bpm + fminf(24.0f, (float)cores * 0.7f);
        float bi = 60.0f / (bpm * 2);
        beat_acc += dt;
        if (beat_acc >= bi) {
            beat_acc -= bi;
            if (beat_step % 2 == 0) {
                float e = beat_step % 4 == 0 ? 1.0f : 0.55f;
                if (beat < e) beat = e;
            }
            beat_step++;
        }
        if (combo_t > 0) {
            combo_t -= dt;
            if (combo_t <= 0) { combo_t = 0; combo = 1; }
        }
        if (bonus_on) {
            bonus_t -= dt;
            if (bonus_t <= 0) bonus_on = false;
        }
        acc += dt;
        while (acc >= step_time && state == ST_PLAY) {
            acc -= step_time;
            step();
        }
    } else if (state == ST_DYING) {
        state_t -= dt;
        if (state_t <= 0) {
            state = ST_OVER;
            return false;
        }
    } else
        return false;
    return true;
}

/* ---- drawing ------------------------------------------------------------------ */
/* a small jagged line: `steps` pieces, the ends stay where they are */
static void zig(int x0, int y0, int x1, int y1, float jag, int steps, uint32_t seed, px_t c, px_t halo)
{
    float dx = (float)(x1 - x0), dy = (float)(y1 - y0);
    float len = sqrtf(dx * dx + dy * dy);
    if (len < 1)
        return;
    float nx = -dy / len, ny = dx / len;
    int ax = x0, ay = y0;
    for (int i = 1; i <= steps; i++) {
        int bx = x1, by = y1;
        if (i < steps) {
            float t = (float)i / (float)steps;
            uint32_t h = sp_hash(seed * 2654435761u + (uint32_t)i * 7919u);
            float off = ((float)(h & 1023) / 511.5f - 1.0f) * jag * sp_sin(t * SP_PI);
            bx = (int)floorf((float)x0 + dx * t + nx * off);
            by = (int)floorf((float)y0 + dy * t + ny * off);
        }
        if (halo) {
            sp_line_add(ax + 1, ay, bx + 1, by, halo);
            sp_line_add(ax, ay + 1, bx, by + 1, halo);
        }
        sp_line(ax, ay, bx, by, c);
        ax = bx; ay = by;
    }
}

/* a horizontal or vertical streak inside the arena */
static void streak(int horiz, int line, float a, float b, px_t c)
{
    int p0 = (int)(fminf(a, b) * ASZ), p1 = (int)(fmaxf(a, b) * ASZ);
    if (p0 < 0) p0 = 0;
    if (p1 > ASZ) p1 = ASZ;
    if (p1 <= p0)
        return;
    if (horiz) sp_fill_add(AX + ox + p0, AY + oy + line * CS, p1 - p0, 1, c);
    else       sp_fill_add(AX + ox + line * CS, AY + oy + p0, 1, p1 - p0, c);
}

/* the snake's line: 0 = head (between two cells), 1 .. n-1 = cells, n = tip of the tail */
static void snake_pt(int i, float t, int *x, int *y)
{
    if (i <= 0) {
        *x = (int)lroundf(sp_lerp((float)cpx(SX(1)), (float)cpx(SX(0)), t));
        *y = (int)lroundf(sp_lerp((float)cpy(SY(1)), (float)cpy(SY(0)), t));
    } else if (i < n) {
        *x = cpx(SX(i)); *y = cpy(SY(i));
    } else {
        *x = (int)lroundf(sp_lerp((float)cpx(tpx), (float)cpx(SX(n - 1)), t));
        *y = (int)lroundf(sp_lerp((float)cpy(tpy), (float)cpy(SY(n - 1)), t));
    }
    *x += ox; *y += oy;
}

static void seg_rect(int ax, int ay, int bx, int by, int h, px_t c)
{
    int x0 = ax < bx ? ax : bx, x1 = ax < bx ? bx : ax;
    int y0 = ay < by ? ay : by, y1 = ay < by ? by : ay;
    sp_fill(x0 - h, y0 - h, x1 - x0 + 2 * h, y1 - y0 + 2 * h, c);
}

/* the part of the square around b that is not the cell around a */
static void aura_part(int ax, int ay, int bx, int by, px_t c)
{
    const int h = CS / 2;
    int x0 = (ax < bx ? ax : bx) - h, x1 = (ax < bx ? bx : ax) + h;
    int y0 = (ay < by ? ay : by) - h, y1 = (ay < by ? by : ay) + h;
    if (bx > ax) x0 = ax + h; else if (bx < ax) x1 = ax - h;
    else if (by > ay) y0 = ay + h; else if (by < ay) y1 = ay - h;
    else return;
    sp_fill_add(x0, y0, x1 - x0, y1 - y0, c);
}

static void head_poly(int hx, int hy, const float *loc, int np, px_t c)
{
    int16_t p[12];
    for (int i = 0; i < np; i++) {
        float lx = loc[2 * i], ly = loc[2 * i + 1], rx, ry;
        switch (dir) {
        case 1:  rx = lx;  ry = ly;  break;
        case 2:  rx = -ly; ry = lx;  break;
        case 3:  rx = -lx; ry = -ly; break;
        default: rx = ly;  ry = -lx; break;
        }
        p[2 * i] = (int16_t)floorf((float)hx + rx);
        p[2 * i + 1] = (int16_t)floorf((float)hy + ry);
    }
    sp_poly_fill(p, np, c);
}

static void head_px(int hx, int hy, float lx, float ly, px_t c)
{
    float rx, ry;
    switch (dir) {
    case 1:  rx = lx;  ry = ly;  break;
    case 2:  rx = -ly; ry = lx;  break;
    case 3:  rx = -lx; ry = -ly; break;
    default: rx = ly;  ry = -lx; break;
    }
    sp_px((int)floorf((float)hx + rx), (int)floorf((float)hy + ry), c);
}

static void draw_snake(uint32_t tick)
{
    float t = (state == ST_PLAY && !fresh) ? sp_clampf(acc / step_time, 0, 1) : 1.0f;
    int ax, ay, bx, by;

    /* the wide aura: once per cell, so it does not add up at the bends */
    px_t aura = sp_scale(sp_th.accent, 61);
    for (int i = 1; i < n; i++)
        sp_fill_add(AX + ox + SX(i) * CS, AY + oy + SY(i) * CS, CS, CS, aura);
    snake_pt(1, t, &ax, &ay); snake_pt(0, t, &bx, &by);
    aura_part(ax, ay, bx, by, aura);
    snake_pt(n - 1, t, &ax, &ay); snake_pt(n, t, &bx, &by);
    aura_part(ax, ay, bx, by, aura);

    /* the body, thinner towards the tail, then its bright core */
    for (int pass = 0; pass < 2; pass++) {
        snake_pt(n, t, &ax, &ay);
        for (int i = n - 1; i >= 0; i--) {
            snake_pt(i, t, &bx, &by);
            if (pass == 0) {
                float taper = 0.42f + 0.58f * (1.0f - (float)(i + 1) / (float)n);
                seg_rect(ax, ay, bx, by, taper > 0.6f ? 3 : 2, sp_th.accent);
            } else
                seg_rect(ax, ay, bx, by, 1, sp_th.bright);
            ax = bx; ay = by;
        }
    }

    /* lightning running through it */
    int stride = n / 10 > 1 ? n / 10 : 1;
    px_t spine = sp_mix(sp_th.bright, SP_WHITE, 210);
    for (int i = 0; i < n; i += stride) {
        int j = i + stride < n ? i + stride : n;
        snake_pt(i, t, &ax, &ay); snake_pt(j, t, &bx, &by);
        zig(ax, ay, bx, by, 2.2f * df->jag, 4, tick + (uint32_t)i * 5u, spine,
            stride > 1 ? sp_th.dim : 0);
    }

    /* the pulses that run down the body after a meal */
    for (int k = 0; k < NPULSE; k++) {
        pulse_t *p = &B->pulses[k];
        int s = (int)p->pos;
        if (!p->on || s >= n - 1)
            continue;
        float f = p->pos - (float)s;
        snake_pt(s, t, &ax, &ay); snake_pt(s + 1, t, &bx, &by);
        int x = ax + (int)((float)(bx - ax) * f), y = ay + (int)((float)(by - ay) * f);
        sp_disc_add(x, y, 5, sp_scale(p->col, 60));
        sp_disc(x, y, 3, p->col);
    }

    /* the head */
    int hx, hy;
    snake_pt(0, t, &hx, &hy);
    if (state == ST_PLAY) {         /* a spark to the fence when the head runs along it */
        int cx = SX(0), cy = SY(0);
        if (cx == 0 || cx == GRID - 1 || cy == 0 || cy == GRID - 1) {
            int wx = cx == 0 ? AX + ox - 1 : cx == GRID - 1 ? AX + ox + ASZ : hx;
            int wy = cy == 0 ? AY + oy - 1 : cy == GRID - 1 ? AY + oy + ASZ : hy;
            if (abs(hx - wx) + abs(hy - wy) < CS * 3 / 2)
                zig(hx, hy, wx, wy, 3, 3, tick + 77, SP_WHITE, sp_scale(C_GOLD, 160));
        }
    }
    static const float skull[] = { 5.8f, -0.6f, 0.7f, -4.6f, -4.2f, -3.4f, -4.2f, 3.4f, 0.7f, 4.6f, 5.8f, 0.6f };
    static const float crest[] = { 4.6f, -0.6f, 0.2f, -2.4f, -2.2f, -0.6f, -2.2f, 0.6f, 0.2f, 2.4f, 4.6f, 0.6f };
    sp_disc_add(hx, hy, 8, sp_scale(sp_th.accent, 60));
    head_poly(hx, hy, skull, 6, sp_th.accent);
    head_poly(hx, hy, crest, 6, SP_WHITE);
    head_px(hx, hy, 0.5f, -3.5f, RGB(4, 8, 20));
    head_px(hx, hy, 0.5f, 3.5f, RGB(4, 8, 20));
    head_px(hx, hy, 1.5f, -3.5f, C_GOLD);
    head_px(hx, hy, 1.5f, 3.5f, C_GOLD);
}

static void draw(void)
{
    sp_backdrop(0);
    if (!B) {
        sp_text_c(SP_F_M, SP_W / 2, 130, "NO MEMORY", SP_RED);
        return;
    }
    uint32_t tick = (uint32_t)(gtime * (float)df->bolt_rate);
    const int x0 = AX + ox, y0 = AY + oy;

    /* the floor of the arena */
    sp_fill(x0, y0, ASZ, ASZ, sp_mix(RGB(3, 7, 16), sp_th.bg2, 64));

    for (int i = 0; i < NMOTE; i++) {
        mote_t *m = &B->motes[i];
        float tw = 0.35f + 0.65f * fabsf(sp_sin(gtime * 2.2f + m->phase));
        px_t c = sp_scale(sp_th.bright, (int)(tw * 70));
        int x = (int)(m->x * SP_W), y = (int)(m->y * SP_H);
        if (m->big) sp_fill_add(x, y, 2, 2, c);
        else sp_px_add(x, y, c);
    }

    /* the reactor's dashed rings, turning under the grid */
    {
        float boost = 1.0f + (float)(combo - 1) * 0.22f;
        float alpha = 0.10f + beat * 0.07f + fminf(0.1f, (float)(combo - 1) * 0.015f);
        px_t c = sp_scale(sp_th.accent, (int)(alpha * 256));
        int cx = x0 + ASZ / 2, cy = y0 + ASZ / 2;
        for (int k = 0; k < 3; k++) {
            float r = ASZ * (0.16f + (float)k * 0.145f) * (1.0f + beat * 0.015f);
            float rot = gtime * (k % 2 == 0 ? 0.22f : -0.17f) * boost + (float)k;
            int parts = k + 1;      /* chords per dash */
            for (float a = 0; a < SP_TAU; a += 0.53f) {
                float e = fminf(a + 0.35f, SP_TAU);
                int px = cx + (int)(sp_cos(rot + a) * r), py = cy + (int)(sp_sin(rot + a) * r);
                for (int j = 1; j <= parts; j++) {
                    float b = a + (e - a) * (float)j / (float)parts;
                    int qx = cx + (int)(sp_cos(rot + b) * r), qy = cy + (int)(sp_sin(rot + b) * r);
                    sp_line_add(px, py, qx, qy, c);
                    px = qx; py = qy;
                }
            }
        }
    }

    /* the cells the snake has just left */
    for (int i = 0; i < CELLS; i++) {
        float g = B->glow[i];
        if (g > 0.04f)
            sp_fill_add(x0 + (i % GRID) * CS + 1, y0 + (i / GRID) * CS + 1, CS - 2, CS - 2,
                        sp_scale(sp_th.accent, (int)(g * 58)));
    }

    /* the grid */
    {
        px_t c = sp_scale(sp_th.accent, 24 + (int)(beat * 12));
        for (int i = 1; i < GRID; i++) {
            sp_fill_add(x0 + i * CS, y0, 1, ASZ, c);
            sp_fill_add(x0, y0 + i * CS, ASZ, 1, c);
        }
    }

    /* data running along the grid's lines: bright in front, fading behind */
    for (int i = 0; i < NCIRC; i++) {
        circ_t *c = &B->circ[i];
        float d = -(float)c->dir * c->len;
        streak(c->horiz, c->line, c->pos, c->pos + d * 0.2f, sp_scale(sp_th.bright, 80));
        streak(c->horiz, c->line, c->pos + d * 0.2f, c->pos + d * 0.5f, sp_scale(sp_th.accent, 70));
        streak(c->horiz, c->line, c->pos + d * 0.5f, c->pos + d, sp_scale(sp_th.accent, 30));
    }

    /* the fence */
    {
        int jag = (int)(2.07f * df->jag + 0.5f);
        int l = x0 - 1, r = x0 + ASZ, tp = y0 - 1, bt = y0 + ASZ;
        sp_bolt(l, tp, r, tp, jag, tick + 1, sp_th.accent);
        sp_bolt(r, tp, r, bt, jag, tick + 2, sp_th.accent);
        sp_bolt(r, bt, l, bt, jag, tick + 3, sp_th.accent);
        sp_bolt(l, bt, l, tp, jag, tick + 4, sp_th.accent);
    }

    /* the core */
    {
        int fx = cpx(food_x) + ox, fy = cpy(food_y) + oy;
        float pulse = 0.88f + 0.16f * sp_sin(gtime * 8);
        int big = pulse > 0.96f;
        sp_disc_add(fx, fy, big ? 7 : 6, sp_scale(C_CORE, 50));
        sp_disc_add(fx, fy, 4, sp_scale(C_CORE, 80));
        if (big) sp_disc(fx, fy, 3, C_CORE);
        else sp_fill(fx - 3, fy - 2, 6, 4, C_CORE), sp_fill(fx - 2, fy - 3, 4, 6, C_CORE);
        sp_fill(fx - 1, fy - 1, 2, 2, SP_WHITE);
        float a = gtime * 4.5f;
        zig(fx, fy, fx + (int)(sp_cos(a) * 7), fy + (int)(sp_sin(a) * 7), 2, 3, tick + 31,
            SP_WHITE, sp_scale(C_CORE, 120));
    }

    /* the golden orb with its time running out around it */
    if (bonus_on) {
        int bx = cpx(bonus_x) + ox, by = cpy(bonus_y) + oy;
        float br = 4.4f * (0.9f + 0.16f * sp_sin(gtime * 11));
        float ratio = sp_clampf(bonus_t / BONUS_TIME, 0, 1);
        sp_disc_add(bx, by, 8, sp_scale(C_GOLD, 56));
        for (float a = 0; a < ratio * SP_TAU; a += 0.14f)
            sp_px(bx + (int)lroundf(sp_sin(a) * 6.5f - 0.5f), by + (int)lroundf(-sp_cos(a) * 6.5f - 0.5f), C_GOLD);
        float rot = gtime * 3.2f, c = sp_cos(rot), s = sp_sin(rot);
        int16_t p[8] = {
            (int16_t)lroundf((float)bx + s * br),          (int16_t)lroundf((float)by - c * br),
            (int16_t)lroundf((float)bx + c * br * 0.85f),  (int16_t)lroundf((float)by + s * br * 0.85f),
            (int16_t)lroundf((float)bx - s * br),          (int16_t)lroundf((float)by + c * br),
            (int16_t)lroundf((float)bx - c * br * 0.85f),  (int16_t)lroundf((float)by - s * br * 0.85f),
        };
        sp_poly_fill(p, 4, C_GOLD);
        sp_fill(bx - 1, by - 1, 2, 2, SP_WHITE);
    }

    for (int i = 0; i < NRING; i++) {
        ring_t *r = &B->rings[i];
        if (r->life <= 0)
            continue;
        float a = r->life / 0.38f;
        float rad = 3 + (r->max_r - 3) * (1 - a);
        sp_circle_add((int)r->x + ox, (int)r->y + oy, (int)rad, sp_scale(r->col, (int)(a * 120)));
    }

    draw_snake(tick);

    for (int i = 0; i < NBOLT; i++) {
        bolt_t *b = &B->bolts[i];
        if (b->life <= 0)
            continue;
        sp_bolt(b->x0 + ox, b->y0 + oy, b->x1 + ox, b->y1 + oy, 7, tick + (uint32_t)(b->life * 40),
                sp_mix(SP_BLACK, C_CRASH, (int)(b->life / b->max * 256)));
    }

    for (int i = 0; i < NSPARK; i++) {
        spark_t *s = &B->sparks[i];
        if (s->life <= 0)
            continue;
        float a = s->life / 0.65f;
        px_t c = sp_scale(s->col, (int)(sp_clampf(a * 1.3f, 0, 1) * 256));
        int x = (int)s->x + ox, y = (int)s->y + oy;
        if (s->big && a > 0.25f) sp_fill_add(x, y, 2, 2, c);
        else sp_px_add(x, y, c);
    }

    for (int i = 0; i < NPOP; i++) {
        pop_t *p = &B->pops[i];
        if (p->life <= 0)
            continue;
        float a = sp_clampf(p->life / p->max * 1.4f, 0, 1);
        int w = sp_text_w(SP_F_S, p->text);
        int x = sp_clampi((int)p->x - w / 2, AX + 2, AX + ASZ - 2 - w);
        int y = (int)p->y - 5;
        if (y < AY + 2) y = AY + 2;
        sp_text(SP_F_S, x + ox, y + oy, p->text, sp_scale(p->col, (int)(a * 256)));
    }

    if (flash > 0.02f)
        sp_fill_add(AX, AY, ASZ, ASZ, sp_scale(flash_col, (int)(flash * 256)));

    sp_hud_row("SCORE", sp_fmt("%ld", (long)pts), "LENGTH", sp_fmt("%d", n),
               "SURGE", sp_fmt("x%d", combo));
    if (combo >= 2 && combo_t > 0 && state <= ST_PLAY) {
        px_t c = combo >= 3 ? C_GOLD : sp_th.bright;
        sp_text_r(SP_F_S, 112, 268, sp_fmt("x%d SURGE", combo), c);
        sp_bar(118, 271, 68, 4, combo_t / df->window, c);
    }
    if (state == ST_READY)
        sp_banner(SP_W / 2, 118, "READY", sp_th.bright);
}

static int32_t score(void) { return pts; }

static const char *verdict(void) { return conquered ? "GRID CONQUERED" : "SHORT CIRCUIT"; }

/* ---- the card in the launcher ------------------------------------------------- */
static void icon(int cx, int cy, float t)
{
    /* a closed track of straight pieces; the snake runs round it */
    static const int16_t wp[][2] = {
        { -84, -30 }, { 84, -30 }, { 84, 30 }, { 28, 30 }, { 28, -2 }, { -28, -2 }, { -28, 30 }, { -84, 30 },
    };
    enum { NW = 8, TOTAL = 520, LEN = 170 };
    static const int16_t foods[] = { 60, 200, 330, 430 };
    float head = fmodf(t * 85.0f, (float)TOTAL);
    float tail = head - LEN;
    int hx = cx, hy = cy, hdir = 1;

    px_t grid = sp_th.faint;
    for (int x = -90; x <= 90; x += 12)
        sp_fill_add(cx + x, cy - 42, 1, 85, grid);
    for (int y = -42; y <= 42; y += 12)
        sp_fill_add(cx - 90, cy + y, 181, 1, grid);

    /* the next core ahead of the head */
    for (int i = 0; i < 4; i++) {
        float d = (float)foods[i] - head;
        if (d < 0) d += TOTAL;
        if (d > 130)
            continue;
        float s = (float)foods[i];
        for (int k = 0; k < NW; k++) {
            int j = (k + 1) % NW;
            float l = (float)(abs(wp[j][0] - wp[k][0]) + abs(wp[j][1] - wp[k][1]));
            if (s <= l) {
                int fx = cx + wp[k][0] + (int)((float)(wp[j][0] - wp[k][0]) * s / l);
                int fy = cy + wp[k][1] + (int)((float)(wp[j][1] - wp[k][1]) * s / l);
                sp_glow_dot(fx, fy, 2, C_CORE);
                sp_px(fx, fy, SP_WHITE);
                break;
            }
            s -= l;
        }
        break;
    }

    for (int pass = 0; pass < 3; pass++) {
        float s0 = 0;
        for (int k = 0; k < NW; k++) {
            int j = (k + 1) % NW;
            int ddx = wp[j][0] - wp[k][0], ddy = wp[j][1] - wp[k][1];
            float l = (float)(abs(ddx) + abs(ddy));
            for (int wrap = -1; wrap <= 0; wrap++) {
                float a = fmaxf(tail, s0 + (float)(wrap * TOTAL)) - (float)(wrap * TOTAL) - s0;
                float b = fminf(head, s0 + l + (float)(wrap * TOTAL)) - (float)(wrap * TOTAL) - s0;
                if (b <= a)
                    continue;
                int xa = cx + wp[k][0] + (int)((float)ddx * a / l), ya = cy + wp[k][1] + (int)((float)ddy * a / l);
                int xb = cx + wp[k][0] + (int)((float)ddx * b / l), yb = cy + wp[k][1] + (int)((float)ddy * b / l);
                if (pass == 0) {
                    int x0 = xa < xb ? xa : xb, y0 = ya < yb ? ya : yb;
                    sp_fill_add(x0 - 5, y0 - 5, abs(xb - xa) + 10, abs(yb - ya) + 10, sp_scale(sp_th.accent, 44));
                } else
                    seg_rect(xa, ya, xb, yb, pass == 1 ? 3 : 1, pass == 1 ? sp_th.accent : sp_th.bright);
                if (wrap == 0 && head >= s0 && head <= s0 + l) {
                    hx = xb; hy = yb;
                    hdir = ddx > 0 ? 1 : ddx < 0 ? 3 : ddy > 0 ? 2 : 0;
                }
            }
            s0 += l;
        }
    }
    sp_disc_add(hx, hy, 8, sp_scale(sp_th.accent, 60));
    sp_fill(hx - 4, hy - 4, 8, 8, sp_th.accent);
    sp_fill(hx - 2 + DX[hdir] * 2, hy - 2 + DY[hdir] * 2, 4, 4, SP_WHITE);
}

const sp_game_t game_serpex = {
    .name = "SERPEX", .sub = "NEON SNAKE",
    .help = { "STICK: STEER THE VIPER", "CHAIN CORES: SURGE UP TO X8", "GOLD ORB: BONUS + TAIL TRIM" },
    .unit = "", .decimals = 0,
    .start = start, .update = update, .draw = draw, .score = score,
    .verdict = verdict, .icon = icon,
};

#ifdef SP_HOST
/* for the test that plays by itself */
int serpex_peek(int what, int i);
int serpex_peek(int what, int i)
{
    switch (what) {
    case 0: return n;
    case 1: return dir;
    case 2: return food_x | food_y << 8;
    case 3: return bonus_on ? (bonus_x | bonus_y << 8) : -1;
    case 4: return qn;
    case 5: return state;
    case 6: return B ? (SX(i) | SY(i) << 8) : 0;
    case 7: return grow;
    case 8: return cores;
    case 9: return combo;
    }
    return 0;
}
#endif
