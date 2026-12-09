/* plasmacut.c -- PLASMACUT: PLASMA SLICER.
 *
 * Run along the rail of the field, cut into the void and close the line to
 * claim what the plasma core is not in. 75 % claimed clears the level.
 * Sparks patrol the rails, the core's arcs ignite an open line, a stalled
 * line burns down from its start (the fuse). A slow "2x GOLD" cut counts
 * double.
 *
 * The field is the original's 88 x 88 cells at 2.5 pixels each. Claimed land
 * is kept as a list of rectangles, the rails as a list of runs; both are
 * rebuilt only when a cut closes.
 */
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "../sp.h"

#define GW 88
#define GH 88
#define NCELL (GW * GH)
#define TOTAL_IN ((GW - 2) * (GH - 2))
#define TARGET 75.0f
#define FX 10                               /* the field on the screen */
#define FY 44
#define FS 220
#define PXS 0.4583f                         /* a pixel of the original's 480 canvas, here */

enum { C_VOID, C_CLAIMED, C_BORDER, C_TRAIL };
enum { ST_PLAY, ST_CLEAR, ST_DYING, ST_NOMEM };

typedef struct {
    float core_speed, spark_speed;
    uint8_t base_sparks, dual_level, depth;
    float bpm, jitter, chaos, flicker, grow, bonus;
    uint8_t orb[3], spark[3], fast[3], slow[3];
} cfg_t;

static const cfg_t CFG[3] = {
    { 15.5f, 16.5f, 2, 3, 2, 132, 2.3f, 0.28f, 15, 0.013f, 1.00f,
      { 255, 209, 102 }, { 255, 59, 92 }, { 9, 44, 82 }, { 94, 62, 12 } },
    { 21.0f, 22.0f, 3, 2, 3, 146, 3.4f, 0.62f, 24, 0.017f, 1.25f,
      { 56, 242, 255 }, { 255, 224, 102 }, { 74, 14, 30 }, { 104, 68, 12 } },
    { 26.5f, 27.5f, 3, 1, 3, 158, 4.5f, 0.92f, 34, 0.022f, 1.50f,
      { 0, 245, 212 }, { 255, 77, 109 }, { 52, 16, 90 }, { 106, 72, 14 } },
};

#define HN 7
typedef struct {
    float x, y, vx, vy, speed, turn, growth;
    float ang[3], spd[3], len[3];
    float hist[HN][8];                      /* ax ay bx by cx cy x y */
    uint8_t hn;
} core_t;

typedef struct {
    int16_t x, y;
    int8_t dx, dy;
    float speed, accum, delay, charge, charge_max, flash;
} spark_t;

typedef struct { float x, y, vx, vy, life, max; uint8_t kind; } part_t;
typedef struct { float x0, y0, x1, y1, life, max; uint32_t seed; bool spark; } ibolt_t;
typedef struct { float x, y, life; px_t col; char text[40], sub[32]; } popup_t;
typedef struct { uint8_t x0, y0, x1, y1, st; } rect_t;
typedef struct { uint8_t x0, y0, x1, y1; } seg_t;
typedef struct { float angle, r, speed, swirl, alpha; } vortex_t;

#define MAX_RECT 1400
#define MAX_FRECT 500
#define MAX_SEG 700
#define MAX_PART 96
#define MAX_IBOLT 16
#define MAX_POP 3
#define MAX_VORTEX 32
#define MAX_SPARK 5
#define BANDS (GH / 4)

/* from sp_alloc */
static uint8_t *grid, *fsty, *vis, *trx, *try_;
static int16_t *queue;
static rect_t *rects, *frects;
static seg_t *segs;
static part_t *parts;
static vortex_t *vortex;

static const cfg_t *cfg;
static int mode, st, level, lives;
static int32_t pts, next_life;
static float claimed, level_time, ambient, invuln, clear_t, die_t;
static float beat_acc, pulse, orb_zap, shake, flash, radar;
static int nrect, nfrect, nseg, ntrail;
static float fflash;                        /* the fresh land lighting up */
static bool fflash_slow;
static bool gold_lock, slow_now;

static struct {
    int x, y, sx, sy;
    bool drawing, slow;
    float acc, idle;
    uint8_t hx[10], hy[10], hn;
} pl;
static struct { bool on; int index; float acc; } fuse;

static core_t cores[2];
static int ncore;
static spark_t sparks[MAX_SPARK];
static int nspark;
static ibolt_t ibolts[MAX_IBOLT];
static popup_t pops[MAX_POP];
static char banner[40];
static float banner_t, crackle_t;
static px_t banner_col;
static uint8_t dirs[4];
static int ndir;

static px_t col_orb, col_spark, col_fill[2][BANDS];
static int ox, oy;                          /* the field's corner, shaken */

static inline int idx(int x, int y) { return y * GW + x; }
static inline bool inb(int x, int y) { return x >= 0 && x < GW && y >= 0 && y < GH; }
static inline int ri(float v) { return (int)floorf(v + 0.5f); }
static inline int cpx(int c) { return (c * 5) >> 1; }          /* a cell's left edge, pixels */
static inline float ccx(float c) { return (float)ox + c * 2.5f + 1.25f; }  /* its centre */
static inline float ccy(float c) { return (float)oy + c * 2.5f + 1.25f; }

static void set_banner(const char *s, px_t c)
{
    snprintf(banner, sizeof banner, "%s", s);
    banner_col = c;
    banner_t = 1.45f;
}

/* ---- particles, impact bolts ------------------------------------------------ */
static void burst(float x, float y, int n, float v0, float v1, float l0, float l1, float max, int kind)
{
    for (int i = 0, k = 0; i < MAX_PART && k < n; i++) {
        part_t *p = &parts[i];
        if (p->life > 0)
            continue;
        float a = sp_rndf() * SP_TAU, v = sp_rnd_range(v0, v1);
        p->x = x; p->y = y;
        p->vx = sp_cos(a) * v; p->vy = sp_sin(a) * v;
        p->life = sp_rnd_range(l0, l1);
        p->max = max;
        p->kind = (uint8_t)((k & 1) ? kind : 0);
        k++;
    }
}

static void add_ibolt(float x, float y, float a, float d, float life, bool spark)
{
    for (int i = 0; i < MAX_IBOLT; i++) {
        ibolt_t *b = &ibolts[i];
        if (b->life > 0)
            continue;
        b->x0 = x; b->y0 = y;
        b->x1 = x + sp_cos(a) * d; b->y1 = y + sp_sin(a) * d;
        b->life = b->max = life;
        b->seed = sp_rand();
        b->spark = spark;
        return;
    }
}

/* ---- the lists the picture is drawn from ------------------------------------ */
/* Rectangles of equal cells: runs per row, joined with the same run above. */
static inline int cell_key(int i, bool land)
{
    if (land)
        return grid[i] == C_CLAIMED ? (fsty[i] == 2 ? 2 : 1) : 0;
    return vis[i] == 255;
}

static int build_rects(rect_t *out, int max, bool land)
{
    uint16_t open[GW / 2 + 2], cur[GW / 2 + 2];     /* the runs of the row above, of this row */
    int nopen = 0, n = 0;
    for (int y = 0; y < GH; y++) {
        int ncur = 0, x = 0;
        while (x < GW) {
            int key = cell_key(idx(x, y), land);
            if (!key) { x++; continue; }
            int x0 = x;
            while (x + 1 < GW && cell_key(idx(x + 1, y), land) == key)
                x++;
            int x1 = x++, at = -1;
            for (int o = 0; o < nopen; o++) {
                const rect_t *r = &out[open[o]];
                if (r->x0 == x0 && r->x1 == x1 && r->st == key) { at = open[o]; break; }
            }
            if (at >= 0) {
                out[at].y1 = (uint8_t)y;
            } else if (n < max) {
                out[n] = (rect_t){ (uint8_t)x0, (uint8_t)y, (uint8_t)x1, (uint8_t)y, (uint8_t)key };
                at = n++;
            }
            if (at >= 0)
                cur[ncur++] = (uint16_t)at;
        }
        memcpy(open, cur, sizeof(uint16_t) * (size_t)ncur);
        nopen = ncur;
    }
    return n;
}

static void build_segs(void)
{
    nseg = 0;
    for (int y = 0; y < GH; y++)
        for (int x = 0; x < GW; x++) {
            if (grid[idx(x, y)] != C_BORDER)
                continue;
            int x0 = x;
            while (x + 1 < GW && grid[idx(x + 1, y)] == C_BORDER)
                x++;
            if (x > x0 && nseg < MAX_SEG)
                segs[nseg++] = (seg_t){ (uint8_t)x0, (uint8_t)y, (uint8_t)x, (uint8_t)y };
        }
    for (int x = 0; x < GW; x++)
        for (int y = 0; y < GH; y++) {
            if (grid[idx(x, y)] != C_BORDER)
                continue;
            int y0 = y;
            while (y + 1 < GH && grid[idx(x, y + 1)] == C_BORDER)
                y++;
            if (y > y0 && nseg < MAX_SEG)
                segs[nseg++] = (seg_t){ (uint8_t)x, (uint8_t)y0, (uint8_t)x, (uint8_t)y };
        }
}

static void nearest_border(int fx, int fy, int ax, int ay, int min_avoid, int *rx, int *ry)
{
    int bx = fx, by = fy, bd = 1 << 30;
    for (int y = 0; y < GH; y++)
        for (int x = 0; x < GW; x++) {
            if (grid[idx(x, y)] != C_BORDER)
                continue;
            if (min_avoid > 0 && (x - ax) * (x - ax) + (y - ay) * (y - ay) < min_avoid * min_avoid)
                continue;
            int d = (x - fx) * (x - fx) + (y - fy) * (y - fy);
            if (d < bd) { bd = d; bx = x; by = y; }
        }
    *rx = bx; *ry = by;
}

/* ---- a level ---------------------------------------------------------------- */
static void init_board(void)
{
    memset(grid, C_VOID, NCELL);
    memset(fsty, 0, NCELL);
    for (int x = 0; x < GW; x++)
        grid[idx(x, 0)] = grid[idx(x, GH - 1)] = C_BORDER;
    for (int y = 0; y < GH; y++)
        grid[idx(0, y)] = grid[idx(GW - 1, y)] = C_BORDER;
    claimed = 0;
    level_time = 0;
    nrect = nfrect = 0;
    fflash = 0;
    for (int i = 0; i < MAX_IBOLT; i++)
        ibolts[i].life = 0;
    build_segs();

    pl.x = pl.sx = GW / 2;
    pl.y = pl.sy = GH - 1;
    pl.drawing = false;
    pl.acc = pl.idle = 0;
    pl.hx[0] = (uint8_t)pl.x; pl.hy[0] = (uint8_t)pl.y; pl.hn = 1;
    ntrail = 0;
    fuse.on = false;
    fuse.index = 0;
    invuln = 1.6f;

    ncore = level >= cfg->dual_level ? 2 : 1;
    float speed = cfg->core_speed + fminf(16.0f, (float)(level - 1) * 2.8f);
    for (int c = 0; c < ncore; c++) {
        core_t *k = &cores[c];
        float a = sp_rndf() * SP_TAU;
        k->x = (float)GW * (ncore == 1 ? 0.5f : (c == 0 ? 0.34f : 0.66f));
        k->y = (float)GH * 0.42f;
        k->vx = sp_cos(a) * speed;
        k->vy = sp_sin(a) * speed;
        k->speed = speed;
        k->turn = sp_rnd_range(0.6f, 1.7f);
        k->growth = 1.0f;
        for (int j = 0; j < 3; j++)
            k->ang[j] = sp_rndf() * SP_TAU;
        k->spd[0] = 2.6f + (float)c * 0.7f; k->len[0] = 5.4f;
        k->spd[1] = -2.2f - (float)c * 0.6f; k->len[1] = 4.9f;
        k->spd[2] = 1.7f + (float)c * 0.5f; k->len[2] = 4.3f;
        k->hn = 0;
    }

    nspark = cfg->base_sparks + (level - 1) / 2;
    if (nspark > MAX_SPARK)
        nspark = MAX_SPARK;
    float ss = cfg->spark_speed + fminf(15.0f, (float)(level - 1) * 2.4f);
    for (int s = 0; s < nspark; s++) {
        spark_t *sp = &sparks[s];
        sp->x = (int16_t)(GW * (s + 1) / (nspark + 1));
        sp->y = 0;
        sp->dx = (s & 1) ? -1 : 1;
        sp->dy = 0;
        sp->speed = ss * (0.92f + (float)(s & 1) * 0.14f);
        sp->accum = 0;
        sp->delay = 0.12f + (float)s * 0.36f;
        sp->charge = sp->charge_max = 0.62f;
        sp->flash = 0;
    }
}

static void add_score(int32_t n)
{
    pts += n;
    if (pts >= next_life) {
        if (lives < 5)
            lives++;
        next_life += 50000;
        set_banner("EXTRA LIFE", SP_GOLD);
        sp_sfx_pick();
    }
}

static void start(int m)
{
    mode = m;
    cfg = &CFG[m];
    grid = sp_alloc(NCELL);
    fsty = sp_alloc(NCELL);
    vis = sp_alloc(NCELL);
    trx = sp_alloc(TOTAL_IN + 4);
    try_ = sp_alloc(TOTAL_IN + 4);
    queue = sp_alloc(NCELL * sizeof(int16_t));
    rects = sp_alloc(MAX_RECT * sizeof(rect_t));
    frects = sp_alloc(MAX_FRECT * sizeof(rect_t));
    segs = sp_alloc(MAX_SEG * sizeof(seg_t));
    parts = sp_alloc(MAX_PART * sizeof(part_t));
    vortex = sp_alloc(MAX_VORTEX * sizeof(vortex_t));

    level = 1;
    pts = 0;
    next_life = 50000;
    lives = 3;
    beat_acc = 0;
    pulse = 0.8f;
    orb_zap = shake = radar = ambient = 0;
    flash = 0.25f;
    gold_lock = slow_now = false;
    ndir = 0;
    crackle_t = 0;
    die_t = clear_t = 0;
    memset(pops, 0, sizeof pops);
    memset(ibolts, 0, sizeof ibolts);
    if (!vortex) {                          /* the last one taken: all or nothing */
        st = ST_NOMEM;
        return;
    }
    st = ST_PLAY;

    col_orb = RGB(cfg->orb[0], cfg->orb[1], cfg->orb[2]);
    col_spark = RGB(cfg->spark[0], cfg->spark[1], cfg->spark[2]);
    for (int s = 0; s < 2; s++) {
        const uint8_t *f = s ? cfg->slow : cfg->fast;
        for (int b = 0; b < BANDS; b++) {
            /* the page's radial "plasma glass": brighter in the middle */
            float d = fabsf((float)b * 4.0f + 2.0f - (float)GH * 0.5f) / ((float)GH * 0.72f);
            float k = sp_lerp(1.45f, 0.62f, d), al = sp_lerp(0.78f, 0.88f, d);
            int r = sp_clampi((int)((float)f[0] * k), 0, 255);
            int g = sp_clampi((int)((float)f[1] * k), 0, 255);
            int bl = sp_clampi((int)((float)f[2] * k), 0, 255);
            col_fill[s][b] = sp_mix(sp_th.bg2, RGB(r, g, bl), (int)(al * 256.0f));
        }
    }
    for (int i = 0; i < MAX_VORTEX; i++) {
        vortex_t *v = &vortex[i];
        v->angle = sp_rndf() * SP_TAU;
        v->r = sp_rnd_range(0.08f, 0.63f);
        v->speed = sp_rnd_range(0.05f, 0.14f);
        v->swirl = sp_rnd_range(0.4f, 1.2f) * (sp_rnd(2) ? 1.0f : -1.0f);
        v->alpha = sp_rnd_range(0.25f, 0.75f);
    }
    init_board();
    set_banner("LEVEL 1", sp_th.bright);
    sp_tone(523, 45); sp_tone(659, 45); sp_tone(784, 45); sp_tone(1047, 70);
}

/* ---- a cut closes: what the cores are not in becomes land -------------------- */
static void complete_cut(void)
{
    bool slow = pl.slow;
    for (int i = 0; i < ntrail; i++)
        grid[idx(trx[i], try_[i])] = C_BORDER;

    memset(vis, 0, NCELL);
    int comp_size[4] = { 0, 0, 0, 0 }, core_comp[2] = { 0, 0 }, next = 1;
    for (int c = 0; c < ncore; c++) {
        int cx = sp_clampi(ri(cores[c].x), 1, GW - 2);
        int cy = sp_clampi(ri(cores[c].y), 1, GH - 2);
        int seed = -1;
        if (grid[idx(cx, cy)] == C_VOID)
            seed = idx(cx, cy);
        else
            for (int rad = 1; rad <= 6 && seed < 0; rad++)
                for (int dy = -rad; dy <= rad && seed < 0; dy++)
                    for (int dx = -rad; dx <= rad; dx++) {
                        int nx = cx + dx, ny = cy + dy;
                        if (nx > 0 && nx < GW - 1 && ny > 0 && ny < GH - 1 &&
                            grid[idx(nx, ny)] == C_VOID) {
                            seed = idx(nx, ny);
                            break;
                        }
                    }
        if (seed < 0)
            continue;
        if (vis[seed]) {
            core_comp[c] = vis[seed];
            continue;
        }
        int cid = next++, qh = 0, qt = 0;
        core_comp[c] = cid;
        vis[seed] = (uint8_t)cid;
        queue[qt++] = (int16_t)seed;
        while (qh < qt) {
            int cur = queue[qh++];
            int bx = cur % GW, by = cur / GW, n;
            if (bx > 1) { n = cur - 1; if (!vis[n] && grid[n] == C_VOID) { vis[n] = (uint8_t)cid; queue[qt++] = (int16_t)n; } }
            if (bx < GW - 2) { n = cur + 1; if (!vis[n] && grid[n] == C_VOID) { vis[n] = (uint8_t)cid; queue[qt++] = (int16_t)n; } }
            if (by > 1) { n = cur - GW; if (!vis[n] && grid[n] == C_VOID) { vis[n] = (uint8_t)cid; queue[qt++] = (int16_t)n; } }
            if (by < GH - 2) { n = cur + GW; if (!vis[n] && grid[n] == C_VOID) { vis[n] = (uint8_t)cid; queue[qt++] = (int16_t)n; } }
        }
        comp_size[cid] = qt;
    }
    int keep = 1;
    if (next > 2 && comp_size[2] > comp_size[1])
        keep = 2;

    /* a core cut off in the smaller pocket is vaporized */
    int32_t split = 0;
    if (next > 2) {
        int alive = 0;
        core_t tmp = cores[0];
        for (int c = 0; c < ncore; c++) {
            if (core_comp[c] == keep) {
                if (!alive)
                    tmp = cores[c];
                alive++;
                continue;
            }
            split += 5000;
            flash = 0.62f;
            shake = 0.32f;
            burst(cores[c].x, cores[c].y, 36, 10, 44, 0.45f, 0.9f, 0.9f, 1);
            for (int k = 0; k < 8; k++)
                add_ibolt(cores[c].x, cores[c].y, (float)k / 8.0f * SP_TAU + sp_rndf() * 0.4f,
                          sp_rnd_range(10, 22), 0.36f, false);
        }
        if (alive > 0 && alive < ncore) {
            cores[0] = tmp;
            ncore = alive;
        }
    }

    int captured = 0, remaining = 0;
    int32_t sum_x = 0, sum_y = 0;
    for (int y = 1; y < GH - 1; y++)
        for (int x = 1; x < GW - 1; x++) {
            int i = idx(x, y);
            if (grid[i] != C_VOID)
                continue;
            if (vis[i] == keep) {
                remaining++;
            } else {
                grid[i] = C_CLAIMED;
                fsty[i] = slow ? 2 : 1;
                vis[i] = 255;               /* marks the fresh land for its flash */
                captured++;
                sum_x += x;
                sum_y += y;
            }
        }

    /* the rail is what still touches the void */
    for (int y = 0; y < GH; y++)
        for (int x = 0; x < GW; x++) {
            int i = idx(x, y);
            if (grid[i] != C_BORDER && grid[i] != C_CLAIMED)
                continue;
            bool touches = false;
            for (int dy = -1; dy <= 1 && !touches; dy++)
                for (int dx = -1; dx <= 1; dx++)
                    if (inb(x + dx, y + dy) && grid[idx(x + dx, y + dy)] == C_VOID) {
                        touches = true;
                        break;
                    }
            if (touches) {
                grid[i] = C_BORDER;
            } else {
                if (grid[i] == C_BORDER && fsty[i] == 0)
                    fsty[i] = slow ? 2 : 1;
                grid[i] = C_CLAIMED;
            }
        }

    if (grid[idx(pl.x, pl.y)] != C_BORDER)
        nearest_border(pl.x, pl.y, 0, 0, 0, &pl.x, &pl.y);
    pl.drawing = false;
    ntrail = 0;
    pl.idle = 0;
    fuse.on = false;
    fuse.index = 0;
    orb_zap = 1.0f;

    for (int s = 0; s < nspark; s++) {
        spark_t *sp = &sparks[s];
        if (grid[idx(sp->x, sp->y)] == C_BORDER)
            continue;
        int nx, ny;
        nearest_border(sp->x, sp->y, pl.x, pl.y, 12, &nx, &ny);
        sp->x = (int16_t)nx; sp->y = (int16_t)ny;
        sp->accum = 0;
        sp->delay = 0.04f;
        sp->charge = sp->charge_max = 0.52f;
        sp->flash = 0;
    }

    float prev = claimed;
    claimed = (float)(TOTAL_IN - remaining) * 100.0f / (float)TOTAL_IN;
    float gain = claimed > prev ? claimed - prev : 0;
    float big = gain >= 15.0f ? 1.5f : 1.0f;
    int32_t got = (int32_t)ri(((float)captured * 4.0f + gain * 140.0f) * (slow ? 2.0f : 1.0f) * big * cfg->bonus) + split;
    int g10 = ri(gain * 10.0f);

    if (captured > 0) {
        nfrect = build_rects(frects, MAX_FRECT, false);
        fflash = 0.92f;
        fflash_slow = slow;
        popup_t *p = &pops[0];
        for (int i = 1; i < MAX_POP; i++)
            if (pops[i].life < p->life)
                p = &pops[i];
        p->x = (float)sum_x / (float)captured;
        p->y = (float)sum_y / (float)captured;
        p->life = 1.4f;
        p->col = (slow || split) ? SP_GOLD : sp_th.accent;
        if (split)
            snprintf(p->text, sizeof p->text, "CORE SPLIT! +%d.%d%%", g10 / 10, g10 % 10);
        else
            snprintf(p->text, sizeof p->text, "+%d.%d%%", g10 / 10, g10 % 10);
        if (slow)
            snprintf(p->sub, sizeof p->sub, "2X GOLD +%d", (int)got);
        else
            snprintf(p->sub, sizeof p->sub, "+%d", (int)got);
    }
    if (split)
        set_banner(sp_fmt("CORE SPLIT! +%d", (int)split), SP_GOLD);

    /* the arc sealing: a snap, a buzz, a rising chord */
    sp_snd_flush();
    sp_noise(12);
    sp_sweep(mode == SP_EXTREME ? 920 : mode == SP_FAST ? 830 : 740, 400, 36);
    {
        unsigned base = slow ? 784 : 659;
        sp_tone(base, 36); sp_tone(base * 5 / 4, 36); sp_tone(base * 3 / 2, 36);
        if (gain >= 15.0f)
            sp_tone(base * 2, 50);
    }
    add_score(got);
    nrect = build_rects(rects, MAX_RECT, true);
    build_segs();

    if (claimed >= TARGET) {
        int32_t bonus = (int32_t)ri((2500.0f * (float)level + (claimed - TARGET) * 500.0f) * cfg->bonus);
        add_score(bonus);
        sp_tone(523, 70); sp_tone(659, 70); sp_tone(784, 70); sp_tone(1047, 70); sp_tone(1319, 120);
        flash = 0.58f;
        st = ST_CLEAR;
        clear_t = 1.9f;
        set_banner(sp_fmt("CLEAR! +%d", (int)bonus), SP_GOLD);
    }
}

static void player_hit(float hx, float hy)
{
    if (invuln > 0 || st != ST_PLAY)
        return;
    shake = 0.4f;
    flash = 0.72f;
    lives--;
    burst(hx, hy, 38, 12, 48, 0.42f, 0.84f, 0.84f, 1);
    for (int i = 0; i < 7; i++)
        add_ibolt(hx, hy, (float)i / 7.0f * SP_TAU + (sp_rndf() - 0.5f) * 0.45f,
                  sp_rnd_range(10, 24), 0.38f, false);

    if (pl.drawing) {
        for (int i = 0; i < ntrail; i++)
            if (grid[idx(trx[i], try_[i])] == C_TRAIL)
                grid[idx(trx[i], try_[i])] = C_VOID;
        pl.x = pl.sx;
        pl.y = pl.sy;
        if (grid[idx(pl.x, pl.y)] != C_BORDER)
            nearest_border(pl.x, pl.y, 0, 0, 0, &pl.x, &pl.y);
        pl.drawing = false;
        ntrail = 0;
        pl.hx[0] = (uint8_t)pl.x; pl.hy[0] = (uint8_t)pl.y; pl.hn = 1;
    }
    fuse.on = false;
    fuse.index = 0;
    pl.idle = 0;
    invuln = 2.0f;

    if (lives <= 0) {
        st = ST_DYING;
        die_t = 0.9f;
        sp_sfx_die();
    } else {
        sp_snd_flush();
        sp_noise(30);
        sp_sweep(680, 90, 220);
        set_banner(sp_fmt("ZAPPED! %d LEFT", lives), SP_RED);
    }
}

/* ---- moving ----------------------------------------------------------------- */
static const int8_t DX[4] = { 0, 0, -1, 1 }, DY[4] = { -1, 1, 0, 0 };   /* up down left right */

static void trail_push(int x, int y)
{
    if (ntrail < TOTAL_IN) {
        trx[ntrail] = (uint8_t)x;
        try_[ntrail] = (uint8_t)y;
        ntrail++;
    }
    grid[idx(x, y)] = C_TRAIL;
    pl.idle = 0;
    fuse.on = false;
    if (crackle_t <= 0) {                   /* the cut crackling */
        crackle_t = 0.1f;
        if (pl.slow) sp_sweep(400, 290, 8); else sp_sweep(580, 420, 8);
    }
}

static bool step_player(int dir)
{
    int nx = pl.x + DX[dir], ny = pl.y + DY[dir];
    if (!inb(nx, ny))
        return false;
    int cell = grid[idx(nx, ny)];
    if (!pl.drawing) {
        if (cell == C_BORDER) {
            pl.x = nx; pl.y = ny;
            return true;
        }
        if (cell == C_VOID) {
            pl.drawing = true;
            pl.slow = slow_now;
            pl.sx = pl.x; pl.sy = pl.y;
            pl.x = nx; pl.y = ny;
            ntrail = 0;
            fuse.index = 0;
            trail_push(nx, ny);
            return true;
        }
        return false;
    }
    if (cell == C_VOID) {
        pl.x = nx; pl.y = ny;
        trail_push(nx, ny);
        return true;
    }
    if (cell == C_BORDER) {
        if (nx == pl.sx && ny == pl.sy && ntrail <= 2)
            return false;
        pl.x = nx; pl.y = ny;
        complete_cut();
        return true;
    }
    return false;
}

static bool blocked(int x, int y)
{
    return !inb(x, y) || grid[idx(x, y)] == C_BORDER || grid[idx(x, y)] == C_CLAIMED;
}

static float sgn(float v) { return v > 0 ? 1.0f : v < 0 ? -1.0f : 0.0f; }

static void update_cores(float dt)
{
    for (int c = 0; c < ncore; c++) {
        core_t *k = &cores[c];
        k->turn -= dt;
        if (k->turn <= 0) {
            k->turn = sp_rnd_range(0.55f, 1.65f);
            float a = atan2f(k->vy, k->vx) + (sp_rndf() - 0.5f) * 1.35f;
            k->vx = sp_cos(a) * k->speed;
            k->vy = sp_sin(a) * k->speed;
        }
        float nx = k->x + k->vx * dt;
        if (blocked(ri(nx + sgn(k->vx) * 1.3f), ri(k->y)))
            k->vx = -k->vx;
        else
            k->x = nx;
        float ny = k->y + k->vy * dt;
        if (blocked(ri(k->x), ri(ny + sgn(k->vy) * 1.3f)))
            k->vy = -k->vy;
        else
            k->y = ny;

        /* never inside land */
        int rx = sp_clampi(ri(k->x), 1, GW - 2), ry = sp_clampi(ri(k->y), 1, GH - 2);
        if (grid[idx(rx, ry)] != C_VOID && grid[idx(rx, ry)] != C_TRAIL) {
            bool found = false;
            for (int rad = 1; rad <= 8 && !found; rad++)
                for (int dy = -rad; dy <= rad && !found; dy++)
                    for (int dx = -rad; dx <= rad; dx++) {
                        int tx = rx + dx, ty = ry + dy;
                        if (tx > 0 && tx < GW - 1 && ty > 0 && ty < GH - 1 &&
                            grid[idx(tx, ty)] == C_VOID) {
                            k->x = (float)tx; k->y = (float)ty;
                            found = true;
                            break;
                        }
                    }
        }

        /* the anomaly grows while the level lasts */
        k->growth = st == ST_PLAY ? fminf(2.35f, 1.0f + level_time * cfg->grow) : 1.0f;
        float g = k->growth * (1.0f + pulse * 0.05f);
        float h[8];
        for (int j = 0; j < 3; j++) {
            k->ang[j] += k->spd[j] * dt;
            if (k->ang[j] > SP_TAU) k->ang[j] -= SP_TAU;
            if (k->ang[j] < 0) k->ang[j] += SP_TAU;
            h[j * 2] = k->x + sp_cos(k->ang[j]) * k->len[j] * g;
            h[j * 2 + 1] = k->y + sp_sin(k->ang[j]) * k->len[j] * g;
        }
        h[6] = k->x; h[7] = k->y;
        memmove(k->hist[1], k->hist[0], sizeof(float) * 8 * (HN - 1));
        memcpy(k->hist[0], h, sizeof h);
        if (k->hn < HN)
            k->hn++;

        if (pl.drawing && st == ST_PLAY) {
            /* the centre and three points along each arm */
            static const float F[3] = { 0.33f, 0.67f, 1.0f };
            for (int p = 0; p < 10; p++) {
                float qx = k->x, qy = k->y;
                if (p) {
                    int a = (p - 1) / 3;
                    float f = F[(p - 1) % 3];
                    qx += (h[a * 2] - k->x) * f;
                    qy += (h[a * 2 + 1] - k->y) * f;
                }
                int gx = ri(qx), gy = ri(qy);
                if (inb(gx, gy) && grid[idx(gx, gy)] == C_TRAIL) {
                    player_hit((float)gx, (float)gy);
                    return;
                }
                float ddx = qx - (float)pl.x, ddy = qy - (float)pl.y;
                if (ddx * ddx + ddy * ddy < 1.35f * 1.35f) {
                    player_hit((float)pl.x, (float)pl.y);
                    return;
                }
            }
        }
    }
}

static void update_sparks(float dt)
{
    for (int s = 0; s < nspark; s++) {
        spark_t *sp = &sparks[s];
        if (sp->delay > 0) {
            sp->delay = fmaxf(0, sp->delay - dt);
            continue;
        }
        if (sp->charge > 0) {
            sp->charge -= dt;
            if (sp->charge <= 0) {
                sp->charge = 0;
                sp->flash = 1.0f;
                if (st == ST_PLAY) {
                    sp_sweep(480, 1960, 28);
                    sp_sweep(1960, 640, 36);
                }
                burst((float)sp->x, (float)sp->y, 16, 8, 32, 0.25f, 0.5f, 0.5f, 2);
                for (int k = 0; k < 5; k++)
                    add_ibolt((float)sp->x, (float)sp->y, (float)k / 5.0f * SP_TAU + sp_rndf() * 0.6f,
                              sp_rnd_range(6, 13), 0.24f, true);
            }
            continue;
        }
        if (sp->flash > 0)
            sp->flash = fmaxf(0, sp->flash - dt * 2.6f);

        sp->accum += sp->speed * dt;
        while (sp->accum >= 1.0f) {
            sp->accum -= 1.0f;
            int valid[4], nv = 0, nonrev[4], nn = 0, straight = -1;
            static const int8_t SX[4] = { 1, -1, 0, 0 }, SY[4] = { 0, 0, 1, -1 };
            for (int d = 0; d < 4; d++) {
                int nx = sp->x + SX[d], ny = sp->y + SY[d];
                if (!inb(nx, ny) || grid[idx(nx, ny)] != C_BORDER)
                    continue;
                valid[nv++] = d;
                if (SX[d] == sp->dx && SY[d] == sp->dy)
                    straight = d;
                if (!(SX[d] == -sp->dx && SY[d] == -sp->dy))
                    nonrev[nn++] = d;
            }
            if (nv > 0) {
                int ch;
                if (straight >= 0 && (nn == 1 || sp_rndf() < 0.72f)) ch = straight;
                else if (nn > 0) ch = nonrev[sp_rnd(nn)];
                else ch = valid[0];
                sp->dx = SX[ch]; sp->dy = SY[ch];
                sp->x = (int16_t)(sp->x + sp->dx);
                sp->y = (int16_t)(sp->y + sp->dy);
            }
            int ddx = sp->x - pl.x, ddy = sp->y - pl.y;
            if (st == ST_PLAY && (float)(ddx * ddx + ddy * ddy) < 1.25f * 1.25f) {
                player_hit((float)pl.x, (float)pl.y);
                return;
            }
        }
    }
}

static int active_dir(const sp_in_t *in)
{
    static const uint32_t BIT[4] = { SP_UP, SP_DOWN, SP_LEFT, SP_RIGHT };
    for (int d = 0; d < 4; d++) {
        bool held = (in->held & BIT[d]) != 0;
        int at = -1;
        for (int i = 0; i < ndir; i++)
            if (dirs[i] == d)
                at = i;
        if ((!held || (in->pressed & BIT[d])) && at >= 0) {     /* take it out */
            for (int i = at; i < ndir - 1; i++)
                dirs[i] = dirs[i + 1];
            ndir--;
            at = -1;
        }
        if (held && at < 0 && ndir < 4) {                       /* the newest first */
            for (int i = ndir; i > 0; i--)
                dirs[i] = dirs[i - 1];
            dirs[0] = (uint8_t)d;
            ndir++;
        }
    }
    return ndir ? dirs[0] : -1;
}

static bool update(const sp_in_t *in, float dt)
{
    if (st == ST_NOMEM)
        return !(in->pressed & (SP_A | SP_B));

    ambient += dt;
    radar -= dt * 16.5f;
    if (radar < 0) radar += 33.0f;
    pulse = fmaxf(0, pulse - dt * 4.5f);
    orb_zap = fmaxf(0, orb_zap - dt * 6.0f);
    invuln = fmaxf(0, invuln - dt);
    shake = fmaxf(0, shake - dt);
    flash = fmaxf(0, flash - dt * 2.2f);
    fflash = fmaxf(0, fflash - dt * 2.3f);
    banner_t = fmaxf(0, banner_t - dt);
    crackle_t = fmaxf(0, crackle_t - dt);

    for (int i = 0; i < MAX_VORTEX; i++) {
        vortex_t *v = &vortex[i];
        v->r -= v->speed * dt;
        v->angle += v->swirl * dt;
        if (v->angle > SP_TAU) v->angle -= SP_TAU;
        if (v->angle < 0) v->angle += SP_TAU;
        if (v->r < 0.04f) {
            v->r = sp_rnd_range(0.55f, 0.7f);
            v->angle = sp_rndf() * SP_TAU;
        }
    }
    float drag = powf(0.94f, dt * 60.0f);
    for (int i = 0; i < MAX_PART; i++) {
        part_t *p = &parts[i];
        if (p->life <= 0)
            continue;
        p->x += p->vx * dt; p->y += p->vy * dt;
        p->vx *= drag; p->vy *= drag;
        p->life -= dt;
    }
    for (int i = 0; i < MAX_IBOLT; i++)
        if (ibolts[i].life > 0)
            ibolts[i].life -= dt;
    for (int i = 0; i < MAX_POP; i++)
        if (pops[i].life > 0) {
            pops[i].y -= 7.0f * dt;
            pops[i].life -= dt;
        }

    if (in->pressed & SP_A) {
        gold_lock = !gold_lock;
        sp_sfx_ui();
    }
    slow_now = gold_lock || (in->held & SP_B);
    int dir = active_dir(in);

    if (st == ST_DYING) {
        die_t -= dt;
        return die_t > 0;
    }
    if (st == ST_CLEAR) {
        clear_t -= dt;
        if (clear_t <= 0) {
            level++;
            st = ST_PLAY;
            init_board();
            set_banner(sp_fmt("LEVEL %d", level), sp_th.bright);
        }
        return true;
    }

    level_time += dt;
    beat_acc += dt;
    float beat = 60.0f / cfg->bpm;
    while (beat_acc >= beat) {              /* the page's kick drum, here only seen */
        beat_acc -= beat;
        pulse = 1.0f;
    }

    float speed = pl.drawing ? (pl.slow ? 16.5f : 30.0f) : 34.0f;
    bool moved = false;
    if (dir >= 0) {
        pl.acc += speed * dt;
        while (pl.acc >= 1.0f) {
            pl.acc -= 1.0f;
            if (!step_player(dir)) {
                pl.acc = 0;
                break;
            }
            moved = true;
            if (pl.hn == 10) {
                memmove(pl.hx, pl.hx + 1, 9);
                memmove(pl.hy, pl.hy + 1, 9);
                pl.hn = 9;
            }
            pl.hx[pl.hn] = (uint8_t)pl.x; pl.hy[pl.hn] = (uint8_t)pl.y;
            pl.hn++;
            if (st != ST_PLAY)
                return true;
        }
    } else {
        pl.acc = 0;
    }

    /* a stalled line burns down from its start */
    if (pl.drawing && !moved) {
        pl.idle += dt;
        if (pl.idle > 0.45f && ntrail > 0) {
            if (!fuse.on) {
                fuse.on = true;
                fuse.index = 0;
                fuse.acc = 0;
                sp_sweep(900, 1500, 30);
            }
            fuse.acc += 26.0f * dt;
            while (fuse.acc >= 1.0f && fuse.on) {
                fuse.acc -= 1.0f;
                fuse.index++;
                if (fuse.index >= ntrail - 1) {
                    fuse.index = ntrail - 1;
                    player_hit((float)pl.x, (float)pl.y);
                    return true;
                }
            }
        }
    }

    update_cores(dt);
    if (st != ST_PLAY)
        return true;
    update_sparks(dt);
    return true;
}

/* ---- drawing ---------------------------------------------------------------- */
/* The page's fractal bolt: the middle of every piece pushed aside, 1 << depth
 * pieces. Returns their number; px/py need room for 9 points. */
static int bolt_pts(float x0, float y0, float x1, float y1, int depth, float jit,
                    uint32_t seed, float chaos, float *px, float *py)
{
    int n = 1 << depth;
    px[0] = x0; py[0] = y0; px[n] = x1; py[n] = y1;
    float disp = jit;
    for (int step = n; step > 1; step >>= 1) {
        for (int i = 0; i < n; i += step) {
            float ax = px[i], ay = py[i], dx = px[i + step] - ax, dy = py[i + step] - ay;
            float len = sqrtf(dx * dx + dy * dy);
            if (len < 0.01f) len = 1.0f;
            uint32_t h = sp_hash(seed + (uint32_t)(i * 16 + step) * 0x9E3779B1u);
            float t = 0.5f + ((float)(h & 0xFFFF) / 32767.5f - 1.0f) * (0.2f + chaos * 0.09f);
            float off = ((float)(h >> 16) / 32767.5f - 1.0f) * disp;
            px[i + step / 2] = ax + dx * t - dy / len * off;
            py[i + step / 2] = ay + dy * t + dx / len * off;
        }
        disp *= 0.54f + chaos * 0.1f;
    }
    return n;
}

/* a core line between two dim ones: a glow for a quarter of the price */
static void thin_glow(int x0, int y0, int x1, int y1, px_t c, px_t halo)
{
    int dx = x1 - x0, dy = y1 - y0;
    if (dx < 0) dx = -dx;
    if (dy < 0) dy = -dy;
    if (dx >= dy) {
        sp_line_add(x0, y0 - 1, x1, y1 - 1, halo);
        sp_line_add(x0, y0 + 1, x1, y1 + 1, halo);
    } else {
        sp_line_add(x0 - 1, y0, x1 - 1, y1, halo);
        sp_line_add(x0 + 1, y0, x1 + 1, y1, halo);
    }
    sp_line(x0, y0, x1, y1, c);
}

/* kind: 0 a plain line, 1 thin glow, 2 the full sp_glow_line */
static void bolt(float x0, float y0, float x1, float y1, int depth, float jit,
                 uint32_t seed, float chaos, int kind, px_t c, px_t halo)
{
    float px[9], py[9];
    int n = bolt_pts(x0, y0, x1, y1, depth, jit, seed, chaos, px, py);
    for (int i = 0; i < n; i++) {
        int ax = ri(px[i]), ay = ri(py[i]), bx = ri(px[i + 1]), by = ri(py[i + 1]);
        if (kind == 2) sp_glow_line(ax, ay, bx, by, c);
        else if (kind == 1) thin_glow(ax, ay, bx, by, c, halo);
        else sp_line(ax, ay, bx, by, c);
    }
}

static void draw_land(void)
{
    px_t sheen[2] = { sp_scale(sp_th.accent, 30), sp_scale(RGB(255, 224, 102), 30) };
    for (int i = 0; i < nrect; i++) {
        const rect_t *r = &rects[i];
        int s = r->st == 2;
        int x0 = cpx(r->x0), x1 = cpx(r->x1 + 1), y0 = cpx(r->y0), y1 = cpx(r->y1 + 1);
        for (int cy = r->y0; cy <= r->y1;) {
            int end = cy | 3;
            if (end > r->y1) end = r->y1;
            sp_fill(ox + x0, oy + cpx(cy), x1 - x0, cpx(end + 1) - cpx(cy), col_fill[s][cy >> 2]);
            cy = end + 1;
        }
        /* the diagonal sheen: lines x + y = 10 k, cut to the rectangle */
        for (int c = ((x0 + y0 + 9) / 10) * 10; c <= x1 - 1 + y1 - 1; c += 10) {
            int xa = c - (y1 - 1), xb = c - y0;
            if (xa < x0) xa = x0;
            if (xb > x1 - 1) xb = x1 - 1;
            if (xa <= xb)
                sp_line_add(ox + xa, oy + c - xa, ox + xb, oy + c - xb, sheen[s]);
        }
    }
    if (fflash > 0.02f) {
        px_t c = fflash_slow ? sp_scale(RGB(255, 224, 102), (int)(fflash * 0.62f * 256.0f))
                             : sp_scale(sp_th.bright, (int)(fflash * 0.52f * 256.0f));
        for (int i = 0; i < nfrect; i++) {
            const rect_t *r = &frects[i];
            int x0 = cpx(r->x0), y0 = cpx(r->y0);
            sp_fill_add(ox + x0, oy + y0, cpx(r->x1 + 1) - x0, cpx(r->y1 + 1) - y0, c);
        }
    }
}

static void draw_rails(void)
{
    px_t core = sp_mix(sp_th.accent, sp_th.bright, 150), halo = sp_scale(sp_th.accent, 95);
    float jit = cfg->jitter * PXS;
    for (int i = 0; i < nseg; i++) {
        const seg_t *s = &segs[i];
        float x0 = ccx((float)s->x0), y0 = ccy((float)s->y0), x1 = ccx((float)s->x1), y1 = ccy((float)s->y1);
        float span = (x1 - x0) + (y1 - y0);
        int depth = span > 64.0f ? cfg->depth : span > 21.0f ? 2 : span > 6.0f ? 1 : 0;
        if (nseg > 150 && depth > 1)
            depth = 1;
        uint32_t id = (uint32_t)i + 1;
        float rate = cfg->flicker * (0.72f + 0.55f * (float)(sp_hash(id * 31u) & 255) / 255.0f);
        uint32_t tick = (uint32_t)(ambient * rate + (float)id * 7.3f);
        bolt(x0, y0, x1, y1, depth, jit, id * 7919u + tick * 104729u, cfg->chaos, 1, core, halo);
    }
}

static void draw_trail(void)
{
    px_t body = pl.slow ? RGB(255, 214, 70) : col_orb;
    px_t core = sp_mix(body, SP_WHITE, 150), halo = sp_scale(pl.slow ? RGB(255, 145, 0) : body, 110);
    uint32_t tick = (uint32_t)(ambient * cfg->flicker);
    /* legs of two cells, as on the page; longer ones when the line gets long */
    int stride = ntrail <= 160 ? 2 : ntrail <= 480 ? 4 : 8;
    int ax = pl.sx, ay = pl.sy, leg = 0;
    for (int i = 0; i < ntrail; i++) {
        int x = trx[i], y = try_[i];
        bool corner = i == ntrail - 1;
        if (!corner) {
            int px_ = i ? trx[i - 1] : pl.sx, py_ = i ? try_[i - 1] : pl.sy;
            corner = (x - px_ != trx[i + 1] - x) || (y - py_ != try_[i + 1] - y) ||
                     (x - ax + y - ay >= stride) || (ax - x + ay - y >= stride);
        }
        if (!corner)
            continue;
        bolt(ccx((float)ax), ccy((float)ay), ccx((float)x), ccy((float)y), 1, 4.2f * PXS,
             tick * 7919u + (uint32_t)leg * 37u, 0.65f, 1, core, halo);
        leg++;
        ax = x; ay = y;
    }
    if (fuse.on && fuse.index < ntrail) {
        float fx = ccx((float)trx[fuse.index]), fy = ccy((float)try_[fuse.index]);
        for (int k = 0; k < 4; k++) {
            float a = (float)k / 4.0f * SP_TAU + ambient * 15.0f;
            bolt(fx, fy, fx + sp_cos(a) * 7.0f, fy + sp_sin(a) * 7.0f, 1, 2.0f,
                 tick * 11u + (uint32_t)k * 7u, 0.8f, 1, RGB(255, 200, 80), RGB(120, 30, 0));
        }
        sp_disc_add(ri(fx), ri(fy), 3, RGB(160, 70, 0));
        sp_disc(ri(fx), ri(fy), 1, RGB(255, 255, 220));
    }
}

static void draw_cores(void)
{
    uint32_t tick = (uint32_t)(ambient * cfg->flicker);
    px_t core = sp_mix(sp_th.accent, sp_th.bright, 150), halo = sp_scale(sp_th.accent, 95);
    for (int c = 0; c < ncore; c++) {
        const core_t *k = &cores[c];
        if (!k->hn)
            continue;
        for (int h = 6; h >= 2; h -= 2) {   /* afterimages */
            if (h >= k->hn)
                continue;
            const float *g = k->hist[h];
            px_t gc = sp_scale(sp_th.accent, (HN - h) * 90 / HN);
            int ax = ri(ccx(g[0])), ay = ri(ccy(g[1])), bx = ri(ccx(g[2])), by = ri(ccy(g[3]));
            int dx = ri(ccx(g[4])), dy = ri(ccy(g[5])), mx = ri(ccx(g[6])), my = ri(ccy(g[7]));
            sp_line_add(ax, ay, mx, my, gc);
            sp_line_add(mx, my, bx, by, gc);
            sp_line_add(bx, by, dx, dy, gc);
            sp_line_add(dx, dy, ax, ay, gc);
        }
        const float *g = k->hist[0];
        float mx = ccx(g[6]), my = ccy(g[7]);
        float nx[3], ny[3];
        for (int j = 0; j < 3; j++) {
            nx[j] = ccx(g[j * 2]);
            ny[j] = ccy(g[j * 2 + 1]);
        }
        float gr = k->growth;
        float jit = (5.5f + cfg->jitter) * (0.85f + gr * 0.25f) * PXS;
        int depth = gr > 1.5f ? 3 : 2;
        for (int j = 0; j < 3; j++)
            bolt(mx, my, nx[j], ny[j], depth, jit, tick * 13u + (uint32_t)(c * 97 + j * 29), cfg->chaos,
                 depth == 3 ? 1 : 2, depth == 3 ? core : sp_th.accent, halo);
        bolt(nx[0], ny[0], nx[1], ny[1], 2, jit, tick * 13u + (uint32_t)(c * 97 + 87), cfg->chaos, 1, core, halo);
        bolt(nx[1], ny[1], nx[2], ny[2], 2, jit, tick * 13u + (uint32_t)(c * 97 + 116), cfg->chaos, 1, core, halo);
        if (gr > 1.35f)
            bolt(nx[0], ny[0], nx[2], ny[2], 2, jit, tick * 13u + (uint32_t)(c * 97 + 145), cfg->chaos, 1, core, halo);

        float nr = 10.0f * (0.82f + gr * 0.34f);
        int ix = ri(mx), iy = ri(my);
        sp_disc_add(ix, iy, ri(nr * 0.85f), sp_scale(sp_th.accent, 36));
        sp_disc_add(ix, iy, ri(nr * 0.55f), sp_scale(sp_th.accent, 90));
        sp_disc_add(ix, iy, ri(nr * 0.32f), sp_th.accent);
        sp_disc(ix, iy, ri(nr * 0.16f), SP_WHITE);
    }
}

static void draw_sparks(void)
{
    uint32_t tick = (uint32_t)(ambient * cfg->flicker);
    const float rad = 4.8f;
    for (int s = 0; s < nspark; s++) {
        const spark_t *sp = &sparks[s];
        if (sp->delay > 0)
            continue;
        float fx = ccx((float)sp->x), fy = ccy((float)sp->y);
        int x = ri(fx), y = ri(fy);
        if (sp->charge > 0) {               /* gathering before it appears */
            float prog = 1.0f - sp->charge / sp->charge_max;
            float rr = rad * (4.2f - prog * 3.4f);
            int a256 = (int)((0.25f + prog * 0.7f) * 256.0f);
            px_t c = sp_scale(col_spark, a256);
            sp_circle_add(x, y, ri(fmaxf(2.0f, rr)), c);
            for (int k = 0; k < 4; k++) {
                float a = (float)k / 4.0f * SP_TAU + prog * 5.0f + (float)s;
                bolt(fx + sp_cos(a) * rr, fy + sp_sin(a) * rr, fx, fy, 1, 2.0f,
                     tick * 19u + (uint32_t)(s * 31 + k * 11), 0.8f, 0, c, 0);
            }
            sp_disc_add(x, y, 1 + (int)(prog * 2.5f), sp_scale(SP_WHITE, a256));
            continue;
        }
        if (sp->flash > 0.01f) {            /* the shock ring right after */
            float f = sp->flash;
            sp_circle_add(x, y, ri(rad * (1.5f + (1.0f - f) * 4.5f)), sp_scale(SP_WHITE, (int)(f * 230.0f)));
            sp_disc_add(x, y, ri(rad * (1.3f + f * 1.2f)), sp_scale(col_spark, (int)(f * 150.0f)));
        }
        sp_disc_add(x, y, 7, sp_scale(col_spark, 46));
        sp_disc_add(x, y, 4, sp_scale(col_spark, 150));
        for (int k = 0; k < 3; k++) {
            float a = ambient * 10.0f + (float)s * 2.1f + (float)k * SP_TAU / 3.0f;
            float len = rad * (0.9f + 0.45f * (float)(sp_hash(tick * 5u + (uint32_t)(s * 13 + k)) & 255) / 255.0f);
            bolt(fx, fy, fx + sp_cos(a) * len, fy + sp_sin(a) * len, 1, 1.5f,
                 tick * 17u + (uint32_t)(s * 31 + k * 7), 0.7f, 0, col_spark, 0);
        }
        sp_disc(x, y, 2, col_spark);
        sp_disc(x, y, 1, SP_WHITE);
    }
}

static void draw_player(void)
{
    if (invuln > 0 && ((int)(ambient * 16.0f) & 1) == 0 && st != ST_DYING)
        return;
    if (st == ST_DYING)
        return;
    bool gold = pl.drawing ? pl.slow : slow_now;
    px_t orb = gold ? RGB(255, 209, 102) : col_orb;
    for (int i = 1; i < pl.hn; i++) {       /* the comet tail */
        int ax = pl.hx[i - 1], ay = pl.hy[i - 1], bx = pl.hx[i], by = pl.hy[i];
        if (ax - bx > 1 || bx - ax > 1 || ay - by > 1 || by - ay > 1)
            continue;
        float t = (float)i / (float)pl.hn;
        int th = 1 + (int)(t * 3.0f);
        int x0 = ri(ccx((float)(ax < bx ? ax : bx))), y0 = ri(ccy((float)(ay < by ? ay : by)));
        int x1 = ri(ccx((float)(ax > bx ? ax : bx))), y1 = ri(ccy((float)(ay > by ? ay : by)));
        sp_fill_add(x0 - th / 2, y0 - th / 2, x1 - x0 + th, y1 - y0 + th, sp_scale(orb, (int)(t * t * 150.0f)));
    }
    float fx = ccx((float)pl.x), fy = ccy((float)pl.y);
    int x = ri(fx), y = ri(fy);
    float gr = 7.0f + pulse * 1.4f + orb_zap * 4.6f;
    sp_disc_add(x, y, ri(gr), sp_scale(orb, 50));
    sp_disc_add(x, y, ri(gr * 0.6f), sp_scale(orb, 80));
    if (orb_zap > 0.05f) {
        uint32_t tick = (uint32_t)(ambient * cfg->flicker);
        px_t zc = sp_scale(sp_mix(orb, SP_WHITE, 120), (int)(orb_zap * 256.0f));
        for (int k = 0; k < 3; k++) {
            float a = (float)k / 3.0f * SP_TAU + ambient * 8.0f, l = 6.5f + orb_zap * 5.5f;
            bolt(fx, fy, fx + sp_cos(a) * l, fy + sp_sin(a) * l, 2, 2.7f, tick * 13u + (uint32_t)k * 23u,
                 0.75f, 1, zc, sp_scale(sp_th.accent, (int)(orb_zap * 90.0f)));
        }
    }
    sp_disc(x, y, 3, orb);
    sp_disc(x, y, 1, SP_WHITE);
}

static void draw_field(void)
{
    int mx = ox + FS / 2, my = oy + FS / 2;
    /* radar rings closing in, six slow rays, sparks swirling to the middle */
    for (float r = radar + 0.5f; r < 108.0f; r += 33.0f) {
        float fade = 1.0f - r / 158.0f;
        sp_circle_add(mx, my, ri(r), sp_scale(sp_th.accent, (int)((23.0f + pulse * 13.0f) * fade)));
    }
    px_t ray = sp_scale(sp_th.accent, 20 + (int)(pulse * 10.0f));
    for (int i = 0; i < 6; i++) {
        float a = (float)i / 6.0f * SP_TAU + ambient * 0.04f;
        float c = sp_cos(a), s = sp_sin(a);
        float m = fmaxf(fabsf(c), fabsf(s));
        sp_line_add(mx, my, mx + ri(c / m * 107.0f), my + ri(s / m * 107.0f), ray);
    }
    for (int i = 0; i < MAX_VORTEX; i++) {
        const vortex_t *v = &vortex[i];
        float px = sp_cos(v->angle) * v->r * (float)FS, py = sp_sin(v->angle) * v->r * (float)FS;
        if (fabsf(px) > 106.0f || fabsf(py) > 106.0f)
            continue;
        float ta = v->angle - v->swirl * 0.06f, tr = (v->r + 0.025f) * (float)FS;
        sp_line_add(mx + ri(sp_cos(ta) * tr), my + ri(sp_sin(ta) * tr), mx + ri(px), my + ri(py),
                    sp_scale(sp_th.accent, (int)(v->alpha * 110.0f)));
        sp_px_add(mx + ri(px), my + ri(py), sp_scale(sp_th.bright, (int)(v->alpha * 200.0f)));
    }

    draw_land();
    draw_rails();
    if (pl.drawing && ntrail > 0)
        draw_trail();
    draw_cores();
    draw_sparks();
    draw_player();

    uint32_t tick = (uint32_t)(ambient * cfg->flicker);
    for (int i = 0; i < MAX_IBOLT; i++) {
        const ibolt_t *b = &ibolts[i];
        if (b->life <= 0)
            continue;
        int a = (int)(b->life / b->max * 256.0f);
        px_t c = sp_scale(sp_mix(b->spark ? col_spark : sp_th.accent, SP_WHITE, 110), a);
        bolt(ccx(b->x0), ccy(b->y0), ccx(b->x1), ccy(b->y1), 2, 6.0f, b->seed + tick * 7u, 0.85f,
             b->spark ? 1 : 2, c, sp_scale(b->spark ? col_spark : sp_th.accent, a * 95 >> 8));
    }
    for (int i = 0; i < MAX_PART; i++) {
        const part_t *p = &parts[i];
        if (p->life <= 0)
            continue;
        int a = sp_clampi((int)(p->life / p->max * 256.0f), 0, 256);
        px_t c = sp_scale(p->kind == 0 ? SP_WHITE : p->kind == 1 ? sp_th.accent : col_spark, a);
        int x = ri(ccx(p->x)), y = ri(ccy(p->y));
        sp_fill_add(x, y, 2, 2, c);
    }
    for (int i = 0; i < MAX_POP; i++) {
        const popup_t *p = &pops[i];
        if (p->life <= 0)
            continue;
        int a = sp_clampi((int)(p->life / 0.7f * 256.0f), 0, 256);
        int w = sp_text_w(SP_F_M, p->text) / 2 + 3;
        int x = sp_clampi(ri(ccx(p->x)), ox + w, ox + FS - w);
        int y = sp_clampi(ri(ccy(p->y)), oy + 16, oy + FS - 20);
        sp_text_c(SP_F_M, x, y - 12, p->text, sp_scale(SP_WHITE, a));
        sp_text_c(SP_F_S, x, y + 3, p->sub, sp_scale(p->col, a));
    }
    if (flash > 0.008f)
        sp_fill_add(ox, oy, FS, FS, sp_scale(RGB(235, 248, 255), (int)(flash * 256.0f)));
}

/* a small lightning sign: a life */
static void draw_zap(int x, int y, px_t c)
{
    for (int k = 0; k < 2; k++) {
        sp_line(x + 4 + k, y, x + 1 + k, y + 5, c);
        sp_line(x + 1 + k, y + 5, x + 5 + k, y + 4, c);
        sp_line(x + 5 + k, y + 4, x + 2 + k, y + 9, c);
    }
}

static void draw(void)
{
    sp_backdrop(0);
    if (st == ST_NOMEM) {
        sp_text_c(SP_F_M, SP_W / 2, 130, "OUT OF MEMORY", SP_RED);
        return;
    }
    ox = FX; oy = FY;
    if (shake > 0) {
        int m = (int)(4.6f * shake / 0.4f) + 1;
        ox += sp_rnd(2 * m + 1) - m;
        oy += sp_rnd(2 * m + 1) - m;
    }
    draw_field();

    char l1[24], v1[16], v2[32];
    int p10 = (int)(claimed * 10.0f);
    snprintf(l1, sizeof l1, "LEVEL %d", level);
    snprintf(v1, sizeof v1, "%d", (int)pts);
    snprintf(v2, sizeof v2, "%d.%d%%", p10 / 10, p10 % 10);
    sp_hud_row(l1, v1, "CLAIM 75%", v2, "LIVES", "");
    for (int i = 0; i < lives && i < 5; i++)
        draw_zap(167 + i * 10, 26, SP_GOLD);
    /* how much is claimed, with the mark at 75 % */
    sp_bar(22, 40, 196, 2, claimed / 100.0f, sp_th.accent);
    sp_fill(22 + 147, 39, 2, 4, SP_GOLD);

    bool gold = pl.drawing ? pl.slow : slow_now;
    if (gold)
        sp_text_c(SP_F_S, SP_W / 2, 267, gold_lock ? "2X GOLD CUT - LOCKED" : "2X GOLD CUT", SP_GOLD);
    else
        sp_text_c(SP_F_S, SP_W / 2, 267, "HOLD B: 2X GOLD", SP_MUTED);

    if (banner_t > 0)
        sp_banner(SP_W / 2, FY + 34, banner, banner_col);
}

static int32_t score(void) { return pts; }
static const char *verdict(void) { return "OVERLOAD"; }

/* The card: a small field with a piece claimed, the core, a cut being made. */
static void icon(int cx, int cy, float t)
{
    int x0 = cx - 46, y0 = cy - 42, w = 92, h = 84;
    sp_fill(x0, y0 + 52, 34, 32, sp_scale(sp_th.accent, 60));
    sp_fill(x0 + 64, y0, 28, 22, sp_scale(sp_th.accent, 60));
    sp_glow_frame(x0, y0, w, h, sp_th.accent);
    sp_line(x0, y0 + 52, x0 + 34, y0 + 52, sp_th.bright);
    sp_line(x0 + 34, y0 + 52, x0 + 34, y0 + h - 1, sp_th.bright);
    sp_line(x0 + 64, y0, x0 + 64, y0 + 22, sp_th.bright);
    sp_line(x0 + 64, y0 + 22, x0 + w - 1, y0 + 22, sp_th.bright);
    /* the core wandering */
    int kx = cx + 2 + (int)(14.0f * sp_sin(t * 0.9f)), ky = cy - 2 + (int)(10.0f * sp_cos(t * 1.3f));
    uint32_t tick = (uint32_t)(t * 14.0f);
    for (int j = 0; j < 3; j++) {
        float a = t * (j == 1 ? -2.2f : 2.6f - (float)j * 0.4f) + (float)j * 2.1f;
        float px[9], py[9];
        int n = bolt_pts((float)kx, (float)ky, (float)kx + sp_cos(a) * 13.0f, (float)ky + sp_sin(a) * 13.0f,
                         1, 3.0f, tick * 13u + (uint32_t)j * 29u, 0.5f, px, py);
        for (int i = 0; i < n; i++)
            sp_line((int)px[i], (int)py[i], (int)px[i + 1], (int)py[i + 1], sp_th.bright);
    }
    sp_disc_add(kx, ky, 6, sp_scale(sp_th.accent, 110));
    sp_disc(kx, ky, 2, SP_WHITE);
    /* a cut from the bottom rail: up, then left to the claimed piece */
    float u = fmodf(t, 3.0f) / 2.2f;
    if (u > 1.0f) u = 1.0f;
    int sx = x0 + 70, sy = y0 + h - 1, len = (int)(u * 64.0f);
    int up = len < 28 ? len : 28, left = len - up;
    sp_line(sx, sy, sx, sy - up, SP_GOLD);
    if (left > 0)
        sp_line(sx, sy - 28, sx - left, sy - 28, SP_GOLD);
    sp_glow_dot(sx - left, sy - up, 2, SP_GOLD);
    /* a spark on the rail */
    int q = (int)(t * 40.0f) % (2 * (w + h));
    int qx = q < w ? x0 + q : q < w + h ? x0 + w - 1 : q < 2 * w + h ? x0 + w - 1 - (q - w - h) : x0;
    int qy = q < w ? y0 : q < w + h ? y0 + q - w : q < 2 * w + h ? y0 + h - 1 : y0 + h - 1 - (q - 2 * w - h);
    sp_glow_dot(qx, qy, 1, SP_RED);
}

#ifdef SP_HOST
/* for the test that plays by itself */
typedef struct {
    const uint8_t *grid;
    int px, py, drawing, state, level, ncore, nspark, ntrail;
    int *lives;
    float cx[2], cy[2], cg[2];
    int sx[5], sy[5], sactive[5];
} plasmacut_dbg_t;
void plasmacut_dbg(plasmacut_dbg_t *d);
void plasmacut_dbg(plasmacut_dbg_t *d)
{
    d->grid = grid;
    d->px = pl.x; d->py = pl.y; d->drawing = pl.drawing;
    d->state = st; d->level = level; d->ncore = ncore; d->nspark = nspark; d->ntrail = ntrail;
    d->lives = &lives;
    for (int c = 0; c < ncore; c++) {
        d->cx[c] = cores[c].x; d->cy[c] = cores[c].y; d->cg[c] = cores[c].growth;
    }
    for (int s = 0; s < nspark; s++) {
        d->sx[s] = sparks[s].x; d->sy[s] = sparks[s].y;
        d->sactive[s] = sparks[s].delay <= 0 && sparks[s].charge <= 0;
    }
}
#endif

const sp_game_t game_plasmacut = {
    .name = "PLASMACUT", .sub = "PLASMA SLICER",
    .help = { "STICK: RUN THE RAIL, CUT IN", "HOLD B: SLOW 2X GOLD CUT", "A: LOCK GOLD ON/OFF" },
    .unit = "", .decimals = 0,
    .start = start, .update = update, .draw = draw, .score = score,
    .verdict = verdict, .icon = icon,
};
