/* slingz.c -- SLINGZ: ARC GRAPPLE.
 *
 * Hold B: a lightning grapple latches onto the next arc anchor and the orb
 * swings on it; let go to fly. Below is the abyss, storm orbs drift in the
 * way, volts can be collected. The score is the distance in metres.
 *
 * All physics run in the original's world units (the canyon is 600 high);
 * only the drawing is scaled to the panel.
 */
#include <math.h>
#include <string.h>
#include "../sp.h"

/* ---- the world (units of the original) ---------------------------------- */
#define WORLD_H 600.0f
#define CEIL_Y  38.0f
#define FLOOR_Y (WORLD_H - 42.0f)

/* world -> screen: the ceiling at y = 47, the world's bottom at y = 280 */
#define SC      ((280.0f - 47.0f) / (WORLD_H - CEIL_Y))
#define Y0      (47.0f - CEIL_Y * SC)
#define VIEW_W  ((float)SP_W / SC)          /* about 579 world units */

typedef struct {
    float gravity, boost;
    float gap_min, gap_max;
    float haz_chance, haz_start;
    float max_dist;
    float bpm;
    int jag;                                /* of the grapple, in pixels */
    float flicker;                          /* Hz */
    float snd;                              /* pitch of the grapple */
    uint8_t danger[3], orb[3];
} cfg_t;

static const cfg_t cfgs[3] = {
    { 780, 290, 215, 280, 0.24f, 1100, 420, 132, 4, 16, 1.00f, { 255, 59, 92 },  { 255, 209, 102 } },
    { 960, 365, 235, 310, 0.42f, 800,  440, 146, 5, 24, 1.12f, { 255, 224, 102 }, { 56, 242, 255 } },
    { 1140, 430, 255, 340, 0.58f, 650, 460, 158, 6, 34, 1.25f, { 255, 42, 85 },  { 0, 245, 212 } },
};

#define N_ANCH  16
#define N_COIN  16
#define N_HAZ   16
#define N_PART  96
#define N_BOLT  8
#define N_SPARK 45
#define N_TRAIL 18

typedef struct { float x, y; int id; } anchor_t;
typedef struct { float x, y; bool taken; } coin_t;
typedef struct { float x, y, base, amp, freq, phase; } hazard_t;
typedef struct { float x, y, vx, vy, life, max; px_t col; uint8_t big; } part_t;
typedef struct { float x0, y0, x1, y1, life; uint32_t seed; } ibolt_t;
typedef struct { float x, y, vx; uint8_t big, alpha; } spark_t;

enum { PLAYING, DYING };

typedef struct {
    const cfg_t *cfg;
    px_t c_orb, c_danger;
    int state;
    float dead_t;
    const char *why;

    float cam, time;
    int dist, next_mile, volts;
    float beat_acc;
    int beat_step;
    float pulse, flash, shake;
    float tip_t, mile_t;
    int mile_shown;

    anchor_t anch[N_ANCH];
    int n_anch, next_id;
    coin_t coin[N_COIN];
    int n_coin;
    hazard_t haz[N_HAZ];
    int n_haz;
    float next_x;

    bool holding;
    /* the orb */
    float x, y, vx, vy;
    bool hooked;
    float ax, ay, rope;                     /* the anchor it hangs on */
    int aid;
    float trail[N_TRAIL][2];
    int n_trail;

    part_t part[N_PART];
    ibolt_t bolt[N_BOLT];
    spark_t spark[N_SPARK];
} game_t;

static game_t *G;
static int final_dist;
static const char *final_why;
#ifdef SP_HOST
static bool sim;                            /* the test looks ahead: no sound */
#define SND(code) do { if (!sim) { code; } } while (0)
#else
#define SND(code) do { code; } while (0)
#endif

/* ---- the endless canyon -------------------------------------------------- */
static void world_ahead(void)
{
    const cfg_t *c = G->cfg;
    float limit = G->cam + VIEW_W + 700.0f;
    while (G->next_x < limit) {
        float gap = sp_rnd_range(c->gap_min, c->gap_max);
        float ay = CEIL_Y + 62.0f + sp_rndf() * 185.0f;
        if (G->n_anch == N_ANCH) {
            memmove(G->anch, G->anch + 1, sizeof(anchor_t) * (N_ANCH - 1));
            G->n_anch--;
        }
        G->anch[G->n_anch++] = (anchor_t){ G->next_x, ay, G->next_id++ };

        /* a volt on the natural arc between two anchors */
        if (sp_rndf() < 0.55f) {
            float cy = ay + 110.0f + sp_rndf() * 120.0f;
            if (cy > FLOOR_Y - 85.0f) cy = FLOOR_Y - 85.0f;
            if (G->n_coin == N_COIN) {
                memmove(G->coin, G->coin + 1, sizeof(coin_t) * (N_COIN - 1));
                G->n_coin--;
            }
            G->coin[G->n_coin++] = (coin_t){ G->next_x + gap * (0.2f + sp_rndf() * 0.5f), cy, false };
        }

        /* a storm orb, after the safe beginning */
        if (G->next_x > c->haz_start && sp_rndf() < c->haz_chance) {
            float hy = sp_clampf(ay + 145.0f + sp_rndf() * 130.0f, CEIL_Y + 130.0f, FLOOR_Y - 75.0f);
            if (hy > FLOOR_Y - 75.0f) hy = FLOOR_Y - 75.0f;
            if (G->n_haz == N_HAZ) {
                memmove(G->haz, G->haz + 1, sizeof(hazard_t) * (N_HAZ - 1));
                G->n_haz--;
            }
            G->haz[G->n_haz++] = (hazard_t){ G->next_x + gap * 0.5f, hy, hy, 20.0f + sp_rndf() * 48.0f,
                                             1.6f + sp_rndf() * 1.8f, sp_rndf() * SP_TAU };
        }
        G->next_x += gap;
    }

    /* forget what lies far behind */
    float min_x = G->cam - 450.0f;
    int k = 0;
    while (k < G->n_anch && G->anch[k].x < min_x) k++;
    if (k) { memmove(G->anch, G->anch + k, sizeof(anchor_t) * (size_t)(G->n_anch - k)); G->n_anch -= k; }
    k = 0;
    while (k < G->n_coin && G->coin[k].x < min_x) k++;
    if (k) { memmove(G->coin, G->coin + k, sizeof(coin_t) * (size_t)(G->n_coin - k)); G->n_coin -= k; }
    k = 0;
    while (k < G->n_haz && G->haz[k].x < min_x) k++;
    if (k) { memmove(G->haz, G->haz + k, sizeof(hazard_t) * (size_t)(G->n_haz - k)); G->n_haz -= k; }
}

/* the anchor a grapple would take now, or -1 */
static int best_anchor(void)
{
    int best = -1;
    float best_score = 1e9f;
    for (int i = 0; i < G->n_anch; i++) {
        float dx = G->anch[i].x - G->x, dy = G->anch[i].y - G->y;
        float d = sqrtf(dx * dx + dy * dy);
        if (d > G->cfg->max_dist || dx < -55.0f)
            continue;
        /* prefer anchors ahead, not ones below */
        float s = d - (dx > 10.0f ? 95.0f : 0.0f) + (dy > 40.0f ? 110.0f : 0.0f);
        if (s < best_score) {
            best_score = s;
            best = i;
        }
    }
    return best;
}

static void sfx(void)
{
    if (G->mile_t < 1.1f)                   /* do not cut the milestone's jingle */
        SND(sp_snd_flush());
}

static void attach(void)
{
    int i = best_anchor();
    if (i < 0)
        return;
    G->hooked = true;
    G->ax = G->anch[i].x;
    G->ay = G->anch[i].y;
    G->aid = G->anch[i].id;
    float dx = G->x - G->ax, dy = G->y - G->ay;
    G->rope = sp_clampf(sqrtf(dx * dx + dy * dy), 70.0f, G->cfg->max_dist * 0.92f);
    sfx();
    SND(sp_sweep((unsigned)(175.0f * G->cfg->snd), (unsigned)(340.0f * G->cfg->snd), 60); sp_noise(8));
}

static void release(void)
{
    if (!G->hooked)
        return;
    G->hooked = false;
    /* a small lift when let go while swinging forward and up */
    if (G->vx > 120.0f && G->vy < 40.0f) {
        G->vy -= 55.0f;
        G->vx *= 1.04f;
    }
    sfx();
    SND(sp_sweep(840, 440, 50));
}

static void spawn(float x, float y, float vx, float vy, float life, float max, px_t col, bool big)
{
    part_t *best = &G->part[0];
    for (int i = 0; i < N_PART; i++) {
        if (G->part[i].life <= 0) { best = &G->part[i]; break; }
        if (G->part[i].life < best->life) best = &G->part[i];
    }
    *best = (part_t){ x, y, vx, vy, life, max, col, big };
}

static void die(const char *why)
{
    G->state = DYING;
    G->dead_t = 0;
    G->why = why;
    final_why = why;
    G->holding = false;
    G->hooked = false;
    SND(sp_snd_flush(); sp_noise(30); sp_sweep(680, 60, 400));
    G->flash = 0.72f;
    G->shake = 0.4f;
    for (int i = 0; i < 42; i++) {
        float a = sp_rndf() * SP_TAU, spd = 90.0f + sp_rndf() * 280.0f;
        spawn(G->x, G->y, sp_cos(a) * spd, sp_sin(a) * spd, 0.45f + sp_rndf() * 0.45f, 0.9f,
              i & 1 ? sp_th.accent : SP_WHITE, sp_rnd(2));
    }
    for (int k = 0; k < N_BOLT; k++) {
        float a = (float)k / N_BOLT * SP_TAU + sp_rndf() * 0.4f, d = 55.0f + sp_rndf() * 85.0f;
        G->bolt[k] = (ibolt_t){ G->x, G->y, G->x + sp_cos(a) * d, G->y + sp_sin(a) * d, 0.4f, sp_rand() };
    }
}

/* ---- start ------------------------------------------------------------------ */
static void start(int mode)
{
    G = sp_alloc(sizeof *G);
    final_dist = 0;
    final_why = NULL;
    if (!G)
        return;
    const cfg_t *c = G->cfg = &cfgs[mode];
    G->c_orb = RGB(c->orb[0], c->orb[1], c->orb[2]);
    G->c_danger = RGB(c->danger[0], c->danger[1], c->danger[2]);
    G->state = PLAYING;

    G->anch[0] = (anchor_t){ 260.0f, 155.0f, 0 };
    G->n_anch = 1;
    G->next_id = 1;
    G->next_x = 500.0f;

    G->x = 120.0f;
    G->y = 265.0f;
    G->vx = 320.0f;
    G->vy = -120.0f;
    G->trail[0][0] = G->x;
    G->trail[0][1] = G->y;
    G->n_trail = 1;

    G->next_mile = 250;
    G->pulse = 0.8f;
    G->flash = 0.25f;
    G->tip_t = 3.5f;

    for (int i = 0; i < N_SPARK; i++)
        G->spark[i] = (spark_t){ sp_rndf() * (VIEW_W + 100.0f), CEIL_Y + sp_rndf() * (FLOOR_Y - CEIL_Y),
                                 -25.0f - sp_rndf() * 55.0f, sp_rnd(3) == 0,
                                 (uint8_t)(28 + sp_rnd(64)) };
    world_ahead();
}

/* ---- one frame of time ------------------------------------------------------ */
static bool update(const sp_in_t *in, float dt)
{
    if (!G)
        return false;
    const cfg_t *c = G->cfg;

    G->time += dt;
    G->pulse = fmaxf(0, G->pulse - dt * 4.5f);
    G->flash = fmaxf(0, G->flash - dt * 2.2f);
    G->shake = fmaxf(0, G->shake - dt);
    G->tip_t = fmaxf(0, G->tip_t - dt);
    G->mile_t = fmaxf(0, G->mile_t - dt);

    for (int i = 0; i < N_SPARK; i++) {
        spark_t *s = &G->spark[i];
        s->x += s->vx * dt;
        if (s->x < 0) s->x += VIEW_W + 100.0f;
    }
    float damp = expf(-3.712f * dt);        /* 0.94 per 1/60 s */
    for (int i = 0; i < N_PART; i++) {
        part_t *p = &G->part[i];
        if (p->life <= 0)
            continue;
        p->x += p->vx * dt;
        p->y += p->vy * dt;
        p->vx *= damp;
        p->vy *= damp;
        p->life -= dt;
    }
    for (int i = 0; i < N_BOLT; i++)
        if (G->bolt[i].life > 0)
            G->bolt[i].life -= dt;

    if (G->state == DYING) {                /* let the burst play, then the frame's box */
        G->dead_t += dt;
        return G->dead_t < 0.7f;
    }

    /* the beat: only its pulse in the orb's glow */
    float step = 60.0f / c->bpm / 4.0f;
    G->beat_acc += dt;
    while (G->beat_acc >= step) {
        G->beat_acc -= step;
        if (G->beat_step % 4 == 0) G->pulse = 1.0f;
        G->beat_step++;
    }

    /* B held: grapple; held while flying: latch as soon as an anchor is in reach */
    if (in->pressed & SP_B)
        G->holding = true;
    if (!(in->held & SP_B)) {
        G->holding = false;
        release();
    }
    if (G->holding && !G->hooked)
        attach();

    G->vy += c->gravity * dt;

    /* the pendulum, with its push forward */
    if (G->hooked) {
        float dx = G->x - G->ax, dy = G->y - G->ay;
        float d = sqrtf(dx * dx + dy * dy);
        if (d < 1e-6f) d = 1.0f;

        /* reel in a little when hanging low over the abyss */
        if (G->y > FLOOR_Y - 120.0f && G->rope > 90.0f)
            G->rope -= 130.0f * dt;

        if (d >= G->rope) {
            float nx = dx / d, ny = dy / d;
            G->x = G->ax + nx * G->rope;
            G->y = G->ay + ny * G->rope;
            float radial = G->vx * nx + G->vy * ny;
            if (radial > 0) {
                G->vx -= radial * nx;
                G->vy -= radial * ny;
            }
            float tx = ny, ty = -nx;
            float fwd = tx >= 0 ? 1.0f : -1.0f;
            G->vx += tx * fwd * c->boost * dt;
            G->vy += ty * fwd * c->boost * dt;
        }
    }

    G->vx = sp_clampf(G->vx, 95.0f, 760.0f);
    G->x += G->vx * dt;
    G->y += G->vy * dt;

    /* the ceiling bounces */
    if (G->y < CEIL_Y + 12.0f) {
        G->y = CEIL_Y + 12.0f;
        G->vy = fabsf(G->vy) * 0.45f;
    }
    /* the abyss does not */
    if (G->y > FLOOR_Y - 8.0f) {
        G->y = FLOOR_Y - 8.0f;
        die("ABYSS ZAP");
        return true;
    }

    if (G->n_trail == N_TRAIL) {
        memmove(G->trail, G->trail + 1, sizeof G->trail[0] * (N_TRAIL - 1));
        G->n_trail--;
    }
    G->trail[G->n_trail][0] = G->x;
    G->trail[G->n_trail][1] = G->y;
    G->n_trail++;

    float target = G->x - VIEW_W * 0.28f;
    G->cam += (target - G->cam) * fminf(1.0f, dt * 8.0f);
    world_ahead();

    int m = (int)floorf((G->x - 120.0f) / 14.0f);
    if (m > G->dist) {
        G->dist = m;
        final_dist = m;
        if (G->dist >= G->next_mile) {
            SND(sp_snd_flush(); sp_tone(440, 55); sp_tone(554, 55); sp_tone(659, 55); sp_tone(880, 130));
            G->flash = 0.36f;
            G->mile_shown = G->next_mile;
            G->mile_t = 1.4f;
            G->next_mile += 250;
        }
    }

    for (int i = 0; i < G->n_coin; i++) {
        coin_t *k = &G->coin[i];
        if (k->taken)
            continue;
        float dx = G->x - k->x, dy = G->y - k->y;
        if (dx * dx + dy * dy < 28.0f * 28.0f) {
            k->taken = true;
            G->volts++;
            if (G->mile_t < 1.1f) SND(sp_tone(1175, 45); sp_tone(1760, 70));
            for (int j = 0; j < 14; j++) {
                float a = sp_rndf() * SP_TAU, spd = 60.0f + sp_rndf() * 140.0f;
                spawn(k->x, k->y, sp_cos(a) * spd, sp_sin(a) * spd, 0.35f, 0.35f, RGB(255, 224, 102), false);
            }
        }
    }

    for (int i = 0; i < G->n_haz; i++) {
        hazard_t *h = &G->haz[i];
        h->y = h->base + sp_sin(G->time * h->freq + h->phase) * h->amp;
        float dx = G->x - h->x, dy = G->y - h->y;
        if (dx * dx + dy * dy < 26.0f * 26.0f) {
            die("STORM HAZARD");
            return true;
        }
    }
    return true;
}

/* ---- drawing ---------------------------------------------------------------- */
static int shx, shy;                        /* the shake of this frame */

static inline int sx(float wx) { return (int)floorf((wx - G->cam) * SC + 0.5f) + shx; }
static inline int sy(float wy) { return (int)floorf(Y0 + wy * SC + 0.5f) + shy; }

/* the page's radial gradient as rows, without the frame's fixed grid: the
 * canyon's own lines scroll sideways */
static void background(void)
{
    for (int y = 0; y < SP_H; y += 4) {
        int d = y + 2 - SP_H / 2;
        if (d < 0) d = -d;
        int t = 256 - d * 256 / (SP_H / 2);
        sp_fill(0, y, SP_W, 4, sp_mix(sp_th.bg, sp_th.bg2, t * t >> 8));
    }
}

static void draw_anchor(const anchor_t *a, bool target, bool active)
{
    int x = sx(a->x), y = sy(a->y);
    if (target) {
        float rr = (22.0f + sp_sin(G->time * 8.0f) * 3.0f) * SC;
        if (active)
            sp_circle(x, y, (int)(rr + 0.5f), SP_WHITE);
        else {
            px_t c = sp_scale(G->c_orb, 166);
            for (int k = 0; k < 8; k++) {       /* dashed */
                float a0 = (float)k * (SP_TAU / 8), a1 = a0 + SP_TAU / 16;
                sp_line(x + (int)(sp_cos(a0) * rr), y + (int)(sp_sin(a0) * rr),
                        x + (int)(sp_cos(a1) * rr), y + (int)(sp_sin(a1) * rr), c);
            }
        }
    }
    sp_disc_add(x, y, 10, sp_scale(sp_th.accent, active ? 60 : 36));
    sp_disc_add(x, y, 7, sp_scale(sp_th.accent, active ? 70 : 40));
    int16_t p[12];
    float rot = G->time * (active ? 3.0f : 0.7f);
    for (int k = 0; k < 6; k++) {
        float ang = (float)k * (SP_TAU / 6) + rot;
        p[2 * k] = (int16_t)(x + (int)floorf(sp_cos(ang) * 5.2f + 0.5f));
        p[2 * k + 1] = (int16_t)(y + (int)floorf(sp_sin(ang) * 5.2f + 0.5f));
    }
    sp_poly_fill(p, 6, RGB(7, 16, 34));
    sp_poly_add(p, 6, sp_th.dim);
    sp_poly(p, 6, active ? SP_WHITE : sp_th.accent);
    sp_fill(x - 1, y - 1, 2, 2, SP_WHITE);
}

static void draw_world(void)
{
    const cfg_t *c = G->cfg;
    uint32_t tick = (uint32_t)(G->time * c->flicker);

    int target_id = -1;
    if (G->state == PLAYING) {
        if (G->hooked)
            target_id = G->aid;
        else {
            int i = best_anchor();
            if (i >= 0) target_id = G->anch[i].id;
        }
    }

    for (int i = 0; i < G->n_anch; i++) {
        const anchor_t *a = &G->anch[i];
        if (a->x < G->cam - 60.0f || a->x > G->cam + VIEW_W + 60.0f)
            continue;
        draw_anchor(a, a->id == target_id, G->hooked && a->id == G->aid);
    }

    /* volts */
    const px_t gold = RGB(255, 224, 102);
    for (int i = 0; i < G->n_coin; i++) {
        const coin_t *k = &G->coin[i];
        if (k->taken || k->x < G->cam - 40.0f || k->x > G->cam + VIEW_W + 40.0f)
            continue;
        int x = sx(k->x), y = sy(k->y + sp_sin(G->time * 5.0f + k->x) * 5.0f);
        sp_disc_add(x, y, 8, sp_scale(gold, 34));
        sp_disc_add(x, y, 5, sp_scale(gold, 60));
        sp_tri(x, y - 4, x + 3, y, x - 3, y, gold);
        sp_tri(x - 3, y, x + 3, y, x, y + 4, gold);
        sp_px(x, y, SP_WHITE);
    }

    /* storm orbs: ball lightning with four arms going round */
    for (int i = 0; i < G->n_haz; i++) {
        const hazard_t *h = &G->haz[i];
        if (h->x < G->cam - 50.0f || h->x > G->cam + VIEW_W + 50.0f)
            continue;
        int x = sx(h->x), y = sy(h->y);
        sp_disc_add(x, y, 13, sp_scale(G->c_danger, 36));
        sp_disc_add(x, y, 9, sp_scale(G->c_danger, 70));
        sp_disc(x, y, 5, G->c_danger);
        sp_disc(x, y, 2, SP_WHITE);
        px_t arm = sp_mix(G->c_danger, SP_WHITE, 110);
        for (int k = 0; k < 4; k++) {
            float ang = G->time * 8.0f + (float)k * (SP_TAU / 4) + h->phase;
            float ca = sp_cos(ang), sa = sp_sin(ang);
            uint32_t hs = sp_hash(tick * 13u + (uint32_t)(h->x) * 29u + (uint32_t)k * 7u);
            float off = ((float)(hs & 255) / 127.5f - 1.0f) * 2.5f;
            int mx = x + (int)(ca * 6.0f - sa * off), my = y + (int)(sa * 6.0f + ca * off);
            int ex = x + (int)(ca * 11.0f), ey = y + (int)(sa * 11.0f);
            sp_line(x + (int)(ca * 3.0f), y + (int)(sa * 3.0f), mx, my, arm);
            sp_line(mx, my, ex, ey, arm);
            sp_px_add(ex, ey, SP_WHITE);
        }
    }

    if (G->state == PLAYING) {
        int ox = sx(G->x), oy = sy(G->y);

        /* the grapple: accent body, bright core, a new shape `flicker` times a second */
        if (G->hooked) {
            int ax = sx(G->ax), ay = sy(G->ay);
            sp_bolt(ox, oy, ax, ay, c->jag, tick * 19u + 7u, sp_th.accent);
            sp_bolt(ox, oy, ax, ay, c->jag, tick * 19u + 7u, sp_th.bright);
        }

        /* the comet's tail */
        for (int i = 1; i < G->n_trail; i++) {
            float t = (float)i / (float)G->n_trail;
            px_t col = sp_scale(G->c_orb, (int)(t * t * 150.0f));
            int x0 = sx(G->trail[i - 1][0]), y0 = sy(G->trail[i - 1][1]);
            int x1 = sx(G->trail[i][0]), y1 = sy(G->trail[i][1]);
            int w = (int)(t * 14.0f * SC * 0.5f);       /* half width */
            for (int o = -w; o <= w; o++)
                sp_line_add(x0, y0 + o, x1, y1 + o, col);
        }

        int gr = 9 + (int)(G->pulse * 2.5f);
        sp_disc_add(ox, oy, gr, sp_scale(G->c_orb, 40));
        sp_disc_add(ox, oy, 7, sp_scale(G->c_orb, 70));
        sp_disc(ox, oy, 4, G->c_orb);
        sp_disc(ox, oy, 2, SP_WHITE);
    }

    for (int i = 0; i < N_BOLT; i++) {
        const ibolt_t *b = &G->bolt[i];
        if (b->life <= 0)
            continue;
        sp_bolt(sx(b->x0), sy(b->y0), sx(b->x1), sy(b->y1), 5, b->seed + tick * 7u,
                sp_scale(sp_th.bright, (int)(b->life / 0.4f * 256.0f)));
    }
    for (int i = 0; i < N_PART; i++) {
        const part_t *p = &G->part[i];
        if (p->life <= 0)
            continue;
        px_t col = sp_scale(p->col, sp_clampi((int)(p->life / p->max * 256.0f), 0, 256));
        int x = sx(p->x), y = sy(p->y);
        if (p->big)
            sp_fill_add(x - 1, y - 1, 3, 3, col);
        else
            sp_fill_add(x, y, 2, 2, col);
    }
}

static void draw(void)
{
    if (!G) {
        sp_backdrop(0);
        sp_banner(SP_W / 2, 130, "NO MEMORY", SP_RED);
        return;
    }
    const cfg_t *c = G->cfg;
    uint32_t tick = (uint32_t)(G->time * c->flicker);

    shx = shy = 0;
    if (G->shake > 0) {
        int m = (int)(6.0f * G->shake / 0.4f) + 1;
        shx = sp_rnd(2 * m + 1) - m;
        shy = sp_rnd(2 * m + 1) - m;
    }

    background();
    int cy = sy(CEIL_Y), fy = sy(FLOOR_Y);

    /* depth lines, moving at a third of the speed */
    float step = 120.0f * SC;
    float off = fmodf(G->cam * 0.35f * SC, step);
    for (float x = -off; x < (float)SP_W; x += step)
        sp_fill_add((int)x + shx, cy, 1, fy - cy, sp_th.faint);

    /* sparks in the air */
    for (int i = 0; i < N_SPARK; i++) {
        const spark_t *s = &G->spark[i];
        int x = (int)(s->x * SC) + shx, y = sy(s->y);
        px_t col = sp_scale(sp_th.bright, s->alpha);
        sp_px_add(x, y, col);
        if (s->big) sp_px_add(x + 1, y, col);
    }

    /* the ceiling's rail */
    sp_bolt(shx - 4, cy, SP_W / 2 + shx, cy, 2, tick * 11u, sp_th.accent);
    sp_bolt(SP_W / 2 + shx, cy, SP_W + 4 + shx, cy, 2, tick * 11u + 5u, sp_th.accent);

    /* the abyss: red rising from below, and its high-voltage line */
    const px_t red = RGB(255, 30, 70);
    for (int y = fy - 9; y < SP_H; y += 2) {
        float a = y < fy ? 0.25f * (float)(y - (fy - 9)) / 9.0f
                         : 0.25f + 0.30f * (float)(y - fy) / (float)(SP_H - fy);
        sp_fill_add(0, y, SP_W, 2, sp_scale(red, (int)(a * 256.0f)));
    }
    const px_t fl = RGB(255, 50, 85);
    uint32_t ft = tick * 17u;
    sp_bolt(shx - 4, fy, 80 + shx, fy, 3, ft, fl);
    sp_bolt(80 + shx, fy, 160 + shx, fy, 3, ft + 3u, fl);
    sp_bolt(160 + shx, fy, SP_W + 4 + shx, fy, 3, ft + 9u, fl);

    draw_world();

    if (G->flash > 0.008f)
        sp_fill_add(0, 0, SP_W, SP_H, sp_scale(RGB(235, 248, 255), (int)(G->flash * 256.0f)));

    sp_hud_row("DIST", sp_fmt("%dm", G->dist), "VOLTS", sp_fmt("%d", G->volts), NULL, NULL);

    if (G->mile_t > 0)
        sp_banner(SP_W / 2, 58, sp_fmt("%dm!", G->mile_shown), SP_GOLD);
    else if (G->tip_t > 0 && G->state == PLAYING)
        sp_banner(SP_W / 2, 58, "HOLD B TO GRAPPLE", sp_th.bright);
}

static int32_t score(void) { return final_dist; }
static const char *verdict(void) { return final_why; }

/* a small canyon: the orb swinging on its bolt */
static void icon(int cx, int cy, float t)
{
    px_t orb = SP_GOLD;
    uint32_t tick = (uint32_t)(t * 16.0f);
    sp_bolt(cx - 100, cy - 44, cx + 100, cy - 44, 2, tick * 11u, sp_th.accent);
    sp_fill_add(cx - 100, cy + 38, 200, 10, sp_scale(SP_RED, 70));
    sp_bolt(cx - 100, cy + 38, cx + 100, cy + 38, 3, tick * 17u, RGB(255, 50, 85));

    static const int8_t an[3][2] = { { -66, -18 }, { 0, -26 }, { 68, -14 } };
    for (int i = 0; i < 3; i++) {
        int x = cx + an[i][0], y = cy + an[i][1];
        sp_disc_add(x, y, 7, sp_scale(sp_th.accent, 50));
        sp_glow_circle(x, y, 4, i == 1 ? SP_WHITE : sp_th.accent);
        sp_px(x, y, SP_WHITE);
    }
    float ang = 1.05f * sp_sin(t * 2.6f);
    int ox = cx + (int)(sp_sin(ang) * 46.0f), oy = cy - 26 + (int)(sp_cos(ang) * 46.0f);
    sp_bolt(ox, oy, cx, cy - 26, 4, tick * 19u, sp_th.accent);
    sp_glow_dot(ox, oy, 4, orb);
    sp_disc(ox, oy, 2, SP_WHITE);

    int vy = cy + 6 + (int)(sp_sin(t * 5.0f) * 2.0f);
    sp_tri(cx + 62, vy - 4, cx + 65, vy, cx + 59, vy, SP_GOLD);
    sp_tri(cx + 59, vy, cx + 65, vy, cx + 62, vy + 4, SP_GOLD);
    sp_glow_dot(cx - 60, cy + 14, 3, SP_RED);
}

#ifdef SP_HOST
/* for the test's own player: orb x, y, vx, vy, hooked, anchor x, y, rope,
 * target (would-be anchor) valid, x, y, gravity, then the nearest hazard
 * ahead: valid, x, y */
void slingz_peek(float *v);
void slingz_peek(float *v)
{
    memset(v, 0, sizeof(float) * 16);
    if (!G || G->state != PLAYING)
        return;
    v[0] = G->x; v[1] = G->y; v[2] = G->vx; v[3] = G->vy;
    v[4] = G->hooked; v[5] = G->ax; v[6] = G->ay; v[7] = G->rope;
    int i = best_anchor();
    if (i >= 0) { v[8] = 1; v[9] = G->anch[i].x; v[10] = G->anch[i].y; }
    v[11] = G->cfg->gravity;
    for (int k = 0; k < G->n_haz; k++)
        if (G->haz[k].x > G->x - 40.0f) {
            v[12] = 1; v[13] = G->haz[k].x; v[14] = G->haz[k].y;
            break;
        }
    v[15] = 1;
}

/* Plays `frames` frames ahead on a copy: `first` are the buttons of the first
 * frame, policy() gives the rest. Returns the frames survived; *endx = how far. */
int slingz_sim(uint32_t prev, uint32_t first, uint32_t (*policy)(void), int frames, float *endx);
int slingz_sim(uint32_t prev, uint32_t first, uint32_t (*policy)(void), int frames, float *endx)
{
    static game_t keep;
    if (!G || G->state != PLAYING)
        return 0;
    keep = *G;
    int kd = final_dist;
    const char *kw = final_why;
    sim = true;
    int n = 0;
    for (; n < frames; n++) {
        uint32_t b = n ? policy() : first;
        sp_in_t in = { .held = b, .pressed = b & ~prev, .released = ~b & prev };
        prev = b;
        update(&in, 1.0f / 60);
        if (G->state != PLAYING)
            break;
    }
    *endx = G->x;
    sim = false;
    *G = keep;
    final_dist = kd;
    final_why = kw;
    return n;
}
#endif

const sp_game_t game_slingz = {
    .name = "SLINGZ", .sub = "ARC GRAPPLE",
    .help = { "HOLD B: GRAPPLE AND SWING", "LET GO: FLY", "MIND THE ABYSS AND STORMS" },
    .unit = "m", .decimals = 0,
    .start = start, .update = update, .draw = draw, .score = score,
    .verdict = verdict, .icon = icon,
};
