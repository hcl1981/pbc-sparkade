/* neondrift.c -- NEONDRIFT: 3D BALL ROLLER.
 *
 * A plasma ball rolls down an endless floating slope. Steer left and right,
 * dodge the high-voltage blocks, take the golden ramps over the gaps, pick
 * up orbs for a boost, and stay on the track. The score is the distance.
 *
 * World units as on the web page (a segment is 8 long, the ball 0.62 in
 * radius); only the projection is fitted to 240 x 280.
 */
#include <math.h>
#include <string.h>
#include "../sp.h"

/* ---- world ------------------------------------------------------------------ */
#define SEG_LEN   8.0f
#define SLOPE     0.24f         /* drop per unit of z */
#define VIEW      190.0f
#define BALL_R    0.62f
#define THICK     0.75f
#define NSEG      40            /* ring of segments: 16 behind, VIEW + 40 ahead */
#define REBASE    100           /* segments; keeps z small enough for floats */

/* ---- camera ----------------------------------------------------------------- */
#define FOV       197.0f        /* 0.82 * 240, as min(w, h) * 0.82 on the page */
#define CX        120.0f
#define CY        118.0f        /* 0.42 * 280 */
#define COS_P     0.96377f      /* pitch 0.27 rad */
#define SIN_P     0.26673f
#define NEAR      0.5f

#define GOLD      RGB(255, 225, 77)
#define BLK_FRONT RGB(215, 20, 56)
#define BLK_TOP   RGB(170, 40, 66)
#define BLK_SIDE  RGB(140, 12, 34)

enum { F_GAP = 1, F_RAMP = 2, F_BLOCK = 4, F_MOVING = 8, F_ORB = 16 };

typedef struct {
    float cx0, cx1, w;
    float brel, bw, bh;         /* block: offset from the middle, width, height */
    float bamp, bspd, bph;      /* a moving block */
    float orel;                 /* orb */
    uint8_t flags;
} seg_t;

typedef struct { float x, y, z; } v3;

typedef struct {
    float x, y, vx, vy, life, max;
    px_t col;
    uint8_t size;
} spark_t;

typedef struct {
    float base_spd, max_spd, accel, width, min_width, obs_rate, jagged, bolt_rate, bpm;
    uint8_t hr, hg, hb;         /* the sky at the horizon */
} diff_t;

static const diff_t DIFFS[3] = {
    { 28, 54, 0.42f, 8.6f, 5.4f, 0.42f, 1.0f, 13, 126, 11, 37, 74 },
    { 36, 68, 0.56f, 7.8f, 4.9f, 0.56f, 1.5f, 18, 146, 60, 11, 27 },
    { 44, 82, 0.72f, 7.2f, 4.5f, 0.68f, 2.0f, 24, 164, 43, 12, 77 },
};

#define NSPARK 64
#define NTRAIL 14

static seg_t segs[NSEG];
static spark_t sparks[NSPARK];
static v3 trail[NTRAIL];
static int n_trail;
static float trail_acc;

static const diff_t *df;
static int first_idx, next_idx, base_idx;
static float last_cx;

static struct { float x, y, z, vx, vy, vz, spin; bool grounded; } ball;
static struct { float x, y, z, roll; } cam;
static float roll_c, roll_s;
static float shx, shy;                      /* this frame's shake, pixels */

static float distance, boost_t, hint_t, dying_t, gtime, shake, flash_a, beat_acc;
static px_t flash_col;
static int bonus, beat_step, end_kind;
static bool dying;

#define SEG(i) (&segs[(unsigned)(i) % NSEG])
static inline float seg_z(int idx) { return (float)(idx - base_idx) * SEG_LEN; }

/* ---- the track -------------------------------------------------------------- */
static void gen_segment(void)
{
    int idx = next_idx++;
    seg_t *s = SEG(idx);
    memset(s, 0, sizeof *s);

    float progress = sp_clampf((float)idx / 95.0f, 0, 1);
    s->w = df->width - (df->width - df->min_width) * progress;

    /* gentle S-curves after a straight runway */
    float shift = 0;
    if (idx > 7)
        shift = sp_sin((float)idx * 0.32f) * 1.45f + (sp_rndf() - 0.5f) * 1.1f;
    s->cx0 = last_cx;
    s->cx1 = sp_clampf(s->cx0 + shift, -14, 14);
    last_cx = s->cx1;

    /* a ramp is always followed by a gap */
    const seg_t *prev = idx > 0 ? SEG(idx - 1) : NULL;
    if (prev && (prev->flags & F_RAMP))
        s->flags |= F_GAP;
    else if (idx > 12 && prev && !(prev->flags & F_GAP) && sp_rndf() < 0.11f)
        s->flags |= F_RAMP;

    if (!(s->flags & (F_GAP | F_RAMP)) && idx > 5) {
        if (sp_rndf() < df->obs_rate + progress * 0.18f) {
            s->bw = 1.4f + sp_rndf();
            s->bh = 1.65f + sp_rndf() * 0.7f;
            float max_off = s->w * 0.5f - s->bw * 0.5f - 0.45f;
            if (max_off < 0.6f) max_off = 0.6f;
            s->brel = (sp_rndf() * 2 - 1) * max_off;
            s->flags |= F_BLOCK;
            if (idx > 16 && sp_rndf() < 0.34f) {
                s->flags |= F_MOVING;
                s->bamp = max_off * 0.78f;
            }
            s->bspd = 1.5f + sp_rndf() * 1.3f;
            s->bph = sp_rndf() * SP_TAU;
        }
        if (sp_rndf() < 0.28f) {
            s->orel = (sp_rndf() * 2 - 1) * (s->w * 0.34f);
            s->flags |= F_ORB;
        }
    }
}

static seg_t *seg_at(float z, int *idx_out)
{
    int idx = (int)floorf(z / SEG_LEN) + base_idx;
    if (idx < first_idx || idx >= next_idx)
        return NULL;
    if (idx_out) *idx_out = idx;
    return SEG(idx);
}

static inline float surface_y(float z) { return -z * SLOPE; }

static float center_x(const seg_t *s, int idx, float z)
{
    float f = sp_clampf((z - seg_z(idx)) / SEG_LEN, 0, 1);
    return s->cx0 + (s->cx1 - s->cx0) * f;
}

static void extend_track(void)
{
    while (first_idx < next_idx && seg_z(first_idx) + SEG_LEN < ball.z - 16)
        first_idx++;
    while (seg_z(next_idx) < ball.z + VIEW + 40 && next_idx - first_idx < NSEG)
        gen_segment();
}

/* ---- projection ------------------------------------------------------------- */
static void tocam(float wx, float wy, float wz, v3 *o)
{
    float dx = wx - cam.x, dy = wy - cam.y, dz = wz - cam.z;
    float ry = dy * COS_P + dz * SIN_P;
    o->z = -dy * SIN_P + dz * COS_P;
    o->x = dx * roll_c - ry * roll_s;
    o->y = dx * roll_s + ry * roll_c;
}

static void toscr(const v3 *c, int *x, int *y)
{
    float s = FOV / c->z;
    *x = (int)sp_clampf(CX + shx + c->x * s, -6000, 6000);
    *y = (int)sp_clampf(CY + shy - c->y * s, -6000, 6000);
}

/* a world point on the screen; false when it is behind the camera */
static bool project(float wx, float wy, float wz, int *x, int *y, float *scale)
{
    v3 c;
    tocam(wx, wy, wz, &c);
    if (c.z < NEAR)
        return false;
    toscr(&c, x, y);
    if (scale) *scale = FOV / c.z;
    return true;
}

/* a filled quad given in camera space, cut at the near plane */
static void quad3(const v3 *a, const v3 *b, const v3 *c, const v3 *d, px_t col)
{
    const v3 *in[4] = { a, b, c, d };
    int16_t xy[16];
    int n = 0;
    for (int i = 0; i < 4; i++) {
        const v3 *p = in[i], *q = in[(i + 1) & 3];
        bool pin = p->z >= NEAR, qin = q->z >= NEAR;
        int x, y;
        if (pin && n < 8) {
            toscr(p, &x, &y);
            xy[2 * n] = (int16_t)x; xy[2 * n + 1] = (int16_t)y; n++;
        }
        if (pin != qin && n < 8) {
            float t = (NEAR - p->z) / (q->z - p->z);
            v3 m = { p->x + (q->x - p->x) * t, p->y + (q->y - p->y) * t, NEAR };
            toscr(&m, &x, &y);
            xy[2 * n] = (int16_t)x; xy[2 * n + 1] = (int16_t)y; n++;
        }
    }
    if (n >= 3)
        sp_poly_fill(xy, n, col);
}

/* a line given in camera space, cut at the near plane */
static bool line3(const v3 *a, const v3 *b, int *x0, int *y0, int *x1, int *y1)
{
    v3 p = *a, q = *b;
    if (p.z < NEAR && q.z < NEAR)
        return false;
    if (p.z < NEAR || q.z < NEAR) {
        float t = (NEAR - p.z) / (q.z - p.z);
        v3 m = { p.x + (q.x - p.x) * t, p.y + (q.y - p.y) * t, NEAR };
        if (p.z < NEAR) p = m; else q = m;
    }
    toscr(&p, x0, y0);
    toscr(&q, x1, y1);
    return true;
}

static inline void lerp3(const v3 *a, const v3 *b, float t, v3 *o)
{
    o->x = a->x + (b->x - a->x) * t;
    o->y = a->y + (b->y - a->y) * t;
    o->z = a->z + (b->z - a->z) * t;
}

/* ---- drawing ---------------------------------------------------------------- */
static px_t sky_h;                          /* the sky at the horizon: what fog fades to */

static inline px_t fogc(px_t c, float a) { return sp_mix(sky_h, c, (int)(a * 256)); }

/* a crackling line of four pieces, as the page's buildBolt */
static void bolt4(int x0, int y0, int x1, int y1, float jag, uint32_t seed, px_t c, bool glow)
{
    static const float env[3] = { 0.707f, 1.0f, 0.707f };
    float dx = (float)(x1 - x0), dy = (float)(y1 - y0);
    float len = sqrtf(dx * dx + dy * dy);
    if (jag < 0.7f || len < 6) {
        if (glow) sp_glow_line(x0, y0, x1, y1, c); else sp_line(x0, y0, x1, y1, c);
        return;
    }
    float nx = -dy / len, ny = dx / len;
    int px = x0, py = y0;
    for (int i = 1; i <= 4; i++) {
        int x = x1, y = y1;
        if (i < 4) {
            uint32_t h = sp_hash(seed * 2654435761u + (uint32_t)i);
            float n = ((float)(h & 1023) / 511.5f - 1.0f) * jag * env[i - 1];
            x = (int)((float)x0 + dx * (float)i * 0.25f + nx * n);
            y = (int)((float)y0 + dy * (float)i * 0.25f + ny * n);
        }
        if (glow) sp_glow_line(px, py, x, y, c); else sp_line(px, py, x, y, c);
        px = x; py = y;
    }
}

static void draw_sky(void)
{
    /* top .. horizon colour at 52 % .. nearly black, and a glow around the
     * horizon in five steps, each row filled once in spans */
    enum { NR = 8 };
    px_t bottom = RGB(2, 4, 10);
    int peak = boost_t > 0 ? 47 : 29;
    px_t gl[NR + 1];
    for (int k = 0; k < NR; k++)
        gl[k] = sp_scale(sp_th.accent, peak * (2 * (NR - k) - 1) / (2 * NR));
    gl[NR] = 0;
    const int hy = 123, split = 146;
    for (int y = 0; y < SP_H; y++) {
        px_t base = y < split ? sp_mix(sp_th.bg, sky_h, y * 256 / split)
                              : sp_mix(sky_h, bottom, (y - split) * 256 / (SP_H - split));
        int d = y - hy;
        int edge[NR];
        uint32_t h = sp_hash((uint32_t)y);
        for (int k = 0; k < NR; k++) {
            /* ragged edges, so the steps do not show as rings */
            int r = 156 * (k + 1) / NR + (int)(h >> (4 * k) & 15) - 8;
            edge[k] = d * d < r * r ? (int)sqrtf((float)(r * r - d * d)) : 0;
            if (edge[k] > SP_W / 2) edge[k] = SP_W / 2;
            if (k && edge[k] < edge[k - 1]) edge[k] = edge[k - 1];
        }
        /* from the outside in: level NR (none) .. level 0 (brightest) */
        for (int k = NR; k >= 0; k--) {
            int inner = k > 0 ? edge[k - 1] : 0;
            int outer = k < NR ? edge[k] : SP_W / 2;
            if (outer <= inner)
                continue;
            px_t c = sp_add(base, gl[k]);
            sp_fill(SP_W / 2 - outer, y, outer - inner, 1, c);
            sp_fill(SP_W / 2 + inner, y, outer - inner, 1, c);
        }
    }
    for (uint32_t i = 0; i < 42; i++) {
        uint32_t h = sp_hash(i * 977u + 11u);
        int x = (int)(h % SP_W), y = (int)((h >> 8) % 157);
        float tw = 0.3f + 0.7f * fabsf(sp_sin(gtime * 1.8f + (float)(h >> 20) * 0.01f));
        px_t c = sp_scale(sp_th.bright, (int)(tw * 140));
        sp_px_add(x, y, c);
        if ((h >> 16 & 3) == 0)
            sp_fill_add(x, y, 2, 2, sp_scale(c, 128));
    }
}

static void draw_block(const seg_t *s, int idx, float fog, uint32_t tick)
{
    float z0 = seg_z(idx), mid_z = z0 + SEG_LEN * 0.5f;
    float mid_y = surface_y(mid_z);
    float cxw = (s->cx0 + s->cx1) * 0.5f + s->brel;
    float hx = s->bw * 0.5f, hz = 0.9f;
    float yf = mid_y + hz * SLOPE, yb = mid_y - hz * SLOPE;
    v3 flb, frb, flt, frt, blb, brb, blt, brt;
    tocam(cxw - hx, yf, mid_z - hz, &flb);
    tocam(cxw + hx, yf, mid_z - hz, &frb);
    tocam(cxw - hx, yf + s->bh, mid_z - hz, &flt);
    tocam(cxw + hx, yf + s->bh, mid_z - hz, &frt);
    tocam(cxw - hx, yb, mid_z + hz, &blb);
    tocam(cxw + hx, yb, mid_z + hz, &brb);
    tocam(cxw - hx, yb + s->bh, mid_z + hz, &blt);
    tocam(cxw + hx, yb + s->bh, mid_z + hz, &brt);
    if (blt.z < NEAR)
        return;

    int x0, y0, x1, y1;
    px_t edge = fogc(RGB(255, 65, 95), 0.85f * fog);
    if (cam.x < cxw - hx) {
        quad3(&blb, &flb, &flt, &blt, fogc(BLK_SIDE, 0.82f * fog));
        if (line3(&flb, &blb, &x0, &y0, &x1, &y1)) sp_line(x0, y0, x1, y1, edge);
    } else if (cam.x > cxw + hx) {
        quad3(&frb, &brb, &brt, &frt, fogc(BLK_SIDE, 0.82f * fog));
        if (line3(&frb, &brb, &x0, &y0, &x1, &y1)) sp_line(x0, y0, x1, y1, edge);
    }
    quad3(&flt, &frt, &brt, &blt, fogc(BLK_TOP, 0.9f * fog));
    px_t rim = fogc(RGB(255, 160, 180), 0.9f * fog);
    if (line3(&blt, &brt, &x0, &y0, &x1, &y1)) sp_line(x0, y0, x1, y1, rim);
    if (line3(&flt, &blt, &x0, &y0, &x1, &y1)) sp_line(x0, y0, x1, y1, rim);
    if (line3(&frt, &brt, &x0, &y0, &x1, &y1)) sp_line(x0, y0, x1, y1, rim);
    quad3(&flb, &frb, &frt, &flt, fogc(BLK_FRONT, 0.85f * fog));

    if (flb.z < NEAR)
        return;
    /* the front face's edges crackle when close */
    float jag = FOV / flb.z * 0.08f * df->jagged;
    if (jag > 3.0f) jag = 3.0f;
    uint32_t seed = tick + (uint32_t)idx * 13u;
    bool glow = fog > 0.78f;
    px_t c = fog > 0.35f ? (glow ? RGB(255, 190, 200) : fogc(RGB(255, 150, 165), fog)) : rim;
    if (fog <= 0.35f) jag = 0;
    if (line3(&flt, &frt, &x0, &y0, &x1, &y1)) bolt4(x0, y0, x1, y1, jag, seed, c, glow);
    if (line3(&flb, &flt, &x0, &y0, &x1, &y1)) bolt4(x0, y0, x1, y1, jag, seed + 3, c, glow);
    if (line3(&frb, &frt, &x0, &y0, &x1, &y1)) bolt4(x0, y0, x1, y1, jag, seed + 7, c, glow);
}

static void draw_segment(int idx, uint32_t tick)
{
    const seg_t *s = SEG(idx);
    float z0 = seg_z(idx), z1 = z0 + SEG_LEN;
    float dz = z0 - cam.z;
    if (dz > VIEW || z1 < cam.z - 1.0f || (s->flags & F_GAP))
        return;
    float fog = sp_clampf(1.0f - dz / VIEW, 0.06f, 1.0f);
    float y0 = surface_y(z0), y1 = surface_y(z1), hw = s->w * 0.5f;
    bool ramp = (s->flags & F_RAMP) != 0;

    v3 l0, r0, l1, r1;
    tocam(s->cx0 - hw, y0, z0, &l0);
    tocam(s->cx0 + hw, y0, z0, &r0);
    tocam(s->cx1 - hw, y1, z1, &l1);
    tocam(s->cx1 + hw, y1, z1, &r1);
    if (l1.z < NEAR && r1.z < NEAR)
        return;

    /* the slab's thickness: the side that faces the camera, and the front
     * lip where nothing nearer hides it */
    if (fog > 0.35f) {
        float mid = (s->cx0 + s->cx1) * 0.5f;
        px_t wc = fogc(sp_scale(sp_th.accent, 64), 0.75f * fog);
        v3 b0, b1;
        if (cam.x < mid - hw) {
            tocam(s->cx0 - hw, y0 - THICK, z0, &b0);
            tocam(s->cx1 - hw, y1 - THICK, z1, &b1);
            quad3(&l0, &l1, &b1, &b0, wc);
        } else if (cam.x > mid + hw) {
            tocam(s->cx0 + hw, y0 - THICK, z0, &b0);
            tocam(s->cx1 + hw, y1 - THICK, z1, &b1);
            quad3(&r0, &r1, &b1, &b0, wc);
        }
        if (idx <= first_idx || (SEG(idx - 1)->flags & F_GAP)) {
            tocam(s->cx0 - hw, y0 - THICK, z0, &b0);
            tocam(s->cx0 + hw, y0 - THICK, z0, &b1);
            quad3(&l0, &r0, &b1, &b0, fogc(sp_scale(sp_th.accent, 128), 0.7f * fog));
        }
    }

    /* the top */
    px_t fill = ramp ? fogc(RGB(120, 96, 22), fog)
              : fogc((idx & 1) ? RGB(12, 26, 52) : RGB(8, 18, 38), 0.92f * fog);
    quad3(&l0, &r0, &r1, &l1, fill);

    int xa, ya, xb, yb;
    if (fog > 0.15f) {
        /* the joint between two tiles, and three lanes */
        px_t lc = ramp ? sp_scale(GOLD, (int)(150 * fog)) : sp_scale(sp_th.accent, (int)(68 * fog));
        if (line3(&l0, &r0, &xa, &ya, &xb, &yb))
            sp_line_add(xa, ya, xb, yb, sp_scale(sp_th.accent, (int)(72 * fog)));
        for (int k = 1; k <= 3; k++) {
            v3 a, b;
            lerp3(&l0, &r0, (float)k * 0.25f, &a);
            lerp3(&l1, &r1, (float)k * 0.25f, &b);
            if (line3(&a, &b, &xa, &ya, &xb, &yb))
                sp_line_add(xa, ya, xb, yb, lc);
        }
    }

    /* the rails: crackling on every second tile when near, else plain */
    px_t rail = ramp ? GOLD : sp_th.accent;
    if (fog > 0.45f && !(idx & 1)) {
        float sc = FOV / (l0.z > NEAR ? l0.z : NEAR);
        float jag = sc * 0.05f * df->jagged;
        if (jag > 2.4f) jag = 2.4f;
        bool glow = fog > 0.72f;
        px_t c = glow ? (ramp ? GOLD : sp_th.bright) : fogc(ramp ? GOLD : sp_th.bright, fog * 0.9f);
        if (glow) {
            /* a coloured halo under the white-hot core */
            if (line3(&l0, &l1, &xa, &ya, &xb, &yb)) sp_line_add(xa + 1, ya, xb + 1, yb, sp_scale(rail, 150));
            if (line3(&r0, &r1, &xa, &ya, &xb, &yb)) sp_line_add(xa - 1, ya, xb - 1, yb, sp_scale(rail, 150));
        }
        if (line3(&l0, &l1, &xa, &ya, &xb, &yb))
            bolt4(xa, ya, xb, yb, jag, tick + (uint32_t)idx * 7u, c, glow);
        if (line3(&r0, &r1, &xa, &ya, &xb, &yb))
            bolt4(xa, ya, xb, yb, jag, tick + (uint32_t)idx * 7u + 3u, c, glow);
    } else {
        px_t c = fogc(rail, (ramp ? 1.0f : 0.88f) * fog);
        if (line3(&l0, &l1, &xa, &ya, &xb, &yb)) {
            sp_line(xa, ya, xb, yb, c);
            if (fog > 0.6f) sp_line(xa + 1, ya, xb + 1, yb, c);
        }
        if (line3(&r0, &r1, &xa, &ya, &xb, &yb)) {
            sp_line(xa, ya, xb, yb, c);
            if (fog > 0.6f) sp_line(xa - 1, ya, xb - 1, yb, c);
        }
    }

    if (ramp) {
        /* the boost arrow down the middle */
        v3 m0, m1;
        tocam(s->cx0 + (s->cx1 - s->cx0) * 0.1875f, surface_y(z0 + 1.5f) + 0.1f, z0 + 1.5f, &m0);
        tocam(s->cx0 + (s->cx1 - s->cx0) * 0.8125f, surface_y(z1 - 1.5f) + 0.1f, z1 - 1.5f, &m1);
        if (line3(&m0, &m1, &xa, &ya, &xb, &yb))
            bolt4(xa, ya, xb, yb, 2.7f, tick + (uint32_t)idx, fog > 0.5f ? GOLD : fogc(GOLD, fog), fog > 0.5f);
    }

    if (s->flags & F_BLOCK)
        draw_block(s, idx, fog, tick);

    if (s->flags & F_ORB) {
        float mid_z = z0 + SEG_LEN * 0.5f;
        float bob = sp_sin(gtime * 6 + (float)(idx & 63)) * 0.25f;
        int ox, oy;
        float sc;
        if (project((s->cx0 + s->cx1) * 0.5f + s->orel, surface_y(mid_z) + 1.15f + bob, mid_z, &ox, &oy, &sc)
            && sc < 90) {
            int r = (int)(0.55f * sc);
            if (r < 2) r = 2;
            sp_disc_add(ox, oy, r * 19 / 10 + 1, sp_scale(GOLD, (int)(82 * fog)));
            sp_disc(ox, oy, r, fogc(GOLD, fog));
            sp_disc(ox, oy, r * 45 / 100, fogc(SP_WHITE, fog));
        }
    }
}

static void draw_ball(bool with_trail)
{
    px_t orb = boost_t > 0 ? GOLD : sp_th.accent;
    int x, y;
    float sc;

    if (with_trail) {
        /* the comet trail */
        for (int i = 1; i < n_trail; i++) {
            float t = (float)i / (float)n_trail;
            if (!project(trail[i].x, trail[i].y, trail[i].z, &x, &y, &sc))
                continue;
            int r = (int)(BALL_R * sc * 0.75f * t);
            if (r < 1) r = 1;
            if (r > 24) r = 24;
            sp_disc_add(x, y, r, sp_scale(orb, (int)(t * t * 90)));
        }
        /* the shadow on the track under the ball */
        int idx;
        const seg_t *s = seg_at(ball.z, &idx);
        if (s && !(s->flags & F_GAP) && fabsf(ball.x - center_x(s, idx, ball.z)) <= s->w * 0.5f) {
            float sy = surface_y(ball.z);
            if (project(ball.x, sy + 0.04f, ball.z, &x, &y, &sc)) {
                float above = ball.y - BALL_R - sy;
                if (above < 0) above = 0;
                float k = 1.0f - above * 0.14f;
                if (k < 0.35f) k = 0.35f;
                float sr = BALL_R * sc * k;
                if (sr < 3) sr = 3;
                float rx = sr * 1.15f, ry = sr * 0.45f;
                for (int dy = -(int)ry; dy <= (int)ry; dy++) {
                    float f = (float)dy / (ry + 0.5f);
                    int hw = (int)(rx * sqrtf(1.0f - f * f));
                    sp_dim_rect(x - hw, y + dy, 2 * hw + 1, 1, 128);
                }
            }
        }
    }

    if (!project(ball.x, ball.y, ball.z, &x, &y, &sc))
        return;
    int br = (int)(BALL_R * sc);
    if (br < 5) br = 5;
    if (br > 40) br = 40;
    /* aura */
    sp_disc_add(x, y, br * 21 / 10, sp_scale(orb, 26));
    sp_disc_add(x, y, br * 16 / 10, sp_scale(orb, 40));
    sp_disc_add(x, y, br * 12 / 10 + 1, sp_scale(orb, 60));
    /* the sphere, lit from the upper left */
    px_t mid = boost_t > 0 ? GOLD : sp_th.bright;
    sp_disc(x, y, br, orb);
    sp_disc(x - br * 8 / 100, y - br * 10 / 100, br * 82 / 100, sp_mix(orb, mid, 110));
    sp_disc(x - br * 16 / 100, y - br * 19 / 100, br * 62 / 100, sp_mix(orb, mid, 200));
    sp_disc(x - br * 23 / 100, y - br * 27 / 100, br * 40 / 100, sp_mix(mid, SP_WHITE, 120));
    sp_disc(x - br * 29 / 100, y - br * 33 / 100, br * 18 / 100, SP_WHITE);
    /* a ring that rolls over it */
    float spin = ball.spin - floorf(ball.spin);
    float ring_y = (spin * 2 - 1) * (float)br;
    float ex = (float)br * 0.96f, ey = (float)br * 0.24f;
    int lim = (br - 1) * (br - 1);
    px_t rc = sp_mix(orb, SP_WHITE, 190);
    int px = 0, py = 0;
    bool pin = false;
    for (int i = 0; i <= 20; i++) {
        float a = (float)i * (SP_TAU / 20);
        int dx = (int)(ex * sp_cos(a)), dy = (int)(ring_y + ey * sp_sin(a));
        bool in = dx * dx + dy * dy <= lim;
        if (in && pin)
            sp_line(x + px, y + py, x + dx, y + dy, rc);
        px = dx; py = dy; pin = in;
    }
}

static void draw(void)
{
    sky_h = RGB(df->hr, df->hg, df->hb);
    draw_sky();

    uint32_t tick = (uint32_t)(gtime * df->bolt_rate);
    /* when the ball has dropped under the track, what is nearer hides it */
    int ball_idx = -1;
    bool sunk = !dying && ball.y + BALL_R < surface_y(ball.z) - 0.2f;
    if (sunk)
        ball_idx = (int)floorf(ball.z / SEG_LEN) + base_idx;
    for (int idx = next_idx - 1; idx >= first_idx; idx--) {
        if (idx == ball_idx)
            draw_ball(false);
        draw_segment(idx, tick);
    }
    if (!dying && !sunk)
        draw_ball(true);

    for (int i = 0; i < NSPARK; i++) {
        const spark_t *p = &sparks[i];
        if (p->life <= 0)
            continue;
        int a = (int)(p->life / p->max * 256);
        if (a > 256) a = 256;
        sp_fill_add((int)p->x + (int)shx, (int)p->y + (int)shy, p->size, p->size, sp_scale(p->col, a));
    }

    if (flash_a > 0.01f)
        sp_fill_add(0, 0, SP_W, SP_H, sp_scale(flash_col, (int)(flash_a * 256)));

    int d = (int)distance;
    char dist[16];
    strncpy(dist, sp_fmt("%dm", d), sizeof dist - 1);
    dist[sizeof dist - 1] = 0;
    sp_hud_row("DISTANCE", dist, "SCORE", sp_fmt("%d", d * 10 + bonus), NULL, NULL);
    if (boost_t > 0 && !dying)
        sp_bar(166, 22, 52, 6, boost_t / 1.6f, GOLD);
    if (hint_t > 0 && !dying)
        sp_banner(SP_W / 2, 244, "HOLD LEFT / RIGHT", sp_th.bright);
}

/* ---- the game --------------------------------------------------------------- */
static void spark(float x, float y, float spd, float life, float max, px_t col, int size)
{
    for (int i = 0; i < NSPARK; i++) {
        spark_t *p = &sparks[i];
        if (p->life > 0)
            continue;
        float a = sp_rndf() * SP_TAU;
        p->x = x; p->y = y;
        p->vx = sp_cos(a) * spd; p->vy = sp_sin(a) * spd;
        p->life = life; p->max = max;
        p->col = col; p->size = (uint8_t)size;
        return;
    }
}

static void set_roll(void)
{
    roll_c = sp_cos(cam.roll);
    roll_s = sp_sin(cam.roll);
}

static void start(int mode)
{
    df = &DIFFS[sp_clampi(mode, 0, 2)];
    memset(segs, 0, sizeof segs);
    memset(sparks, 0, sizeof sparks);
    first_idx = next_idx = base_idx = 0;
    last_cx = 0;
    ball.x = 0; ball.y = BALL_R; ball.z = 4.0f;
    ball.vx = 0; ball.vy = 0; ball.vz = df->base_spd;
    ball.grounded = true; ball.spin = 0;
    extend_track();
    cam.x = 0; cam.y = 4.8f; cam.z = -2.6f; cam.roll = 0;
    set_roll();
    n_trail = 0; trail_acc = 0;
    distance = 0; bonus = 0; boost_t = 0;
    hint_t = 3.2f; dying = false; dying_t = 0; end_kind = 0;
    gtime = 0; shake = 0; shx = shy = 0; flash_a = 0; flash_col = SP_RED;
    beat_acc = 0; beat_step = 0;
    sp_sweep(220, 660, 200);
}

#ifdef SP_HOST
int neondrift_immortal;                     /* for long test runs: crashes do not end the game */
#endif

static void crash(int kind)
{
    if (dying)
        return;
#ifdef SP_HOST
    if (neondrift_immortal) {
        int idx;
        const seg_t *s = seg_at(ball.z, &idx);
        if (kind == 0 && s) {               /* back onto the track */
            ball.x = center_x(s, idx, ball.z);
            ball.y = surface_y(ball.z) + BALL_R + 3;
            ball.vy = 0;
        }
        neondrift_immortal++;
        return;
    }
#endif
    dying = true;
    dying_t = 0.95f;
    end_kind = kind;
    shake = 10;
    flash_a = 0.5f;
    flash_col = SP_RED;
    sp_snd_flush();
    sp_noise(40);
    sp_sweep(340, 44, 520);
    int x, y;
    if (project(ball.x, ball.y, ball.z, &x, &y, NULL)) {
        x = sp_clampi(x, -40, SP_W + 40);
        y = sp_clampi(y, -40, SP_H + 40);
        for (int i = 0; i < 36; i++)
            spark((float)x, (float)y, 60 + sp_rndf() * 160, 0.35f + sp_rndf() * 0.45f, 0.8f,
                  (i & 1) ? SP_RED : SP_WHITE, 1 + sp_rnd(3));
    }
}

/* keep the numbers small: move everything REBASE segments back */
static void rebase(void)
{
    float dz = REBASE * SEG_LEN, dy = dz * SLOPE;
    base_idx += REBASE;
    ball.z -= dz; ball.y += dy;
    cam.z -= dz; cam.y += dy;
    for (int i = 0; i < n_trail; i++) { trail[i].z -= dz; trail[i].y += dy; }
}

static bool update(const sp_in_t *in, float dt)
{
    gtime += dt;
    if (gtime > 3600.0f) gtime -= 3600.0f;
    if (shake > 0) { shake -= dt * 18; if (shake < 0) shake = 0; }
    if (flash_a > 0) { flash_a -= dt * 1.9f; if (flash_a < 0) flash_a = 0; }
    shx = shake > 0.2f ? (sp_rndf() - 0.5f) * shake : 0;
    shy = shake > 0.2f ? (sp_rndf() - 0.5f) * shake : 0;

    float damp = expf(-3.71f * dt);         /* 0.94 per frame at 60 Hz */
    for (int i = 0; i < NSPARK; i++) {
        spark_t *p = &sparks[i];
        if (p->life <= 0)
            continue;
        p->x += p->vx * dt; p->y += p->vy * dt;
        p->vx *= damp; p->vy *= damp;
        p->life -= dt;
    }

    if (dying) {
        dying_t -= dt;
        return dying_t > 0;
    }

    if (hint_t > 0) hint_t -= dt;
    if (boost_t > 0) { boost_t -= dt; if (boost_t < 0) boost_t = 0; }

    /* the pulse of the page's bass line: a short tick on every second step */
    float beat_int = 60.0f / (df->bpm * 2);
    beat_acc += dt;
    if (beat_acc >= beat_int) {
        static const uint16_t seq[8] = { 220, 220, 262, 220, 330, 294, 262, 294 };
        beat_acc -= beat_int;
        if (!(beat_step & 1)) {
            unsigned f = seq[beat_step & 7];
            if (boost_t > 0) f = f * 5 / 4;
            sp_tone(f, (beat_step & 3) == 0 ? 22 : 12);
        }
        beat_step++;
    }

    /* speed grows with the distance */
    float target = df->base_spd + distance * df->accel * 0.08f;
    if (target > df->max_spd) target = df->max_spd;
    if (boost_t > 0) target *= 1.24f;
    ball.vz += (target - ball.vz) * sp_clampf(dt * 3.5f, 0, 1);

    /* steering: holding accelerates sideways, letting go brakes */
    if (in->dx)
        ball.vx += (float)in->dx * 44.0f * dt;
    else
        ball.vx *= expf(-4.2f * dt);        /* 0.015 ^ dt */
    ball.vx = sp_clampf(ball.vx, -18, 18);

    ball.x += ball.vx * dt;
    ball.z += ball.vz * dt;
    ball.spin += ball.vz * dt * 0.25f;
    if (ball.spin > 64.0f) ball.spin -= 64.0f;
    if (ball.z > 2 * REBASE * SEG_LEN)
        rebase();
    extend_track();
    float dist = (ball.z - 4.0f) * 0.5f + (float)base_idx * (SEG_LEN * 0.5f);
    if (dist > distance) distance = dist;

    /* moving blocks */
    for (int idx = first_idx; idx < next_idx; idx++) {
        seg_t *s = SEG(idx);
        if (s->flags & F_MOVING)
            s->brel = sp_sin(gtime * s->bspd + s->bph) * s->bamp;
    }

    /* gravity and the track */
    int idx = 0;
    seg_t *seg = seg_at(ball.z, &idx);
    float surf = surface_y(ball.z);
    bool on_track = seg && !(seg->flags & F_GAP)
                    && fabsf(ball.x - center_x(seg, idx, ball.z)) <= seg->w * 0.5f + 0.18f;
    if (on_track) {
        /* (a rolling ball stays down: the page's test alone would let it
         * lift off every frame once the slope drops more than 0.15 per frame) */
        if ((ball.grounded || ball.y - BALL_R <= surf + 0.15f) && ball.vy <= 1.5f) {
            if (!ball.grounded) {
                int x, y;
                if (project(ball.x, surf, ball.z, &x, &y, NULL))
                    for (int k = 0; k < 8; k++)
                        spark((float)x, (float)y, 73, 0.25f, 0.25f, sp_th.bright, 2);
                sp_sfx_zap();
            }
            ball.y = surf + BALL_R;
            ball.vy = -ball.vz * SLOPE;
            ball.grounded = true;
            /* a ramp throws the ball up and gives a boost */
            if ((seg->flags & F_RAMP) && ball.z > seg_z(idx) + SEG_LEN * 0.45f) {
                ball.vy = 11.5f;
                ball.grounded = false;
                if (boost_t < 1.4f) boost_t = 1.4f;
                sp_sweep(220, 740, 200);
                shake = 3;
            }
        } else {
            ball.vy -= 36 * dt;
            ball.y += ball.vy * dt;
            ball.grounded = false;
        }
    } else {
        ball.vy -= 38 * dt;
        ball.y += ball.vy * dt;
        ball.grounded = false;
    }

    if (ball.y < surf - 9.5f)
        crash(0);

    if (seg && !dying) {
        float mid_z = seg_z(idx) + SEG_LEN * 0.5f;
        float mid_y = surface_y(mid_z);
        float mid_cx = (seg->cx0 + seg->cx1) * 0.5f;
        if (seg->flags & F_BLOCK) {
            float bx = mid_cx + seg->brel;
            if (fabsf(ball.x - bx) < seg->bw * 0.5f + BALL_R * 0.72f
                && fabsf(ball.z - mid_z) < 0.9f + BALL_R * 0.72f
                && ball.y - BALL_R < mid_y + seg->bh - 0.15f)
                crash(1);
        }
        if ((seg->flags & F_ORB) && !dying) {
            float ox = mid_cx + seg->orel;
            float ddx = ball.x - ox, ddz = ball.z - mid_z;
            if (ddx * ddx + ddz * ddz < 1.35f * 1.35f && fabsf(ball.y - (mid_y + 1.15f)) < 1.8f) {
                seg->flags &= (uint8_t)~F_ORB;
                bonus += 250;
                if (boost_t < 1.6f) boost_t = 1.6f;
                flash_a = 0.16f;
                flash_col = GOLD;
                sp_sweep(540, 1080, 60);
                sp_sweep(820, 1480, 80);
                int x, y;
                if (project(ox, mid_y + 1.15f, mid_z, &x, &y, NULL))
                    for (int k = 0; k < 14; k++)
                        spark((float)x, (float)y, 107, 0.3f, 0.3f, GOLD, 2);
            }
        }
    }

    /* the trail: a point every 1/60 s */
    trail_acc += dt;
    if (trail_acc >= 1.0f / 60) {
        trail_acc -= 1.0f / 60;
        if (trail_acc > 1.0f / 60) trail_acc = 0;
        if (n_trail == NTRAIL) {
            memmove(&trail[0], &trail[1], sizeof(v3) * (NTRAIL - 1));
            n_trail--;
        }
        trail[n_trail].x = ball.x; trail[n_trail].y = ball.y; trail[n_trail].z = ball.z;
        n_trail++;
    }

    /* the camera follows and banks into the turn */
    cam.x += (ball.x - cam.x) * sp_clampf(dt * 8.5f, 0, 1);
    float cy = surf + 4.3f;
    if (ball.y + 3.6f > cy) cy = ball.y + 3.6f;
    cam.y += (cy - cam.y) * sp_clampf(dt * 7.5f, 0, 1);
    cam.z = ball.z - 6.6f;
    cam.roll += (-ball.vx * 0.014f - cam.roll) * sp_clampf(dt * 8, 0, 1);
    set_roll();
    return true;
}

static int32_t score(void) { return (int32_t)distance; }

static const char *verdict(void) { return end_kind ? "ZAPPED" : "DERAILED"; }

/* ---- the card in the launcher ----------------------------------------------- */
static void icon(int cx, int cy, float t)
{
    int hy = cy - 30, by = cy + 46;
    int vx = cx + (int)(18 * sp_sin(t * 0.7f));
    int16_t road[8] = { (int16_t)(vx - 5), (int16_t)hy, (int16_t)(vx + 5), (int16_t)hy,
                        (int16_t)(cx + 78), (int16_t)by, (int16_t)(cx - 78), (int16_t)by };
    sp_poly_fill(road, 4, RGB(8, 18, 38));
    /* tiles rushing towards the viewer, one of them with a block */
    float ph = t * 2.2f;
    ph -= floorf(ph);
    int lap = (int)floorf(t * 2.2f);
    for (int k = 6; k >= 0; k--) {
        float z = (float)k + 1.0f - ph;         /* 0 .. 7 */
        float p = 1.0f / (0.35f + z * 0.55f);   /* 2.9 near .. 0.24 far */
        float f = p / 2.86f;
        if (f > 1) f = 1;
        int y = hy + (int)((float)(by - hy) * f);
        int xm = vx + (int)((float)(cx - vx) * f);
        int hw = 5 + (int)(73 * f);
        sp_line_add(xm - hw, y, xm + hw, y, sp_scale(sp_th.accent, 40 + (int)(60 * f)));
        if (((lap + k) % 5) == 0 && f < 0.8f && f > 0.12f) {
            int side = ((lap + k) / 5 & 1) ? 1 : -1;
            int bw = 3 + (int)(22 * f), bh = 3 + (int)(24 * f);
            int bx = xm + side * hw / 2 - bw / 2;
            sp_fill(bx, y - bh, bw, bh, BLK_FRONT);
            sp_bolt(bx, y - bh, bx + bw, y - bh, 2, (uint32_t)(t * 14) + (uint32_t)k, RGB(255, 190, 200));
        }
    }
    sp_glow_line(vx - 5, hy, cx - 78, by, sp_th.accent);
    sp_glow_line(vx + 5, hy, cx + 78, by, sp_th.accent);
    int bx = cx + (int)(30 * sp_sin(t * 1.6f));
    sp_disc_add(bx, cy + 24, 15, sp_scale(sp_th.accent, 40));
    sp_disc(bx, cy + 24, 9, sp_th.accent);
    sp_disc(bx - 2, cy + 22, 6, sp_th.bright);
    sp_disc(bx - 3, cy + 21, 2, SP_WHITE);
}

const sp_game_t game_neondrift = {
    .name = "NEONDRIFT", .sub = "3D BALL ROLLER",
    .help = { "STICK LEFT/RIGHT: STEER", "GOLD RAMPS JUMP THE GAPS", "ORBS: BOOST AND +250" },
    .unit = "m", .decimals = 0,
    .start = start, .update = update, .draw = draw, .score = score,
    .verdict = verdict, .icon = icon,
};

#ifdef SP_HOST
/* for the test's own player */
void neondrift_probe(float *st);
void neondrift_probe(float *st)
{
    st[0] = ball.x; st[1] = ball.z; st[2] = ball.vx; st[3] = ball.vz;
    st[4] = ball.y - surface_y(ball.z); st[5] = ball.vy; st[6] = ball.grounded; st[7] = dying;
}
/* the segment `ahead` of the ball's: its middle, width, flags, block */
int neondrift_seg(int ahead, float *z0, float *cx0, float *cx1, float *w, float *blk_x, float *blk_w);
int neondrift_seg(int ahead, float *z0, float *cx0, float *cx1, float *w, float *blk_x, float *blk_w)
{
    int idx = (int)floorf(ball.z / SEG_LEN) + base_idx + ahead;
    if (idx < first_idx || idx >= next_idx)
        return -1;
    const seg_t *s = SEG(idx);
    *z0 = seg_z(idx); *cx0 = s->cx0; *cx1 = s->cx1; *w = s->w;
    *blk_x = (s->cx0 + s->cx1) * 0.5f + s->brel; *blk_w = s->bw;
    return s->flags;
}
#endif
