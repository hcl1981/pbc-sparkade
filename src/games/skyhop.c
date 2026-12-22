/* skyhop.c -- SKYHOP: NEON VERTICAL PLATFORM HOPPER.
 *
 * The pod bounces by itself; steer it left and right (the edges wrap) from
 * deck to deck, ever higher. Green springs throw it far up, glass decks
 * break after one bounce, pink decks move, a jetpack carries it for a while,
 * red drones are deadly from below and worth 300 when stomped from above.
 *
 * All of the game is computed in the page's world units (420 wide, y grows
 * downwards, so heights are negative); S brings them to the screen.
 */
#include <math.h>
#include <string.h>
#include "../sp.h"

#define WORLD_W  420.0f
#define S        ((float)SP_W / WORLD_W)        /* 0.571 pixels per world unit */
#define VIEW_H   ((float)SP_H / S)              /* 490 world units are seen */
#define CAM_AT   0.50f          /* where the pod is held (the page: 0.44 of a taller view) */
#define JUMP_V   (-760.0f)
#define SPRING_V (-1380.0f)
#define GRAV     1780.0f        /* a jump peaks at 162 world units */
#define PR       16.0f          /* the pod's radius */

#define NPLAT  64
#define NDRONE 16
#define NSPARK 96
#define NPOP   4
#define NTRAIL 14

#define C_MOVE    RGB(255, 68, 245)
#define C_MOVE_B  RGB(255, 194, 251)
#define C_YELLOW  RGB(255, 225, 77)
#define C_SPRING  RGB(57, 255, 20)
#define C_GLASS   RGB(166, 236, 255)

enum { T_SOLID, T_MOVE, T_GLASS };

typedef struct {
    float plat_w, move, glass, drone, speed, mult, jag;
    uint8_t bolt_rate;
} cfg_t;

/* DIFFS of the page */
static const cfg_t cfgs[3] = {
    { 78, 0.16f, 0.14f, 0.040f, 1.00f, 1.00f, 0.5f, 12 },
    { 66, 0.28f, 0.22f, 0.075f, 1.12f, 1.35f, 3.0f, 22 },
    { 58, 0.38f, 0.28f, 0.110f, 1.24f, 1.75f, 5.4f, 30 },
};

typedef struct {
    float x, y, w, vx;
    float regen;                /* a broken glass deck comes back after this, see update */
    uint8_t type, broken, spring, jet;
    uint16_t id;
} plat_t;
typedef struct { float x, y, vx; uint16_t id; } drone_t;
typedef struct { float x, y, vx, vy, life, max; px_t col; } spark_t;
typedef struct { float x, y, life; const char *text; px_t col; } pop_t;

static const cfg_t *cfg;
static plat_t plats[NPLAT];
static drone_t drones[NDRONE];
static spark_t sparks[NSPARK];
static pop_t pops[NPOP];
static float trail[NTRAIL][2];
static int nplat, ndrone, ntrail;
static uint16_t next_id;

static struct { float x, y, vx, vy, jet, stretch; int facing; } pl;
static float cam_y, top_y, max_h, time_t_, shake, dead_t;
static int bonus, stomps;
static bool last_glass, dead, crashed;

#ifdef SP_HOST
int skyhop_god;                 /* set by the test: nothing kills */
#endif

/* ---- effects ---------------------------------------------------------------- */
static void spark1(float x, float y, float vx, float vy, float life, float max, px_t col)
{
    for (int i = 0; i < NSPARK; i++) {
        spark_t *s = &sparks[i];
        if (s->life > 0)
            continue;
        s->x = x; s->y = y; s->vx = vx; s->vy = vy;
        s->life = life; s->max = max; s->col = col;
        return;
    }
}

static void emit(float x, float y, px_t col, int n, float spd)
{
    for (int i = 0; i < n; i++) {
        float a = sp_rndf() * SP_TAU, v = (0.3f + sp_rndf() * 0.85f) * spd;
        spark1(x, y, sp_cos(a) * v, sp_sin(a) * v, 0.25f + sp_rndf() * 0.25f, 0.5f, col);
    }
}

static void pop(float x, float y, const char *text, px_t col, float life)
{
    int k = 0;
    for (int i = 1; i < NPOP; i++)
        if (pops[i].life < pops[k].life) k = i;
    pops[k].x = x; pops[k].y = y; pops[k].text = text; pops[k].col = col; pops[k].life = life;
}

/* ---- the endless tower ------------------------------------------------------ */
static void spawn(void)
{
    float height_m = -top_y / 25.0f;
    if (height_m < 0) height_m = 0;
    float prog = height_m / 450.0f;
    if (prog > 1) prog = 1;
    /* the gap stays under 122, a jump reaches 162 */
    float min_gap = 56.0f + prog * 18.0f, max_gap = 92.0f + prog * 30.0f;
    top_y -= min_gap + sp_rndf() * (max_gap - min_gap);

    float w = cfg->plat_w - prog * 10.0f;
    if (w < 52) w = 52;
    float x = 14.0f + sp_rndf() * (WORLD_W - w - 28.0f);
    int type = T_SOLID;
    float r = sp_rndf();
    if (!last_glass && r < cfg->glass + prog * 0.08f) {
        type = T_GLASS;
        last_glass = true;
    } else {
        last_glass = false;
        if (r < cfg->glass + cfg->move + prog * 0.14f)
            type = T_MOVE;
    }
    bool spring = type != T_GLASS && sp_rndf() < 0.14f;
    bool jet = !spring && type == T_SOLID && height_m > 40 && sp_rndf() < 0.045f;
    float vx = type == T_MOVE ? (sp_rndf() < 0.5f ? 1.0f : -1.0f) * (65.0f + prog * 65.0f) * cfg->speed : 0;

    if (nplat < NPLAT) {
        plat_t *p = &plats[nplat++];
        p->x = x; p->y = top_y; p->w = w; p->vx = vx;
        p->type = (uint8_t)type; p->broken = 0; p->spring = spring; p->jet = jet;
        p->id = next_id++;
    }

    /* now and then a red drone hovers over the deck */
    if (height_m > 70 && sp_rndf() < cfg->drone + prog * 0.03f) {
        float dx = 36.0f + sp_rndf() * (WORLD_W - 72.0f);
        float dv = (sp_rndf() < 0.5f ? 1.0f : -1.0f) * (55.0f + prog * 45.0f) * cfg->speed;
        if (ndrone < NDRONE) {
            drone_t *d = &drones[ndrone++];
            d->x = dx; d->y = top_y - 38.0f; d->vx = dv; d->id = next_id++;
        }
    }
}

static void start(int mode)
{
    cfg = &cfgs[mode];
    memset(plats, 0, sizeof plats);
    memset(sparks, 0, sizeof sparks);
    memset(pops, 0, sizeof pops);
    nplat = ndrone = ntrail = 0;
    next_id = 0;
    max_h = 0; bonus = 0; stomps = 0; shake = 0;
    time_t_ = 0; dead_t = 0;
    dead = crashed = false;
    last_glass = false;

    /* a wide deck to start from */
    plats[0] = (plat_t){ .x = WORLD_W * 0.5f - 70, .y = 0, .w = 140, .type = T_SOLID, .id = next_id++ };
    nplat = 1;
    top_y = 0;
    for (int i = 0; i < 24; i++)
        spawn();

    pl.x = WORLD_W * 0.5f; pl.y = -24;
    pl.vx = 0; pl.vy = JUMP_V;
    pl.jet = 0; pl.stretch = 1; pl.facing = 1;
    cam_y = -VIEW_H * 0.65f;
    sp_sweep(280, 660, 85);
}

static int32_t score(void)
{
    float base = floorf(max_h / 10.0f) * 10.0f + (float)bonus;
    return (int32_t)floorf(base * cfg->mult + 0.5f);
}

static void end_game(bool crash)
{
    dead = true;
    crashed = crash;
    dead_t = crash ? 0.6f : 0.3f;
    sp_snd_flush();
    sp_sweep(340, 48, 420);
}

static bool update(const sp_in_t *in, float dt)
{
    time_t_ += dt;
    if (shake > 0) {
        shake -= dt * 2.5f;
        if (shake < 0) shake = 0;
    }
    for (int i = 0; i < NSPARK; i++) {
        spark_t *s = &sparks[i];
        if (s->life <= 0)
            continue;
        s->life -= dt;
        s->x += s->vx * dt; s->y += s->vy * dt;
        s->vy += 420.0f * dt;
    }
    for (int i = 0; i < NPOP; i++)
        if (pops[i].life > 0) {
            pops[i].life -= dt;
            pops[i].y -= 38.0f * dt;
        }

    if (dead) {
        /* let the sparks play, then hand over to the frame */
        dead_t -= dt;
        return dead_t > 0;
    }

    /* 1. steering: quick to pick up, quick to stop; the edges wrap */
    int dir = ((in->dx > 0 || (in->held & SP_B)) ? 1 : 0) - ((in->dx < 0 || (in->held & SP_A)) ? 1 : 0);
    if (dir) {
        pl.vx = sp_clampf(pl.vx + (float)dir * 2400.0f * dt, -440, 440);
        pl.facing = dir;
    } else
        pl.vx *= powf(0.0012f, dt);

    float prev_y = pl.y;
    float dtp = dt * cfg->speed;

    /* 2. jetpack or gravity */
    if (pl.jet > 0) {
        pl.jet -= dt;
        pl.vy = -1240;
        if (sp_rndf() < 0.85f * dt * 60.0f)
            spark1(pl.x + (sp_rndf() - 0.5f) * 10.0f, pl.y + 18, (sp_rndf() - 0.5f) * 60.0f, 220, 0.25f, 0.25f,
                   sp_rndf() < 0.5f ? C_YELLOW : sp_th.bright);
    } else
        pl.vy += GRAV * dtp;

    pl.x += pl.vx * dt;
    pl.y += pl.vy * dtp;
    float k = dt * 12.0f;
    pl.stretch += (1.0f - pl.stretch) * (k > 1 ? 1 : k);

    if (pl.x < -14) pl.x = WORLD_W + 14;
    else if (pl.x > WORLD_W + 14) pl.x = -14;

    /* 3. the decks move; landing on one from above bounces */
    for (int i = 0; i < nplat; i++) {
        plat_t *p = &plats[i];
        if (p->vx != 0) {
            p->x += p->vx * dt;
            if (p->x < 8) { p->x = 8; p->vx = fabsf(p->vx); }
            else if (p->x + p->w > WORLD_W - 8) { p->x = WORLD_W - 8 - p->w; p->vx = -fabsf(p->vx); }
        }
        if (p->broken) {
            /* Not in the page: glass the pod fell back under returns after
             * 5 s. Without it a gap of two steps can be out of reach for
             * good, and there is no restart button here. */
            if (pl.y > p->y + 40) {
                p->regen -= dt;
                if (p->regen <= 0) {
                    p->broken = 0;
                    emit(p->x + p->w * 0.5f, p->y, SP_WHITE, 6, 90);
                }
            }
            continue;
        }

        if (p->jet) {
            float jx = pl.x - (p->x + p->w * 0.5f), jy = pl.y - (p->y - 16);
            if (jx * jx + jy * jy < 26.0f * 26.0f) {
                p->jet = 0;
                pl.jet = 1.65f;
                bonus += 250;
                sp_snd_flush();
                sp_tone(440, 50); sp_tone(660, 50); sp_tone(880, 50); sp_tone(1180, 90);
                pop(pl.x, pl.y - 18, "JETPACK BOOST! +250", C_YELLOW, 1.0f);
            }
        }

        if (pl.vy > 0 && pl.jet <= 0) {
            float foot_prev = prev_y + PR, foot_now = pl.y + PR;
            if (foot_prev <= p->y + 12 && foot_now >= p->y && pl.x + 12 >= p->x && pl.x - 12 <= p->x + p->w) {
                pl.y = p->y - PR;
                pl.stretch = 1.35f;
                if (p->spring) {
                    pl.vy = SPRING_V;
                    bonus += 100;
                    sp_sweep(340, 1420, 220);
                    emit(pl.x, p->y, C_SPRING, 16, 220);
                    pop(pl.x, p->y - 16, "SUPER BOOST!", C_SPRING, 0.75f);
                } else if (p->type == T_GLASS) {
                    pl.vy = JUMP_V;
                    p->broken = 1;
                    p->regen = 5.0f;
                    sp_sweep(940, 240, 90);
                    emit(p->x + p->w * 0.5f, p->y, SP_WHITE, 14, 180);
                } else {
                    pl.vy = JUMP_V;
                    sp_sweep(280, 660, 85);
                    emit(pl.x, p->y, p->type == T_MOVE ? C_MOVE : sp_th.bright, 6, 120);
                }
            }
        }
    }

    /* 4. drones: stomped from above (or rammed with the jetpack) +300, else the end */
    for (int i = ndrone - 1; i >= 0; i--) {
        drone_t *d = &drones[i];
        d->x += d->vx * dt;
        if (d->x < 24) { d->x = 24; d->vx = fabsf(d->vx); }
        else if (d->x > WORLD_W - 24) { d->x = WORLD_W - 24; d->vx = -fabsf(d->vx); }

        float dx = pl.x - d->x, dy = pl.y - d->y, reach = PR + 15.0f - 2.0f;
        if (dx * dx + dy * dy >= reach * reach)
            continue;
        if (pl.jet > 0 || (pl.vy > 0 && prev_y < d->y - 4)) {
            float ex = d->x, ey = d->y;
            drones[i] = drones[--ndrone];
            if (pl.jet <= 0) pl.vy = JUMP_V * 1.18f;
            bonus += 300; stomps++; shake = 0.25f;
            sp_sweep(520, 1120, 120);
            emit(ex, ey, SP_RED, 18, 220);
            pop(ex, ey - 12, "STOMP +300!", C_YELLOW, 0.9f);
        } else {
#ifdef SP_HOST
            if (skyhop_god)
                continue;
#endif
            shake = 0.5f;
            emit(pl.x, pl.y, SP_RED, 22, 240);
            end_game(true);
            return true;
        }
    }

    /* 5. the camera follows upwards only; decks are made ahead of it */
    if (-pl.y > max_h) max_h = -pl.y;
    float target = pl.y - VIEW_H * CAM_AT;
    if (target < cam_y) {
        k = dt * 10.0f;
        cam_y += (target - cam_y) * (k > 1 ? 1 : k);
    }
    while (top_y > cam_y - 260)
        spawn();

    float cull = cam_y + VIEW_H + 80;
    int gone = 0;
    while (gone < nplat && plats[gone].y > cull)
        gone++;
    if (gone) {
        nplat -= gone;
        memmove(plats, plats + gone, sizeof plats[0] * (size_t)nplat);
    }
    for (int i = ndrone - 1; i >= 0; i--)
        if (drones[i].y > cull)
            drones[i] = drones[--ndrone];

    if (ntrail == NTRAIL)
        memmove(trail[0], trail[1], sizeof trail[0] * (NTRAIL - 1));
    else
        ntrail++;
    trail[ntrail - 1][0] = pl.x;
    trail[ntrail - 1][1] = pl.y;

    /* 6. fallen out of the picture */
    if (pl.y - PR > cam_y + VIEW_H + 18) {
#ifdef SP_HOST
        if (skyhop_god) {
            pl.vy = SPRING_V * 1.3f;
            return true;
        }
#endif
        end_game(false);
    }
    return true;
}

/* ---- drawing ---------------------------------------------------------------- */
static int shx, shy;
static inline int X(float wx) { return (int)floorf(wx * S + 0.5f) + shx; }
static inline int Y(float wy) { return (int)floorf((wy - cam_y) * S + 0.5f) + shy; }

/* a crackling line of n pieces: `jag` pixels of zigzag, a halo in c, a core */
static void zig(int x0, int y0, int x1, int y1, int n, float jag, uint32_t seed, px_t c, px_t core)
{
    float dx = (float)(x1 - x0), dy = (float)(y1 - y0);
    float len = sqrtf(dx * dx + dy * dy);
    if (len < 1)
        return;
    float nx = -dy / len, ny = dx / len;
    int px = x0, py = y0;
    for (int i = 1; i <= n; i++) {
        float t = (float)i / (float)n, off = 0;
        if (i < n)
            off = ((float)(sp_hash(seed + (uint32_t)i * 7919u) & 1023) / 511.5f - 1.0f) * jag;
        int qx = (int)floorf((float)x0 + dx * t + nx * off + 0.5f);
        int qy = (int)floorf((float)y0 + dy * t + ny * off + 0.5f);
        sp_glow_line(px, py, qx, qy, c);
        if (core != c)
            sp_line(px, py, qx, qy, core);
        px = qx; py = qy;
    }
}

/* the hopper pod around (x, y): sc pixels per world unit */
static void draw_pod(int x, int y, float sc, float stretch, int facing, bool jet, bool flame)
{
    static const int8_t shape[5][2] = { { 0, -18 }, { 14, -2 }, { 11, 14 }, { -11, 14 }, { -14, -2 } };
    float kx = sc / sqrtf(stretch), ky = sc * stretch;
    int16_t q[10];
    for (int i = 0; i < 5; i++) {
        q[i * 2] = (int16_t)(x + (int)floorf((float)shape[i][0] * kx + 0.5f));
        q[i * 2 + 1] = (int16_t)(y + (int)floorf((float)shape[i][1] * ky + 0.5f));
    }
    if (flame) {
        int fl = (int)((20.0f + sp_rndf() * 14.0f) * ky), fy = y + (int)(12.0f * ky), fw = (int)(10.0f * kx);
        sp_tri(x - fw, fy, x + fw, fy, x, fy + fl, C_YELLOW);
        sp_tri(x - fw / 2, fy, x + fw / 2, fy, x, fy + fl / 2, SP_WHITE);
    }
    sp_poly_fill(q, 5, RGB(4, 12, 26));
    sp_glow_poly(q, 5, jet ? C_YELLOW : SP_WHITE);
    /* the visor looks where it steers */
    int ex = x + (int)floorf((float)facing * 4.0f * kx + 0.5f);
    int ey = y - (int)floorf(6.0f * ky + 0.5f);
    int ew = (int)(4.0f * kx + 0.5f), eh = (int)(5.0f * ky + 0.5f);
    if (ew < 1) ew = 1;
    if (eh < 2) eh = 2;
    sp_fill(ex - ew - 1, ey, ew, eh, sp_th.bright);
    sp_fill(ex + 1, ey, ew, eh, sp_th.bright);
    /* the skis */
    int sy = y + (int)floorf(16.0f * ky + 0.5f), s0 = (int)(13.0f * kx + 0.5f), s1 = (int)(4.0f * kx + 0.5f);
    sp_fill(x - s0, sy, s0 - s1 + 1, 1, sp_th.accent);
    sp_fill(x + s1, sy, s0 - s1 + 1, 1, sp_th.accent);
}

static void draw_deck(int x, int y, int w, int type, float jag, uint32_t seed)
{
    const int h = 6;
    if (type == T_GLASS) {
        sp_fill_add(x, y, w, h, RGB(30, 30, 30));
        if (jag > 1.0f) {
            zig(x, y, x + w, y, 5, jag * 0.7f * S, seed + 1, sp_scale(C_GLASS, 200), SP_WHITE);
            zig(x, y + h, x + w, y + h, 4, jag * 0.5f * S, seed + 2, sp_scale(C_GLASS, 110), sp_scale(SP_WHITE, 150));
        } else {
            for (int i = 0; i < w; i += 6) {
                int n = w - i < 4 ? w - i : 4;
                sp_fill(x + i, y, n, 1, SP_WHITE);
                sp_fill(x + i, y + h - 1, n, 1, SP_WHITE);
            }
            sp_fill(x, y + 1, 1, 2, SP_WHITE);
            sp_fill(x + w - 1, y + 1, 1, 2, SP_WHITE);
            sp_fill(x, y + h - 2, 1, 1, SP_WHITE);
            sp_fill(x + w - 1, y + h - 2, 1, 1, SP_WHITE);
        }
        return;
    }
    px_t col = type == T_MOVE ? C_MOVE : sp_th.accent;
    px_t brt = type == T_MOVE ? C_MOVE_B : sp_th.bright;
    sp_fill(x, y, w, h, type == T_MOVE ? sp_scale(C_MOVE, 56) : RGB(6, 18, 38));
    if (jag > 1.0f) {
        sp_fill(x, y, 1, h, col);
        sp_fill(x + w - 1, y, 1, h, col);
        zig(x, y + h - 1, x + w - 1, y + h - 1, 5, jag * 0.65f * S, seed + 2, sp_scale(col, 200), brt);
        zig(x, y, x + w - 1, y, 6, jag * 0.85f * S, seed + 1, col, SP_WHITE);
    } else {
        sp_glow_frame(x, y, w, h, col);
        sp_fill(x + 2, y + 1, w - 4, 1, sp_mix(col, SP_WHITE, 166));
    }
}

static void draw_spring(int cx, int y, float jag, uint32_t seed)
{
    sp_fill(cx - 7, y - 4, 14, 4, sp_scale(C_SPRING, 90));
    if (jag > 1.0f)
        zig(cx - 7, y - 4, cx + 7, y - 4, 4, jag * 0.6f * S, seed, C_SPRING, SP_WHITE);
    else
        sp_glow_frame(cx - 7, y - 4, 14, 4, C_SPRING);
}

static void draw_jet(int x, int y)
{
    sp_disc(x, y, 6, sp_scale(C_YELLOW, 64));
    sp_glow_circle(x, y, 6, C_YELLOW);
    /* the lightning sign */
    sp_line(x + 1, y - 4, x - 2, y, SP_WHITE);
    sp_line(x - 2, y, x + 2, y, SP_WHITE);
    sp_line(x + 2, y, x - 1, y + 4, SP_WHITE);
}

static void draw_drone(int x, int y, float rot, float jag, uint32_t seed)
{
    const float r = 15.0f * S;
    float c = sp_cos(rot), s = sp_sin(rot);
    int16_t q[8] = {
        (int16_t)(x + (int)floorf(s * r + 0.5f)), (int16_t)(y - (int)floorf(c * r + 0.5f)),
        (int16_t)(x + (int)floorf(c * r * 1.2f + 0.5f)), (int16_t)(y + (int)floorf(s * r * 1.2f + 0.5f)),
        (int16_t)(x - (int)floorf(s * r + 0.5f)), (int16_t)(y + (int)floorf(c * r + 0.5f)),
        (int16_t)(x - (int)floorf(c * r * 1.2f + 0.5f)), (int16_t)(y - (int)floorf(s * r * 1.2f + 0.5f)),
    };
    sp_poly_fill(q, 4, sp_scale(SP_RED, 62));
    if (jag > 1.0f) {
        for (int k = 0; k < 4; k++) {
            int n = (k + 1) & 3;
            zig(q[k * 2], q[k * 2 + 1], q[n * 2], q[n * 2 + 1], 3, jag * 0.55f * S, seed + (uint32_t)k * 101u,
                SP_RED, SP_WHITE);
        }
    } else
        sp_glow_poly(q, 4, SP_RED);
    sp_disc(x, y, 2, SP_WHITE);
}

static void draw(void)
{
    uint32_t tick = (uint32_t)(time_t_ * (float)cfg->bolt_rate);
    float jag = cfg->jag;

    sp_backdrop((int)floorf(-cam_y * S * 0.5f));

    shx = shy = 0;
    if (shake > 0) {
        float m = shake * 12.0f * S * 0.5f;
        shx = (int)floorf(sp_rnd_range(-m, m) + 0.5f);
        shy = (int)floorf(sp_rnd_range(-m, m) + 0.5f);
    }

    /* 1. the side rails, crackling in FAST and EXTREME, and the altitude lines */
    if (jag > 1.0f) {
        float j = jag * 1.15f * S;
        px_t c = sp_scale(sp_th.accent, 210);
        zig(1 + shx, 0, 1 + shx, SP_H, 18, j, tick * 7 + 11, c, sp_th.bright);
        zig(SP_W - 2 + shx, 0, SP_W - 2 + shx, SP_H, 18, j, tick * 7 + 53, c, sp_th.bright);
    } else {
        sp_fill_add(shx, 0, 1, SP_H, sp_scale(sp_th.accent, 90));
        sp_fill_add(SP_W - 1 + shx, 0, 1, SP_H, sp_scale(sp_th.accent, 90));
    }
    {
        const float step = 70.0f;
        px_t gc = sp_scale(sp_th.accent, jag > 3.5f ? 40 : 28);
        for (float gy = floorf(cam_y / step) * step; gy < cam_y + VIEW_H + step; gy += step) {
            int sy = Y(gy);
            if (jag > 2.0f) {
                int px = 0, py = sy;
                uint32_t seed = tick * 5 + (uint32_t)(int32_t)(gy * 0.13f) * 31u;
                for (int s = 1; s <= 6; s++) {
                    int qx = s * SP_W / 6, qy = sy;
                    if (s < 6)
                        qy += (int)floorf(((float)(sp_hash(seed + (uint32_t)s * 13u) & 1023) / 511.5f - 1.0f) *
                                          jag * 0.45f * S + 0.5f);
                    sp_line_add(px, py, qx, qy, gc);
                    px = qx; py = qy;
                }
            } else
                sp_fill_add(0, sy, SP_W, 1, gc);
        }
    }

    /* 2. decks, springs, jetpacks */
    for (int i = 0; i < nplat; i++) {
        const plat_t *p = &plats[i];
        if (p->broken)
            continue;
        int sy = Y(p->y);
        if (sy < -24 || sy > SP_H + 24)
            continue;
        int x = X(p->x), w = (int)floorf(p->w * S + 0.5f);
        uint32_t seed = tick * 9 + (uint32_t)p->id * 31u;
        draw_deck(x, sy, w, p->type, jag, seed);
        if (p->spring)
            draw_spring(X(p->x + p->w * 0.5f), sy, jag, seed + 77);
        if (p->jet)
            draw_jet(X(p->x + p->w * 0.5f), sy - 9 + (int)floorf(sp_sin(time_t_ * 6.0f) * 1.7f + 0.5f));
    }

    /* 3. drones */
    for (int i = 0; i < ndrone; i++) {
        const drone_t *d = &drones[i];
        int sy = Y(d->y);
        if (sy < -20 || sy > SP_H + 20)
            continue;
        draw_drone(X(d->x), sy, sp_sin(time_t_ * 5.0f) * 0.12f, jag, tick * 13 + (uint32_t)d->id * 19u);
    }

    /* 4. the ribbon behind the pod, and the pod */
    if (!dead) {
        px_t tc = pl.jet > 0 ? C_YELLOW : sp_th.accent;
        for (int i = 1; i < ntrail; i++) {
            float t = (float)i / (float)ntrail;
            if (fabsf(trail[i][0] - trail[i - 1][0]) > 100)
                continue;               /* wrapped around the edge */
            int x0 = X(trail[i - 1][0]), y0 = Y(trail[i - 1][1]), x1 = X(trail[i][0]), y1 = Y(trail[i][1]);
            int half = (int)(t * 14.0f * S * 0.5f);
            px_t c = sp_scale(tc, (int)(t * 0.45f * 256));
            for (int o = -half; o <= half; o++)
                sp_line_add(x0 + o, y0, x1 + o, y1, c);
        }
        draw_pod(X(pl.x), Y(pl.y), S, pl.stretch, pl.facing, pl.jet > 0, pl.jet > 0);
    }

    /* 5. sparks and the words that float up */
    for (int i = 0; i < NSPARK; i++) {
        const spark_t *s = &sparks[i];
        if (s->life <= 0)
            continue;
        float a = s->life / s->max;
        int sx = X(s->x), sy = Y(s->y);
        if (a > 0.5f)
            sp_fill_add(sx - 1, sy - 1, 3, 3, sp_scale(s->col, (int)(a * 256)));
        else
            sp_fill_add(sx - 1, sy - 1, 2, 2, sp_scale(s->col, (int)(a * 256)));
    }
    for (int i = 0; i < NPOP; i++) {
        const pop_t *p = &pops[i];
        if (p->life <= 0)
            continue;
        float a = p->life * 1.4f;
        int w = sp_text_w(SP_F_S, p->text), cx = sp_clampi(X(p->x), w / 2 + 6, SP_W - w / 2 - 6);
        int y = Y(p->y) - 8;
        if (y < 46) y = 46;
        sp_text_c(SP_F_S, cx, y, p->text, a < 1 ? sp_scale(p->col, (int)(a * 256)) : p->col);
    }

    sp_hud_row("SCORE", sp_fmt("%ld", (long)score()), "HEIGHT", sp_fmt("%dm", (int)(max_h / 25.0f)), NULL, NULL);
    if (time_t_ < 1.6f && !dead)
        sp_banner(SP_W / 2, 52, "LAUNCH UPWARD", sp_th.bright);
}

static const char *verdict(void) { return "SIGNAL LOST"; }

/* ---- the card in the launcher: three decks, a drone, the pod hopping --------- */
static void icon(int cx, int cy, float t)
{
    float sway = sp_sin(t * 1.6f) * 14.0f;
    const float deck[3][2] = { { (float)cx - 48, (float)cy + 36 }, { (float)cx + 22 + sway, (float)cy + 8 },
                               { (float)cx - 30, (float)cy - 20 } };
    const int w = 40;
    draw_deck((int)deck[0][0] - w / 2, (int)deck[0][1], w, T_SOLID, 0, 0);
    draw_deck((int)deck[1][0] - w / 2, (int)deck[1][1], w, T_MOVE, 0, 0);
    draw_deck((int)deck[2][0] - w / 2, (int)deck[2][1], w, T_SOLID, 0, 0);
    draw_spring((int)deck[2][0], (int)deck[2][1], 0, 0);
    draw_drone(cx + 66, cy - 26, sp_sin(t * 5.0f) * 0.12f, 0, 0);

    /* four hops of 0.7 s: on deck 0, to 1, to 2, and down again */
    static const uint8_t from[4] = { 0, 0, 1, 2 }, to[4] = { 0, 1, 2, 0 };
    static const float peak[4] = { 26, 16, 14, 26 };
    float ph = fmodf(t, 2.8f) / 0.7f;
    int k = (int)ph;
    if (k > 3) k = 3;
    float u = ph - (float)k;
    float x = sp_lerp(deck[from[k]][0], deck[to[k]][0], u);
    float y = sp_lerp(deck[from[k]][1], deck[to[k]][1], u) - 4.0f * peak[k] * u * (1.0f - u) - 9;
    float st = u < 0.2f ? 1.35f - u * 1.75f : 1.0f;
    draw_pod((int)x, (int)y, S, st, to[k] == 0 && k ? -1 : 1, false, false);
}

const sp_game_t game_skyhop = {
    .name = "SKYHOP", .sub = "VERTICAL PLATFORM HOPPER",
    .help = { "STICK OR A/B: STEER", "SCREEN EDGES WRAP AROUND", "STOMP RED DRONES: +300" },
    .unit = "", .decimals = 0,
    .start = start, .update = update, .draw = draw, .score = score,
    .verdict = verdict, .icon = icon,
};

#ifdef SP_HOST
/* for the test that plays by itself */
void skyhop_player(float *x, float *y, float *vx, float *vy, float *jet, int *is_dead);
int skyhop_plat(int i, float *x, float *y, float *w, float *vx, int *flags);
int skyhop_drone(int i, float *x, float *y, float *vx);
float skyhop_speed(void);
int skyhop_stomps(void);

void skyhop_player(float *x, float *y, float *vx, float *vy, float *jet, int *is_dead)
{
    *x = pl.x; *y = pl.y; *vx = pl.vx; *vy = pl.vy; *jet = pl.jet; *is_dead = dead;
}

/* flags: 1 broken, 2 spring, 4 jetpack, 8 glass */
int skyhop_plat(int i, float *x, float *y, float *w, float *vx, int *flags)
{
    if (i < 0 || i >= nplat)
        return 0;
    const plat_t *p = &plats[i];
    *x = p->x; *y = p->y; *w = p->w; *vx = p->vx;
    *flags = (p->broken ? 1 : 0) | (p->spring ? 2 : 0) | (p->jet ? 4 : 0) | (p->type == T_GLASS ? 8 : 0);
    return 1;
}

int skyhop_drone(int i, float *x, float *y, float *vx)
{
    if (i < 0 || i >= ndrone)
        return 0;
    *x = drones[i].x; *y = drones[i].y; *vx = drones[i].vx;
    return 1;
}

float skyhop_speed(void) { return cfg ? cfg->speed : 1.0f; }
int skyhop_stomps(void) { return stomps; }
#endif
