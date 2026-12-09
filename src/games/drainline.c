/* drainline.c -- DRAINLINE: CIRCUIT ROUTING.
 *
 * A grid of conduit tiles (6x6, 7x7, 8x8). Turn them so that the current,
 * which starts at SRC when the countdown ends, finds its way to DRN. Gold
 * x2 nodes double the grid's multiplier; a cross bridge crossed on both
 * axes pays a bonus. SURGE FLOW rushes the countdown and the current.
 */
#include "../sp.h"
#include <math.h>
#include <string.h>
#include <stdlib.h>

/* directions: 0 = N, 1 = E, 2 = S, 3 = W; port masks: bit d */
static const int8_t DX[4] = { 0, 1, 0, -1 }, DY[4] = { -1, 0, 1, 0 };
#define OPP(d) (((d) + 2) & 3)

enum { T_STRAIGHT, T_CORNER, T_CROSS, T_SOURCE, T_TARGET, T_BLOCK, T_NONE };
static const uint8_t PORTS[7] = { 5, 3, 15, 2, 8, 0, 0 };

enum { F_BOOST = 1, F_USED = 2, F_LIVE = 4, F_AXH = 8, F_AXV = 16 };

typedef struct {
    uint8_t type, rot, flags, nflow;
    struct { int8_t in, out; float p; } flow[2];
    float off;                  /* what the picture still lags behind rot (radians) */
} tile_t;

typedef struct { float x, y, vx, vy, life; px_t col; uint8_t big; } spark_t;
typedef struct { float x, y, life, max; px_t col; char text[14]; } popup_t;
typedef struct { float x, y, vx, vy, ph; } mote_t;

enum { ST_PREP, ST_FLOW, ST_WIN, ST_FAIL };
#define MAXN 8
#define NSPARK 96
#define NPOPUP 6
#define NMOTE 16

static const float PREP[3] = { 8.0f, 6.2f, 5.0f };
static const float RATE[3] = { 0.42f, 0.56f, 0.72f };     /* cells per second */
static const float BOLT_RATE[3] = { 13, 19, 25 };
static const uint8_t CELL[3] = { 32, 28, 24 };

static tile_t tiles[MAXN * MAXN];
static spark_t *sparks;
static popup_t popups[NPOPUP];
static mote_t motes[NMOTE];
static uint8_t path[MAXN * MAXN + 2];

static int md, N, cell, bx, by;
static int state, stage, lives, pts, mult, live_count, serial;
static int src_y, tgt_y, cur_x, cur_y;
static bool surge, over;
static float prep, state_t, gtime, shake, flash, intro;
static px_t flash_col;
static int shx, shy;
/* the head of the current */
static int hx, hy, hout, hflow, prev_tile;
static float hprog;

static int rot_mask(int m, int rot)
{
    for (int i = 0; i < (rot & 3); i++)
        m = ((m << 1) & 15) | ((m >> 3) & 1);
    return m;
}

static inline int cx_of(int x) { return bx + x * cell + cell / 2; }
static inline int cy_of(int y) { return by + y * cell + cell / 2; }

/* ---- effects ---------------------------------------------------------------- */
static void spawn_sparks(int x, int y, px_t col, int count, float speed)
{
    if (!sparks)
        return;
    for (int i = 0; i < NSPARK && count > 0; i++) {
        spark_t *s = &sparks[i];
        if (s->life > 0)
            continue;
        float a = sp_rndf() * SP_TAU, v = speed * (0.3f + sp_rndf() * 0.85f);
        s->x = (float)x; s->y = (float)y;
        s->vx = sp_cos(a) * v; s->vy = sp_sin(a) * v;
        s->life = 0.24f + sp_rndf() * 0.34f;
        s->col = col;
        s->big = sp_rnd(3) == 0;
        count--;
    }
}

static void popup(int x, int y, const char *text, px_t col, float life)
{
    popup_t *p = &popups[0];
    for (int i = 0; i < NPOPUP; i++) {
        if (popups[i].life <= 0) { p = &popups[i]; break; }
        if (popups[i].life < p->life) p = &popups[i];
    }
    p->x = (float)sp_clampi(x, 44, SP_W - 44);
    p->y = (float)y;
    p->life = p->max = life;
    p->col = col;
    strncpy(p->text, text, sizeof p->text - 1);
    p->text[sizeof p->text - 1] = 0;
}

static void add_score(int n, int x, int y, px_t col)
{
    pts += n;
    if (x >= 0)
        popup(x, y, sp_fmt("+%d", n), col, 0.95f);
}

/* ---- a new grid: a path that can be solved, scrambled, and filler ------------- */
static int dir_between(int a, int b)
{
    int ax = a % N, ay = a / N, bx_ = b % N, by_ = b / N;
    if (by_ < ay) return 0;
    if (bx_ > ax) return 1;
    if (by_ > ay) return 2;
    return 3;
}

static void set_tile(int i, int type, int rot, bool boost)
{
    tile_t *t = &tiles[i];
    memset(t, 0, sizeof *t);
    t->type = (uint8_t)type;
    t->rot = (uint8_t)rot;
    if (boost) t->flags = F_BOOST;
}

static void generate(void)
{
    int len = 0;
    src_y = 1 + sp_rnd(N - 2);
    tgt_y = 1 + sp_rnd(N - 2);
    int src = src_y * N, tgt = tgt_y * N + N - 1;

    bool found = false;
    for (int attempt = 0; attempt < 40 && !found; attempt++) {
        uint8_t seen[MAXN * MAXN] = { 0 };
        seen[src] = seen[tgt] = 1;
        len = 0;
        path[len++] = (uint8_t)src;
        int x = 1, y = src_y;
        path[len++] = (uint8_t)(y * N + x);
        seen[y * N + x] = 1;
        for (int steps = 0; (x != N - 2 || y != tgt_y) && steps < N * N * 2; steps++) {
            int cand[4], wt[4], nc = 0, total = 0;
            int now = abs(x - (N - 2)) + abs(y - tgt_y);
            for (int d = 0; d < 4; d++) {
                int nx = x + DX[d], ny = y + DY[d];
                if (nx < 1 || nx > N - 2 || ny < 0 || ny >= N || seen[ny * N + nx])
                    continue;
                int next = abs(nx - (N - 2)) + abs(ny - tgt_y);
                cand[nc] = ny * N + nx;
                wt[nc] = next < now ? 3 : 2;    /* towards the drain, with detours */
                total += wt[nc++];
            }
            if (!nc)
                break;
            int r = sp_rnd(total), k = 0;
            while (r >= wt[k]) r -= wt[k++];
            seen[cand[k]] = 1;
            path[len++] = (uint8_t)cand[k];
            x = cand[k] % N; y = cand[k] / N;
        }
        if (x == N - 2 && y == tgt_y) {
            path[len++] = (uint8_t)tgt;
            found = true;
        }
    }
    if (!found) {                               /* the plain way: always works */
        len = 0;
        path[len++] = (uint8_t)src;
        int x = 1, y = src_y;
        path[len++] = (uint8_t)(y * N + x);
        while (x < N / 2) { x++; path[len++] = (uint8_t)(y * N + x); }
        while (y != tgt_y) { y += tgt_y > y ? 1 : -1; path[len++] = (uint8_t)(y * N + x); }
        while (x < N - 2) { x++; path[len++] = (uint8_t)(y * N + x); }
        path[len++] = (uint8_t)tgt;
    }

    for (int i = 0; i < N * N; i++)
        set_tile(i, T_NONE, 0, false);
    set_tile(src, T_SOURCE, 0, false);
    set_tile(tgt, T_TARGET, 0, false);

    int nboost = 1 + stage / 2, bi[3] = { -1, -1, -1 };
    if (nboost > 3) nboost = 3;
    if (len > 4)
        for (int b = 0; b < nboost; b++)
            bi[b] = 2 + (int)(((float)b + 0.5f) / (float)nboost * (float)(len - 4));

    for (int i = 1; i < len - 1; i++) {
        int d1 = dir_between(path[i], path[i - 1]), d2 = dir_between(path[i], path[i + 1]);
        int type = OPP(d1) == d2 ? T_STRAIGHT : T_CORNER;
        if (type == T_STRAIGHT && sp_rndf() < 0.20f)
            type = T_CROSS;
        set_tile(path[i], type, type == T_CROSS ? 0 : sp_rnd(4), i == bi[0] || i == bi[1] || i == bi[2]);
    }

    int cap = (int)((float)(stage - 1) * 0.9f), blocks = 0;
    if (cap > N - 2) cap = N - 2;
    static const uint8_t pool[6] = { T_STRAIGHT, T_STRAIGHT, T_CORNER, T_CORNER, T_CORNER, T_CROSS };
    for (int i = 0; i < N * N; i++) {
        if (tiles[i].type != T_NONE)
            continue;
        int x = i % N;
        if (blocks < cap && x > 0 && x < N - 1 && sp_rndf() < 0.14f) {
            set_tile(i, T_BLOCK, 0, false);
            blocks++;
        } else {
            int t = pool[sp_rnd(6)];
            set_tile(i, t, t == T_CROSS ? 0 : sp_rnd(4), false);
        }
    }

    prep = PREP[md] - (float)(stage - 1) * 0.35f;
    if (prep < 3.2f) prep = 3.2f;
    surge = false;
    mult = 1;
    live_count = 1;
    tiles[src].flags |= F_LIVE;
    hx = 0; hy = src_y; hout = 1; hprog = 1; hflow = -1;
    prev_tile = -1;
    cur_x = 1; cur_y = src_y;
    state = ST_PREP;
    serial++;
}

/* ---- the current -------------------------------------------------------------- */
static int dead_x, dead_y;

static void short_circuit(void)
{
    state = ST_FAIL;
    state_t = 1.45f;
    surge = false;
    spawn_sparks(cx_of(dead_x), cy_of(dead_y), SP_RED, 32, 150);
    shake = 9;
    flash = 0.48f; flash_col = SP_RED;
    sp_snd_flush();
    sp_sweep(260, 48, 500);
}

/* the head has crossed its tile: into the next. 0 on, 1 won, 2 dead */
static int advance(void)
{
    int nx = hx + DX[hout], ny = hy + DY[hout], in = OPP(hout);
    if (nx < 0 || nx >= N || ny < 0 || ny >= N) {
        dead_x = hx; dead_y = hy;
        return 2;
    }
    tile_t *t = &tiles[ny * N + nx];
    int mask = rot_mask(PORTS[t->type], t->rot);
    int px = cx_of(nx), py = cy_of(ny);
    dead_x = nx; dead_y = ny;
    if (!((mask >> in) & 1))
        return 2;

    if (t->type == T_TARGET) {
        t->flags |= F_LIVE;
        t->flow[0].in = (int8_t)in; t->flow[0].out = -1; t->flow[0].p = 1;
        t->nflow = 1;
        state = ST_WIN;
        state_t = 1.65f;
        surge = false;
        add_score((500 + stage * 150) * mult, px, py - 10, SP_GREEN);
        spawn_sparks(px, py, SP_GREEN, 30, 145);
        flash = 0.36f; flash_col = SP_GREEN;
        shake = 5;
        sp_snd_flush();
        sp_tone(440, 75); sp_tone(554, 75); sp_tone(659, 75); sp_tone(880, 180);
        return 1;
    }

    bool crossover = false;
    if (t->type == T_CROSS) {
        int ax = (in == 0 || in == 2) ? F_AXV : F_AXH;
        if (t->flags & ax)
            return 2;
        if (t->flags & (F_AXH | F_AXV))
            crossover = true;
        t->flags |= (uint8_t)ax;
    } else if (t->flags & F_LIVE) {
        return 2;
    }

    int out = -1;
    if (t->type == T_CROSS) {
        out = OPP(in);
    } else {
        for (int d = 0; d < 4 && out < 0; d++)
            if (d != in && ((mask >> d) & 1))
                out = d;
    }
    if (out < 0 || t->nflow >= 2)
        return 2;

    t->flags |= F_LIVE;
    t->off = 0;
    t->flow[t->nflow].in = (int8_t)in;
    t->flow[t->nflow].out = (int8_t)out;
    t->flow[t->nflow].p = 0;
    prev_tile = hy * N + hx;
    hx = nx; hy = ny; hout = out; hprog = 0; hflow = t->nflow++;
    live_count++;

    if (crossover) {
        spawn_sparks(px, py, SP_CYAN, 20, 120);
        sp_sweep(540, 1180, 90); sp_sweep(820, 1520, 110);
        add_score(300 * mult, px, py - 9, RGB(89, 240, 255));
        popup(px, py + 6, "CROSSOVER!", RGB(89, 240, 255), 1.0f);
    } else if ((t->flags & F_BOOST) && !(t->flags & F_USED)) {
        t->flags |= F_USED;
        mult = mult * 2 > 8 ? 8 : mult * 2;
        spawn_sparks(px, py, SP_GOLD, 22, 125);
        sp_sweep(540, 1180, 90); sp_sweep(820, 1520, 110);
        add_score(250 * mult, px, py - 9, SP_GOLD);
        popup(px, py + 6, sp_fmt("X%d BOOST!", mult), SP_GOLD, 1.0f);
    } else {
        spawn_sparks(px, py, sp_th.bright, 6, 62);
        unsigned f = 260u + (unsigned)(live_count > 20 ? 20 : live_count) * 24u;
        sp_sweep(f, f * 115u / 100u, 80);
        pts += 50 * mult;
    }
    return 0;
}

/* ---- start, update ------------------------------------------------------------ */
static void start(int mode)
{
    md = sp_clampi(mode, 0, 2);
    N = 6 + md;
    cell = CELL[md];
    bx = (SP_W - N * cell) / 2;
    by = 45 + (198 - N * cell) / 2;
    sparks = sp_alloc(NSPARK * sizeof(spark_t));
    memset(popups, 0, sizeof popups);
    for (int i = 0; i < NMOTE; i++) {
        motes[i].x = sp_rndf() * SP_W; motes[i].y = sp_rndf() * SP_H;
        motes[i].vx = (sp_rndf() - 0.5f) * 4.5f;
        motes[i].vy = -1.6f - sp_rndf() * 4.5f;
        motes[i].ph = sp_rndf() * SP_TAU;
    }
    pts = 0; stage = 1; lives = 3;
    gtime = 0; shake = 0; flash = 0; shx = shy = 0;
    over = false;
    intro = 1.1f;
    generate();
    sp_sweep(220, 680, 200);
}

static void rotate(int dir)
{
    tile_t *t = &tiles[cur_y * N + cur_x];
    if ((t->flags & F_LIVE) || t->type > T_CORNER) {
        sp_tone(140, 25);                       /* fixed: cannot be turned */
        return;
    }
    t->rot = (uint8_t)((t->rot + dir) & 3);
    t->off += dir == 1 ? -SP_PI / 2 : SP_PI / 2;
    sp_sweep(520, 340, 55);
    spawn_sparks(cx_of(cur_x), cy_of(cur_y), sp_th.bright, 5, 52);
}

static bool update(const sp_in_t *in, float dt)
{
    gtime += dt;
    if (intro > 0) intro -= dt;
    if (shake > 0) {
        shake -= dt * 18;
        if (shake < 0) shake = 0;
        int s = (int)shake;
        shx = s ? sp_rnd(s + 1) - s / 2 : 0;
        shy = s ? sp_rnd(s + 1) - s / 2 : 0;
    } else {
        shx = shy = 0;
    }
    if (flash > 0) flash -= dt * 1.9f;

    for (int i = 0; i < NMOTE; i++) {
        mote_t *m = &motes[i];
        m->x += m->vx * dt; m->y += m->vy * dt;
        if (m->y < -4) { m->y = SP_H + 4; m->x = sp_rndf() * SP_W; }
        if (m->x < -4) m->x = SP_W + 4; else if (m->x > SP_W + 4) m->x = -4;
    }
    float ease = dt * 18 > 1 ? 1 : dt * 18;
    for (int i = 0; i < N * N; i++) {
        tile_t *t = &tiles[i];
        if (t->off != 0) {
            t->off -= t->off * ease;
            if (fabsf(t->off) < 0.02f) t->off = 0;
        }
    }
    if (sparks) {
        float damp = 1 - 4.35f * dt;
        if (damp < 0) damp = 0;
        for (int i = 0; i < NSPARK; i++) {
            spark_t *s = &sparks[i];
            if (s->life <= 0) continue;
            s->x += s->vx * dt; s->y += s->vy * dt;
            s->vx *= damp; s->vy *= damp;
            s->life -= dt;
        }
    }
    for (int i = 0; i < NPOPUP; i++)
        if (popups[i].life > 0) {
            popups[i].y -= dt * 21;
            popups[i].life -= dt;
        }

    if (state == ST_PREP || state == ST_FLOW) {
        if (in->repeat & SP_LEFT)  { if (cur_x > 0) cur_x--; }
        if (in->repeat & SP_RIGHT) { if (cur_x < N - 1) cur_x++; }
        if (in->repeat & SP_UP)    { if (cur_y > 0) cur_y--; }
        if (in->repeat & SP_DOWN)  { if (cur_y < N - 1) cur_y++; }
        if (in->pressed & SP_B) rotate(1);
        if (in->pressed & SP_C) rotate(3);
        if (in->pressed & SP_A) {
            surge = !surge;
            sp_sweep(420, 880, 100);
        }
    }

    if (state == ST_PREP) {
        prep -= dt * (surge ? 6 : 1);
        if (prep <= 0) {
            prep = 0;
            state = ST_FLOW;
            if (advance() == 2)
                short_circuit();
        }
    } else if (state == ST_FLOW) {
        float rate = (RATE[md] + (float)(stage - 1) * 0.045f) * (surge ? 4.2f : 1.0f);
        hprog += rate * dt;
        if (hprog > 1) hprog = 1;
        if (hflow >= 0)
            tiles[hy * N + hx].flow[hflow].p = hprog;
        if (hprog >= 1 && advance() == 2)
            short_circuit();
    } else if (state == ST_WIN) {
        state_t -= dt;
        if (state_t <= 0) {
            stage++;
            generate();
        }
    } else if (!over) {
        state_t -= dt;
        if (state_t <= 0) {
            if (--lives <= 0) {
                lives = 0;
                over = true;
                sp_sfx_die();
                return false;
            }
            generate();
        }
    }
    return true;
}

/* ---- drawing ------------------------------------------------------------------ */
static px_t c_chan, c_rail, c_hub, c_frame, c_live, c_zig;
static uint32_t bolt_seed;
static int jag;

static void port_pos(int d, int len, int *x, int *y)
{
    *x = DX[d] * len; *y = DY[d] * len;
}

/* a thin bolt of four pieces, as the page's buildBolt */
static void zig(int x0, int y0, int x1, int y1, uint32_t seed, px_t c)
{
    static const float env[4] = { 0, 0.707f, 1, 0.707f };
    float dx = (float)(x1 - x0), dy = (float)(y1 - y0);
    float len = sqrtf(dx * dx + dy * dy);
    if (len < 4) {
        sp_line(x0, y0, x1, y1, c);
        return;
    }
    float nx = -dy / len, ny = dx / len;
    int px = x0, py = y0;
    for (int i = 1; i <= 4; i++) {
        int qx = x1, qy = y1;
        if (i < 4) {
            float o = ((float)(sp_hash(seed + (uint32_t)i * 7919u) & 1023) / 511.5f - 1.0f) * (float)jag * env[i];
            qx = (int)floorf((float)x0 + dx * 0.25f * (float)i + nx * o + 0.5f);
            qy = (int)floorf((float)y0 + dy * 0.25f * (float)i + ny * o + 0.5f);
        }
        sp_line(px, py, qx, qy, c);
        px = qx; py = qy;
    }
}

/* one arm of a conduit, from (x0, y0) to (x1, y1), straight along an axis */
static void arm(int x0, int y0, int x1, int y1, px_t chan, px_t rail, bool glow)
{
    int x = x0 < x1 ? x0 : x1, y = y0 < y1 ? y0 : y1;
    int w = abs(x1 - x0) + 1, h = abs(y1 - y0) + 1;
    if (w > h) {
        if (glow) sp_fill_add(x, y - 2, w, 5, sp_scale(rail, 46));
        sp_fill(x, y - 1, w, 3, chan);
        sp_fill(x, y, w, 1, rail);
    } else {
        if (glow) sp_fill_add(x - 2, y, 5, h, sp_scale(rail, 46));
        sp_fill(x - 1, y, 3, h, chan);
        sp_fill(x, y, 1, h, rail);
    }
}

static void tiny_x2(int cx, int cy, px_t c)
{
    static const uint8_t g[5] = { 0x06, 0x51, 0x22, 0x54, 0x07 };   /* "x2", 3 + 1 + 3 wide */
    for (int r = 0; r < 5; r++)
        for (int b = 0; b < 7; b++)
            if ((g[r] >> (6 - b)) & 1)
                sp_px(cx - 3 + b, cy - 2 + r, c);
}

static void draw_tile(int gx, int gy)
{
    int i = gy * N + gx;
    const tile_t *t = &tiles[i];
    int x0 = bx + shx + gx * cell, y0 = by + shy + gy * cell;
    int half = cell / 2, cx = x0 + half, cy = y0 + half, L = half - 1;
    bool live = t->flags & F_LIVE;
    int s = cell - 2;

    if (t->type == T_BLOCK) {
        sp_fill(x0 + 1, y0 + 1, s, s, RGB(20, 8, 18));
        sp_frame(x0 + 1, y0 + 1, s, s, c_frame);
        int q = s * 28 / 100;
        px_t r = RGB(118, 24, 40);
        sp_line(cx - q, cy - q, cx + q, cy + q, r);
        sp_line(cx - q + 1, cy - q, cx + q + 1, cy + q, r);
        sp_line(cx + q, cy - q, cx - q, cy + q, r);
        sp_line(cx + q + 1, cy - q, cx - q + 1, cy + q, r);
        return;
    }
    if (live && t->type != T_SOURCE && t->type != T_TARGET)
        sp_fill(x0 + 1, y0 + 1, s, s, sp_th.bg2);
    px_t fc = t->type == T_SOURCE ? SP_GREEN : t->type == T_TARGET ? SP_GOLD : live ? sp_scale(c_live, 190) : c_frame;
    sp_frame(x0 + 1, y0 + 1, s, s, fc);

    px_t chan = live ? RGB(52, 56, 64) : c_chan;
    if (t->type == T_CROSS) {
        int gap = cell * 16 / 100, bh = cell * 13 / 100;
        if (gap < 3) gap = 3;
        if (bh < 3) bh = 3;
        bool v = t->flags & F_AXV, h = t->flags & F_AXH;
        px_t rv = v ? c_live : sp_scale(c_rail, 210), ch = v ? RGB(52, 56, 64) : sp_scale(c_chan, 220);
        arm(cx, cy - L, cx, cy - gap, ch, rv, v);
        arm(cx, cy + gap, cx, cy + L, ch, rv, v);
        sp_fill(cx - gap - 1, cy - bh, gap * 2 + 3, bh * 2 + 1, RGB(4, 8, 18));
        arm(cx - L, cy, cx + L, cy, h ? RGB(56, 60, 68) : sp_mix(c_chan, SP_WHITE, 20),
            h ? c_live : sp_mix(c_rail, SP_WHITE, 50), h);
        sp_fill(cx - gap, cy - bh, gap * 2 + 1, 1, RGB(70, 74, 82));
        sp_fill(cx - gap, cy + bh, gap * 2 + 1, 1, RGB(70, 74, 82));
    } else if (t->type == T_STRAIGHT || t->type == T_CORNER) {
        px_t rail = live ? c_live : c_rail;
        int base = PORTS[t->type];
        if (t->off == 0) {
            int m = rot_mask(base, t->rot);
            for (int d = 0; d < 4; d++)
                if ((m >> d) & 1)
                    arm(cx, cy, cx + DX[d] * L, cy + DY[d] * L, chan, rail, live);
        } else {                                /* turning: slanted lines */
            float a = (float)t->rot * (SP_PI / 2) + t->off;
            for (int d = 0; d < 4; d++) {
                if (!((base >> d) & 1))
                    continue;
                float th = a + (float)d * (SP_PI / 2);
                int ex = cx + (int)floorf(sp_sin(th) * (float)L + 0.5f);
                int ey = cy - (int)floorf(sp_cos(th) * (float)L + 0.5f);
                sp_line(cx - 1, cy, ex - 1, ey, chan);
                sp_line(cx + 1, cy, ex + 1, ey, chan);
                sp_line(cx, cy - 1, ex, ey - 1, chan);
                sp_line(cx, cy + 1, ex, ey + 1, chan);
                sp_line(cx, cy, ex, ey, rail);
            }
        }
        sp_disc(cx, cy, cell >= 28 ? 3 : 2, live ? sp_th.bright : c_hub);
    }

    if (t->flags & F_BOOST) {
        float pulse = 0.88f + 0.16f * sp_sin(gtime * 8 + (float)i);
        int br = (int)((float)cell * 0.22f * pulse + 0.5f);
        if (br < 5) br = 5;
        px_t g = (t->flags & F_USED) ? SP_GREEN : SP_GOLD;
        sp_disc_add(cx, cy, br + 3, sp_scale(g, 70));
        sp_disc(cx, cy, br, g);
        tiny_x2(cx, cy, RGB(3, 7, 16));
    }

    if (t->type == T_SOURCE || t->type == T_TARGET) {
        bool src = t->type == T_SOURCE;
        px_t c = src ? SP_GREEN : SP_GOLD;
        int r = cell * 36 / 100;
        sp_disc_add(cx, cy, r + 1, sp_scale(c, 62));
        sp_circle(cx, cy, r, c);
        sp_circle_add(cx, cy, r + 1, sp_scale(c, 90));
        const char *lbl = src ? "SRC" : "DRN";
        if (sp_text_w(SP_F_S, "DRN") > cell - 6)
            lbl = src ? "S" : "D";
        sp_text_c(SP_F_S, cx + 1, cy - sp_text_h(SP_F_S) / 2, lbl, SP_WHITE);
    }

    /* the current that crackles in a live conduit */
    if (live && t->type != T_SOURCE) {
        bool head = state == ST_FLOW && gx == hx && gy == hy;
        bool glow = head || (state == ST_FLOW && i == prev_tile);
        px_t col = (t->flags & F_BOOST) ? SP_GOLD : state == ST_WIN ? SP_GREEN : sp_th.accent;
        for (int f = 0; f < t->nflow; f++) {
            float p = t->flow[f].p;
            uint32_t seed = bolt_seed + (uint32_t)(i * 3 + f * 11);
            int ex, ey;
            port_pos(t->flow[f].in, half, &ex, &ey);
            if (t->type == T_TARGET) {
                sp_bolt(cx + ex, cy + ey, cx, cy, jag, seed, sp_mix(SP_GREEN, SP_WHITE, 150));
                continue;
            }
            bool tip = head && f == hflow;
            float p1 = p * 2 > 1 ? 1 : p * 2;
            int mx = cx + ex - (int)((float)ex * p1), my = cy + ey - (int)((float)ey * p1);
            if (tip || (glow && f == t->nflow - 1))
                sp_bolt(cx + ex, cy + ey, mx, my, jag, seed, sp_mix(col, SP_WHITE, 120));
            else
                zig(cx + ex, cy + ey, mx, my, seed, c_zig);
            int tx = mx, ty = my;
            if (p > 0.5f && t->flow[f].out >= 0) {
                int ox, oy;
                port_pos(t->flow[f].out, half, &ox, &oy);
                float p2 = (p - 0.5f) * 2;
                tx = cx + (int)((float)ox * p2); ty = cy + (int)((float)oy * p2);
                if (tip || (glow && f == t->nflow - 1))
                    sp_bolt(cx, cy, tx, ty, jag, seed + 7, sp_mix(col, SP_WHITE, 120));
                else
                    zig(cx, cy, tx, ty, seed + 7, c_zig);
            }
            if (tip)
                sp_glow_dot(tx, ty, 2, SP_WHITE);
        }
    } else if (t->type == T_SOURCE && (state == ST_FLOW || state == ST_WIN)) {
        sp_bolt(cx, cy, cx + half, cy, jag, bolt_seed + 99, sp_mix(SP_GREEN, SP_WHITE, 150));
    }
}

static void draw(void)
{
    sp_backdrop(0);
    for (int i = 0; i < NMOTE; i++) {
        float tw = 0.3f + 0.7f * fabsf(sp_sin(gtime * 2 + motes[i].ph));
        px_t c = sp_scale(sp_th.bright, (int)(tw * 80));
        sp_px_add((int)motes[i].x, (int)motes[i].y, c);
        if (i & 1) sp_px_add((int)motes[i].x + 1, (int)motes[i].y, c);
    }

    sp_hud_row("SCORE", sp_fmt("%d", (int)pts), "GRID", sp_fmt("%d", stage), "CORES", "");
    for (int i = 0; i < lives; i++)
        sp_glow_dot(170 + i * 15, 30, 3, sp_th.bright);

    bolt_seed = (uint32_t)(gtime * BOLT_RATE[md]);
    jag = 2 + md;
    c_chan = sp_mix(RGB(46, 64, 88), sp_th.dim, 50);
    c_rail = sp_mix(RGB(128, 160, 196), sp_th.accent, 36);
    c_hub = sp_mix(RGB(88, 118, 156), sp_th.accent, 30);
    c_frame = RGB(30, 34, 42);
    c_live = state == ST_WIN ? SP_GREEN : sp_th.accent;
    c_zig = state == ST_WIN ? sp_mix(SP_GREEN, SP_WHITE, 170) : sp_mix(sp_th.bright, SP_WHITE, 110);

    /* the board in its crackling frame */
    int bs = N * cell, fx = bx + shx - 3, fy = by + shy - 3, fs = bs + 6;
    sp_dim_rect(fx, fy, fs, fs, 96);
    int fj = md == 2 ? 3 : 2;
    sp_bolt(fx, fy, fx + fs, fy, fj, bolt_seed + 1, sp_th.accent);
    sp_bolt(fx + fs, fy, fx + fs, fy + fs, fj, bolt_seed + 2, sp_th.accent);
    sp_bolt(fx + fs, fy + fs, fx, fy + fs, fj, bolt_seed + 3, sp_th.accent);
    sp_bolt(fx, fy + fs, fx, fy, fj, bolt_seed + 4, sp_th.accent);

    for (int y = 0; y < N; y++)
        for (int x = 0; x < N; x++)
            draw_tile(x, y);

    /* the cursor */
    if (state == ST_PREP || state == ST_FLOW) {
        const tile_t *t = &tiles[cur_y * N + cur_x];
        bool can = !(t->flags & F_LIVE) && t->type <= T_CORNER;
        int k = 200 + (int)(56 * sp_sin(gtime * 9));
        px_t c = can ? sp_scale(SP_WHITE, k) : sp_scale(SP_MUTED, k);
        int x0 = bx + shx + cur_x * cell, y0 = by + shy + cur_y * cell;
        sp_glow_frame(x0, y0, cell, cell, c);
        sp_frame(x0 - 1, y0 - 1, cell + 2, cell + 2, sp_scale(c, 150));
    }

    if (sparks)
        for (int i = 0; i < NSPARK; i++) {
            const spark_t *s = &sparks[i];
            if (s->life <= 0) continue;
            int a = (int)(s->life * (256 / 0.58f));
            px_t c = sp_scale(s->col, a > 256 ? 256 : a);
            int x = (int)s->x + shx, y = (int)s->y + shy;
            if (s->big) sp_fill_add(x, y, 2, 2, c);
            else sp_px_add(x, y, c);
        }
    for (int i = 0; i < NPOPUP; i++) {
        const popup_t *p = &popups[i];
        if (p->life <= 0) continue;
        int a = (int)(p->life / p->max * 1.4f * 256);
        int w = sp_text_w(SP_F_S, p->text);
        sp_dim_rect((int)p->x - w / 2 - 2, (int)p->y - 1, w + 4, sp_text_h(SP_F_S) + 1, 110);
        sp_text_c(SP_F_S, (int)p->x, (int)p->y, p->text, sp_scale(p->col, a > 256 ? 256 : a));
    }

    /* below: what the current does, and the surge switch */
    const char *msg;
    px_t mc;
    if (state == ST_PREP) {
        int ds = (int)(prep * 10 + 0.5f);
        msg = sp_fmt("SURGE IN %d.%ds", ds / 10, ds % 10);
        mc = prep < 2 ? SP_GOLD : SP_TEXT;
    } else if (state == ST_FLOW) {
        msg = mult > 1 ? sp_fmt("LIVE  X%d AMP", mult) : "CURRENT LIVE";
        mc = mult > 1 ? SP_GOLD : sp_th.bright;
    } else if (state == ST_WIN) {
        msg = "CIRCUIT SYNCED!"; mc = SP_GREEN;
    } else {
        msg = "SHORT CIRCUIT!"; mc = SP_RED;
    }
    sp_banner(86, 251, msg, mc);
    if (surge) {
        sp_box_full(163, 251, 56, 21, SP_GOLD);
        sp_text_ink(SP_F_S, 171, 256, "A:SURGE", RGB(10, 8, 0));
    } else {
        sp_box(163, 251, 56, 21, sp_scale(SP_GOLD, 170));
        sp_text(SP_F_S, 171, 256, "A:SURGE", SP_GOLD);
    }

    if (intro > 0 && state == ST_PREP && stage == 1)
        sp_banner(SP_W / 2, by + bs / 2 - 10, "LINK SRC TO DRN", sp_th.bright);

    if (flash > 0.02f)
        sp_fill_add(0, 0, SP_W, SP_H, sp_scale(flash_col, (int)(flash * 150)));
}

static int32_t score(void) { return pts; }
static const char *verdict(void) { return "GRID MELTDOWN"; }

static void icon(int cx, int cy, float t)
{
    static const int8_t pt[8][2] = {
        { -78, 12 }, { -42, 12 }, { -42, -22 }, { -4, -22 }, { -4, 24 }, { 36, 24 }, { 36, -8 }, { 78, -8 },
    };
    float seg[7], total = 0;
    for (int i = 0; i < 7; i++) {
        seg[i] = (float)(abs(pt[i + 1][0] - pt[i][0]) + abs(pt[i + 1][1] - pt[i][1]));
        total += seg[i];
    }
    float ph = t * 0.45f;
    ph -= floorf(ph);
    float run = ph * 1.35f * total;             /* then a pause, all lit */
    px_t rail = sp_mix(RGB(100, 126, 152), sp_th.accent, 36);
    for (int i = 0; i < 7; i++) {
        int x0 = cx + pt[i][0], y0 = cy + pt[i][1], x1 = cx + pt[i + 1][0], y1 = cy + pt[i + 1][1];
        sp_line(x0, y0, x1, y1, sp_scale(rail, 150));
        if (run > 0) {
            float f = run >= seg[i] ? 1 : run / seg[i];
            int mx = x0 + (int)((float)(x1 - x0) * f), my = y0 + (int)((float)(y1 - y0) * f);
            if (f < 1) {
                sp_bolt(x0, y0, mx, my, 2, (uint32_t)(t * 14) + (uint32_t)i, sp_th.bright);
                sp_glow_dot(mx, my, 2, SP_WHITE);
            } else {
                sp_glow_line(x0, y0, mx, my, sp_th.accent);
            }
        }
        run -= seg[i];
        if (i)
            sp_disc(x0, y0, 2, sp_th.bright);
    }
    sp_glow_dot(cx - 4, cy + 2, 4, SP_GOLD);
    sp_glow_circle(cx - 78, cy + 12, 8, SP_GREEN);
    sp_glow_circle(cx + 78, cy - 8, 8, run > 0 ? SP_WHITE : SP_GOLD);
}

const sp_game_t game_drainline = {
    .name = "DRAINLINE", .sub = "CIRCUIT ROUTING",
    .help = { "STICK: MOVE   B: ROTATE", "STICK PRESS: ROTATE BACK", "A: SURGE FLOW ON/OFF" },
    .unit = "", .decimals = 0,
    .start = start, .update = update, .draw = draw, .score = score,
    .verdict = verdict, .icon = icon,
};

#ifdef SP_HOST
/* for the self-playing test */
int drainline_peek(int what, int i)
{
    switch (what) {
    case 0: return N;
    case 1: return state;
    case 2: return cur_x;
    case 3: return cur_y;
    case 4: return src_y;
    case 5: return tgt_y;
    case 6: return serial;
    case 7: return tiles[i].type;
    case 8: return tiles[i].rot;
    case 9: return (tiles[i].flags & F_LIVE) != 0;
    case 10: return surge;
    case 11: return stage;
    case 12: return lives;
    }
    return 0;
}
#endif
