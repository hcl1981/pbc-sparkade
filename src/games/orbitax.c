/* orbitax.c -- ORBITAX: POLAR LABYRINTH.
 *
 * A maze of rings around a core. The whole maze zooms out without end, so
 * every ring shrinks into the core; the player draws a path outward through
 * the gaps and must not be swallowed. Score: rings cleared.
 *
 * Ring k lies between the radii r(k) and r(k+1), r(k) = R_CORE * RATIO^(k - zoom).
 * Each ring has 12 sectors: `arc` bit c = the outer wall of sector c is open,
 * `spoke` bit c = the wall between sector c and c+1 is open.
 */
#include <math.h>
#include "../sp.h"

#define SECTORS      12
#define SECTOR_ANGLE (SP_TAU / SECTORS)
#define SC           0.5f                   /* page pixels (520 wide) -> ours */
#define R_CORE       (36.0f * SC)
#define RATIO        1.29f
#define LN_RATIO     0.2546422f
#define MAX_VISIBLE  11
#define MAX_LEAD     6.2f
#define CX           (SP_W / 2)
#define CY           162
#define MAX_R        205.0f                 /* centre to the farthest corner */

#define RING_N  32                          /* rings kept (a window that moves outward) */
#define PATH_N  1024
#define PART_N  72
#define SPARK_N 48

typedef struct {
    float base_zoom, max_zoom, ramp;        /* rings per second */
    float ring_ramp;                        /* more of it per ring cleared */
    float speed;                            /* pixels per second, grows with the zoom */
    float rot;                              /* radians per second */
    float extra_open;
    float bpm;
    int depth;                              /* 2^depth pieces per wall at full size */
    float jitter, flicker;
    uint8_t path[3];
} cfg_t;

static const cfg_t cfgs[3] = {
    { 0.62f, 3.6f, 0.032f, 0.018f, 310 * SC, 0.06f, 0.24f, 128, 2, 3.4f * SC, 14, { 255, 209, 102 } },
    { 0.86f, 4.2f, 0.046f, 0.024f, 360 * SC, 0.22f, 0.16f, 142, 3, 4.8f * SC, 22, {  56, 242, 255 } },
    { 1.12f, 5.0f, 0.062f, 0.032f, 410 * SC, 0.36f, 0.10f, 156, 3, 6.2f * SC, 32, {   0, 245, 212 } },
};

typedef struct { uint16_t spoke, arc; } ring_t;
typedef struct { float ring, angle; } ppt_t;
typedef struct { float x, y, vx, vy, life, max_life; px_t color; uint8_t size; } part_t;
typedef struct { float ring, angle, swirl; uint8_t size, alpha; } spark_t;

typedef struct {
    ring_t rings[RING_N];
    ppt_t path[PATH_N];
    part_t parts[PART_N];
    spark_t sparks[SPARK_N];
} mem_t;

static mem_t *m;
static const cfg_t *cfg;
static int mode_now;
static int gen_upto;
static uint16_t last_gates;
static int path_head, path_len;
static float elapsed, ambient, zoom, world, rot_flip;
static int rot_dir;
static float speed_mult;                   /* the zoom rate over the mode's first one */
static int next_speed, banner_speed;        /* in tenths: the next "SPEED UP!", the one shown */
static float p_ring, p_angle;
static int max_ring;
static float beat_acc, pulse, orb_zap, flash, shake, scrape_t, banner_t, dead_t;
static int beat_step, banner_ring;
static bool dead;
static px_t col_path;

/* ---- small helpers ---------------------------------------------------------- */
static float norm_angle(float a)
{
    a = fmodf(a, SP_TAU);
    if (a < 0) a += SP_TAU;
    if (a >= SP_TAU) a = 0;
    return a;
}

static float hash_signed(uint32_t n)        /* -1 .. 1 */
{
    return (float)(sp_hash(n) & 0xffff) * (1.0f / 32767.5f) - 1.0f;
}

static float ring_r(float ring)             /* radius on the screen */
{
    return R_CORE * expf((ring - zoom) * LN_RATIO);
}

/* ---- the maze: every corridor of a ring has a gate outward ------------------ */
static ring_t *ring_at(int k) { return &m->rings[k & (RING_N - 1)]; }

static void gen_next(void)
{
    int k = ++gen_upto;
    ring_t *r = ring_at(k);
    r->spoke = 0x0fff;
    r->arc = 0;
    if (k < 2) {                            /* the opening rings: no spokes, four gates */
        r->arc = 0x0249;
        return;
    }
    int count = 3 + sp_rnd(3), n = 0;
    int offset = sp_rnd(SECTORS);
    int walls[5];
    for (int i = 0; i < count; i++) {
        int pos = (offset + i * SECTORS / count + sp_rnd(2)) % SECTORS;
        if (r->spoke & (1u << pos)) {
            r->spoke &= (uint16_t)~(1u << pos);
            walls[n++] = pos;
        }
    }
    for (int i = 1; i < n; i++)             /* sort */
        for (int j = i; j > 0 && walls[j - 1] > walls[j]; j--) {
            int t = walls[j]; walls[j] = walls[j - 1]; walls[j - 1] = t;
        }
    uint16_t gates = 0;
    for (int i = 0; i < n; i++) {
        int end = walls[(i + 1) % n];
        int cells[SECTORS], nc = 0, pool[SECTORS], np = 0;
        for (int cur = (walls[i] + 1) % SECTORS; nc < SECTORS; cur = (cur + 1) % SECTORS) {
            cells[nc++] = cur;
            if (cur == end)
                break;
        }
        /* rather not right above a gate of the ring below: the player has to steer */
        for (int j = 0; j < nc; j++)
            if (!(last_gates & (1u << cells[j])))
                pool[np++] = cells[j];
        int g1 = np ? pool[sp_rnd(np)] : cells[sp_rnd(nc)];
        gates |= (uint16_t)(1u << g1);
        if (nc >= 4 && sp_rndf() < cfg->extra_open + 0.12f) {
            np = 0;
            for (int j = 0; j < nc; j++)
                if (cells[j] != g1)
                    pool[np++] = cells[j];
            gates |= (uint16_t)(1u << pool[sp_rnd(np)]);
        }
    }
    r->arc = gates;
    last_gates = gates;
}

static void ensure_ring(int k)
{
    while (gen_upto < k)
        gen_next();
}

/* ---- particles -------------------------------------------------------------- */
static void spawn(float x, float y, float spd, float life, float max_life, int size, px_t c)
{
    for (int i = 0; i < PART_N; i++) {
        part_t *p = &m->parts[i];
        if (p->life > 0)
            continue;
        float a = sp_rndf() * SP_TAU;
        p->x = x; p->y = y;
        p->vx = sp_cos(a) * spd; p->vy = sp_sin(a) * spd;
        p->life = life; p->max_life = max_life;
        p->size = (uint8_t)size; p->color = c;
        return;
    }
}

static void player_xy(float *x, float *y)
{
    float r = ring_r(p_ring), a = p_angle + world;
    *x = CX + sp_cos(a) * r;
    *y = CY + sp_sin(a) * r;
}

static void wall_spark(void)
{
    if (scrape_t <= 0) {
        scrape_t = 0.09f;
        sp_noise(10);
    }
    float x, y;
    player_xy(&x, &y);
    for (int i = 0; i < 3; i++)
        spawn(x, y, sp_rnd_range(40, 130) * SC, sp_rnd_range(0.18f, 0.32f), 0.32f, 1, SP_WHITE);
}

/* ---- moving in the maze: as the page does it, with its help at corners ------- */
static void move_sub(float d_ring, float d_angle)
{
    const float r_pad = 0.18f, a_pad = 0.12f;
    int k = (int)floorf(p_ring);
    if (k < 0) k = 0;
    float na = p_angle / SECTOR_ANGLE;
    int c = (int)na % SECTORS;
    float u = na - floorf(na);
    ensure_ring(k);
    const ring_t *rd = ring_at(k);
    bool scraped = false;

    if (d_angle != 0) {
        float next_u = u + d_angle / SECTOR_ANGLE;
        float frac = p_ring - (float)k;
        bool near_arc = frac < r_pad * 1.1f || frac > 1 - r_pad * 1.1f;
        if (next_u > 1 - a_pad || next_u < a_pad) {
            bool fwd = next_u > 1 - a_pad;
            int sp = fwd ? c : (c + SECTORS - 1) % SECTORS;
            bool open = rd->spoke >> sp & 1;
            if (open && !near_arc)
                p_angle = norm_angle(p_angle + d_angle);
            else if (open) {                /* towards the middle of the corridor */
                p_ring += ((float)k + 0.5f - p_ring) * 0.35f;
                p_angle = norm_angle(p_angle + d_angle * 0.5f);
            } else {
                p_angle = norm_angle(((float)c + (fwd ? 1 - a_pad : a_pad)) * SECTOR_ANGLE);
                scraped = true;
            }
        } else
            p_angle = norm_angle(p_angle + d_angle);
    }

    na = p_angle / SECTOR_ANGLE;
    c = (int)na % SECTORS;
    u = na - floorf(na);
    bool near_spoke = u < a_pad * 1.05f || u > 1 - a_pad * 1.05f;

    if (d_ring != 0) {
        float next = p_ring + d_ring;
        if (d_ring > 0 && next > (float)(k + 1) - r_pad) {
            bool open = rd->arc >> c & 1;
            if (open && !near_spoke)
                p_ring = next;
            else if (open) {                /* into the middle of the doorway */
                float target = ((float)c + 0.5f) * SECTOR_ANGLE;
                p_angle = norm_angle(p_angle + (target - p_angle) * 0.35f);
                float lim = (float)(k + 1) - r_pad * 0.5f;
                p_ring = next < lim ? next : lim;
            } else {                        /* slide towards a gate next door */
                int nc = (c + 1) % SECTORS, pc = (c + SECTORS - 1) % SECTORS;
                if (u > 0.65f && (rd->spoke >> c & 1) && (rd->arc >> nc & 1))
                    p_angle = norm_angle(p_angle + 0.045f);
                else if (u < 0.35f && (rd->spoke >> pc & 1) && (rd->arc >> pc & 1))
                    p_angle = norm_angle(p_angle - 0.045f);
                float lim = (float)(k + 1) - r_pad;
                if (p_ring > lim) p_ring = lim;
                scraped = true;
            }
        } else if (d_ring < 0 && next < (float)k + r_pad) {
            bool open = k > 0 && (ring_at(k - 1)->arc >> c & 1);
            if (open && !near_spoke)
                p_ring = next;
            else if (open) {
                float target = ((float)c + 0.5f) * SECTOR_ANGLE;
                p_angle = norm_angle(p_angle + (target - p_angle) * 0.35f);
                float lim = (float)k + r_pad * 0.5f;
                p_ring = next > lim ? next : lim;
            } else {
                float lim = (float)k + r_pad;
                if (p_ring < lim) p_ring = lim;
                scraped = true;
            }
        } else
            p_ring = next;
    }

    if (p_ring > zoom + MAX_LEAD)           /* the camera's ceiling */
        p_ring = zoom + MAX_LEAD;
    if (scraped && sp_rndf() < 0.25f)
        wall_spark();
}

/* ---- the path --------------------------------------------------------------- */
static ppt_t *path_at(int i) { return &m->path[(path_head + i) & (PATH_N - 1)]; }

static void path_push(float ring, float angle)
{
    if (path_len == PATH_N) {
        path_head = (path_head + 1) & (PATH_N - 1);
        path_len--;
    }
    ppt_t *p = path_at(path_len++);
    p->ring = ring;
    p->angle = angle;
}

/* ---- a game ----------------------------------------------------------------- */
static void start(int mode)
{
    mode_now = mode;
    cfg = &cfgs[mode];
    col_path = RGB(cfg->path[0], cfg->path[1], cfg->path[2]);
    m = sp_alloc(sizeof *m);
    if (!m)
        return;
    gen_upto = -1;
    last_gates = 0x0249;
    for (int k = 0; k <= 14; k++)
        ensure_ring(k);

    elapsed = ambient = 0;
    zoom = 0;
    world = -SP_PI * 0.5f;
    rot_dir = sp_rnd(2) ? 1 : -1;
    rot_flip = sp_rnd_range(5.0f, 8.0f);

    p_ring = 2.5f;
    p_angle = SECTOR_ANGLE * 0.5f;
    max_ring = 2;
    path_head = path_len = 0;
    path_push(0.5f, p_angle);
    path_push(1.5f, p_angle);
    path_push(p_ring, p_angle);

    beat_acc = 0; beat_step = 0;
    pulse = 0.8f; orb_zap = 0; flash = 0.28f; shake = 0; scrape_t = 0;
    banner_t = 1.6f; banner_ring = 0; banner_speed = 0;
    speed_mult = 1.0f; next_speed = 15;
    dead = false; dead_t = 0;

    for (int i = 0; i < SPARK_N; i++) {
        spark_t *s = &m->sparks[i];
        s->ring = sp_rndf() * 9;
        s->angle = sp_rndf() * SP_TAU;
        s->swirl = sp_rnd_range(0.2f, 0.7f) * (sp_rnd(2) ? 1.0f : -1.0f);
        s->size = (uint8_t)(1 + sp_rnd(3) / 2);
        s->alpha = (uint8_t)(50 + sp_rnd(100));
    }

    static const uint16_t hello[4] = { 523, 659, 784, 1047 };
    for (int i = 0; i < 4; i++)
        sp_tone(hello[i], 45);
}

static void swallowed(void)
{
    dead = true;
    dead_t = 0;
    sp_snd_flush();
    sp_noise(40);
    sp_sweep(600, 70, 420);
    flash = 0.72f;
    shake = 0.4f;
    float x, y;
    player_xy(&x, &y);
    for (int i = 0; i < 40; i++)
        spawn(x, y, sp_rnd_range(80, 340) * SC, sp_rnd_range(0.45f, 0.9f), 0.9f,
              1 + sp_rnd(3), i & 1 ? col_path : SP_WHITE);
}

static bool update(const sp_in_t *in, float dt)
{
    if (!m)
        return false;
    ambient += dt;
    pulse -= dt * 4.5f;       if (pulse < 0) pulse = 0;
    orb_zap -= dt * 6.5f;     if (orb_zap < 0) orb_zap = 0;
    flash -= dt * 2.2f;       if (flash < 0) flash = 0;
    shake -= dt;              if (shake < 0) shake = 0;
    if (scrape_t > 0) scrape_t -= dt;
    if (banner_t > 0) banner_t -= dt;

    float drag = expf(-3.7f * dt);          /* the page: * 0.94 per frame */
    for (int i = 0; i < PART_N; i++) {
        part_t *p = &m->parts[i];
        if (p->life <= 0)
            continue;
        p->x += p->vx * dt; p->y += p->vy * dt;
        p->vx *= drag; p->vy *= drag;
        p->life -= dt;
    }
    for (int i = 0; i < SPARK_N; i++) {
        spark_t *s = &m->sparks[i];
        s->angle = norm_angle(s->angle + s->swirl * dt);
        if (s->ring < zoom - 0.2f) {
            s->ring = zoom + 7.5f + sp_rndf() * 2.5f;
            s->angle = sp_rndf() * SP_TAU;
        }
    }

    if (dead) {                             /* the maze drifts on while the sparks fly */
        dead_t += dt;
        zoom += dt * 0.42f;
        world += dt * 0.14f;
        ensure_ring((int)zoom + MAX_VISIBLE + 2);
        return dead_t < 0.9f;
    }

    elapsed += dt;

    /* the zoom never stops gaining: with the time played and with every ring cleared */
    int cleared = max_ring > 2 ? max_ring - 2 : 0;
    float rate = cfg->base_zoom + elapsed * cfg->ramp + (float)cleared * cfg->ring_ramp;
    if (rate > cfg->max_zoom) rate = cfg->max_zoom;
    speed_mult = rate / cfg->base_zoom;
    if (speed_mult * 10.0f >= (float)next_speed) {
        static const uint16_t up[4] = { 880, 1109, 1319, 1760 };
        for (int i = 0; i < 4; i++)
            sp_tone(up[i], 55);
        if (flash < 0.22f) flash = 0.22f;
        banner_speed = next_speed;
        banner_ring = 0;
        banner_t = 1.4f;
        next_speed += 5;
    }

    /* the beat quickens with it */
    float quick = 1.0f + (speed_mult - 1.0f) * 0.28f;
    if (quick > 1.6f) quick = 1.6f;
    float step = 60.0f / (cfg->bpm * quick) / 4;
    beat_acc += dt;
    while (beat_acc >= step) {
        beat_acc -= step;
        if (beat_step % 4 == 0) {
            pulse = 1.0f;
            sp_sweep(240, 90, 16);          /* the kick of the page's beat */
        }
        beat_step++;
    }

    /* and faster still for a player far ahead */
    float lead = p_ring - zoom;
    if (lead > 4.4f) rate += (lead - 4.4f) * 0.34f;
    zoom += rate * dt;

    /* the world turns: on NORMAL from ring 6, with reversals on EXTREME and late on FAST */
    if (mode_now != SP_NORMAL || cleared >= 6) {
        if (mode_now == SP_EXTREME || (mode_now == SP_FAST && speed_mult >= 1.8f)) {
            rot_flip -= dt;
            if (rot_flip <= 0) {
                rot_dir = -rot_dir;
                float least = 4.8f - speed_mult * 0.5f;
                if (least < 2.6f) least = 2.6f;
                rot_flip = least + sp_rndf() * 2.5f;
            }
        }
        world += (float)rot_dir * cfg->rot * (1.0f + (speed_mult - 1.0f) * 0.55f) * dt;
        if (world > SP_TAU) world -= SP_TAU;
        if (world < -SP_TAU) world += SP_TAU;
    }

    ensure_ring((int)zoom + MAX_VISIBLE + 3);

    /* the joystick points on the screen, as the page's arrow keys */
    if (in->dx || in->dy) {
        float v = cfg->speed * (1.0f + (speed_mult - 1.0f) * 0.48f);  /* so the pen can keep up */
        if (in->dx && in->dy) v *= 0.70710678f;
        float vx = (float)in->dx * v, vy = (float)in->dy * v;
        float r = ring_r(p_ring);
        if (r < 18 * SC) r = 18 * SC;
        float a = p_angle + world, ca = sp_cos(a), sa = sp_sin(a);
        float d_ring = (vx * ca + vy * sa) * dt / (r * LN_RATIO);
        float d_angle = (-vx * sa + vy * ca) * dt / r;
        float s1 = fabsf(d_ring) / 0.07f, s2 = fabsf(d_angle) / (SECTOR_ANGLE * 0.08f);
        int steps = (int)ceilf(s1 > s2 ? s1 : s2);
        if (steps < 1) steps = 1;
        if (steps > 64) steps = 64;
        for (int s = 0; s < steps; s++)
            move_sub(d_ring / (float)steps, d_angle / (float)steps);
    }

    const ppt_t *last = path_at(path_len - 1);
    float da = fabsf(last->angle - p_angle);
    if (da > SP_PI) da = SP_TAU - da;
    if (fabsf(last->ring - p_ring) > 0.06f || da > 0.035f)
        path_push(p_ring, p_angle);
    while (path_len > 2 && path_at(0)->ring < zoom - 0.5f && path_at(1)->ring < zoom - 0.5f) {
        path_head = (path_head + 1) & (PATH_N - 1);
        path_len--;
    }

    int cur = (int)floorf(p_ring);
    if (cur > max_ring) {
        max_ring = cur;
        float mult = mode_now == SP_EXTREME ? 1.3f : mode_now == SP_FAST ? 1.14f : 1.0f;
        sp_sweep((unsigned)(1520 * mult), (unsigned)(880 * mult), 55);
        sp_noise(18);
        orb_zap = 1.0f;
        int shown = max_ring - 2;
        if (shown > 0 && shown % 10 == 0) {
            static const uint16_t up[4] = { 880, 1109, 1319, 1760 };
            for (int i = 0; i < 4; i++)
                sp_tone(up[i], 55);
            flash = 0.42f;
            banner_ring = shown;
            banner_speed = 0;
            banner_t = 1.4f;
        }
    }

    if (p_ring - zoom <= 0.16f)
        swallowed();
    return true;
}

/* ---- drawing ---------------------------------------------------------------- */
enum { ST_PLAIN, ST_HALO, ST_GLOW };

/* a line through n + 1 points */
static void strip(const float *x, const float *y, int n, px_t core, px_t halo, int style)
{
    for (int i = 0; i < n; i++) {
        int x0 = (int)x[i], y0 = (int)y[i], x1 = (int)x[i + 1], y1 = (int)y[i + 1];
        if ((x0 < -3 && x1 < -3) || (x0 > SP_W + 2 && x1 > SP_W + 2) ||
            (y0 < -3 && y1 < -3) || (y0 > SP_H + 2 && y1 > SP_H + 2))
            continue;
        if (style == ST_GLOW) {
            sp_glow_line(x0, y0, x1, y1, core);
            continue;
        }
        if (style == ST_HALO) {
            int dx = x1 > x0 ? x1 - x0 : x0 - x1, dy = y1 > y0 ? y1 - y0 : y0 - y1;
            if (dx >= dy) {
                sp_line_add(x0, y0 - 1, x1, y1 - 1, halo);
                sp_line_add(x0, y0 + 1, x1, y1 + 1, halo);
            } else {
                sp_line_add(x0 - 1, y0, x1 - 1, y1, halo);
                sp_line_add(x0 + 1, y0, x1 + 1, y1, halo);
            }
        }
        sp_line(x0, y0, x1, y1, core);
    }
}

/* A crackling wall from (a0, r0) to (a1, r1) around (cx, cy) in n pieces
 * (n <= 8): an arc when the radii are equal, a spoke when the angles are. */
static void wall(float cx, float cy, float a0, float r0, float a1, float r1, int n,
                 float jit, uint32_t seed, px_t core, px_t halo, int style)
{
    float x[9], y[9];
    bool arc = a0 != a1;
    for (int i = 0; i <= n; i++) {
        float t = (float)i / (float)n;
        float a = a0 + (a1 - a0) * t, r = r0 + (r1 - r0) * t;
        if (i && i < n) {
            float off = hash_signed(seed + (uint32_t)i * 7919u) * jit;
            if (arc) r += off;
            else a += off / r;
        }
        x[i] = cx + sp_cos(a) * r;
        y[i] = cy + sp_sin(a) * r;
    }
    strip(x, y, n, core, halo, style);
}

static void draw(void)
{
    sp_backdrop(0);
    if (!m) {
        sp_text_c(SP_F_M, SP_W / 2, 130, "NO MEMORY", SP_RED);
        return;
    }

    float cx = CX, cy = CY;
    if (shake > 0) {
        float mag = 12 * SC * (shake / 0.4f);
        cx += sp_rnd_range(-mag, mag);
        cy += sp_rnd_range(-mag, mag);
    }
    float ps = 1 + pulse * 0.02f;
    float core_r = R_CORE * ps;

    /* the sectors' guide lines */
    px_t guide = sp_scale(sp_th.accent, 22 + (int)(pulse * 10));
    for (int c = 0; c < SECTORS; c++) {
        float a = (float)c * SECTOR_ANGLE + world, ca = sp_cos(a), sa = sp_sin(a);
        sp_line_add((int)(cx + ca * core_r), (int)(cy + sa * core_r),
                    (int)(cx + ca * MAX_R), (int)(cy + sa * MAX_R), guide);
    }

    /* sparks drifting in the vortex */
    for (int i = 0; i < SPARK_N; i++) {
        const spark_t *s = &m->sparks[i];
        float r = ring_r(s->ring) * ps;
        if (r < R_CORE * 0.9f || r > MAX_R)
            continue;
        float a = s->angle + world;
        int x = (int)(cx + sp_cos(a) * r), y = (int)(cy + sp_sin(a) * r);
        px_t c = sp_scale(sp_th.bright, s->alpha);
        if (s->size > 1) sp_fill_add(x, y, 2, 2, c);
        else sp_px_add(x, y, c);
    }

    /* the rings */
    int zk = (int)floorf(zoom);
    int min_k = zk - 1 < 0 ? 0 : zk - 1;
    float r_in = ring_r((float)min_k) * ps;
    for (int k = min_k; k <= zk + MAX_VISIBLE && k <= gen_upto; k++, r_in *= RATIO) {
        float r_out = r_in * RATIO;
        if (r_out < R_CORE * 0.85f)
            continue;
        if (r_in > MAX_R)
            break;
        float outer = sp_clampf((1.15f - r_in / MAX_R) * 3.0f, 0, 1);
        float inner = sp_clampf((r_out - R_CORE * 0.85f) / (R_CORE * 0.6f), 0, 1);
        float alpha = outer * inner;
        if (alpha <= 0.02f)
            continue;
        const ring_t *rd = ring_at(k);
        float size = sp_clampf(r_out / (170 * SC), 0.45f, 1.25f);
        int depth = r_out < 75 * SC ? 1 : r_out < 130 * SC ? (cfg->depth < 2 ? cfg->depth : 2) : cfg->depth;
        int al = (int)(alpha * 256);
        /* thin and blue near the core, bright with a halo further out */
        px_t core = sp_scale(sp_mix(sp_th.accent, sp_th.bright, (int)(40 + 200 * (size - 0.45f))), al);
        px_t halo = sp_scale(sp_th.accent, (int)((50 + 80 * (size - 0.45f)) * alpha));
        int style = r_out < 30 * SC ? ST_PLAIN : ST_HALO;
        float jit = cfg->jitter * size;
        for (int c = 0; c < SECTORS; c++) {
            float a0 = (float)c * SECTOR_ANGLE + world, a1 = a0 + SECTOR_ANGLE;
            if (!(rd->arc >> c & 1)) {
                uint32_t id = (uint32_t)(k * 37 + c * 13);
                float rate = cfg->flicker * (0.72f + 0.55f * fabsf(hash_signed(id * 21u)));
                uint32_t tick = (uint32_t)(ambient * rate) + id;
                wall(cx, cy, a0, r_out, a1, r_out, 1 << depth, jit,
                     sp_hash(id * 193u + tick * 71u), core, halo, style);
            }
            if (!(rd->spoke >> c & 1)) {
                uint32_t id = (uint32_t)(k * 53 + c * 17 + 7);
                float rate = cfg->flicker * (0.72f + 0.55f * fabsf(hash_signed(id * 17u)));
                uint32_t tick = (uint32_t)(ambient * rate) + id;
                wall(cx, cy, a1, r_in, a1, r_out, depth > 1 ? 1 << (depth - 1) : 2, jit * 0.72f,
                     sp_hash(id * 231u + tick * 57u), core, halo, style);
            }
        }
    }

    /* the path drawn so far; it shrinks into the core with the maze */
    float px = 0, py = 0;
    if (!dead) {
        float lx = 0, ly = 0;
        for (int i = 0; i < path_len; i++) {
            const ppt_t *p = path_at(i);
            float r = ring_r(p->ring) * ps;
            if (r < R_CORE * 0.65f) r = R_CORE * 0.65f;
            float a = p->angle + world;
            float x = cx + sp_cos(a) * r, y = cy + sp_sin(a) * r;
            if (i == 0) { lx = x; ly = y; continue; }
            float dx = x - lx, dy = y - ly;
            if (dx * dx + dy * dy < 9.0f && i < path_len - 1)
                continue;
            sp_glow_line((int)lx, (int)ly, (int)x, (int)y, col_path);
            lx = x; ly = y;
        }
        px = lx; py = ly;
    }

    /* the core */
    bool danger = !dead && p_ring - zoom < 1.35f;
    px_t cc = danger ? RGB(255, 50, 80) : sp_th.accent;
    sp_disc_add((int)cx, (int)cy, (int)(core_r * 1.9f), sp_scale(cc, danger ? 44 : 30));
    sp_disc_add((int)cx, (int)cy, (int)(core_r * 1.4f), sp_scale(cc, danger ? 60 : 40));
    sp_disc((int)cx, (int)cy, (int)core_r, sp_scale(sp_th.bg, 200));
    uint32_t core_tick = (uint32_t)(ambient * cfg->flicker);
    for (int i = 0; i < 6; i++)
        wall(cx, cy, (float)i * (SP_TAU / 6) + world, core_r, (float)(i + 1) * (SP_TAU / 6) + world, core_r,
             4, 3.5f * SC, sp_hash(core_tick * 173u + (uint32_t)i * 31u), cc, 0, ST_GLOW);

    /* the player: a light at the tip of the path */
    if (!dead) {
        int glow_r = (int)((16 + pulse * 4 + orb_zap * 10) * SC);
        sp_disc_add((int)px, (int)py, glow_r, sp_scale(col_path, 40));
        if (orb_zap > 0.04f)                /* two small arcs on entering a new ring */
            for (int s = 0; s < 2; s++) {
                float a = p_angle + world + (s ? -1.0f : 1.0f) *
                          (SP_PI * 0.5f + hash_signed(core_tick * 7u + (uint32_t)s * 19u) * 0.5f);
                float len = (15 + orb_zap * 12) * SC;
                float x[4], y[4];
                float nx = -sp_sin(a), ny = sp_cos(a);
                for (int i = 0; i < 4; i++) {
                    float off = i ? hash_signed(core_tick * 13u + (uint32_t)(s * 29 + i)) * 3.0f : 0;
                    x[i] = px + sp_cos(a) * len * (float)i / 3 + nx * off;
                    y[i] = py + sp_sin(a) * len * (float)i / 3 + ny * off;
                }
                strip(x, y, 3, sp_scale(sp_th.bright, (int)(orb_zap * 256)),
                      sp_scale(sp_th.accent, (int)(orb_zap * 120)), ST_HALO);
            }
        sp_glow_dot((int)px, (int)py, 3, col_path);
        sp_disc((int)px, (int)py, 1, SP_WHITE);
    }

    for (int i = 0; i < PART_N; i++) {
        const part_t *p = &m->parts[i];
        if (p->life <= 0)
            continue;
        int t = (int)(p->life / p->max_life * 256);
        sp_fill_add((int)p->x, (int)p->y, p->size, p->size, sp_scale(p->color, t > 256 ? 256 : t));
    }

    if (flash > 0.02f)
        sp_fill_add(0, 0, SP_W, SP_H, sp_scale(RGB(240, 248, 255), (int)(flash * 256)));

    int shown = max_ring - 2;
    int cs = (int)(elapsed * 100);
    int tenths = (int)(speed_mult * 10.0f + 0.5f);
    sp_hud_row("RING", sp_fmt("%d", shown < 0 ? 0 : shown),
               "SPEED", sp_fmt("%d.%dX", tenths / 10, tenths % 10),
               "TIME", sp_fmt("%d.%02d", cs / 100, cs % 100));
    if (dead)
        return;
    if (banner_t > 0) {
        if (banner_speed)
            sp_banner(SP_W / 2, 50, sp_fmt("SPEED UP! %d.%dX", banner_speed / 10, banner_speed % 10),
                      RGB(255, 224, 102));
        else if (banner_ring)
            sp_banner(SP_W / 2, 50, sp_fmt("RING %d REACHED!", banner_ring), SP_WHITE);
        else
            sp_banner(SP_W / 2, 50, "DRAW OUTWARD", sp_th.bright);
    }
    if (danger && ((int)(ambient * 5) & 1 || p_ring - zoom > 0.8f))
        sp_banner(SP_W / 2, 248, "VORTEX CLOSING", SP_RED);
}

static int32_t score(void) { return max_ring > 2 ? max_ring - 2 : 0; }

static const char *verdict(void) { return "SWALLOWED"; }

/* the card in the launcher: a small maze that zooms out around its core */
static void icon(int cx, int cy, float t)
{
    float z = t * 0.42f, rot = t * 0.14f - SP_PI * 0.5f;
    int zk = (int)z;
    float r_in = 9.0f * expf(((float)zk - z) * LN_RATIO);
    float orb_r = 0;
    for (int k = zk; k < zk + 8; k++, r_in *= RATIO) {
        float r_out = r_in * RATIO;
        if (r_out > 46)
            break;
        int al = (int)(sp_clampf((46 - r_out) / 8, 0, 1) * sp_clampf((r_out - 9) / 3, 0, 1) * 256);
        px_t col = sp_scale(sp_mix(sp_th.accent, sp_th.bright, 90), al), h = sp_scale(sp_th.accent, al / 3);
        uint32_t bits = sp_hash((uint32_t)k * 2654435u + 99u);
        if (k == zk + 3) orb_r = (r_in + r_out) * 0.5f;
        for (int c = 0; c < SECTORS; c++, bits >>= 2) {
            float a0 = (float)c * SECTOR_ANGLE + rot, a1 = a0 + SECTOR_ANGLE;
            int x1 = cx + (int)(sp_cos(a1) * r_out), y1 = cy + (int)(sp_sin(a1) * r_out);
            if ((bits & 3) != 0) {
                int x0 = cx + (int)(sp_cos(a0) * r_out), y0 = cy + (int)(sp_sin(a0) * r_out);
                sp_line(x0, y0, x1, y1, col);
                if (r_out > 24) {
                    sp_line_add(x0, y0 + 1, x1, y1 + 1, h);
                    sp_line_add(x0 + 1, y0, x1 + 1, y1, h);
                }
            }
            if ((bits & 3) == 1 && (c & 1))
                sp_line(cx + (int)(sp_cos(a1) * r_in), cy + (int)(sp_sin(a1) * r_in), x1, y1, col);
        }
    }
    sp_disc_add(cx, cy, 14, sp_scale(sp_th.accent, 40));
    sp_disc(cx, cy, 9, sp_scale(sp_th.bg, 200));
    sp_glow_circle(cx, cy, 9, sp_th.accent);
    if (orb_r > 0) {
        float a = rot + SECTOR_ANGLE * 0.5f + sp_sin(t * 0.9f) * 1.4f;
        sp_glow_dot(cx + (int)(sp_cos(a) * orb_r), cy + (int)(sp_sin(a) * orb_r), 2, SP_GOLD);
    }
}

#ifdef SP_HOST
/* for the test that plays by itself */
void orbitax_peek(float *v, unsigned *spoke, unsigned *arc);
void orbitax_peek(float *v, unsigned *spoke, unsigned *arc)
{
    v[0] = p_ring; v[1] = p_angle; v[2] = world; v[3] = zoom; v[4] = dead ? 1.0f : 0.0f; v[5] = elapsed;
    int k = (int)floorf(p_ring);
    *spoke = m && k >= 0 && k <= gen_upto ? ring_at(k)->spoke : 0xfffu;
    *arc = m && k >= 0 && k <= gen_upto ? ring_at(k)->arc : 0u;
}
#endif

const sp_game_t game_orbitax = {
    .name = "ORBITAX", .sub = "POLAR LABYRINTH",
    .help = { "STICK: DRAW YOUR PATH", "OUT THROUGH THE GAPS", "DON'T GET SWALLOWED" },
    .unit = " RINGS", .decimals = 0,
    .start = start, .update = update, .draw = draw, .score = score,
    .verdict = verdict, .icon = icon,
};
