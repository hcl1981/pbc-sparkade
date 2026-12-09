/* volthop.c -- VOLTHOP: ISOMETRIC 3D HOPPER.
 *
 * Hop forward over lanes drawn in an angled isometric view: surge shuttles
 * on the roads, flux pads floating over the plasma chasms, hyper-rails that
 * fire after a warning, and a storm wall that follows from behind. The score
 * is the furthest row reached.
 *
 * World: x = column (0 .. 9 playable), y = row (ahead), z = height.
 *   +x -> right and a little down, +y -> up and a little right, +z -> up.
 * Rows are painted from the back to the front, objects in a row from left
 * to right; of a box the front, right and top faces are seen.
 */
#include <math.h>
#include <string.h>
#include "../sp.h"

#define COLS    9
#define EXL     (-6.0f)         /* the lanes go on beyond the playable columns */
#define EXR     13.0f
#define HOP_T   0.11f
#define NLANE   64              /* ring of lanes, row & 63 */
#define UNIT    25.0f           /* pixels per tile (the page: 36.8 at 360 x 420) */
#define NPART   64
#define NTRAIL  11

enum { L_SAFE, L_ROAD, L_RIVER, L_RAIL };
enum { D_NONE, D_UP, D_DOWN, D_LEFT, D_RIGHT };

typedef struct {
    int16_t row;
    uint8_t type;
    int8_t coin;                /* column of the volt crystal, -1 none */
    int8_t dir;
    uint8_t n;                  /* vehicles or pads */
    uint16_t pyl;               /* pylons, one bit per column */
    uint8_t warned, blasted, active, warning;
    float speed, len, x[3];
    float period, timer, blastp;
} lane_t;

/* what the three modes differ in (DIFFICULTIES of the page) */
typedef struct {
    float scroll, max_scroll, traffic, pad_lo, pad_hi, rail;
    uint8_t jag, flick;
    uint8_t bpm;
    uint8_t safe_top[3], safe_side[3], road_top[3], road_side[3], void_top[3];
    uint8_t grid[3], glow[3], danger[3], orb[3], pad[3];
} cfg_t;

static const cfg_t cfgs[3] = {
    { 0.72f, 1.55f, 1.00f, 2.3f, 3.1f, 0.11f, 2, 15, 132,
      { 14, 38, 68 }, { 8, 22, 42 }, { 7, 16, 32 }, { 4, 10, 22 }, { 3, 8, 20 },
      { 36, 180, 255 }, { 0, 119, 255 }, { 255, 59, 92 }, { 255, 209, 102 }, { 0, 245, 212 } },
    { 1.02f, 2.05f, 1.32f, 2.0f, 2.7f, 0.16f, 3, 24, 146,
      { 46, 14, 26 }, { 28, 8, 16 }, { 22, 6, 13 }, { 14, 4, 8 }, { 10, 2, 7 },
      { 255, 66, 91 }, { 217, 0, 36 }, { 255, 224, 102 }, { 56, 242, 255 }, { 255, 159, 28 } },
    { 1.35f, 2.60f, 1.65f, 1.8f, 2.4f, 0.21f, 4, 34, 158,
      { 34, 14, 62 }, { 20, 8, 40 }, { 16, 6, 30 }, { 10, 4, 20 }, { 7, 2, 16 },
      { 192, 107, 255 }, { 123, 0, 255 }, { 255, 42, 85 }, { 0, 245, 212 }, { 255, 209, 102 } },
};

/* the colours of a mode, worked out once */
static struct {
    px_t safe_top, safe_mar, safe_side, safe_edge, safe_seam, safe_brd;
    px_t road_top, road_mar, road_side, road_edge, road_dash, road_brd, road_shadow;
    px_t void_top, void_mar, void_streak;
    px_t rail_top, rail_mar, rail_side, rail_line;
    px_t pyl_top, pyl_front, pyl_right, pyl_edge;
    px_t veh_top, veh_front, veh_right, veh_edge;
    px_t can_top, can_front, can_right, can_edge;
    px_t pad_top, pad_front, pad_right, pad_edge, pad_glow;
    px_t bolt, core, danger, orb, orb_dark, orb_hi, grid;
} P;

static const cfg_t *cfg;
static lane_t lanes[NLANE];
static int gen_to, river_dir, zone_left, zone_type;

static float cam_row, cam_x, amb, pulse, orbzap, flash, shake, beat_t;
static int max_row, volts, beat_n;
static bool dead;
static float dead_t, mile_t;
static int mile_n;
static const char *why;

static struct {
    float x, row, fx, frow, tx, trow, hopt;
    bool hopping;
    uint8_t queued;
    uint8_t ntrail;
    float trail[NTRAIL][3];     /* x, row, z */
} pl;

typedef struct { float x, y, vx, vy, life, max; px_t col; uint8_t size; } part_t;
static part_t parts[NPART];
static struct { int16_t x0, y0, x1, y1; uint16_t seed; } forks[8];
static float fork_t;
static struct { float x, row, z, life; } rip[4];

/* the view: set_view() before anything is projected */
static float g_ox, g_oy, g_u = UNIT, g_cx, g_cy;

/* ---- small things ---------------------------------------------------------- */
static inline int rnd_i(float v) { return (int)floorf(v + 0.5f); }

static px_t shade(const uint8_t *c, float f)
{
    int r = (int)((float)c[0] * f + 0.5f), g = (int)((float)c[1] * f + 0.5f), b = (int)((float)c[2] * f + 0.5f);
    return RGB(r > 255 ? 255 : r, g > 255 ? 255 : g, b > 255 ? 255 : b);
}

static void set_pal(int mode)
{
    const cfg_t *c = &cfgs[mode];
    static const uint8_t rail_bed[3] = { 10, 7, 22 }, rail_side[3] = { 6, 4, 15 };
    px_t grid = shade(c->grid, 1), bolt = sp_th.accent;
    P.grid = grid;
    P.bolt = bolt;
    P.core = sp_th.bright;
    P.danger = shade(c->danger, 1);
    P.orb = shade(c->orb, 1);
    P.orb_dark = shade(c->orb, 0.55f);
    P.orb_hi = sp_mix(P.orb, SP_WHITE, 170);

    P.safe_top = shade(c->safe_top, 1);
    P.safe_mar = shade(c->safe_top, 0.58f);
    P.safe_side = shade(c->safe_side, 1);
    P.safe_edge = sp_mix(P.safe_top, grid, 64);
    P.safe_seam = sp_mix(P.safe_top, bolt, 36);
    P.safe_brd = sp_mix(P.safe_top, bolt, 130);

    P.road_top = shade(c->road_top, 1);
    P.road_mar = shade(c->road_top, 0.52f);
    P.road_side = shade(c->road_side, 1);
    P.road_edge = sp_mix(P.road_top, grid, 40);
    P.road_dash = sp_mix(P.road_top, grid, 64);
    P.road_brd = sp_mix(P.road_top, bolt, 140);
    P.road_shadow = shade(c->road_top, 0.45f);

    P.void_top = shade(c->void_top, 1);
    P.void_mar = shade(c->void_top, 0.5f);
    P.void_streak = sp_mix(P.void_top, bolt, 60);

    P.rail_top = shade(rail_bed, 1);
    P.rail_mar = shade(rail_bed, 0.55f);
    P.rail_side = shade(rail_side, 1);
    P.rail_line = sp_mix(P.rail_top, grid, 108);

    P.pyl_top = sp_scale(bolt, 97);
    P.pyl_front = shade(c->safe_top, 1.15f);
    P.pyl_right = shade(c->safe_side, 0.9f);
    P.pyl_edge = sp_scale(bolt, 218);

    P.veh_top = sp_scale(bolt, 92);
    P.veh_front = shade(c->glow, 0.58f);
    P.veh_right = shade(c->glow, 0.34f);
    P.veh_edge = sp_scale(bolt, 230);
    P.can_top = sp_scale(bolt, 159);
    P.can_front = sp_scale(bolt, 115);
    P.can_right = sp_scale(bolt, 72);
    P.can_edge = sp_mix(bolt, SP_WHITE, 170);

    P.pad_top = shade(c->pad, 0.42f);
    P.pad_front = shade(c->pad, 0.68f);
    P.pad_right = shade(c->pad, 0.35f);
    P.pad_edge = shade(c->pad, 0.92f);
    P.pad_glow = sp_mix(P.void_top, shade(c->pad, 1), 46);
}

static void set_view(float sx, float sy)
{
    g_u = UNIT;
    g_ox = (float)SP_W * 0.46f + sx;
    g_oy = (float)SP_H * 0.72f + sy;
    g_cx = cam_x + 0.5f;
    g_cy = cam_row;
}

/* world -> screen */
static inline void prj(float wx, float wy, float wz, int16_t *o)
{
    float rx = wx - g_cx, ry = wy - g_cy;
    o[0] = (int16_t)((int)(g_ox + (rx * 0.92f + ry * 0.29f) * g_u + 1024.5f) - 1024);
    o[1] = (int16_t)((int)(g_oy + (rx * 0.23f - ry * 0.67f - wz * 0.88f) * g_u + 1024.5f) - 1024);
}

static lane_t *lane_at(int row)
{
    lane_t *l = &lanes[row & (NLANE - 1)];
    return l->row == row ? l : NULL;
}

static float surf_z(const lane_t *l)
{
    if (!l) return 0;
    if (l->type == L_SAFE) return 0.22f;
    if (l->type == L_RIVER) return 0.08f;
    return 0;
}

/* the height the ground of a lane is painted at */
static float floor_z(const lane_t *l)
{
    if (l->type == L_SAFE) return 0.22f;
    if (l->type == L_RIVER) return -0.36f;
    return 0;
}

/* ---- the endless lanes ------------------------------------------------------ */
static lane_t *gen_lane(int row)
{
    lane_t *l = lane_at(row);
    if (l)
        return l;
    l = &lanes[row & (NLANE - 1)];
    memset(l, 0, sizeof *l);
    l->row = (int16_t)row;
    l->coin = -1;
    if (row > gen_to)
        gen_to = row;

    if (row <= 2) {
        l->type = L_SAFE;
        if (row <= 0)
            l->pyl = 1u | 1u << (COLS - 1);
        return l;
    }

    if (zone_left <= 0) {
        float roll = sp_rndf();
        if (zone_type != L_SAFE && roll < 0.3f) {
            zone_type = L_SAFE;
            zone_left = 1 + (sp_rndf() < 0.45f ? 1 : 0);
        } else if (roll < 0.3f + cfg->rail && row > 5) {
            zone_type = L_RAIL;
            zone_left = 1;
        } else if (roll < 0.68f) {
            zone_type = L_ROAD;
            zone_left = 2 + sp_rnd(3);
        } else {
            zone_type = L_RIVER;
            zone_left = 1 + sp_rnd(3);
        }
    }
    zone_left--;

    float intensity = 1.0f + (float)row * 0.0045f;
    if (intensity > 1.55f) intensity = 1.55f;
    l->type = (uint8_t)zone_type;
    if (sp_rndf() < 0.22f)
        l->coin = (int8_t)(1 + sp_rnd(COLS - 2));

    if (zone_type == L_SAFE) {
        int count = 1 + sp_rnd(3);
        for (int i = 0; i < count; i++) {
            int c = sp_rnd(COLS);
            if (c != l->coin)
                l->pyl |= (uint16_t)(1u << c);
        }
    } else if (zone_type == L_ROAD || zone_type == L_RIVER) {
        const float span = COLS + 8;
        if (zone_type == L_ROAD) {
            bool lng = sp_rndf() < 0.35f;
            l->dir = sp_rndf() < 0.5f ? 1 : -1;
            l->len = lng ? 2.3f + sp_rndf() * 0.9f : 1.15f + sp_rndf() * 0.55f;
            l->speed = (lng ? 1.7f + sp_rndf() * 1.1f : 2.3f + sp_rndf() * 1.7f) * cfg->traffic * intensity;
            l->n = (uint8_t)(lng ? 2 : (sp_rndf() < 0.55f ? 2 : 3));
        } else {
            river_dir = -river_dir;
            l->dir = (int8_t)river_dir;
            l->len = cfg->pad_lo + sp_rndf() * (cfg->pad_hi - cfg->pad_lo);
            l->speed = (1.35f + sp_rndf() * 1.25f) * (0.85f + cfg->traffic * 0.25f) *
                       (intensity > 1.35f ? 1.35f : intensity);
            l->n = (uint8_t)(l->len > 2.4f ? 2 : 3);
            l->coin = -1;
        }
        float spacing = span / (float)l->n;
        float phase = sp_rndf() * spacing;
        for (int i = 0; i < l->n; i++)
            l->x[i] = fmodf(phase + (float)i * spacing, span) - 4.0f;
    } else {
        l->dir = sp_rndf() < 0.5f ? 1 : -1;
        l->period = (5.2f - (float)row * 0.012f) / sqrtf(cfg->traffic);
        if (l->period < 2.8f) l->period = 2.8f;
        l->timer = sp_rndf() * l->period * 0.7f;
    }
    return l;
}

static void lanes_ahead(void)
{
    int needed = (int)floorf(cam_row) + 24;
    while (gen_to < needed)
        gen_lane(gen_to + 1);
}

/* ---- effects ---------------------------------------------------------------- */
static void spark(float x, float y, float spd, float life, float max, int size, px_t col)
{
    for (int i = 0; i < NPART; i++) {
        part_t *p = &parts[i];
        if (p->life > 0)
            continue;
        float a = sp_rndf() * SP_TAU;
        p->x = x; p->y = y;
        p->vx = sp_cos(a) * spd; p->vy = sp_sin(a) * spd;
        p->life = life; p->max = max;
        p->size = (uint8_t)size;
        p->col = col;
        return;
    }
}

#ifdef SP_HOST
int volthop_god;                /* set by the test: nothing kills */
#endif

static void die(const char *reason)
{
    if (dead)
        return;
#ifdef SP_HOST
    if (volthop_god) {
        pl.x = sp_clampf(pl.x, 0, COLS - 1);
        return;
    }
#endif
    dead = true;
    dead_t = 0;
    why = reason;
    flash = 0.75f;
    shake = 0.4f;
    sp_sfx_die();

    int16_t p[2];
    set_view(0, 0);
    prj(pl.x + 0.5f, pl.row + 0.5f, 0.45f, p);
    for (int i = 0; i < 42; i++)
        spark(p[0], p[1], 55.0f + sp_rndf() * 175.0f, 0.45f + sp_rndf() * 0.45f, 0.9f,
              2 + sp_rnd(3), i & 1 ? P.bolt : SP_WHITE);
    for (int k = 0; k < 8; k++) {
        float a = (float)k / 8.0f * SP_TAU + (sp_rndf() - 0.5f) * 0.4f;
        float d = 37.0f + sp_rndf() * 58.0f;
        forks[k].x0 = p[0]; forks[k].y0 = p[1];
        forks[k].x1 = (int16_t)(p[0] + (int)(sp_cos(a) * d));
        forks[k].y1 = (int16_t)(p[1] + (int)(sp_sin(a) * d));
        forks[k].seed = (uint16_t)sp_rand();
    }
    fork_t = 0.4f;
}

/* ---- hopping ---------------------------------------------------------------- */
static void try_hop(int dir)
{
    if (dead)
        return;
    if (pl.hopping) {
        pl.queued = (uint8_t)dir;
        return;
    }
    int trow = rnd_i(pl.row);
    float tx = pl.x;
    if (dir == D_UP) trow++;
    else if (dir == D_DOWN) trow--;
    else if (dir == D_LEFT) tx -= 1;
    else tx += 1;

    lane_t *tl = gen_lane(trow);
    lane_t *cl = lane_at(rnd_i(pl.row));
    if (tl->type != L_RIVER)
        tx = (float)rnd_i(tx);
    if (tx < 0 || tx > COLS - 1)
        return;

    if (tl->type == L_SAFE && (tl->pyl >> rnd_i(tx) & 1)) {
        if (cl && cl->type == L_RIVER) {
            /* coming off a pad: slip beside the pylon */
            int t = rnd_i(tx), s = pl.x > (float)t ? 1 : -1;
            int a = t + s, b = t - s;
            if (a >= 0 && a < COLS && !(tl->pyl >> a & 1)) tx = (float)a;
            else if (b >= 0 && b < COLS && !(tl->pyl >> b & 1)) tx = (float)b;
            else return;
        } else
            return;
    }
    if (trow < (int)floorf(cam_row) - 2)
        return;

    pl.fx = pl.x; pl.frow = pl.row;
    pl.tx = tx; pl.trow = (float)trow;
    pl.hopping = true;
    pl.hopt = 0;

    /* the page: a triangle chirp, with a hiss when going forward */
    unsigned f0 = (unsigned)((dir == D_UP ? 560.0f : 440.0f) * (1.0f + 0.1f * (float)(cfg - cfgs)));
    if (dir == D_UP)
        sp_noise(6);
    sp_sweep(f0, f0 * 19 / 10, 48);
}

static void finish_hop(void)
{
    pl.hopping = false;
    pl.hopt = 0;
    pl.x = pl.tx;
    pl.row = pl.trow;
    int row = rnd_i(pl.row);
    lane_t *l = lane_at(row);

    int k = 0;
    for (int i = 1; i < 4; i++)
        if (rip[i].life < rip[k].life) k = i;
    rip[k].x = pl.x; rip[k].row = pl.row; rip[k].z = surf_z(l); rip[k].life = 0.32f;

    if (row > max_row) {
        max_row = row;
        orbzap = 0.85f;
        int dist = max_row - 1;
        if (dist > 0 && dist % 25 == 0) {
            sp_snd_flush();
            sp_tone(880, 55); sp_tone(1109, 55); sp_tone(1319, 55); sp_tone(1760, 110);
            flash = 0.38f;
            mile_t = 1.4f;
            mile_n = dist;
        }
    }

    if (l && l->coin >= 0 && fabsf(pl.x - (float)l->coin) < 0.65f) {
        l->coin = -1;
        volts++;
        orbzap = 1.0f;
        sp_tone(1175, 45); sp_tone(1760, 70);
        int16_t p[2];
        set_view(0, 0);
        prj(pl.x + 0.5f, pl.row + 0.5f, surf_z(l) + 0.4f, p);
        for (int i = 0; i < 14; i++)
            spark(p[0], p[1], 34.0f + sp_rndf() * 95.0f, 0.35f, 0.35f, 2, RGB(255, 224, 102));
    }

    if (pl.queued) {
        int d = pl.queued;
        pl.queued = D_NONE;
        try_hop(d);
    }
}

static float player_z(void)
{
    if (pl.hopping) {
        float fz = surf_z(lane_at(rnd_i(pl.frow))), tz = surf_z(lane_at(rnd_i(pl.trow)));
        return fz + (tz - fz) * pl.hopt + 0.34f + sp_sin(pl.hopt * SP_PI) * 0.82f;
    }
    return surf_z(lane_at(rnd_i(pl.row))) + 0.34f;
}

/* ---- a game ----------------------------------------------------------------- */
static void start(int mode)
{
    cfg = &cfgs[mode];
    set_pal(mode);

    for (int i = 0; i < NLANE; i++)
        lanes[i].row = INT16_MIN;
    gen_to = -9;
    river_dir = 1;
    zone_left = 0;
    zone_type = L_SAFE;
    for (int r = -8; r <= 26; r++)
        gen_lane(r);

    cam_row = 0;
    cam_x = 4;
    max_row = 1;
    volts = 0;
    amb = 0;
    beat_t = 0;
    beat_n = 0;
    pulse = 0.8f;
    orbzap = 0;
    flash = 0.25f;
    shake = 0;
    dead = false;
    dead_t = 0;
    mile_t = 0;
    mile_n = 0;
    why = NULL;
    fork_t = 0;
    memset(parts, 0, sizeof parts);
    memset(rip, 0, sizeof rip);
    memset(&pl, 0, sizeof pl);
    pl.x = pl.fx = pl.tx = 4;
    pl.row = pl.frow = pl.trow = 1;
}

static void update_lanes(float dt)
{
    int lo = (int)floorf(cam_row) - 8;
    for (int r = lo; r <= gen_to; r++) {
        lane_t *l = lane_at(r);
        if (!l)
            continue;
        if (l->type == L_ROAD || l->type == L_RIVER) {
            const float span = COLS + 8;
            for (int i = 0; i < l->n; i++) {
                l->x[i] += (float)l->dir * l->speed * dt;
                if (l->dir > 0 && l->x[i] > COLS + 4) l->x[i] -= span;
                else if (l->dir < 0 && l->x[i] + l->len < -4) l->x[i] += span;
            }
        } else if (l->type == L_RAIL) {
            const float warn_dur = 0.95f, blast_dur = 0.34f;
            l->timer += dt;
            if (l->timer >= l->period) {
                l->timer -= l->period;
                l->warned = l->blasted = 0;
            }
            float t_warn = l->period - warn_dur - blast_dur, t_blast = l->period - blast_dur;
            l->warning = l->timer >= t_warn && l->timer < t_blast;
            l->active = l->timer >= t_blast;
            l->blastp = l->active ? (l->timer - t_blast) / blast_dur : 0;
            bool near = !dead && fabsf((float)r - pl.row) <= 7;
            if (l->warning && !l->warned) {
                l->warned = 1;
                if (near) { sp_tone(740, 60); sp_quiet(30); sp_tone(980, 60); }
            }
            if (l->active && !l->blasted) {
                l->blasted = 1;
                if (near) {
                    sp_noise(130);
                    if (shake < 0.16f) shake = 0.16f;
                }
            }
        }
    }
}

static bool update(const sp_in_t *in, float dt)
{
    amb += dt;
    pulse -= dt * 4.5f;   if (pulse < 0) pulse = 0;
    orbzap -= dt * 6.0f;  if (orbzap < 0) orbzap = 0;
    flash -= dt * 2.2f;   if (flash < 0) flash = 0;
    shake -= dt;          if (shake < 0) shake = 0;
    if (mile_t > 0) mile_t -= dt;
    if (fork_t > 0) fork_t -= dt;

    float damp = 1.0f - 3.7f * dt;
    for (int i = 0; i < NPART; i++) {
        part_t *p = &parts[i];
        if (p->life <= 0)
            continue;
        p->x += p->vx * dt; p->y += p->vy * dt;
        p->vx *= damp; p->vy *= damp;
        p->life -= dt;
    }
    for (int i = 0; i < 4; i++)
        if (rip[i].life > 0) rip[i].life -= dt;

    update_lanes(dt);

    if (dead) {
        /* let the flash and the sparks play, then hand over to the frame */
        dead_t += dt;
        return dead_t < 0.85f;
    }

    /* the page's beat, here only as the pulse of the orb's glow */
    float step = 60.0f / (float)cfg->bpm;
    beat_t += dt;
    while (beat_t >= step) {
        beat_t -= step;
        pulse = 1.0f;
        beat_n++;
    }

    if (in->pressed & (SP_UP | SP_B)) try_hop(D_UP);
    else if (in->pressed & SP_DOWN) try_hop(D_DOWN);
    else if (in->pressed & SP_LEFT) try_hop(D_LEFT);
    else if (in->pressed & SP_RIGHT) try_hop(D_RIGHT);

    if (pl.hopping) {
        pl.hopt += dt / HOP_T;
        if (pl.hopt >= 1)
            finish_hop();
        else {
            pl.x = pl.fx + (pl.tx - pl.fx) * pl.hopt;
            pl.row = pl.frow + (pl.trow - pl.frow) * pl.hopt;
        }
    }

    if (pl.ntrail == NTRAIL)
        memmove(pl.trail[0], pl.trail[1], sizeof pl.trail[0] * (NTRAIL - 1));
    else
        pl.ntrail++;
    pl.trail[pl.ntrail - 1][0] = pl.x;
    pl.trail[pl.ntrail - 1][1] = pl.row;
    pl.trail[pl.ntrail - 1][2] = player_z();

    /* the camera: the storm's own pace, and after the player */
    int dist = max_row - 1;
    float scroll = cfg->scroll + (float)dist * 0.008f;
    if (scroll > cfg->max_scroll) scroll = cfg->max_scroll;
    if (dist >= 1)
        cam_row += scroll * dt;
    float want = pl.row - 1.8f;
    if (want > cam_row) {
        float k = dt * 7.5f;
        cam_row += (want - cam_row) * (k > 1 ? 1 : k);
    }
    float want_x = 4.0f + (pl.x - 4.0f) * 0.42f, k = dt * 6.0f;
    cam_x += (want_x - cam_x) * (k > 1 ? 1 : k);
    lanes_ahead();

    float pc = pl.x + 0.5f;
    lane_t *cl = lane_at(rnd_i(pl.row));
    if (cl) {
        if (cl->type == L_ROAD) {
            for (int i = 0; i < cl->n; i++)
                if (pc + 0.26f > cl->x[i] && pc - 0.26f < cl->x[i] + cl->len) {
                    die("SURGE HIT");
                    return true;
                }
        } else if (cl->type == L_RAIL && cl->active) {
            die("HYPER-BOLT");
            return true;
        } else if (cl->type == L_RIVER && !pl.hopping) {
            bool on = false;
            for (int i = 0; i < cl->n; i++)
                if (pc >= cl->x[i] - 0.16f && pc <= cl->x[i] + cl->len + 0.16f) {
                    on = true;
                    break;
                }
            if (!on) {
                die("VOID FALL");
                return true;
            }
            pl.x += (float)cl->dir * cl->speed * dt;
            if (pl.x < -0.45f || pl.x > COLS - 0.55f) {
                die("OUT OF GRID");
                return true;
            }
        }
    }
    if (pl.row < cam_row - 2.35f)
        die("STORM FRONT");
    return true;
}

/* ---- drawing ---------------------------------------------------------------- */
/* a flat piece of ground: x0 .. x1, y0 .. y1 at height z */
static void quad(float x0, float x1, float y0, float y1, float z, px_t c)
{
    int16_t q[8];
    prj(x0, y0, z, q); prj(x1, y0, z, q + 2); prj(x1, y1, z, q + 4); prj(x0, y1, z, q + 6);
    if (q[4] < 0 || q[0] >= SP_W || q[7] >= SP_H || q[3] < 0)
        return;
    sp_poly_fill(q, 4, c);
}

static void wline(float x0, float y0, float x1, float y1, float z, px_t c)
{
    int16_t a[2], b[2];
    prj(x0, y0, z, a); prj(x1, y1, z, b);
    sp_line(a[0], a[1], b[0], b[1], c);
}

/* A box: front (y0), right (x1) and top (z1) faces, and its edges. */
static void box(float x0, float x1, float y0, float y1, float z0, float z1,
                px_t top, px_t front, px_t right, px_t edge)
{
    int16_t t[8], f[8];
    prj(x0, y0, z1, t); prj(x1, y0, z1, t + 2); prj(x1, y1, z1, t + 4); prj(x0, y1, z1, t + 6);
    int dz = (int)((z1 - z0) * 0.88f * g_u + 0.5f);
    if (t[4] < 0 || t[0] >= SP_W || t[7] >= SP_H || t[3] + dz < 0)
        return;
    f[0] = t[0]; f[1] = (int16_t)(t[1] + dz); f[2] = t[2]; f[3] = (int16_t)(t[3] + dz);
    f[4] = t[2]; f[5] = t[3]; f[6] = t[0]; f[7] = t[1];
    sp_poly_fill(f, 4, front);
    f[0] = t[2]; f[1] = (int16_t)(t[3] + dz); f[2] = t[4]; f[3] = (int16_t)(t[5] + dz);
    f[4] = t[4]; f[5] = t[5]; f[6] = t[2]; f[7] = t[3];
    sp_poly_fill(f, 4, right);
    sp_poly_fill(t, 4, top);
    sp_poly(t, 4, edge);
    sp_line(t[0], t[1] + dz, t[2], t[3] + dz, edge);
    sp_line(t[2], t[3] + dz, t[4], t[5] + dz, edge);
    sp_fill(t[0], t[1], 1, dz + 1, edge);
    sp_fill(t[2], t[3], 1, dz + 1, edge);
    sp_fill(t[4], t[5], 1, dz + 1, edge);
}

/* a zigzag from a to b: a halo in c, a core */
static void zbolt(int x0, int y0, int x1, int y1, int n, int jag, uint32_t seed, px_t c, px_t core)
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
            off = ((float)(sp_hash(seed + (uint32_t)i * 7919u) & 1023) / 511.5f - 1.0f) * (float)jag;
        int qx = (int)((float)x0 + dx * t + nx * off), qy = (int)((float)y0 + dy * t + ny * off);
        sp_glow_line(px, py, qx, qy, c);
        if (core != c)
            sp_line(px, py, qx, qy, core);
        px = qx; py = qy;
    }
}

/* a line across the lanes, cut to what the screen shows (a .. b in x) */
static void span(float wy, float wz, int16_t *a, int16_t *b)
{
    int16_t p[2], q[2];
    prj(EXL, wy, wz, p); prj(EXR, wy, wz, q);
    int w = q[0] - p[0];
    if (w < 1) w = 1;
    a[0] = -6; a[1] = (int16_t)(p[1] + (q[1] - p[1]) * (-6 - p[0]) / w);
    b[0] = SP_W + 5; b[1] = (int16_t)(p[1] + (q[1] - p[1]) * (SP_W + 5 - p[0]) / w);
}

/* a soft shadow: an ellipse of the frame made darker */
static void shadow(int cx, int cy, int rx, int ry)
{
    if (ry < 1) ry = 1;
    for (int dy = -ry; dy <= ry; dy++) {
        int w = (int)((float)rx * sqrtf(1.0f - (float)(dy * dy) / (float)((ry + 1) * (ry + 1))));
        sp_dim_rect(cx - w + dy / 3, cy + dy, 2 * w + 1, 1, 110);
    }
}

static void light(int x, int y, int r, px_t c)
{
    sp_disc_add(x, y, r, sp_scale(c, 46));
    sp_disc_add(x, y, r / 2 + 1, sp_scale(c, 120));
    sp_fill(x - 1, y - 1, 2, 2, SP_WHITE);
}

static void draw_orb(int x, int y, int glow_r, float zap, uint32_t tick)
{
    sp_disc_add(x, y, glow_r, sp_scale(P.orb, 40));
    sp_disc_add(x, y, glow_r * 3 / 5, sp_scale(P.orb, 70));
    if (zap > 0.05f) {
        px_t zc = sp_scale(P.orb, (int)(zap * 255));
        for (int k = 0; k < 2; k++) {
            float ang = (k ? SP_PI : 0) +
                        ((float)(sp_hash(tick * 9 + (uint32_t)k * 17) & 255) / 127.5f - 1.0f) * 0.6f;
            float len = g_u * 0.44f + zap * 6.0f;
            zbolt(x, y, x + (int)(sp_cos(ang) * len), y + (int)(sp_sin(ang) * len), 3, 3,
                  tick * 13 + (uint32_t)k * 29, zc, sp_scale(SP_WHITE, (int)(zap * 255)));
        }
    }
    int r = (int)(g_u * 0.27f + 0.5f);
    sp_disc(x, y, r, P.orb_dark);
    sp_disc(x, y, r - 1, P.orb);
    sp_disc(x - r / 3, y - r / 3, r / 2, P.orb_hi);
    sp_fill(x - r / 3 - 1, y - r / 3 - 1, 2, 2, SP_WHITE);
}

static void draw_player(uint32_t tick)
{
    int16_t a[2], b[2];
    for (int i = 1; i < pl.ntrail; i++) {
        float t = (float)i / (float)pl.ntrail;
        prj(pl.trail[i - 1][0] + 0.5f, pl.trail[i - 1][1] + 0.5f, pl.trail[i - 1][2], a);
        prj(pl.trail[i][0] + 0.5f, pl.trail[i][1] + 0.5f, pl.trail[i][2], b);
        px_t c = sp_scale(P.orb, (int)(t * t * 174));
        sp_line_add(a[0], a[1], b[0], b[1], c);
        if (t > 0.4f) {
            sp_line_add(a[0], a[1] - 1, b[0], b[1] - 1, c);
            sp_line_add(a[0], a[1] + 1, b[0], b[1] + 1, c);
        }
        if (t > 0.75f) {
            sp_line_add(a[0] - 1, a[1], b[0] - 1, b[1], c);
            sp_line_add(a[0] + 1, a[1], b[0] + 1, b[1], c);
        }
    }
    float z = player_z(), gz = surf_z(lane_at(rnd_i(pl.row)));
    float lift = z - (gz + 0.34f);
    if (lift < 0) lift = 0;
    float s = 1.0f - lift * 0.45f;
    if (s < 0.45f) s = 0.45f;
    prj(pl.x + 0.5f, pl.row + 0.5f, gz + 0.02f, a);
    shadow(a[0], a[1], (int)(g_u * 0.28f * s), (int)(g_u * 0.14f * s));
    prj(pl.x + 0.5f, pl.row + 0.5f, z, b);
    draw_orb(b[0], b[1], (int)(g_u * 0.52f + pulse * 2.0f + orbzap * 6.0f), orbzap, tick);
}

/* the ground of a lane in three pieces: beside the columns it is darker */
static void ground(int r, float z, px_t mid, px_t mar)
{
    float y0 = (float)r, y1 = (float)(r + 1);
    quad(EXL, 0, y0, y1, z, mar);
    quad(0, COLS, y0, y1, z, mid);
    quad(COLS, EXR, y0, y1, z, mar);
}

/* the wall of a lane towards the lower lane in front of it */
static void wall(int r, float z, px_t side)
{
    lane_t *f = lane_at(r - 1);
    float zf = f ? floor_z(f) : z - 0.57f;
    if (zf >= z)
        return;
    int16_t q[8];
    prj(EXL, (float)r, z, q); prj(EXR, (float)r, z, q + 2);
    int dz = (int)((z - zf) * 0.88f * g_u + 0.5f);
    q[4] = q[2]; q[5] = (int16_t)(q[3] + dz); q[6] = q[0]; q[7] = (int16_t)(q[1] + dz);
    sp_poly_fill(q, 4, side);
}

static void draw_vehicle(const lane_t *l, int i, uint32_t tick)
{
    float fr = (float)l->row;
    float x0 = l->x[i] + 0.06f, x1 = l->x[i] + l->len - 0.06f;
    int16_t a[2], b[2];
    prj(x0, fr, 0, a); prj(x1, fr + 1, 0, b);
    if (b[0] < -8 || a[0] > SP_W + 8)
        return;
    quad(x0 + 0.05f, x1 + 0.05f, fr + 0.14f, fr + 0.86f, 0.01f, P.road_shadow);
    box(x0, x1, fr + 0.16f, fr + 0.84f, 0.06f, 0.48f, P.veh_top, P.veh_front, P.veh_right, P.veh_edge);
    box(x0 + 0.22f, x1 - 0.22f, fr + 0.26f, fr + 0.74f, 0.48f, 0.64f,
        P.can_top, P.can_front, P.can_right, P.can_edge);
    /* the bolt that crackles along the roof */
    uint32_t id = (uint32_t)(l->row * 31 + i * 7);
    prj(x0 + 0.08f, fr + 0.5f, 0.66f, a); prj(x1 - 0.08f, fr + 0.5f, 0.66f, b);
    zbolt(a[0], a[1], b[0], b[1], l->len > 2 ? 5 : 3, cfg->jag, id * 17 + (tick + id * 3) * 9, P.bolt, P.core);
    prj(l->dir > 0 ? x1 : x0, fr + 0.5f, 0.3f, a);
    light(a[0], a[1], (int)(g_u * 0.3f), P.bolt);
}

static void draw_pylon(int r, int c)
{
    int16_t p[2];
    float fr = (float)r, fc = (float)c;
    prj(fc + 0.5f, fr + 0.5f, 0.23f, p);
    shadow(p[0], p[1], (int)(g_u * 0.34f), (int)(g_u * 0.18f));
    box(fc + 0.2f, fc + 0.8f, fr + 0.2f, fr + 0.8f, 0.22f, 1.05f, P.pyl_top, P.pyl_front, P.pyl_right, P.pyl_edge);
    prj(fc + 0.5f, fr + 0.5f, 1.18f, p);
    light(p[0], p[1], (int)(g_u * 0.28f), P.bolt);
}

static void draw_coin(const lane_t *l)
{
    int16_t p[2];
    float fr = (float)l->row, fc = (float)l->coin, gz = surf_z(l);
    float bob = 0.48f + sp_sin(amb * 5.5f + fr) * 0.12f;
    prj(fc + 0.5f, fr + 0.5f, gz + 0.02f, p);
    shadow(p[0], p[1], (int)(g_u * 0.18f), (int)(g_u * 0.09f));
    prj(fc + 0.5f, fr + 0.5f, gz + bob, p);
    const px_t gold = RGB(255, 224, 102);
    sp_disc_add(p[0], p[1], (int)(g_u * 0.34f), sp_scale(gold, 50));
    int s = (int)(g_u * 0.18f);
    int16_t d[8] = { p[0], (int16_t)(p[1] - s - 2), (int16_t)(p[0] + s), p[1],
                     p[0], (int16_t)(p[1] + s + 2), (int16_t)(p[0] - s), p[1] };
    sp_poly_fill(d, 4, gold);
    sp_poly(d, 4, SP_WHITE);
}

static void draw_row(int r, const lane_t *l, uint32_t tick, bool with_player)
{
    float fr = (float)r;
    int16_t a[2], b[2];

    if (l->type == L_SAFE) {
        ground(r, 0.22f, P.safe_top, P.safe_mar);
        wall(r, 0.22f, P.safe_side);
        wline(EXL, fr, EXR, fr, 0.22f, P.safe_edge);
        for (int c = 1; c < COLS; c++)
            wline((float)c, fr, (float)c, fr + 1, 0.22f, P.safe_seam);
        wline(0, fr, 0, fr + 1, 0.22f, P.safe_brd);
        wline(COLS, fr, COLS, fr + 1, 0.22f, P.safe_brd);
    } else if (l->type == L_ROAD) {
        ground(r, 0, P.road_top, P.road_mar);
        wall(r, 0, P.road_side);
        wline(EXL, fr, EXR, fr, 0, P.road_edge);
        for (int i = 0; i < 18; i++)
            wline((float)i * 0.5f + 0.1f, fr + 0.5f, (float)i * 0.5f + 0.32f, fr + 0.5f, 0, P.road_dash);
        wline(0, fr, 0, fr + 1, 0, P.road_brd);
        wline(COLS, fr, COLS, fr + 1, 0, P.road_brd);
    } else if (l->type == L_RIVER) {
        ground(r, -0.36f, P.void_top, P.void_mar);
        /* the current in the chasm */
        float shift = fmodf(amb * (float)l->dir * 1.1f, 2.0f);
        if (shift < 0) shift += 2;
        for (float x = -6; x < COLS + 3; x += 2)
            wline(x + shift, fr + 0.35f, x + shift + 0.8f, fr + 0.65f, -0.34f, P.void_streak);
        /* the pads, from the left */
        int ord[3] = { 0, 1, 2 };
        for (int i = 1; i < l->n; i++)
            for (int j = i; j > 0 && l->x[ord[j]] < l->x[ord[j - 1]]; j--) {
                int t = ord[j]; ord[j] = ord[j - 1]; ord[j - 1] = t;
            }
        for (int i = 0; i < l->n; i++) {
            float x0 = l->x[ord[i]] + 0.06f, x1 = l->x[ord[i]] + l->len - 0.06f;
            prj(x0, fr, 0, a); prj(x1, fr + 1, 0, b);
            if (b[0] < -8 || a[0] > SP_W + 8)
                continue;
            quad(x0, x1, fr + 0.14f, fr + 0.86f, -0.33f, P.pad_glow);
            box(x0, x1, fr + 0.12f, fr + 0.88f, -0.14f, 0.08f, P.pad_top, P.pad_front, P.pad_right, P.pad_edge);
            wline(x0 + 0.18f, fr + 0.5f, x1 - 0.18f, fr + 0.5f, 0.09f, RGB(200, 200, 200));
        }
        /* the fence at both sides, with a blinking buoy */
        float bl = 0.5f + 0.5f * sp_sin(amb * 6.5f + fr * 0.9f);
        bl = 0.15f + 0.85f * bl * bl;
        px_t fence = sp_scale(P.danger, 128);
        for (int k = 0; k < 2; k++) {
            float bx = k ? (float)COLS : 0.0f, px = k ? COLS + 0.08f : -0.09f;
            wline(bx, fr, bx, fr + 1, 0.16f, fence);
            prj(px, fr + 0.5f, 0.2f, a);
            sp_fill(a[0] - 1, a[1], 2, (int)(0.4f * 0.88f * g_u), RGB(20, 26, 40));
            sp_disc_add(a[0], a[1], 1 + (int)(bl * 3.0f), sp_scale(P.danger, (int)(bl * 110)));
            sp_fill(a[0] - 1, a[1] - 1, 2, 2, sp_scale(P.danger, 90 + (int)(bl * 165)));
        }
    } else {
        float wp = l->warning ? 0.45f + 0.55f * sp_sin(amb * 36.0f) : 0;
        ground(r, 0, P.rail_top, P.rail_mar);
        wall(r, 0, P.rail_side);
        wline(EXL, fr, EXR, fr, 0, P.road_edge);
        if (l->warning)
            quad(0, COLS, fr + 0.05f, fr + 0.95f, 0.02f, sp_mix(P.rail_top, RGB(255, 40, 75), (int)(wp * 61)));
        px_t rc = l->warning ? sp_scale(RGB(255, 55, 85), 102 + (int)(wp * 153)) : P.rail_line;
        for (int k = 0; k < 2; k++) {
            float ry = fr + (k ? 0.24f : 0.76f);
            span(ry, 0.07f, a, b);
            sp_line(a[0], a[1], b[0], b[1], rc);
            sp_line(a[0], a[1] + 1, b[0], b[1] + 1, rc);
        }
    }

    /* the rings where the orb landed */
    for (int i = 0; i < 4; i++) {
        if (rip[i].life <= 0 || rnd_i(rip[i].row) != r)
            continue;
        float t = 1.0f - rip[i].life / 0.32f;
        prj(rip[i].x + 0.5f, rip[i].row + 0.5f, rip[i].z + 0.03f, a);
        float rx = g_u * (0.2f + t * 0.48f), ry = g_u * (0.11f + t * 0.25f);
        px_t c = sp_scale(P.orb, (int)((1.0f - t) * 166));
        int ox = a[0] + (int)rx, oy = a[1];
        for (int k = 1; k <= 12; k++) {
            float ang = (float)k * (SP_TAU / 12);
            int qx = a[0] + (int)(sp_cos(ang) * rx), qy = a[1] + (int)(sp_sin(ang) * ry);
            sp_line_add(ox, oy, qx, qy, c);
            ox = qx; oy = qy;
        }
    }

    /* what stands in the lane, from the left: 0 .. 15 pylon, 16 .. 18 vehicle, 32 coin, 33 player */
    struct { float x; int what; } ob[8];
    int n = 0;
    if (l->type == L_SAFE) {
        int cnt = 0;
        for (int c = 0; c < COLS && cnt < 3; c++)
            if (l->pyl >> c & 1) { ob[n].x = (float)c; ob[n++].what = c; cnt++; }
    } else if (l->type == L_ROAD)
        for (int i = 0; i < l->n; i++) { ob[n].x = l->x[i]; ob[n++].what = 16 + i; }
    if (l->coin >= 0) { ob[n].x = (float)l->coin; ob[n++].what = 32; }
    if (with_player) { ob[n].x = pl.x; ob[n++].what = 33; }
    for (int i = 1; i < n; i++)
        for (int j = i; j > 0 && ob[j].x < ob[j - 1].x; j--) {
            float tx = ob[j].x; ob[j].x = ob[j - 1].x; ob[j - 1].x = tx;
            int tw = ob[j].what; ob[j].what = ob[j - 1].what; ob[j - 1].what = tw;
        }
    for (int i = 0; i < n; i++) {
        int w = ob[i].what;
        if (w < 16) draw_pylon(r, w);
        else if (w < 32) draw_vehicle(l, w - 16, tick);
        else if (w == 32) draw_coin(l);
        else draw_player(tick);
    }

    if (l->type == L_RAIL) {
        /* the strobe pylons at both ends, and the beam when the rail fires */
        float wp = l->warning ? 0.45f + 0.55f * sp_sin(amb * 36.0f) : 0;
        px_t red = sp_scale(RGB(255, 65, 95), 128 + (int)(wp * 127));
        for (int k = 0; k < 2; k++) {
            float bx = k ? COLS + 0.1f : -0.45f;
            box(bx, bx + 0.35f, fr + 0.32f, fr + 0.68f, 0, 0.85f, RGB(26, 26, 46), RGB(16, 16, 31),
                RGB(10, 10, 22), l->warning ? red : sp_scale(P.grid, 90));
            prj(bx + 0.18f, fr + 0.5f, 0.92f, a);
            if (l->warning)
                light(a[0], a[1], 5, red);
            else
                sp_disc(a[0], a[1], 2, sp_scale(P.grid, 102));
        }
        if (l->active) {
            int al = (int)((1.0f - l->blastp * 0.85f) * 256);
            span(fr + 0.5f, 0.45f, a, b);
            zbolt(a[0], a[1], b[0], b[1], 14, 7, tick * 23 + (uint32_t)r * 7,
                  sp_scale(P.danger, al), sp_scale(SP_WHITE, al));
            zbolt(a[0], a[1], b[0], b[1], 9, 4, tick * 29 + (uint32_t)r * 5,
                  sp_scale(P.danger, al), sp_scale(SP_WHITE, al));
        }
    }
}

static void draw(void)
{
    sp_clear(sp_th.bg);                 /* the lanes cover all of it */
    uint32_t tick = (uint32_t)(amb * (float)cfg->flick);

    float sx = 0, sy = 0;
    if (shake > 0) {
        float m = 7.0f * (shake / 0.4f);
        sx = sp_rnd_range(-m, m);
        sy = sp_rnd_range(-m, m);
    }
    set_view(sx, sy);

    int lo = (int)floorf(cam_row) - 7, hi = (int)floorf(cam_row) + 14;
    int prow = rnd_i(pl.row);
    bool drawn = dead;
    for (int r = hi; r >= lo; r--) {
        const lane_t *l = lane_at(r);
        if (!l)
            continue;
        bool wp = !dead && prow == r;
        draw_row(r, l, tick, wp);
        if (wp) drawn = true;
    }
    if (!drawn)
        draw_player(tick);

    /* the storm front that follows */
    {
        int16_t a[2], b[2];
        float srow = cam_row - 2.35f;
        span(srow, -0.3f, a, b);
        int h = (int)(1.65f * 0.88f * g_u);
        const px_t red = RGB(61, 5, 14);
        for (int x = 0; x < SP_W; x += 4) {
            int y = a[1] + (b[1] - a[1]) * (x + 2 - a[0]) / (b[0] - a[0]);
            sp_fill_add(x, y - h, 4, h, red);
        }
        zbolt(a[0], a[1] - h, b[0], b[1] - h, 12, 6, tick * 17, RGB(255, 50, 85), RGB(255, 240, 245));
        zbolt(a[0], a[1] - h / 2, b[0], b[1] - h / 2, 12, 5, tick * 17 + 41, RGB(190, 30, 60), RGB(255, 170, 185));
    }

    if (fork_t > 0) {
        int al = (int)(fork_t / 0.4f * 256);
        for (int k = 0; k < 8; k++)
            zbolt(forks[k].x0, forks[k].y0, forks[k].x1, forks[k].y1, 6, 8, forks[k].seed + tick * 7,
                  sp_scale(P.bolt, al), sp_scale(P.core, al));
    }
    for (int i = 0; i < NPART; i++) {
        const part_t *p = &parts[i];
        if (p->life <= 0)
            continue;
        int al = (int)(p->life / p->max * 256);
        sp_fill_add((int)p->x - p->size / 2, (int)p->y - p->size / 2, p->size, p->size, sp_scale(p->col, al));
    }
    if (flash > 0.01f)
        sp_fill_add(0, 0, SP_W, SP_H, sp_scale(RGB(235, 248, 255), (int)(flash * 256)));

    sp_hud_row("STEPS", sp_fmt("%d", max_row - 1), "VOLTS", sp_fmt("%d", volts), NULL, NULL);
    if (mile_t > 0)
        sp_banner(SP_W / 2, 52, sp_fmt("%d ROWS!", mile_n), SP_GOLD);
    else if (max_row == 1 && amb < 4.0f && !dead)
        sp_banner(SP_W / 2, 52, "OUTRUN THE STORM", sp_th.bright);
}

static int32_t score(void) { return max_row - 1; }
static const char *verdict(void) { return why ? why : "ZAPPED"; }

/* ---- the card in the launcher: three lanes, a shuttle, a pad, the orb -------- */
static void icon(int cx, int cy, float t)
{
    int mode = sp_th.accent == RGB(255, 42, 70) ? 1 : sp_th.accent == RGB(182, 61, 255) ? 2 : 0;
    set_pal(mode);
    g_u = 13;
    g_ox = (float)cx - 2;
    g_oy = (float)cy + 6;
    g_cx = 3.5f;
    g_cy = 2.5f;

    const float W = 7;
    float tc = fmodf(t, 4.0f);
    /* the orb: a hop every 0.8 s, rows 0 .. 4 */
    int step = (int)(tc / 0.8f);
    float ht = (tc - (float)step * 0.8f) / 0.16f;
    float orow = (float)step, oz_hop = 0;
    if (ht < 1 && step > 0) {
        orow = (float)(step - 1) + ht;
        oz_hop = sp_sin(ht * SP_PI) * 0.82f;
    }
    static const uint8_t type[5] = { L_SAFE, L_ROAD, L_RIVER, L_ROAD, L_SAFE };
    static const float zs[5] = { 0.22f, 0, -0.36f, 0, 0.22f };
    for (int r = 4; r >= 0; r--) {
        float fr = (float)r, z = zs[r];
        px_t top = type[r] == L_SAFE ? P.safe_top : type[r] == L_ROAD ? P.road_top : P.void_top;
        px_t side = type[r] == L_SAFE ? P.safe_side : P.road_side;
        if (type[r] == L_RIVER) {
            quad(0, W, fr, fr + 1, z, top);
            box(2.3f, 4.7f, fr + 0.12f, fr + 0.88f, -0.14f, 0.08f, P.pad_top, P.pad_front, P.pad_right, P.pad_edge);
        } else {
            float zf = r ? zs[r - 1] : z - 0.5f;
            box(0, W, fr, fr + 1, zf < z ? zf : z, z, top, side, side,
                type[r] == L_SAFE ? P.safe_edge : P.road_edge);
        }
        if (type[r] == L_ROAD) {
            float fq = t / 4.0f + (r == 1 ? 0.6f : 0.2f);
            fq -= floorf(fq);
            if (r == 3) fq = 1 - fq;
            float x0 = fq * (W + 1.4f) - 1.4f, x1 = x0 + 1.4f;
            if (x0 < 0) x0 = 0;
            if (x1 > W) x1 = W;
            if (x1 - x0 > 0.3f) {
                box(x0, x1, fr + 0.16f, fr + 0.84f, 0.06f, 0.48f, P.veh_top, P.veh_front, P.veh_right, P.veh_edge);
                int16_t a[2];
                prj(r == 1 ? x1 : x0, fr + 0.5f, 0.3f, a);
                light(a[0], a[1], 3, P.bolt);
            }
        }
        if (type[r] == L_SAFE) {
            float pc = r ? 1.0f : 5.0f;
            box(pc + 0.2f, pc + 0.8f, fr + 0.2f, fr + 0.8f, 0.22f, 1.05f, P.pyl_top, P.pyl_front, P.pyl_right, P.pyl_edge);
            int16_t a[2];
            prj(pc + 0.5f, fr + 0.5f, 1.18f, a);
            light(a[0], a[1], 3, P.bolt);
        }
        if (rnd_i(orow) == r) {
            int k = rnd_i(orow);
            float gz = type[k] == L_SAFE ? 0.22f : type[k] == L_RIVER ? 0.08f : 0;
            int16_t a[2];
            prj(3.5f, orow + 0.5f, gz + 0.34f + oz_hop, a);
            draw_orb(a[0], a[1], 7, 0, 0);
        }
    }
    g_u = UNIT;
}

const sp_game_t game_volthop = {
    .name = "VOLTHOP", .sub = "ISOMETRIC 3D",
    .help = { "STICK UP OR B: HOP FORWARD", "LEFT/RIGHT: SIDESTEP", "DOWN: HOP BACK" },
    .unit = " STEPS", .decimals = 0,
    .start = start, .update = update, .draw = draw, .score = score,
    .verdict = verdict, .icon = icon,
};

#ifdef SP_HOST
/* for the test that plays by itself */
void volthop_state(float *x, float *row, int *hopping, float *cam, int *is_dead);
int volthop_probe(int drow, int dcol, float t0, float t1);
const char *volthop_why(void);
const char *volthop_why(void) { return why ? why : "-"; }

void volthop_state(float *x, float *row, int *hopping, float *cam, int *is_dead)
{
    *x = pl.x; *row = pl.row; *hopping = pl.hopping; *cam = cam_row; *is_dead = dead;
}

/* Would the tile drow, dcol away be deadly between t0 and t1 seconds from
 * now? 0 fine, 1 deadly, 2 cannot be entered. */
int volthop_probe(int drow, int dcol, float t0, float t1)
{
    int row = rnd_i(pl.row) + drow;
    lane_t *l = gen_lane(row);
    float x = pl.x + (float)dcol;
    if (l->type != L_RIVER) x = (float)rnd_i(x);
    if (x < 0 || x > COLS - 1) return 2;
    if (l->type == L_SAFE) return (l->pyl >> rnd_i(x) & 1) ? 2 : 0;
    if (row < (int)floorf(cam_row) - 2) return 2;
    const float span = COLS + 8;
    float pc = x + 0.5f;
    if (l->type == L_RAIL) {
        float tb = l->period - 0.34f;
        for (float t = t0; t <= t1; t += 0.03f)
            if (fmodf(l->timer + t, l->period) >= tb) return 1;
        return 0;
    }
    for (float t = t0; t <= t1; t += 0.03f) {
        bool on = false;
        for (int i = 0; i < l->n; i++) {
            float ix = l->x[i] + (float)l->dir * l->speed * t;
            for (int k = -1; k <= 1; k++) {
                float jx = ix + (float)k * span;
                if (l->type == L_ROAD) {
                    if (pc + 0.5f > jx && pc - 0.5f < jx + l->len) return 1;
                } else if (pc >= jx + 0.25f && pc <= jx + l->len - 0.25f)
                    on = true;
            }
        }
        if (l->type == L_RIVER) {
            if (!on) return 1;
            float end = x + (float)l->dir * l->speed * (t1 - t0);
            if (end < 0.2f || end > COLS - 1.2f) return 1;
            return 0;                   /* once on a pad the orb rides with it */
        }
    }
    return 0;
}
#endif
