/* synapse.c -- SYNAPSE: PATTERN SEQUENCE.
 *
 * The arc core in the middle fires lightning into a ring of sectors; watch
 * and hear the sequence, then repeat it. Every round adds one step.
 * Always 4 sectors here (the page's EXTREME has 6); the modes differ in pace.
 *
 * Buttons: with 4 sectors the joystick points at the sector (up, right,
 * down, left). With 6 the joystick gives the upper three (left, up, right)
 * and the top one's opposite (down); A and B are the lower left and the
 * lower right one. Every sector shows its button.
 */
#include <math.h>
#include <stdio.h>
#include "../sp.h"

/* ---- layout: the page's ring (radius 127 of 360) on 240 x 280 ---------------- */
#define CX      120
#define CY      143
#define R_OUT   85.0f
#define R_IN    37.0f                       /* 0.44 of the outer radius */
#define R_CORE  29                          /* 0.78 of the inner */
#define SCALE   0.68f                       /* lengths of the page -> here */
#define BANNER_Y 243

#define MAX_SEQ   400
#define MAX_SPARK 56
#define MAX_RING  2
#define MAX_AMB   2
#define N_MOTE    14

typedef struct {
    uint8_t pads;
    float step_on, step_gap, min_on, timeout, jag, bolt_rate;
} diff_t;

static const diff_t DIFFS[3] = {
    { 4, 0.44f, 0.16f, 0.24f, 5.5f, 1.0f, 13 },
    { 4, 0.29f, 0.11f, 0.16f, 3.4f, 1.5f, 19 },
    { 4, 0.22f, 0.08f, 0.12f, 2.6f, 2.0f, 26 },   /* the page has 6 here: too many for one stick */
};

typedef struct { px_t col, bright; uint16_t hz; uint8_t btn; } pad_t;

static const pad_t PADS4[4] = {
    { RGB(0, 216, 255),   RGB(201, 248, 255), 330, SP_UP },     /* cyan, E4 */
    { RGB(255, 184, 0),   RGB(255, 240, 179), 440, SP_RIGHT },  /* amber, A4 */
    { RGB(255, 54, 200),  RGB(255, 201, 242), 523, SP_DOWN },   /* magenta, C5 */
    { RGB(24, 240, 140),  RGB(196, 255, 228), 659, SP_LEFT },   /* emerald, E5 */
};
static const pad_t PADS6[6] = {
    { RGB(0, 216, 255),   RGB(201, 248, 255), 294, SP_UP },     /* cyan, D4 */
    { RGB(24, 240, 140),  RGB(196, 255, 228), 330, SP_RIGHT },  /* emerald, E4 */
    { RGB(255, 184, 0),   RGB(255, 240, 179), 392, SP_B },      /* amber, G4 */
    { RGB(255, 54, 88),   RGB(255, 194, 204), 440, SP_DOWN },   /* crimson, A4 */
    { RGB(232, 74, 255),  RGB(247, 201, 255), 523, SP_A },      /* magenta, C5 */
    { RGB(107, 124, 255), RGB(207, 214, 255), 587, SP_LEFT },   /* indigo, D5 */
};

#define COL_OK   RGB(89, 255, 158)
#define COL_TURN RGB(89, 240, 255)

enum { ST_WATCH, ST_INPUT, ST_SUCCESS, ST_FAIL };

typedef struct { float x, y, vx, vy, life; px_t col; uint8_t size; } spark_t;
typedef struct { float r, max_r, life; px_t col; } ring_t;
typedef struct { int16_t x1, y1, x2, y2; float life; uint32_t seed; } amb_t;
typedef struct { float x, y, vx, vy, phase; uint8_t big; } mote_t;

static const diff_t *D;
static const pad_t *pads;
static int n_pads;

static uint8_t seq[MAX_SEQ];
static int seq_len, completed;
static int32_t points;
static int state;
static int play_idx, input_idx;
static bool play_on;
static float phase_t, input_t, step_elapsed;
static int wrong_pad, expected_pad;

static float energy[6];
static int arc_pad;
static float arc_t;
static px_t tint_col;
static float tint_a;

static spark_t sparks[MAX_SPARK];
static ring_t rings[MAX_RING];
static amb_t ambs[MAX_AMB];
static mote_t motes[N_MOTE];
static float amb_timer, shake, flash_a, gtime;
static px_t flash_col;
static int shx, shy;
static uint32_t tick;

static char banner[32];
static px_t banner_col;

/* ---- geometry ---------------------------------------------------------------- */
static void pad_angles(int n, int i, float *a0, float *a1, float *mid)
{
    float step = SP_TAU / (float)n;
    float c = -SP_PI / 2 + (float)i * step;         /* pad 0 on top */
    float gap = n == 6 ? 0.075f : 0.095f;
    *a0 = c - step * 0.5f + gap;
    *a1 = c + step * 0.5f - gap;
    *mid = c;
}

static inline int rnd_i(float v) { return (int)floorf(v + 0.5f); }

static float noise(uint32_t seed, int i)             /* -1 .. 1 */
{
    uint32_t h = sp_hash(seed * 2654435761u + (uint32_t)i * 40503u + 17u);
    return (float)(h & 1023) / 511.5f - 1.0f;
}

/* a jagged arc around (ox, oy): segs + 1 points */
static void arc_bolt(int ox, int oy, float r, float a0, float a1, float jag, int segs,
                     uint32_t seed, int16_t *xy)
{
    for (int i = 0; i <= segs; i++) {
        float t = (float)i / (float)segs;
        float a = a0 + (a1 - a0) * t;
        float rad = r + noise(seed, i) * jag * sp_sin(t * SP_PI);
        xy[2 * i] = (int16_t)(ox + rnd_i(sp_cos(a) * rad));
        xy[2 * i + 1] = (int16_t)(oy + rnd_i(sp_sin(a) * rad));
    }
}

/* a jagged line from a to b: steps + 1 points */
static void line_bolt(float x1, float y1, float x2, float y2, float jag, int steps,
                      uint32_t seed, int16_t *xy)
{
    float dx = x2 - x1, dy = y2 - y1;
    float len = sqrtf(dx * dx + dy * dy);
    if (len < 1) len = 1;
    float nx = -dy / len, ny = dx / len;
    for (int i = 0; i <= steps; i++) {
        float t = (float)i / (float)steps;
        float off = (i && i < steps) ? noise(seed, i) * jag * sp_sin(t * SP_PI) : 0;
        xy[2 * i] = (int16_t)rnd_i(x1 + dx * t + nx * off);
        xy[2 * i + 1] = (int16_t)rnd_i(y1 + dy * t + ny * off);
    }
}

enum { M_PLAIN, M_ADD, M_GLOW };
static void strip(const int16_t *xy, int n, px_t c, int how)    /* open: n points */
{
    for (int i = 0; i + 1 < n; i++) {
        int x0 = xy[2 * i], y0 = xy[2 * i + 1], x1 = xy[2 * i + 2], y1 = xy[2 * i + 3];
        if (how == M_GLOW) sp_glow_line(x0, y0, x1, y1, c);
        else if (how == M_ADD) sp_line_add(x0, y0, x1, y1, c);
        else sp_line(x0, y0, x1, y1, c);
    }
}

static int scale_of(float f) { return sp_clampi((int)(f * 256.0f), 0, 256); }

/* a glowing strip at brightness a (0 .. 1), all of it added: a faded bolt
 * must not paint a dark core over a lit sector */
static void strip_fade(const int16_t *xy, int n, px_t col, float a)
{
    px_t c = sp_scale(col, scale_of(a)), h = sp_scale(col, scale_of(a * 0.36f));
    for (int i = 0; i + 1 < n; i++) {
        int x0 = xy[2 * i], y0 = xy[2 * i + 1], x1 = xy[2 * i + 2], y1 = xy[2 * i + 3];
        int dx = x1 > x0 ? x1 - x0 : x0 - x1, dy = y1 > y0 ? y1 - y0 : y0 - y1;
        int hx = dx >= dy ? 0 : 1, hy = 1 - hx;
        sp_line_add(x0 - hx, y0 - hy, x1 - hx, y1 - hy, h);
        sp_line_add(x0 + hx, y0 + hy, x1 + hx, y1 + hy, h);
        sp_line_add(x0, y0, x1, y1, c);
    }
}

/* part of a circle, clockwise from a0 over `sweep` radians */
static void arc(int ox, int oy, float r, float a0, float sweep, px_t c)
{
    int segs = (int)(sweep / 0.22f) + 1;
    int px = ox + rnd_i(sp_cos(a0) * r), py = oy + rnd_i(sp_sin(a0) * r);
    for (int i = 1; i <= segs; i++) {
        float a = a0 + sweep * (float)i / (float)segs;
        int x = ox + rnd_i(sp_cos(a) * r), y = oy + rnd_i(sp_sin(a) * r);
        sp_line(px, py, x, y, c);
        px = x; py = y;
    }
}

/* the button of a sector, drawn into it */
static void label(int x, int y, uint32_t btn, px_t c)
{
    switch (btn) {
    case SP_UP:    sp_tri(x, y - 4, x - 4, y + 3, x + 4, y + 3, c); break;
    case SP_DOWN:  sp_tri(x, y + 4, x - 4, y - 3, x + 4, y - 3, c); break;
    case SP_LEFT:  sp_tri(x - 4, y, x + 3, y - 4, x + 3, y + 4, c); break;
    case SP_RIGHT: sp_tri(x + 4, y, x - 3, y - 4, x - 3, y + 4, c); break;
    case SP_A:     sp_text_c(SP_F_M, x, y - 7, "A", c); break;
    case SP_B:     sp_text_c(SP_F_M, x, y - 7, "B", c); break;
    }
}

/* ---- effects ----------------------------------------------------------------- */
static void spawn_sparks(float x, float y, px_t col, int count, float speed)
{
    for (int i = 0; i < MAX_SPARK && count > 0; i++) {
        spark_t *s = &sparks[i];
        if (s->life > 0)
            continue;
        float a = sp_rndf() * SP_TAU;
        float v = speed * (0.3f + sp_rndf() * 0.85f);
        s->x = x; s->y = y;
        s->vx = sp_cos(a) * v; s->vy = sp_sin(a) * v;
        s->life = 0.24f + sp_rndf() * 0.34f;
        s->col = col;
        s->size = (uint8_t)(1 + sp_rnd(2));
        count--;
    }
}

static void spawn_ring(px_t col, float max_r)
{
    ring_t *r = &rings[rings[0].life <= rings[1].life ? 0 : 1];
    r->r = R_IN * 0.8f;
    r->max_r = max_r;
    r->life = 0.42f;
    r->col = col;
}

static void set_banner(const char *s, px_t col)
{
    snprintf(banner, sizeof banner, "%s", s);
    banner_col = col;
}

/* the pad's own tone, after a small electric click */
static void pad_tone(int idx, unsigned ms)
{
    unsigned hz = pads[idx].hz;
    sp_snd_flush();
    sp_sweep(hz * 3, hz, 12);
    sp_tone(hz, ms);
}

static void fire_pad(int idx, float dur, bool from_player, unsigned tone_ms)
{
    const pad_t *p = &pads[idx];
    float a0, a1, mid;
    pad_angles(n_pads, idx, &a0, &a1, &mid);
    energy[idx] = 1.0f;
    arc_pad = idx;
    arc_t = dur;
    tint_col = p->col;
    tint_a = 0.24f;
    float r = R_IN + (R_OUT - R_IN) * 0.55f;
    float x = CX + sp_cos(mid) * r, y = CY + sp_sin(mid) * r;
    spawn_sparks(x, y, p->col, from_player ? 16 : 10, (from_player ? 185.0f : 135.0f) * SCALE);
    spawn_sparks(x, y, SP_WHITE, 5, 110.0f * SCALE);
    if (from_player && shake < 4.5f * SCALE)
        shake = 4.5f * SCALE;
    pad_tone(idx, tone_ms);
}

/* ---- the rounds -------------------------------------------------------------- */
static void next_step_and_watch(void)
{
    if (seq_len < MAX_SEQ) {
        int next = sp_rnd(n_pads);
        /* never three of the same in a row */
        if (seq_len >= 2 && seq[seq_len - 1] == next && seq[seq_len - 2] == next)
            next = (next + 1 + sp_rnd(n_pads - 1)) % n_pads;
        seq[seq_len++] = (uint8_t)next;
    }
    state = ST_WATCH;
    play_idx = 0;
    play_on = false;
    phase_t = 0.55f;
    wrong_pad = expected_pad = -1;
    set_banner(sp_fmt("WATCH - STEP %d", seq_len), sp_th.accent);
}

static void fail(int picked, int expected, const char *reason)
{
    state = ST_FAIL;
    phase_t = 1.15f;
    wrong_pad = picked;
    expected_pad = expected;
    if (expected >= 0 && expected < n_pads)
        energy[expected] = 1.0f;
    shake = 14.0f * SCALE;
    flash_a = 0.45f;
    flash_col = SP_RED;
    spawn_ring(SP_RED, R_OUT * 1.3f);
    sp_snd_flush();                             /* the page's buzz: 135 Hz falling to 52 */
    sp_noise(30);
    sp_sweep(150, 55, 500);
    set_banner(reason, SP_RED);
}

static void pad_input(int idx)
{
    int expected = seq[input_idx];
    if (idx != expected) {
        fail(idx, expected, "SEQUENCE DESYNCED");
        return;
    }
    float el = step_elapsed < 0.08f ? 0.08f : step_elapsed;
    float bonus = 80.0f - el * 20.0f;
    if (bonus < 10.0f) bonus = 10.0f;
    points += 50 + seq_len * 15 + rnd_i(bonus);
    bool last = input_idx + 1 >= seq_len;
    fire_pad(idx, 0.26f, true, last ? 110 : 220);
    input_idx++;
    input_t = D->timeout;
    step_elapsed = 0;
    if (last) {
        completed = seq_len;
        points += seq_len * 100;
        state = ST_SUCCESS;
        phase_t = 0.72f;
        spawn_ring(COL_OK, R_OUT * 1.38f);
        flash_a = 0.22f;
        flash_col = COL_OK;
        sp_tone(523, 55); sp_tone(659, 55); sp_tone(784, 140);
        set_banner(sp_fmt("SYNCED! - %d", completed), COL_OK);
    }
}

static void start(int mode)
{
    D = &DIFFS[mode];
    n_pads = D->pads;
    pads = n_pads == 6 ? PADS6 : PADS4;
    seq_len = completed = 0;
    points = 0;
    for (int i = 0; i < 6; i++) energy[i] = 0;
    for (int i = 0; i < MAX_SPARK; i++) sparks[i].life = 0;
    for (int i = 0; i < MAX_RING; i++) rings[i].life = 0;
    for (int i = 0; i < MAX_AMB; i++) ambs[i].life = 0;
    for (int i = 0; i < N_MOTE; i++) {
        mote_t *m = &motes[i];
        m->x = sp_rndf(); m->y = sp_rndf();
        m->vx = (sp_rndf() - 0.5f) * 0.02f;
        m->vy = -0.007f - sp_rndf() * 0.016f;
        m->phase = sp_rndf() * SP_TAU;
        m->big = (uint8_t)(sp_rnd(3) == 0);
    }
    arc_pad = -1;
    arc_t = tint_a = shake = flash_a = gtime = 0;
    shx = shy = 0;
    amb_timer = 1.2f;
    tick = 0;
    next_step_and_watch();
}

static bool update(const sp_in_t *in, float dt)
{
    gtime += dt;
    tick = (uint32_t)(gtime * D->bolt_rate);

    if (shake > 0) { shake -= dt * 28.0f * SCALE; if (shake < 0) shake = 0; }
    if (shake > 0.2f) {
        shx = rnd_i((sp_rndf() - 0.5f) * shake);
        shy = rnd_i((sp_rndf() - 0.5f) * shake);
    } else
        shx = shy = 0;
    if (flash_a > 0) { flash_a -= dt * 1.9f; if (flash_a < 0) flash_a = 0; }
    if (tint_a > 0) { tint_a -= dt * 0.8f; if (tint_a < 0) tint_a = 0; }
    if (arc_t > 0) { arc_t -= dt; if (arc_t < 0) arc_t = 0; }
    for (int i = 0; i < n_pads; i++)
        if (energy[i] > 0) { energy[i] -= dt * 2.9f; if (energy[i] < 0) energy[i] = 0; }

    /* motes and the far storm */
    for (int i = 0; i < N_MOTE; i++) {
        mote_t *m = &motes[i];
        m->x += m->vx * dt; m->y += m->vy * dt;
        if (m->y < -0.02f) { m->y = 1.02f; m->x = sp_rndf(); }
        if (m->x < -0.02f) m->x = 1.02f; else if (m->x > 1.02f) m->x = -0.02f;
    }
    amb_timer -= dt;
    if (amb_timer <= 0) {
        amb_timer = 1.2f + sp_rndf() * 2.2f;
        amb_t *b = &ambs[ambs[0].life <= ambs[1].life ? 0 : 1];
        float a = sp_rndf() * SP_TAU, a2 = a + (sp_rndf() - 0.5f) * 0.4f;
        const float r1 = R_OUT * 1.22f, r2 = 200.0f;
        b->x1 = (int16_t)(CX + sp_cos(a) * r2);  b->y1 = (int16_t)(CY + sp_sin(a) * r2);
        b->x2 = (int16_t)(CX + sp_cos(a2) * r1); b->y2 = (int16_t)(CY + sp_sin(a2) * r1);
        b->life = 0.24f;
        b->seed = sp_rand() % 999u;
    }
    for (int i = 0; i < MAX_AMB; i++)
        if (ambs[i].life > 0) ambs[i].life -= dt;

    float drag = 1.0f - 4.35f * dt;             /* the page: 0.93 per frame at 60 */
    if (drag < 0) drag = 0;
    for (int i = 0; i < MAX_SPARK; i++) {
        spark_t *s = &sparks[i];
        if (s->life <= 0) continue;
        s->x += s->vx * dt; s->y += s->vy * dt;
        s->vx *= drag; s->vy *= drag;
        s->life -= dt;
    }
    for (int i = 0; i < MAX_RING; i++) {
        ring_t *r = &rings[i];
        if (r->life <= 0) continue;
        r->life -= dt;
        float p = 1.0f - (r->life > 0 ? r->life / 0.42f : 0);
        r->r = R_IN * 0.8f + (r->max_r - R_IN * 0.8f) * p;
    }

    switch (state) {
    case ST_WATCH:                              /* buttons are ignored here */
        phase_t -= dt;
        if (phase_t <= 0) {
            float sc = 1.0f - (float)(seq_len - 1) * 0.032f;
            if (sc < 0.55f) sc = 0.55f;
            float on = D->step_on * sc, gap = D->step_gap * sc;
            if (on < D->min_on) on = D->min_on;
            if (gap < 0.08f) gap = 0.08f;
            if (play_on) {
                play_on = false;
                phase_t = gap;
            } else if (play_idx < seq_len) {
                fire_pad(seq[play_idx], on, false, (unsigned)(on * 900.0f));
                play_idx++;
                play_on = true;
                phase_t = on;
            } else {
                state = ST_INPUT;
                input_idx = 0;
                input_t = D->timeout;
                step_elapsed = 0;
                set_banner(sp_fmt("YOUR TURN - REPEAT %d", seq_len), COL_TURN);
            }
        }
        break;

    case ST_INPUT: {
        step_elapsed += dt;
        input_t -= dt;
        int hit = -1;
        for (int i = 0; i < n_pads; i++)
            if (in->pressed & pads[i].btn) { hit = i; break; }
        if (hit >= 0)
            pad_input(hit);
        else if (input_t <= 0)
            fail(-1, seq[input_idx], "TIME OVERLOAD");
        break;
    }

    case ST_SUCCESS:
        phase_t -= dt;
        if (phase_t <= 0)
            next_step_and_watch();
        break;

    case ST_FAIL:
        phase_t -= dt;
        if (phase_t <= 0)
            return false;
        break;
    }
    return true;
}

/* ---- the picture ------------------------------------------------------------- */
static void draw_sector(int ox, int oy, int i)
{
    const pad_t *p = &pads[i];
    float a0, a1, mid;
    pad_angles(n_pads, i, &a0, &a1, &mid);
    bool wrong = state == ST_FAIL && wrong_pad == i;
    bool blink = state == ST_FAIL && expected_pad == i && ((int)(gtime * 10) & 1) == 0;
    float lit = energy[i];
    if (blink && lit < 0.95f) lit = 0.95f;
    px_t col = wrong ? SP_RED : p->col;
    px_t bright = wrong ? RGB(255, 176, 188) : p->bright;

    /* the wedge: a strip of quads between the two arcs, then its outline */
    enum { FMAX = 6 };
    int f = n_pads == 6 ? 4 : FMAX;
    int16_t out[2 * (FMAX + 1)], inn[2 * (FMAX + 1)], q[8];
    for (int k = 0; k <= f; k++) {
        float a = a0 + (a1 - a0) * (float)k / (float)f;
        float c = sp_cos(a), s = sp_sin(a);
        out[2 * k] = (int16_t)(ox + rnd_i(c * R_OUT)); out[2 * k + 1] = (int16_t)(oy + rnd_i(s * R_OUT));
        inn[2 * k] = (int16_t)(ox + rnd_i(c * R_IN));  inn[2 * k + 1] = (int16_t)(oy + rnd_i(s * R_IN));
    }
    px_t fill = wrong ? sp_mix(sp_th.bg2, SP_RED, 108)
                      : sp_mix(sp_th.bg2, p->col, scale_of(0.15f + lit * 0.53f));
    for (int k = 0; k < f; k++) {
        q[0] = inn[2 * k];     q[1] = inn[2 * k + 1];
        q[2] = out[2 * k];     q[3] = out[2 * k + 1];
        q[4] = out[2 * k + 2]; q[5] = out[2 * k + 3];
        q[6] = inn[2 * k + 2]; q[7] = inn[2 * k + 3];
        sp_poly_fill(q, 4, fill);
    }
    px_t edge = sp_scale(col, scale_of(0.62f + lit * 0.38f));
    strip(out, f + 1, edge, M_PLAIN);
    strip(inn, f + 1, edge, M_PLAIN);
    sp_line(inn[0], inn[1], out[0], out[1], edge);
    sp_line(inn[2 * f], inn[2 * f + 1], out[2 * f], out[2 * f + 1], edge);

    /* lightning along the edges: faint at rest, roaring when lit */
    float jag = (1.6f + lit * 5.2f) * D->jag * SCALE;
    float ea = 0.34f + lit * 0.66f;
    uint32_t seed = tick + (uint32_t)i * 29u;
    int16_t pts[2 * 11];
    int so = n_pads == 6 ? 7 : 10;
    bool hot = lit > 0.25f;
    px_t core = hot ? sp_mix(col, SP_WHITE, 210) : sp_scale(bright, scale_of(ea * 0.8f));
    arc_bolt(ox, oy, R_OUT, a0, a1, jag, so, seed + 1, pts);
    if (hot) { strip(pts, so + 1, sp_scale(col, scale_of(ea)), M_GLOW); strip(pts, so + 1, core, M_PLAIN); }
    else strip(pts, so + 1, core, M_ADD);
    arc_bolt(ox, oy, R_IN, a0, a1, jag * 0.65f, 6, seed + 2, pts);
    if (hot) { strip(pts, 7, sp_scale(col, scale_of(ea * 0.85f)), M_GLOW); strip(pts, 7, core, M_PLAIN); }
    else strip(pts, 7, sp_scale(core, 218), M_ADD);
    if (lit > 0.15f) {
        px_t c2 = sp_scale(SP_WHITE, scale_of(lit * 0.8f));
        line_bolt(inn[0], inn[1], out[0], out[1], jag * 0.8f, 5, seed + 5, pts);
        strip_fade(pts, 6, col, lit); strip(pts, 6, c2, M_ADD);
        line_bolt(inn[2 * f], inn[2 * f + 1], out[2 * f], out[2 * f + 1], jag * 0.8f, 5, seed + 9, pts);
        strip_fade(pts, 6, col, lit); strip(pts, 6, c2, M_ADD);
    }

    /* which button fires it */
    float r = R_IN + (R_OUT - R_IN) * 0.52f;
    px_t lc = lit > 0.3f ? SP_WHITE : sp_mix(fill, bright, scale_of(0.42f + lit * 0.58f));
    label(ox + rnd_i(sp_cos(mid) * r), oy + rnd_i(sp_sin(mid) * r), p->btn, lc);
}

static void draw(void)
{
    sp_backdrop(0);
    const int ox = CX + shx, oy = CY + shy;
    int16_t pts[2 * 9];

    /* a wash in the colour of the pad that fired last */
    if (tint_a > 0.005f) {
        px_t c = sp_scale(tint_col, scale_of(tint_a * 0.3f));
        sp_disc_add(CX, CY, 112, c);
        sp_disc_add(CX, CY, 96, c);
    }

    /* far storm */
    for (int i = 0; i < MAX_AMB; i++) {
        const amb_t *b = &ambs[i];
        if (b->life <= 0) continue;
        float a = b->life / 0.24f * 0.36f;
        line_bolt(b->x1, b->y1, b->x2, b->y2, 22.0f * D->jag * SCALE, 7, tick + b->seed, pts);
        strip(pts, 8, sp_scale(sp_th.accent, scale_of(a)), M_ADD);
        for (int k = 0; k < 16; k += 2) pts[k]++;
        strip(pts, 8, sp_scale(sp_th.bright, scale_of(a * 0.6f)), M_ADD);
    }

    /* plasma motes */
    for (int i = 0; i < N_MOTE; i++) {
        const mote_t *m = &motes[i];
        float tw = 0.3f + 0.7f * fabsf(sp_sin(gtime * 2.1f + m->phase));
        px_t c = sp_scale(sp_th.bright, scale_of(tw * 0.34f));
        int x = (int)(m->x * SP_W), y = (int)(m->y * SP_H);
        if (m->big) sp_fill_add(x, y, 2, 2, c);
        else sp_px_add(x, y, c);
    }

    /* two dashed radar rings, turning against each other */
    for (int k = 0; k < 2; k++) {
        float rr = R_OUT * (1.16f + (float)k * 0.18f);
        float rot = gtime * (k == 0 ? 0.14f : -0.1f) + (float)k;
        px_t c = sp_scale(sp_th.accent, 40);
        for (float a = 0; a < SP_TAU - 0.2f; a += 0.43f) {
            float b0 = rot + a, b1 = b0 + 0.125f, b2 = b0 + 0.25f;
            int x0 = ox + rnd_i(sp_cos(b0) * rr), y0 = oy + rnd_i(sp_sin(b0) * rr);
            int x1 = ox + rnd_i(sp_cos(b1) * rr), y1 = oy + rnd_i(sp_sin(b1) * rr);
            int x2 = ox + rnd_i(sp_cos(b2) * rr), y2 = oy + rnd_i(sp_sin(b2) * rr);
            sp_line_add(x0, y0, x1, y1, c);
            sp_line_add(x1, y1, x2, y2, c);
        }
    }

    /* shock waves */
    for (int i = 0; i < MAX_RING; i++) {
        const ring_t *r = &rings[i];
        if (r->life <= 0) continue;
        float a = r->life / 0.42f;
        px_t c = sp_scale(r->col, scale_of(a * 0.65f));
        sp_circle_add(ox, oy, (int)r->r, c);
        sp_circle_add(ox, oy, (int)r->r + 1, c);
        if (a > 0.5f) sp_circle_add(ox, oy, (int)r->r - 1, c);
    }

    for (int i = 0; i < n_pads; i++)
        draw_sector(ox, oy, i);

    /* the discharge from the core into the sector */
    if (arc_t > 0 && arc_pad >= 0) {
        float a0, a1, mid;
        pad_angles(n_pads, arc_pad, &a0, &a1, &mid);
        float a = arc_t / 0.18f;
        if (a > 1) a = 1;
        float r = R_IN + (R_OUT - R_IN) * 0.62f;
        float tx = (float)ox + sp_cos(mid) * r, ty = (float)oy + sp_sin(mid) * r;
        px_t col = pads[arc_pad].col;
        line_bolt(ox, oy, tx, ty, 12.0f * D->jag * SCALE, 7, tick + 77, pts);
        strip_fade(pts, 8, col, a);
        strip(pts, 8, sp_scale(SP_WHITE, scale_of(a)), M_ADD);
        line_bolt(ox, oy, tx, ty, 9.0f * D->jag * SCALE, 6, tick + 131, pts);
        strip_fade(pts, 7, col, a * 0.7f);
        strip(pts, 7, sp_scale(SP_WHITE, scale_of(a * 0.5f)), M_ADD);
    }

    /* the core: time ring, progress ring, count */
    sp_disc(ox, oy, R_CORE, RGB(5, 10, 24));
    sp_glow_circle(ox, oy, R_CORE, sp_th.accent);
    if (state == ST_INPUT && seq_len > 0) {
        float tf = sp_clampf(input_t / D->timeout, 0, 1);
        px_t c = tf < 0.3f ? SP_RED : RGB(92, 98, 112);
        if (tf > 0.01f) {
            arc(ox, oy, R_CORE - 5, -SP_PI / 2, SP_TAU * tf, c);
            arc(ox, oy, R_CORE - 6, -SP_PI / 2, SP_TAU * tf, c);
        }
        float sf = (float)input_idx / (float)seq_len;
        if (sf > 0) {
            arc(ox, oy, R_CORE + 3, -SP_PI / 2, SP_TAU * sf, COL_OK);
            arc(ox, oy, R_CORE + 4, -SP_PI / 2, SP_TAU * sf, COL_OK);
        }
    }
    const char *main_s, *sub_s;
    px_t mc = SP_WHITE;
    switch (state) {
    case ST_WATCH:   main_s = sp_fmt("%d/%d", play_idx, seq_len); sub_s = "WATCH"; break;
    case ST_INPUT:   main_s = sp_fmt("%d/%d", input_idx, seq_len); sub_s = "REPEAT"; break;
    case ST_SUCCESS: main_s = "OK!"; sub_s = "SYNCED"; mc = COL_OK; break;
    default:         main_s = "ERR"; sub_s = "DESYNC"; mc = SP_RED; break;
    }
    sp_text_c(SP_F_M, ox, oy - 14, main_s, mc);
    sp_text_c(SP_F_S, ox, oy + 5, sub_s, sp_th.bright);

    /* sparks */
    for (int i = 0; i < MAX_SPARK; i++) {
        const spark_t *s = &sparks[i];
        if (s->life <= 0) continue;
        px_t c = sp_scale(s->col, scale_of(s->life / 0.58f));
        sp_fill_add(ox - CX + (int)s->x, oy - CY + (int)s->y, s->size, s->size, c);
    }

    if (flash_a > 0.01f)
        sp_fill_add(0, 0, SP_W, SP_H, sp_scale(flash_col, scale_of(flash_a)));

    char v1[12], v2[16];
    snprintf(v1, sizeof v1, "%d", completed);
    if (points >= 1000) snprintf(v2, sizeof v2, "%d,%03d", (int)(points / 1000), (int)(points % 1000));
    else snprintf(v2, sizeof v2, "%d", (int)points);
    sp_hud_row("SEQUENCE", v1, "SCORE", v2, NULL, NULL);
    sp_banner(SP_W / 2, BANNER_Y, banner, banner_col);
}

static int32_t score(void) { return completed; }
static const char *verdict(void) { return "SHORT CIRCUIT"; }

/* the card in the launcher: a small ring, the core firing into it */
static void icon(int cx, int cy, float t)
{
    const float ro = 40, ri = 17;
    float beat = t * 2.2f;
    int step = (int)beat;
    float fr = beat - (float)step;
    int lit_pad = (int)(sp_hash((uint32_t)step) & 3);
    uint32_t seed = (uint32_t)(t * 13);
    for (int i = 0; i < 4; i++) {
        float a0, a1, mid;
        pad_angles(4, i, &a0, &a1, &mid);
        float lit = i == lit_pad ? 1.0f - fr : 0;
        int16_t out[8], inn[8], q[8];
        for (int k = 0; k <= 3; k++) {
            float a = a0 + (a1 - a0) * (float)k / 3.0f;
            float c = sp_cos(a), s = sp_sin(a);
            out[2 * k] = (int16_t)(cx + rnd_i(c * ro)); out[2 * k + 1] = (int16_t)(cy + rnd_i(s * ro));
            inn[2 * k] = (int16_t)(cx + rnd_i(c * ri)); inn[2 * k + 1] = (int16_t)(cy + rnd_i(s * ri));
        }
        px_t fill = sp_mix(sp_th.bg2, PADS4[i].col, scale_of(0.12f + lit * 0.56f));
        for (int k = 0; k < 3; k++) {
            q[0] = inn[2 * k];     q[1] = inn[2 * k + 1];
            q[2] = out[2 * k];     q[3] = out[2 * k + 1];
            q[4] = out[2 * k + 2]; q[5] = out[2 * k + 3];
            q[6] = inn[2 * k + 2]; q[7] = inn[2 * k + 3];
            sp_poly_fill(q, 4, fill);
        }
        px_t edge = sp_scale(PADS4[i].col, scale_of(0.5f + lit * 0.5f));
        strip(out, 4, edge, lit > 0.4f ? M_GLOW : M_PLAIN);
        strip(inn, 4, edge, M_PLAIN);
        sp_line(inn[0], inn[1], out[0], out[1], edge);
        sp_line(inn[6], inn[7], out[6], out[7], edge);
        if (lit > 0.45f)
            sp_bolt(cx, cy, cx + rnd_i(sp_cos(mid) * 30), cy + rnd_i(sp_sin(mid) * 30), 4, seed,
                    PADS4[i].col);
    }
    sp_disc(cx, cy, 12, RGB(5, 10, 24));
    sp_glow_circle(cx, cy, 12, sp_th.accent);
    sp_bolt(cx - 4, cy + 1, cx + 4, cy - 1, 3, seed + 5, sp_th.bright);
    /* far bolts left and right, as the storm around the ring */
    if ((seed & 7) < 2) {
        int side = seed & 8 ? 1 : -1;
        sp_bolt(cx + side * 96, cy - 30 + (int)(sp_hash(seed) % 60u), cx + side * 52, cy, 6, seed, sp_th.dim);
    }
}

#ifdef SP_HOST
/* for the self-playing test: the button to press now, 0 while watching */
uint32_t synapse_bot_button(void);
uint32_t synapse_bot_button(void) { return state == ST_INPUT ? pads[seq[input_idx]].btn : 0; }
int synapse_bot_len(void);
int synapse_bot_len(void) { return seq_len; }
int synapse_bot_pads(void);
int synapse_bot_pads(void) { return n_pads; }
#endif

const sp_game_t game_synapse = {
    .name = "SYNAPSE", .sub = "PATTERN SEQUENCE",
    .help = { "WATCH THE CORE, THEN REPEAT", "STICK: POINT AT THE SECTOR", "EVERY ROUND ADDS ONE STEP" },
    .unit = " STEPS", .decimals = 0,
    .start = start, .update = update, .draw = draw, .score = score,
    .verdict = verdict, .icon = icon,
};
