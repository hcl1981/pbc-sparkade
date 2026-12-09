/* zyklo.c -- ZYKLO: HEXAGON DODGER.
 *
 * Orbit the core, slip through the gaps of the lightning walls that close
 * in. The whole picture turns, tilts and pulses with the beat. The score is
 * the time survived. All lengths are the web page's "virtual" units (core 46,
 * orbit 62, walls appear at 540); only the drawing scales them down.
 */
#include "../sp.h"
#include <math.h>

#define SIDES     6
#define SECTOR    (SP_TAU / SIDES)
#define CENTER_R  46.0f
#define PLAYER_R  62.0f
#define SPAWN_R   540.0f
#define BASE_SC   (240.0f / 560.0f)
#define CX        (SP_W / 2)
#define CY        158

typedef struct {
    float wall_speed, max_wall_speed, speed_ramp;
    float rot_speed, max_rot_speed;
    float player_speed, pattern_gap;
    float bpm, hit_r;
    float flip_min, flip_range, rot_smooth, rot_ramp, tight;
    float jitter_mult, flicker_hz, core_jitter;
    uint8_t segs, core_segs, branches;
    px_t orb_a, orb_b;
} cfg_t;

static const cfg_t cfgs[3] = {
    { 160, 255, 1.35f, 0.42f, 0.90f, 7.0f, 235, 128, 3.2f, 4.5f, 3.5f, 3.0f, 0.008f, 0.0f,
      0.9f, 14, 3.2f, 4, 3, 0, RGB(255, 209, 102), RGB(255, 224, 102) },
    { 255, 375, 2.35f, 0.90f, 1.60f, 7.5f, 182, 146, 3.8f, 3.4f, 3.2f, 3.8f, 0.010f, 0.45f,
      1.45f, 23, 5.2f, 5, 4, 2, RGB(77, 243, 255), RGB(114, 248, 255) },
    { 365, 500, 3.3f, 1.45f, 2.35f, 8.1f, 152, 160, 4.5f, 2.6f, 3.2f, 4.5f, 0.012f, 1.0f,
      1.9f, 34, 7.4f, 6, 4, 3, RGB(0, 245, 212), RGB(255, 224, 102) },
};

static const char *const mode_names[3] = { "NORMAL", "FAST", "EXTREME" };
static const int rank_time[6] = { 0, 10, 20, 30, 45, 60 };
static const char *const rank_name[6] = { "SPARK", "SURGE", "ARC", "STORM", "TEMPEST", "CYCLONE!" };
static const char *const rank_msg[6] = { "", "SURGE - 10s!", "ARC - 20s!", "STORM - 30s!",
                                         "TEMPEST - 45s!", "CYCLONE! - 60s!" };
static const char *const rank_verdict[6] = { "RANK: SPARK", "RANK: SURGE", "RANK: ARC",
                                             "RANK: STORM", "RANK: TEMPEST", "RANK: CYCLONE!" };

typedef struct { float dist, thick; uint16_t id; uint8_t lane, ring; } wall_t;
typedef struct { float angle, r, speed, swirl; uint8_t alpha; } vortex_t;
typedef struct { float x, y, vx, vy, life; uint8_t white, big; } spark_t;
typedef struct { float x0, y0, x1, y1, life; uint32_t seed; } dbolt_t;

#define MAX_WALLS  96
#define N_VORTEX   56
#define N_SPARKS   32
#define N_DBOLTS   8
#define TRAIL      16

#ifdef SP_HOST                  /* the test's player looks at these */
#define VIS
#else
#define VIS static
#endif
VIS wall_t zy_walls[MAX_WALLS];
VIS int zy_nwalls;
VIS float zy_angle;             /* the player's, in the turning world */
VIS bool zy_dead;
#define walls  zy_walls
#define nwalls zy_nwalls

static const cfg_t *cfg;
static int mode_i;
static uint16_t next_id;
static float elapsed, ambient, pal_t;
static float world, rot_dir, target_rot, flip_t;
static float trail[TRAIL];
static int trail_n;
static vortex_t vortex[N_VORTEX];
static spark_t sparks[N_SPARKS];
static dbolt_t dbolts[N_DBOLTS];
static float radar;
static float beat_acc, pulse, flash, shake_t, zap, dead_t, banner_t;
static int beat_step, rank, last_type;

static const float lead_scale[7] = { 220, 261.63f, 293.66f, 329.63f, 392.0f, 440, 523.25f };
static const uint8_t arp[16] = { 0, 2, 4, 5, 4, 2, 3, 1, 0, 4, 6, 5, 4, 3, 2, 1 };

static float norm_angle(float a)
{
    a = fmodf(a, SP_TAU);
    return a < 0 ? a + SP_TAU : a;
}

static int lane_of(float a) { return (int)(norm_angle(a) / SECTOR) % SIDES; }

static float hashf(uint32_t x) { return (float)(sp_hash(x) & 0xffff) / 32767.5f - 1.0f; }   /* -1 .. 1 */

static void new_vortex(vortex_t *v, bool edge)
{
    v->angle = sp_rndf() * SP_TAU;
    v->r = edge ? 460 + sp_rndf() * 140 : CENTER_R + 20 + sp_rndf() * 520;
    v->speed = 75 + sp_rndf() * 115;
    v->swirl = (0.45f + sp_rndf() * 0.85f) * (sp_rnd(2) ? 1.0f : -1.0f);
    v->alpha = (uint8_t)(64 + sp_rnd(140));
}

/* ---- the patterns: every one can be passed ---------------------------------- */
static void add_wall(int lane, float dist, float thick, bool ring)
{
    if (nwalls >= MAX_WALLS)
        return;
    wall_t *w = &walls[nwalls++];
    w->dist = dist;
    w->thick = thick;
    w->lane = (uint8_t)lane;
    w->ring = ring;
    w->id = next_id++;
}

static void spawn_ring(float dist, unsigned open, float thick)
{
    for (int lane = 0; lane < SIDES; lane++)
        if (!(open & (1u << lane)))
            add_wall(lane, dist, thick, true);
}

static float wall_speed(void)
{
    float s = cfg->wall_speed + elapsed * cfg->speed_ramp;
    return s > cfg->max_wall_speed ? cfg->max_wall_speed : s;
}

static float mix(float a, float b) { return a + (b - a) * cfg->tight; }
static float maxf(float a, float b) { return a > b ? a : b; }

static void spawn_pattern(float start)
{
    float dps = wall_speed() * SECTOR / cfg->player_speed;      /* distance per sector */
    int max_types = (mode_i == SP_NORMAL && elapsed < 12) ? 5 : 6;
    float t = cfg->tight;
    int type;
    do
        type = sp_rnd(max_types);
    while (type == last_type);
    last_type = type;

    int base = sp_rnd(SIDES);
    int dir = sp_rnd(2) ? 1 : -1;

    if (type == 0) {                                            /* spiral */
        int steps = (t >= 0.9f ? 4 : 3) + sp_rnd(3);
        float thick = roundf(mix(16, 18));
        float step = thick + maxf(mix(96, 68), dps * mix(2.35f, 1.8f));
        for (int i = 0; i < steps; i++)
            spawn_ring(start + (float)i * step, 1u << ((base + i * dir + SIDES * 10) % SIDES), thick);
    } else if (type == 1) {                                     /* alternating teeth */
        int waves = 3 + sp_rnd(2);
        float thick = roundf(mix(16, 20));
        float step = thick + maxf(mix(108, 82), dps * mix(2.45f, 2.0f));
        for (int i = 0; i < waves; i++)
            spawn_ring(start + (float)i * step, 0x15u << (i % 2), thick);
    } else if (type == 2) {                                     /* zigzag */
        int waves = 3 + (mode_i == SP_NORMAL ? 0 : 1);
        int jump = (mode_i == SP_NORMAL || sp_rndf() < mix(0.65f, 0.5f)) ? 1 : 2;
        float thick = roundf(mix(16, 20));
        float clear = maxf(jump == 1 ? mix(112, 86) : mix(165, 132),
                           (float)jump * dps * mix(2.4f, 1.9f) + mix(38, 26));
        float step = thick + clear;
        for (int i = 0; i < waves; i++) {
            int open = i % 2 == 0 ? base : (base + jump * dir + SIDES) % SIDES;
            spawn_ring(start + (float)i * step, 1u << open, thick);
        }
    } else if (type == 3) {                                     /* half flip */
        int waves = 3 + (t >= 0.9f ? sp_rnd(2) : 0);
        float thick = roundf(mix(18, 22));
        float step = thick + maxf(mix(130, 106), dps * mix(2.35f, 1.9f) + mix(40, 30));
        for (int i = 0; i < waves; i++) {
            int o = (base + (i % 2) * 3) % SIDES;
            spawn_ring(start + (float)i * step,
                       (1u << o) | (1u << ((o + 1) % SIDES)) | (1u << ((o + 2) % SIDES)), thick);
        }
    } else if (type == 4) {                                     /* twin opposing gaps */
        float thick = roundf(mix(16, 20));
        float step = thick + maxf(mix(102, 76), dps * mix(2.3f, 1.85f));
        for (int i = 0; i < 4; i++) {
            int a = (base + i * dir + SIDES * 10) % SIDES;
            spawn_ring(start + (float)i * step, (1u << a) | (1u << ((a + 3) % SIDES)), thick);
        }
    } else {                                                    /* tunnel squeeze */
        float thick = roundf(mix(16, 20));
        float tunnel = roundf(mix(48, 58));
        spawn_ring(start, 1u << base, thick);
        float ts = start + thick;
        add_wall((base - 1 + SIDES) % SIDES, ts, tunnel, false);
        add_wall((base + 1) % SIDES, ts, tunnel, false);
        int jump = (mode_i == SP_NORMAL || sp_rndf() < mix(0.65f, 0.5f)) ? 1 : 2;
        float clear = maxf(jump == 1 ? mix(120, 95) : mix(172, 145),
                           (float)jump * dps * mix(2.4f, 1.95f) + mix(44, 34));
        spawn_ring(ts + tunnel + clear, 1u << ((base + dir * jump + SIDES) % SIDES), thick);
    }
}

/* ---- sound ------------------------------------------------------------------ */
static void snd_step(int step)
{
    if (step % 4 == 0)
        sp_sweep(420, 140, 12);                                 /* the kick */
    if (step % 2 == 0)
        sp_tone((unsigned)(lead_scale[arp[step % 16]] * 2.0f), 20);
}

static void snd_gap(void)
{
    unsigned pm = mode_i == SP_EXTREME ? 132 : mode_i == SP_FAST ? 115 : 100;
    sp_noise(8);
    sp_sweep(1650 * pm / 100, 920 * pm / 100, 28);
}

/* ---- a new game ------------------------------------------------------------- */
static void start(int mode)
{
    mode_i = sp_clampi(mode, 0, 2);
    cfg = &cfgs[mode_i];
    elapsed = 0;
    ambient = 0;
    pal_t = 0;
    nwalls = 0;
    next_id = 1;
    zap = 0;
    for (int i = 0; i < N_SPARKS; i++) sparks[i].life = 0;
    for (int i = 0; i < N_DBOLTS; i++) dbolts[i].life = 0;
    for (int i = 0; i < N_VORTEX; i++) new_vortex(&vortex[i], false);
    trail_n = 0;
    zy_angle = SECTOR * 0.5f;
    world = 0;
    rot_dir = sp_rnd(2) ? 1.0f : -1.0f;
    target_rot = rot_dir;
    flip_t = 3.5f + sp_rndf() * 2.5f;
    beat_acc = 0;
    beat_step = 0;
    pulse = 0.8f;
    flash = 0.28f;
    shake_t = 0;
    rank = 0;
    last_type = -1;
    radar = 0;
    zy_dead = false;
    dead_t = 0;
    banner_t = 0;
    sp_tone(523, 40); sp_tone(659, 40); sp_tone(784, 40); sp_tone(1047, 70);
    spawn_pattern(SPAWN_R);
}

static void die(void)
{
    zy_dead = true;
    dead_t = 0;
    sp_sfx_die();
    flash = 0.78f;
    shake_t = 0.4f;
    float px = sp_cos(zy_angle) * PLAYER_R, py = sp_sin(zy_angle) * PLAYER_R;
    for (int i = 0; i < N_SPARKS; i++) {
        spark_t *p = &sparks[i];
        float a = sp_rndf() * SP_TAU, spd = 95 + sp_rndf() * 290;
        p->x = px;
        p->y = py;
        p->vx = sp_cos(a) * spd;
        p->vy = sp_sin(a) * spd;
        p->life = 0.45f + sp_rndf() * 0.45f;
        p->white = (i & 1) == 0;
        p->big = sp_rnd(3) == 0;
    }
    for (int i = 0; i < N_DBOLTS; i++) {
        dbolt_t *b = &dbolts[i];
        float a = (float)i / N_DBOLTS * SP_TAU + (sp_rndf() - 0.5f) * 0.4f;
        float d = 65 + sp_rndf() * 95;
        b->x0 = px;
        b->y0 = py;
        b->x1 = px + sp_cos(a) * d;
        b->y1 = py + sp_sin(a) * d;
        b->life = 0.42f;
        b->seed = sp_rand();
    }
}

/* ---- one step of the game: false when a wall was hit ------------------------- */
static bool step(int move, float dt)
{
    elapsed += dt;

    int r = 0;
    for (int i = 0; i < 6; i++)
        if (elapsed >= (float)rank_time[i]) r = i;
    if (r > rank) {
        rank = r;
        flash = 0.5f;
        pulse = 1.0f;
        banner_t = 1.4f;
        sp_snd_flush();
        sp_tone(880, 50); sp_tone(1109, 50); sp_tone(1319, 50); sp_tone(1760, 90);
    }

    float interval = 60.0f / cfg->bpm / 4;
    beat_acc += dt;
    while (beat_acc >= interval) {
        beat_acc -= interval;
        snd_step(beat_step);
        if (beat_step % 4 == 0)
            pulse = 1.0f;
        beat_step++;
    }

    flip_t -= dt;
    if (flip_t <= 0) {
        target_rot = -target_rot;
        flip_t = cfg->flip_min + sp_rndf() * cfg->flip_range;
    }
    rot_dir += (target_rot - rot_dir) * sp_clampf(dt * cfg->rot_smooth, 0, 1);
    float rs = cfg->rot_speed + elapsed * cfg->rot_ramp;
    if (rs > cfg->max_rot_speed) rs = cfg->max_rot_speed;
    world = norm_angle(world + rot_dir * rs * dt);

    /* the player slides along the side of a wall instead of dying on it */
    float hr = cfg->hit_r;
    if (move) {
        int prev_lane = lane_of(zy_angle);
        float next = norm_angle(zy_angle + (float)move * cfg->player_speed * dt);
        int next_lane = lane_of(next);
        bool blocked = false;
        if (next_lane != prev_lane)
            for (int i = 0; i < nwalls; i++) {
                const wall_t *w = &walls[i];
                if (w->lane == next_lane && w->dist <= PLAYER_R + hr && w->dist + w->thick >= PLAYER_R - hr) {
                    blocked = true;
                    break;
                }
            }
        if (blocked)
            zy_angle = norm_angle(move > 0 ? (float)(prev_lane + 1) * SECTOR - 0.008f
                                           : (float)prev_lane * SECTOR + 0.008f);
        else
            zy_angle = next;
    }

    float ws = wall_speed();
    int lane = lane_of(zy_angle);
    bool hit = false, passed = false;
    float farthest = 0;
    for (int i = nwalls - 1; i >= 0; i--) {
        wall_t *w = &walls[i];
        float prev = w->dist;
        w->dist -= ws * dt;
        if (w->lane == lane && w->dist <= PLAYER_R + hr && w->dist + w->thick >= PLAYER_R - hr)
            hit = true;
        if (w->ring && prev >= PLAYER_R && w->dist < PLAYER_R)
            passed = true;
        if (w->dist + w->thick <= CENTER_R) {
            walls[i] = walls[--nwalls];
            continue;
        }
        if (w->dist + w->thick > farthest) farthest = w->dist + w->thick;
    }
    if (hit)
        return false;
    if (passed) {
        snd_gap();
        zap = 1.0f;
    }
    if (farthest < SPAWN_R) {
        float dps = ws * SECTOR / cfg->player_speed, t = cfg->tight;
        float spacing = maxf(cfg->pattern_gap, 3 * dps * (1.95f - 0.40f * t) + (50 - 15 * t));
        spawn_pattern(maxf(SPAWN_R, farthest + spacing));
    }
    return true;
}

static void update_vortex(float dt, float mult)
{
    radar = fmodf(radar - dt * 55 * mult + 90, 90);
    for (int i = 0; i < N_VORTEX; i++) {
        vortex_t *v = &vortex[i];
        float prox = 1 + maxf(0, (320 - v->r) / 180);
        v->r -= v->speed * mult * prox * dt;
        v->angle += v->swirl * (0.6f + prox * 0.55f) * dt;
        if (v->angle > SP_TAU) v->angle -= SP_TAU;
        if (v->angle < 0) v->angle += SP_TAU;
        if (v->r <= CENTER_R)
            new_vortex(v, true);
    }
}

static bool update(const sp_in_t *in, float dt)
{
    ambient += dt;
    pal_t += dt;
    pulse = maxf(0, pulse - dt * 4.5f);
    zap = maxf(0, zap - dt * 6.5f);
    flash = maxf(0, flash - dt * 2.4f);
    shake_t = maxf(0, shake_t - dt);
    banner_t = maxf(0, banner_t - dt);

    float drag = maxf(0, 1 - 3.1f * dt);
    for (int i = 0; i < N_SPARKS; i++) {
        spark_t *p = &sparks[i];
        if (p->life <= 0) continue;
        p->x += p->vx * dt;
        p->y += p->vy * dt;
        p->vx *= drag;
        p->vy *= drag;
        p->life -= dt;
    }
    for (int i = 0; i < N_DBOLTS; i++)
        if (dbolts[i].life > 0) dbolts[i].life -= dt;

    if (zy_dead) {                              /* let the discharge be seen, then end */
        world = norm_angle(world + dt * 0.35f);
        update_vortex(dt, 0.7f);
        dead_t += dt;
        return dead_t < 0.7f;
    }

    update_vortex(dt, 1.0f + sp_clampf(elapsed * 0.015f, 0, 1.1f));

    int move = in->dx;
    if (in->held & SP_B) move++;
    if (in->held & SP_A) move--;
    move = sp_clampi(move, -1, 1);

    /* small steps, so that a fast wall cannot jump over the player */
    int n = (int)(dt / 0.0171f) + 1;
    for (int i = 0; i < n; i++)
        if (!step(move, dt / (float)n)) {
            die();
            break;
        }

    if (trail_n == TRAIL) {
        for (int i = 1; i < TRAIL; i++) trail[i - 1] = trail[i];
        trail_n--;
    }
    trail[trail_n++] = zy_angle;
    return true;
}

/* ---- drawing ---------------------------------------------------------------- */
static float d_cx, d_cy, d_sx, d_sy;            /* centre and scale of this frame */
static float lane_x[SIDES + 1], lane_y[SIDES + 1];      /* the six rays, scaled */

static void pol(float ang, float r, int *x, int *y)     /* world polar -> screen */
{
    *x = (int)lroundf(d_cx + sp_cos(ang + world) * r * d_sx);
    *y = (int)lroundf(d_cy + sp_sin(ang + world) * r * d_sy);
}

static void w2s(float vx, float vy, int *x, int *y)     /* world x, y -> screen */
{
    float c = sp_cos(world), s = sp_sin(world);
    *x = (int)lroundf(d_cx + (vx * c - vy * s) * d_sx);
    *y = (int)lroundf(d_cy + (vx * s + vy * c) * d_sy);
}

static void corner(int lane, float r, int *x, int *y)
{
    *x = (int)lroundf(d_cx + lane_x[lane] * r);
    *y = (int)lroundf(d_cy + lane_y[lane] * r);
}

/* A jagged line of n pieces (n <= 8): bright core, and a halo when halo != 0.
 * Much cheaper than sp_bolt, which the many walls could not afford. */
static bool bolt_add;                           /* the core is added too: for bolts that fade */

static void zbolt(int x0, int y0, int x1, int y1, int n, float jag, uint32_t seed, px_t core, px_t halo)
{
    int16_t px[9], py[9];
    float dx = (float)(x1 - x0), dy = (float)(y1 - y0);
    float len = sqrtf(dx * dx + dy * dy);
    if (len < 2)
        return;
    if (len < 12 && n > 2) n = 2;
    float nx = -dy / len, ny = dx / len;
    px[0] = (int16_t)x0; py[0] = (int16_t)y0;
    px[n] = (int16_t)x1; py[n] = (int16_t)y1;
    for (int i = 1; i < n; i++) {
        uint32_t h = sp_hash(seed + (uint32_t)i * 7919u);
        float t = ((float)i + ((float)(h >> 20 & 255) / 255.0f - 0.5f) * 0.6f) / (float)n;     /* uneven pieces */
        float off = ((float)(h & 1023) / 511.5f - 1.0f) * jag;
        px[i] = (int16_t)lroundf((float)x0 + dx * t + nx * off);
        py[i] = (int16_t)lroundf((float)y0 + dy * t + ny * off);
    }
    if (halo)
        for (int i = 0; i < n; i++) {
            int ax = px[i + 1] - px[i], ay = py[i + 1] - py[i];
            if (ax < 0) ax = -ax;
            if (ay < 0) ay = -ay;
            int ox = ax >= ay ? 0 : 1, oy = 1 - ox;
            sp_line_add(px[i] - ox, py[i] - oy, px[i + 1] - ox, py[i + 1] - oy, halo);
            sp_line_add(px[i] + ox, py[i] + oy, px[i + 1] + ox, py[i + 1] + oy, halo);
        }
    for (int i = 0; i < n; i++)
        if (bolt_add) sp_line_add(px[i], py[i], px[i + 1], py[i + 1], core);
        else          sp_line(px[i], py[i], px[i + 1], py[i + 1], core);
}

static void ring_poly(float r, px_t c)          /* a circle of the tilted world */
{
    int x0, y0, x1, y1;
    pol(0, r, &x0, &y0);
    for (int i = 1; i <= 24; i++) {
        pol((float)i * (SP_TAU / 24), r, &x1, &y1);
        sp_line_add(x0, y0, x1, y1, c);
        x0 = x1;
        y0 = y1;
    }
}

static void draw_wall(const wall_t *w, px_t core, px_t halo, px_t fill)
{
    float r0 = maxf(CENTER_R, w->dist), r1 = maxf(CENTER_R, w->dist + w->thick);
    if (r1 <= r0 || r0 * d_sx > 232)
        return;
    int a = w->lane, b = w->lane + 1;
    int16_t q[8];
    int x, y;
    corner(a, r0, &x, &y); q[0] = (int16_t)x; q[1] = (int16_t)y;
    corner(b, r0, &x, &y); q[2] = (int16_t)x; q[3] = (int16_t)y;
    corner(b, r1, &x, &y); q[4] = (int16_t)x; q[5] = (int16_t)y;
    corner(a, r1, &x, &y); q[6] = (int16_t)x; q[7] = (int16_t)y;
    sp_poly_fill(q, 4, fill);

    /* every wall flickers at its own pace */
    float rate = cfg->flicker_hz * (0.68f + 0.64f * fabsf(hashf(w->id * 317u)));
    uint32_t seed = w->id * 9733u + (uint32_t)(ambient * rate + (float)w->id * 11.3f) * 3171u;

    /* the leading edge: this is where the wall hits */
    sp_line(q[0], q[1], q[2], q[3], sp_th.accent);
    sp_line_add(q[6], q[7], q[4], q[5], halo);

    float thick_px = (r1 - r0) * d_sx;
    float jag = sp_clampf(thick_px * 0.48f, 2.2f, 5.6f) * cfg->jitter_mult;
    if (jag > 9) jag = 9;
    float rm = (r0 + r1) * 0.5f;
    int mx0, my0, mx1, my1;
    corner(a, rm, &mx0, &my0);
    corner(b, rm, &mx1, &my1);
    zbolt(mx0, my0, mx1, my1, cfg->segs, jag, seed, core, halo);

    /* forks that come and go (FAST, EXTREME) */
    for (int k = 0; k < cfg->branches; k++) {
        uint32_t h = sp_hash(seed + (uint32_t)k * 917u);
        if ((h & 255) < 108)
            continue;
        float t = 0.15f + (float)(h >> 8 & 255) / 364.0f;
        float out = ((h >> 16 & 1) ? 1.0f : -1.0f) * (4 + (float)(h >> 17 & 15) * 0.6f) * (0.75f + cfg->tight * 0.5f);
        int bx = mx0 + (int)((float)(mx1 - mx0) * t), by = my0 + (int)((float)(my1 - my0) * t);
        float ux = (float)(q[6] - q[0]), uy = (float)(q[7] - q[1]);    /* outwards */
        float ul = sqrtf(ux * ux + uy * uy) + 0.01f;
        float side = hashf(h) * 0.8f;
        int ex = bx + (int)((ux / ul - uy / ul * side) * out), ey = by + (int)((uy / ul + ux / ul * side) * out);
        zbolt(bx, by, ex, ey, 2, 2, h, core, 0);
    }

    /* the long walls of a tunnel: a bolt on the far edge and one across */
    if (r1 - r0 > 28) {
        zbolt(q[6], q[7], q[4], q[5], cfg->segs, jag * 0.5f, seed + 222, core, halo);
        zbolt(q[0], q[1], q[4], q[5], cfg->segs, jag, seed + 555, sp_th.accent, 0);
        sp_line(q[0], q[1], q[6], q[7], sp_th.accent);
        sp_line(q[2], q[3], q[4], q[5], sp_th.accent);
    }

    sp_fill_add(mx0 - 1, my0 - 1, 2, 2, SP_WHITE);
    sp_fill_add(mx1 - 1, my1 - 1, 2, 2, SP_WHITE);
}

static void draw_orb(px_t orb, uint32_t tick)
{
    for (int i = 1; i < trail_n; i++) {
        float t = (float)i / (float)trail_n;
        int x0, y0, x1, y1;
        px_t c = sp_scale(orb, (int)(t * t * 190));
        pol(trail[i - 1], PLAYER_R, &x0, &y0);
        pol(trail[i], PLAYER_R, &x1, &y1);
        sp_line_add(x0, y0, x1, y1, c);
        if (t > 0.45f) {
            pol(trail[i - 1], PLAYER_R + 2.6f, &x0, &y0);
            pol(trail[i], PLAYER_R + 2.6f, &x1, &y1);
            sp_line_add(x0, y0, x1, y1, c);
            pol(trail[i - 1], PLAYER_R - 2.6f, &x0, &y0);
            pol(trail[i], PLAYER_R - 2.6f, &x1, &y1);
            sp_line_add(x0, y0, x1, y1, c);
        }
    }
    int px, py;
    pol(zy_angle, PLAYER_R, &px, &py);
    int gr = (int)((18 + pulse * 4 + zap * 9) * BASE_SC + 0.5f);
    sp_disc_add(px, py, gr, sp_scale(orb, 44));
    sp_disc_add(px, py, 5, sp_scale(orb, 80));

    bolt_add = true;
    if (zap > 0.04f)                            /* sparks fly off as a gap is taken */
        for (int s = 0; s < 2; s++) {
            float ang = zy_angle + (s ? -1.0f : 1.0f) * (SP_PI * 0.5f + hashf(tick * 93u + (uint32_t)s * 23u) * 0.55f);
            float l = 16 + zap * 14;
            int ex, ey;
            w2s(sp_cos(zy_angle) * PLAYER_R + sp_cos(ang) * l, sp_sin(zy_angle) * PLAYER_R + sp_sin(ang) * l, &ex, &ey);
            zbolt(px, py, ex, ey, 3, 3, tick * 171u + (uint32_t)s * 417u,
                  sp_scale(SP_WHITE, 60 + (int)(zap * 190)), sp_scale(sp_th.accent, (int)(zap * 200)));
        }
    bolt_add = false;
    sp_disc(px, py, 3, orb);
    sp_disc(px, py, 1, SP_WHITE);
}

static void draw(void)
{
    float pal = 0.5f - 0.5f * sp_cos(pal_t * 0.7f);
    px_t orb = sp_mix(cfg->orb_a, cfg->orb_b, (int)(pal * 256));
    uint32_t tick = (uint32_t)(ambient * cfg->flicker_hz);

    /* the stormy backdrop: lighter round the core */
    sp_clear(sp_th.bg);
    px_t lift = sp_scale(sp_th.bg2, 60);
    sp_disc_add(CX, CY, 116, lift);
    sp_disc_add(CX, CY, 82, lift);
    sp_disc_add(CX, CY, 48, lift);

    d_cx = CX;
    d_cy = CY;
    if (shake_t > 0) {
        float m = 7.0f * (shake_t / 0.4f);
        d_cx += (sp_rndf() * 2 - 1) * m;
        d_cy += (sp_rndf() * 2 - 1) * m;
    }
    float tilt = zy_dead ? 0.03f : fabsf(sp_sin(elapsed * 1.9f)) * 0.075f;
    d_sx = BASE_SC * (1 + pulse * 0.045f);
    d_sy = d_sx * (1 - tilt);
    for (int i = 0; i <= SIDES; i++) {
        lane_x[i] = sp_cos((float)i * SECTOR + world) * d_sx;
        lane_y[i] = sp_sin((float)i * SECTOR + world) * d_sy;
    }

    /* radar rings and the six rays */
    for (float r = CENTER_R + radar; r * d_sx < 190; r += 90) {
        float fade = 1 - r / 480;
        ring_poly(r, sp_scale(sp_th.accent, (int)((26 + pulse * 16) * fade)));
    }
    px_t ray = sp_scale(sp_th.accent, 40 + (int)(pulse * 18));
    for (int i = 0; i < SIDES; i++) {
        int x0, y0, x1, y1;
        corner(i, CENTER_R, &x0, &y0);
        corner(i, 480, &x1, &y1);
        sp_line_add(x0, y0, x1, y1, ray);
    }
    if (pulse > 0.55f && !zy_dead) {            /* on the beat a faint arc runs up one ray */
        int l = (int)(tick % SIDES), x0, y0, x1, y1;
        corner(l, CENTER_R, &x0, &y0);
        corner(l, 380, &x1, &y1);
        bolt_add = true;
        zbolt(x0, y0, x1, y1, 8, 6 * cfg->jitter_mult, tick * 137u,
              sp_scale(sp_th.accent, (int)((pulse - 0.55f) * 420)), 0);
        bolt_add = false;
    }

    /* sparks sucked into the vortex */
    for (int i = 0; i < N_VORTEX; i++) {
        const vortex_t *v = &vortex[i];
        if (v->r * d_sx > 215)
            continue;
        float edge = sp_clampf((v->r - CENTER_R) / 40, 0, 1);
        int a = (int)((float)v->alpha * edge);
        int x0, y0, x1, y1;
        pol(v->angle, v->r, &x0, &y0);
        pol(v->angle - v->swirl * 0.055f, v->r + 12, &x1, &y1);
        sp_line_add(x1, y1, x0, y0, sp_scale(sp_th.accent, a * 2 / 3));
        sp_px_add(x0, y0, sp_scale(sp_th.bright, a));
    }

    /* the walls */
    px_t core = sp_mix(sp_th.bright, SP_WHITE, 120);
    px_t halo = sp_scale(sp_th.accent, 130);
    px_t fill = sp_scale(sp_th.accent, 104);
    for (int i = 0; i < nwalls; i++)
        draw_wall(&walls[i], core, halo, fill);

    /* the orbit */
    ring_poly(PLAYER_R, sp_scale(orb, 50 + (int)(pulse * 30)));

    /* the core: a dark hexagon in crackling light */
    float hr = CENTER_R * (1 + pulse * 0.06f);
    int16_t hx[12];
    for (int i = 0; i < SIDES; i++) {
        int x, y;
        corner(i, hr, &x, &y);
        hx[2 * i] = (int16_t)x;
        hx[2 * i + 1] = (int16_t)y;
    }
    sp_poly_fill(hx, SIDES, sp_scale(sp_th.bg2, 150));
    for (int i = 0; i < SIDES; i++) {
        int j = (i + 1) % SIDES;
        uint32_t et = (uint32_t)(ambient * cfg->flicker_hz * (0.75f + 0.5f * fabsf(hashf((uint32_t)i * 93u))) + (float)i * 7.1f);
        zbolt(hx[2 * i], hx[2 * i + 1], hx[2 * j], hx[2 * j + 1], cfg->core_segs,
              cfg->core_jitter * BASE_SC, et * 191u + (uint32_t)i * 413u, core, halo);
    }
    for (int i = 0; i < SIDES; i++) {
        int x, y;
        corner(i, hr * 0.58f, &x, &y);
        hx[2 * i] = (int16_t)x;
        hx[2 * i + 1] = (int16_t)y;
    }
    sp_poly_add(hx, SIDES, sp_scale(orb, 120 + (int)(pulse * 100)));

    if (!zy_dead)
        draw_orb(orb, tick);

    /* the discharge of a crash */
    bolt_add = true;
    for (int i = 0; i < N_DBOLTS; i++) {
        const dbolt_t *b = &dbolts[i];
        if (b->life <= 0) continue;
        int a = (int)(b->life / 0.42f * 256), x0, y0, x1, y1;
        w2s(b->x0, b->y0, &x0, &y0);
        w2s(b->x1, b->y1, &x1, &y1);
        zbolt(x0, y0, x1, y1, 6, 7, b->seed + tick * 7u, sp_scale(core, a), sp_scale(sp_th.accent, a * 2 / 3));
    }
    bolt_add = false;
    for (int i = 0; i < N_SPARKS; i++) {
        const spark_t *p = &sparks[i];
        if (p->life <= 0) continue;
        int a = sp_clampi((int)(p->life / 0.9f * 256), 0, 256), x, y;
        w2s(p->x, p->y, &x, &y);
        px_t c = sp_scale(p->white ? SP_WHITE : sp_th.accent, a);
        if (p->big) sp_fill_add(x - 1, y - 1, 3, 3, c);
        else        sp_fill_add(x, y, 2, 2, c);
    }

    if (flash > 0.02f) {
        int f = (int)(flash * 200);
        sp_fill_add(0, 0, SP_W, SP_H, RGB(f, f, f));
    }

    /* the page's two boxes: mode and rank, time */
    int cs = (int)(elapsed * 100);
    sp_hud(18, 14, 84, mode_names[mode_i], rank_name[rank]);
    sp_hud(108, 14, 64, "TIME", sp_fmt("%d.%02d", cs / 100, cs % 100));

    if (banner_t > 0)
        sp_banner(CX, 50, rank_msg[rank], SP_WHITE);
    else if (elapsed < 2.4f && !zy_dead)
        sp_banner(CX, 236, "<  HOLD LEFT / RIGHT  >", SP_TEXT);
}

static int32_t score(void) { return (int32_t)(elapsed * 100); }

static const char *verdict(void) { return rank_verdict[rank]; }

/* ---- the card in the launcher: rings closing in on a small core -------------- */
static int icon_gap(int n) { return (int)(sp_hash((uint32_t)n * 2654435761u) % SIDES); }

static void icon(int cx, int cy, float t)
{
    const float spacing = 17, inner = 11, outer = 46, orbit = 15;
    float rot = t * 0.6f;
    float prog = t * 15;                        /* how far the rings have come */
    int n0 = (int)(prog / spacing);
    float ph = prog - (float)n0 * spacing;
    float ux[SIDES + 1], uy[SIDES + 1];
    for (int i = 0; i <= SIDES; i++) {
        ux[i] = sp_cos((float)i * SECTOR + rot);
        uy[i] = sp_sin((float)i * SECTOR + rot);
    }
    px_t fill = sp_scale(sp_th.accent, 80);
    for (int k = 0; k < 3; k++) {
        float r0 = orbit + (float)k * spacing + (spacing - ph) - 6, r1 = r0 + 4;
        if (r1 > outer) r1 = outer;
        if (r0 < inner) r0 = inner;
        if (r1 <= r0) continue;
        int gap = icon_gap(n0 + k);
        for (int l = 0; l < SIDES; l++) {
            if (l == gap) continue;
            int16_t q[8] = {
                (int16_t)(cx + (int)(ux[l] * r0)), (int16_t)(cy + (int)(uy[l] * r0)),
                (int16_t)(cx + (int)(ux[l + 1] * r0)), (int16_t)(cy + (int)(uy[l + 1] * r0)),
                (int16_t)(cx + (int)(ux[l + 1] * r1)), (int16_t)(cy + (int)(uy[l + 1] * r1)),
                (int16_t)(cx + (int)(ux[l] * r1)), (int16_t)(cy + (int)(uy[l] * r1)),
            };
            sp_poly_fill(q, 4, fill);
            sp_line(q[0], q[1], q[2], q[3], sp_th.bright);
            sp_line_add(q[6], q[7], q[4], q[5], sp_th.accent);
        }
    }
    int16_t hx[12];
    for (int i = 0; i < SIDES; i++) {
        hx[2 * i] = (int16_t)(cx + (int)(ux[i] * inner));
        hx[2 * i + 1] = (int16_t)(cy + (int)(uy[i] * inner));
    }
    sp_poly_fill(hx, SIDES, sp_th.bg2);
    sp_glow_poly(hx, SIDES, sp_th.accent);

    /* the orb goes from the gap just passed to the one that comes next */
    float a0 = ((float)icon_gap(n0 - 1) + 0.5f) * SECTOR, a1 = ((float)icon_gap(n0) + 0.5f) * SECTOR;
    float d = a1 - a0;
    if (d > SP_PI) d -= SP_TAU;
    if (d < -SP_PI) d += SP_TAU;
    float f = sp_clampf(ph / spacing * 1.8f, 0, 1);
    f = f * f * (3 - 2 * f);
    float oa = a0 + d * f + rot;
    sp_glow_dot(cx + (int)(sp_cos(oa) * orbit), cy + (int)(sp_sin(oa) * orbit), 1, SP_GOLD);
}

const sp_game_t game_zyklo = {
    .name = "ZYKLO", .sub = "HEXAGON DODGER",
    .help = { "STICK LEFT/RIGHT: ORBIT", "A / B: LEFT / RIGHT AS WELL", "SLIP THROUGH THE GAPS" },
    .unit = "s", .decimals = 2,
    .start = start, .update = update, .draw = draw, .score = score,
    .verdict = verdict, .icon = icon,
};
