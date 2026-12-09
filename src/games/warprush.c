/* warprush.c -- WARPRUSH: 3D NEON TUNNEL.
 *
 * A twelve-sided tunnel rushes past; the stick rolls it, and the orb at the
 * bottom must slip through the gaps of rotating plasma barriers. Every
 * barrier passed is a gate; the speed climbs with the time survived.
 */
#include <math.h>
#include "../sp.h"

#define SIDES     12
#define SECTOR    (SP_TAU / SIDES)
#define Z_FAR     26.0f
#define Z_PLAYER  1.25f
#define RING_STEP 1.3f
#define NRING     20                /* ceil(Z_FAR / RING_STEP) */
#define FILL_Z    8.0f              /* nearer slices are chequered quads, farther ones discs */
#define FOCAL     134.0f            /* 0.56 * 240, as the page's 0.56 * min(w, h) */
#define CX        120
#define CY        158
#define R_IN      0.42f             /* inner radius of a barrier */
#define PAD_ANG   0.08f             /* forgiving angular margin */
#define MAXG      10
#define NPART     44
#define NSTREAK   36
#define DIE_TIME  0.8f

typedef struct {
    float base, max, ramp, roll, spacing, rot, curve;
    float bpm, jitter, flicker;
    uint16_t zap;                   /* pitch of the gate sound, percent */
    uint8_t wall_a[3], wall_b[3];
    px_t orb;
} cfg_t;

static const cfg_t CFG[3] = {
    { 8.5f, 16.5f, 0.14f, 3.9f, 6.4f, 0.35f, 0.011f, 136, 2.4f, 16, 100,
      { 10, 26, 52 }, { 6, 17, 36 }, RGB(255, 209, 102) },
    { 11.2f, 21.0f, 0.19f, 4.5f, 5.8f, 0.72f, 0.015f, 148, 3.4f, 24, 114,
      { 36, 10, 20 }, { 22, 6, 13 }, RGB(56, 242, 255) },
    { 14.0f, 26.0f, 0.24f, 5.1f, 5.3f, 1.15f, 0.019f, 160, 4.4f, 34, 130,
      { 28, 11, 52 }, { 17, 6, 34 }, RGB(0, 245, 212) },
};

/* the blocked arcs of the five kinds of barrier: start and span, radians */
typedef struct { uint8_t n; float a[3][2]; } kind_t;
static const kind_t KIND[5] = {
    { 1, { { 0, SP_PI } } },                                            /* half wall */
    { 1, { { 0, SP_TAU * 0.61f } } },                                   /* arch doorway */
    { 2, { { 0, SP_PI * 0.44f }, { SP_PI, SP_PI * 0.44f } } },          /* twin blades */
    { 3, { { 0, SP_TAU * 0.14f }, { SP_TAU / 3, SP_TAU * 0.14f },
           { SP_TAU * 2 / 3, SP_TAU * 0.14f } } },                      /* turbine */
    { 1, { { 0, SP_TAU * 0.69f } } },                                   /* narrow slit */
};

typedef struct { float z, ang, rot; uint16_t id; uint8_t kind, on, cleared; } gate_t;
typedef struct { float x, y, vx, vy, life; uint8_t size, white; } part_t;
typedef struct { float ang, z; } streak_t;

static const cfg_t *cfg;
static gate_t gates[MAXG];
static part_t parts[NPART];
static streak_t streaks[NSTREAK];
static int16_t pt[NRING + 2][SIDES][2];     /* the rings, projected */

static float elapsed, ambient, phase, roll, speed;
static float beat_acc, pulse, orb_zap, flash, shake, dying, banner_t, hint_t;
static int ring_base, beat_step, cleared, banner_n, mode_now;
static uint16_t next_id;
static bool dead;

/* set by draw() for proj() */
static float bend_x, bend_y;
static int off_x, off_y;

static float norm_ang(float a)
{
    a = fmodf(a, SP_TAU);
    return a < 0 ? a + SP_TAU : a;
}

static px_t scale_f(px_t c, float f)
{
    int t = (int)(f * 256.0f);
    return sp_scale(c, sp_clampi(t, 0, 256));
}

/* ---- the barriers ----------------------------------------------------------- */
static void spawn_gate(float z)
{
    for (int i = 0; i < MAXG; i++) {
        gate_t *g = &gates[i];
        if (g->on)
            continue;
        g->on = 1;
        g->cleared = 0;
        g->id = next_id++;
        g->z = z;
        g->kind = (uint8_t)sp_rnd(5);
        g->ang = sp_rndf() * SP_TAU;
        float dir = sp_rndf() < 0.5f ? 1.0f : -1.0f;
        float turn = sp_rndf() < 0.65f ? 1.0f : 0.0f;
        g->rot = turn * cfg->rot * (0.65f + sp_rndf() * 0.7f) * dir;
        return;
    }
}

static void start(int mode)
{
    mode_now = sp_clampi(mode, 0, 2);
    cfg = &CFG[mode_now];
    elapsed = 0;
    phase = 0;
    ring_base = 0;
    roll = 0;
    cleared = 0;
    beat_acc = 0;
    beat_step = 0;
    pulse = 0.8f;
    orb_zap = 0;
    flash = 0.28f;
    shake = 0;
    dying = 0;
    dead = false;
    banner_t = 0;
    banner_n = 0;
    hint_t = 2.8f;
    speed = cfg->base;
    next_id = 1;
    for (int i = 0; i < MAXG; i++)
        gates[i].on = 0;
    for (int i = 0; i < NPART; i++)
        parts[i].life = 0;
    for (int i = 0; i < NSTREAK; i++) {
        streaks[i].ang = sp_rndf() * SP_TAU;
        streaks[i].z = 1.5f + sp_rndf() * (Z_FAR - 2);
    }
    for (float z = 11; z <= Z_FAR + 6; z += cfg->spacing)
        spawn_gate(z);
}

static void crash(void)
{
    dead = true;
    dying = DIE_TIME;
    flash = 0.82f;
    shake = 0.42f;
    sp_snd_flush();
    sp_noise(40);
    sp_sweep(640, 72, 400);
    for (int i = 0; i < NPART; i++) {
        part_t *p = &parts[i];
        float a = sp_rndf() * SP_TAU, v = 60 + sp_rndf() * 190;
        p->x = CX;
        p->y = CY + 0.84f * FOCAL / Z_PLAYER;
        p->vx = sp_cos(a) * v;
        p->vy = sp_sin(a) * v;
        p->life = 0.45f + sp_rndf() * 0.45f;
        p->size = (uint8_t)(1 + sp_rnd(3));
        p->white = (uint8_t)(i & 1);
    }
}

static bool update(const sp_in_t *in, float dt)
{
    static const uint16_t bass[8] = { 220, 220, 262, 294, 220, 220, 330, 294 };

    ambient += dt;
    pulse = fmaxf(0, pulse - dt * 4.5f);
    orb_zap = fmaxf(0, orb_zap - dt * 6.5f);
    flash = fmaxf(0, flash - dt * 2.2f);
    shake = fmaxf(0, shake - dt);
    if (banner_t > 0) banner_t -= dt;
    if (hint_t > 0) hint_t -= dt;

    for (int i = 0; i < NPART; i++) {
        part_t *p = &parts[i];
        if (p->life <= 0)
            continue;
        p->x += p->vx * dt;
        p->y += p->vy * dt;
        float k = fmaxf(0, 1 - 3.7f * dt);      /* 0.94 per frame at 60 Hz */
        p->vx *= k;
        p->vy *= k;
        p->life -= dt;
    }

    speed = dead ? 5.5f : fminf(cfg->max, cfg->base + elapsed * cfg->ramp);
    phase += speed * dt;
    while (phase >= RING_STEP) {
        phase -= RING_STEP;
        ring_base++;
    }
    for (int i = 0; i < NSTREAK; i++) {
        streak_t *s = &streaks[i];
        s->z -= speed * 1.35f * dt;
        if (s->z < 0.8f) {
            s->z = Z_FAR;
            s->ang = sp_rndf() * SP_TAU;
        }
    }

    if (dead) {                             /* the wreck drifts on for a moment */
        roll = norm_ang(roll + dt * 0.25f);
        dying -= dt;
        return dying > 0;
    }

    elapsed += dt;

    /* the beat: a pulse of the rails, and a short bass note on the piezo */
    float step = 60.0f / cfg->bpm / 4;
    beat_acc += dt;
    while (beat_acc >= step) {
        beat_acc -= step;
        if (beat_step % 4 == 0) {
            pulse = 1.0f;
            sp_tone(bass[(beat_step / 4) % 8], 18);
        }
        beat_step++;
    }

    /* rolling: stick, or A = left and B = right */
    int dir = in->dx;
    if (!dir)
        dir = ((in->held & SP_B) ? 1 : 0) - ((in->held & SP_A) ? 1 : 0);
    roll = norm_ang(roll + (float)dir * cfg->roll * dt);

    /* the orb sits at the bottom: PI/2 on the screen */
    float me = norm_ang(SP_PI * 0.5f + roll);
    float farthest = 0;
    for (int i = 0; i < MAXG; i++) {
        gate_t *g = &gates[i];
        if (!g->on)
            continue;
        float prev = g->z;
        g->z -= speed * dt;
        g->ang = norm_ang(g->ang + g->rot * dt);
        if (g->z > farthest)
            farthest = g->z;

        if (!g->cleared && prev >= Z_PLAYER && g->z < Z_PLAYER) {
            const kind_t *k = &KIND[g->kind];
            bool hit = false;
            for (int a = 0; a < k->n; a++) {
                float rel = norm_ang(me - (g->ang + k->a[a][0]));
                if (rel > PAD_ANG && rel < k->a[a][1] - PAD_ANG) {
                    hit = true;
                    break;
                }
            }
            if (hit) {
                crash();
                return true;
            }
            g->cleared = 1;
            cleared++;
            orb_zap = 1.0f;
            unsigned m = cfg->zap;
            sp_sweep(780 * m / 100, 380 * m / 100, 60);
            if (cleared % 25 == 0) {
                sp_tone(440, 55); sp_tone(554, 55); sp_tone(659, 55); sp_tone(880, 110);
                flash = 0.4f;
                banner_t = 1.4f;
                banner_n = cleared;
            }
        }
        if (g->z < 0.25f)
            g->on = 0;
    }
    if (farthest < Z_FAR + 2) {
        float sp = cfg->spacing * (0.95f + speed / cfg->base * 0.16f);
        spawn_gate(fmaxf(Z_FAR, farthest + sp));
    }
    return true;
}

/* ---- drawing ---------------------------------------------------------------- */
/* a point of the tunnel: (c, s) = cosine and sine of its angle on the screen */
static void proj(float c, float s, float r, float z, int16_t *o)
{
    float cz = z < 0.18f ? 0.18f : z;
    float k = FOCAL / cz;
    float x = (float)(CX + off_x) + (c * r + bend_x * cz * cz) * k;
    float y = (float)(CY + off_y) + (s * r + bend_y * cz * cz) * k;
    o[0] = (int16_t)sp_clampf(x, -4000, 4000);
    o[1] = (int16_t)sp_clampf(y, -4000, 4000);
}

/* Any polygon, even-odd, added to the frame: the frame's sp_poly_fill is
 * convex only and replaces, and a barrier is a see-through ring sector. */
static void fill_add_poly(const int16_t *xy, int n, px_t c)
{
    int ymin = SP_H, ymax = -1;
    for (int i = 0; i < n; i++) {
        int y = xy[2 * i + 1];
        if (y < ymin) ymin = y;
        if (y > ymax) ymax = y;
    }
    if (ymin < 0) ymin = 0;
    if (ymax > SP_H) ymax = SP_H;
    for (int y = ymin; y < ymax; y++) {
        int xs[12], m = 0;
        for (int i = 0; i < n && m < 12; i++) {
            int j = i + 1 == n ? 0 : i + 1;
            int x0 = xy[2 * i], y0 = xy[2 * i + 1], x1 = xy[2 * j], y1 = xy[2 * j + 1];
            if (y0 > y1) { int t = x0; x0 = x1; x1 = t; t = y0; y0 = y1; y1 = t; }
            if (y < y0 || y >= y1)
                continue;
            int x = x0 + (x1 - x0) * (y - y0) / (y1 - y0);
            int k = m++;
            while (k > 0 && xs[k - 1] > x) { xs[k] = xs[k - 1]; k--; }
            xs[k] = x;
        }
        for (int k = 0; k + 1 < m; k += 2)
            if (xs[k + 1] > xs[k])
                sp_fill_add(xs[k], y, xs[k + 1] - xs[k], 1, c);
    }
}

/* the page's bolt of depth 2: four pieces; `glow` for the near ones */
static void bolt4(const int16_t *a, const int16_t *b, float jag, uint32_t seed, px_t c, bool glow)
{
    float dx = (float)(b[0] - a[0]), dy = (float)(b[1] - a[1]);
    float len = sqrtf(dx * dx + dy * dy);
    if (len < 1)
        return;
    if (len > 600)                          /* far off the screen: no detail */
        jag = 0;
    float nx = -dy / len, ny = dx / len;
    int px = a[0], py = a[1];
    for (int i = 1; i <= 4; i++) {
        float t = (float)i * 0.25f, off = 0;
        if (i < 4) {
            uint32_t h = sp_hash(seed + (uint32_t)i * 7919u);
            off = ((float)(h & 1023) / 511.5f - 1.0f) * jag;
        }
        int qx = (int)((float)a[0] + dx * t + nx * off);
        int qy = (int)((float)a[1] + dy * t + ny * off);
        if (glow)
            sp_glow_line(px, py, qx, qy, c);
        else
            sp_line_add(px, py, qx, qy, c);
        px = qx;
        py = qy;
    }
}

static void draw_gate(const gate_t *g, uint32_t tick)
{
    if (g->z < 0.35f || g->z > Z_FAR)
        return;
    float fog = sp_clampf(1 - g->z / Z_FAR, 0, 1);
    const kind_t *k = &KIND[g->kind];
    bool near = g->z < 7.0f;
    float per = g->z > 12 ? SP_TAU / 8 : g->z > 6 ? SP_TAU / 12 : SP_TAU / 18;
    px_t body = scale_f(sp_th.accent, 0.42f * fog);
    px_t edge = scale_f(sp_th.accent, 0.85f * fog);
    px_t core = near ? sp_mix(sp_th.accent, sp_th.bright, (int)(fog * 256)) : scale_f(sp_th.bright, fog);

    for (int a = 0; a < k->n; a++) {
        float a0 = g->ang + k->a[a][0] - roll, span = k->a[a][1];
        int segs = (int)ceilf(span / per);
        if (segs < 2) segs = 2;
        if (segs > 13) segs = 13;
        int16_t xy[2 * 2 * 14];
        int n = 2 * (segs + 1);
        for (int i = 0; i <= segs; i++) {
            float w = a0 + span * (float)i / (float)segs;
            float c = sp_cos(w), s = sp_sin(w);
            proj(c, s, 1.0f, g->z, &xy[2 * i]);
            proj(c, s, R_IN, g->z, &xy[2 * (n - 1 - i)]);
        }
        fill_add_poly(xy, n, body);
        for (int i = 0; i < segs; i++) {
            const int16_t *p = &xy[2 * i], *q = &xy[2 * (n - 2 - i)];
            sp_line_add(p[0], p[1], p[2], p[3], edge);
            sp_line_add(q[0], q[1], q[2], q[3], edge);
            if (near)                       /* the inner rim, twice as bright */
                sp_line_add(q[0], q[1], q[2], q[3], edge);
        }
        /* lightning along the two radial edges */
        if (fog > 0.18f) {
            uint32_t seed = (uint32_t)g->id * 31u + (uint32_t)a * 17u + tick * 11u;
            float jag = cfg->jitter * fog;
            bolt4(&xy[2 * (n - 1)], &xy[0], jag, seed, core, near);
            bolt4(&xy[2 * (segs + 1)], &xy[2 * segs], jag, seed + 7, core, near);
        }
    }
}

static void draw(void)
{
    uint32_t tick = (uint32_t)(ambient * cfg->flicker);
    const uint8_t *wa = cfg->wall_a, *wb = cfg->wall_b;

    bend_x = (sp_sin(ambient * 0.42f) + sp_sin(ambient * 0.19f) * 0.5f) * cfg->curve;
    bend_y = sp_cos(ambient * 0.31f) * cfg->curve * 0.8f;
    off_x = off_y = 0;
    if (shake > 0) {
        float m = 7.0f * shake / 0.42f;
        off_x = (int)sp_rnd_range(-m, m);
        off_y = (int)sp_rnd_range(-m, m);
    }

    sp_clear(sp_th.bg);

    /* the rings: boundary k lies at z = k * RING_STEP - phase */
    float cs[SIDES], sn[SIDES], fogk[NRING + 2];
    for (int s = 0; s < SIDES; s++) {
        cs[s] = sp_cos((float)s * SECTOR - roll);
        sn[s] = sp_sin((float)s * SECTOR - roll);
    }
    for (int k = 0; k <= NRING + 1; k++) {
        float z = fmaxf(0.4f, (float)k * RING_STEP - phase);
        fogk[k] = sp_clampf(1 - z / Z_FAR, 0, 1);
        for (int s = 0; s < SIDES; s++)
            proj(cs[s], sn[s], 1.0f, z, pt[k][s]);
    }

    /* walls. Near slices are chequered quads. A far slice is small: it is
     * painted as the disc inside its near ring, nearest first, so that each
     * farther one lies on top. */
    for (int r = 0; r <= NRING; r++) {
        float z = fmaxf(0.4f, (float)r * RING_STEP - phase);
        float fog = fogk[r];
        if (fog <= 0.01f)
            break;
        int sh = (int)((0.25f + fog * 0.95f) * 256.0f);
        if (z < FILL_Z) {
            for (int s = 0; s < SIDES; s++) {
                int s1 = s + 1 == SIDES ? 0 : s + 1;
                const uint8_t *w = ((s + ring_base + r) & 1) ? wb : wa;
                int16_t q[8] = { pt[r + 1][s][0], pt[r + 1][s][1], pt[r + 1][s1][0], pt[r + 1][s1][1],
                                 pt[r][s1][0], pt[r][s1][1], pt[r][s][0], pt[r][s][1] };
                /* wholly off the screen? */
                if ((q[0] < 0 && q[2] < 0 && q[4] < 0 && q[6] < 0) ||
                    (q[0] >= SP_W && q[2] >= SP_W && q[4] >= SP_W && q[6] >= SP_W) ||
                    (q[1] < 0 && q[3] < 0 && q[5] < 0 && q[7] < 0) ||
                    (q[1] >= SP_H && q[3] >= SP_H && q[5] >= SP_H && q[7] >= SP_H))
                    continue;
                sp_poly_fill(q, 4, RGB(sp_clampi(w[0] * sh >> 8, 0, 255), sp_clampi(w[1] * sh >> 8, 0, 255),
                                       sp_clampi(w[2] * sh >> 8, 0, 255)));
            }
        } else {
            const uint8_t *w = ((ring_base + r) & 1) ? wb : wa;
            sp_poly_fill(&pt[r][0][0], SIDES, RGB(w[0] * sh >> 8, w[1] * sh >> 8, w[2] * sh >> 8));
        }
    }
    sp_poly_fill(&pt[NRING + 1][0][0], SIDES, sp_scale(sp_th.bg, 110));    /* the far end */

    /* seams and rails, lit by the beat, fading into the depth */
    float lit = 0.24f + pulse * 0.16f;
    for (int k = NRING + 1; k >= 1; k--) {
        float fog = fogk[k];
        if (fog <= 0.02f)
            continue;
        px_t c = scale_f(sp_th.accent, lit * fog);
        if (pt[k][0][0] != pt[k][SIDES / 2][0] || pt[k][0][1] != pt[k][SIDES / 2][1])
            sp_poly_add(&pt[k][0][0], SIDES, c);
        if (fog > 0.25f)
            for (int s = 0; s < SIDES; s++)
                sp_line_add(pt[k][s][0], pt[k][s][1], pt[k - 1][s][0], pt[k - 1][s][1], c);
    }

    /* the glow of the far end */
    {
        int16_t h[2];
        proj(0, 0, 0, Z_FAR, h);
        sp_disc_add(h[0], h[1], 13, sp_scale(sp_th.bg2, 90));
        sp_disc_add(h[0], h[1], 7, sp_scale(sp_th.bg2, 90));
    }

    /* barriers, far to near */
    {
        uint8_t done[MAXG] = { 0 };
        for (;;) {
            int best = -1;
            for (int i = 0; i < MAXG; i++)
                if (gates[i].on && !done[i] && (best < 0 || gates[i].z > gates[best].z))
                    best = i;
            if (best < 0)
                break;
            done[best] = 1;
            draw_gate(&gates[best], tick);
        }
    }

    /* warp streaks */
    for (int i = 0; i < NSTREAK; i++) {
        const streak_t *s = &streaks[i];
        float c = sp_cos(s->ang - roll), n = sp_sin(s->ang - roll);
        int16_t p0[2], p1[2];
        proj(c, n, 0.88f, s->z, p0);
        proj(c, n, 0.88f, fmaxf(0.4f, s->z - 1.2f), p1);
        sp_line_add(p0[0], p0[1], p1[0], p1[1], scale_f(sp_th.bright, (1 - s->z / Z_FAR) * 0.5f));
    }

    /* the orb */
    if (!dead) {
        int16_t o[2];
        proj(0, 1, 0.84f, Z_PLAYER, o);
        int gr = (int)(16 + pulse * 3 + orb_zap * 9);
        sp_disc_add(o[0], o[1], gr, sp_scale(cfg->orb, 26));
        sp_disc_add(o[0], o[1], gr * 2 / 3, sp_scale(cfg->orb, 44));
        sp_disc_add(o[0], o[1], gr / 3 + 3, sp_scale(cfg->orb, 70));
        if (orb_zap > 0.05f) {
            for (int k = 0; k < 2; k++) {
                uint32_t h = sp_hash(tick * 9u + (uint32_t)k * 19u);
                float a = (k ? SP_PI : 0) + ((float)(h & 1023) / 511.5f - 1.0f) * 0.5f;
                float len = 15 + orb_zap * 11;
                int16_t e[2] = { (int16_t)((float)o[0] + sp_cos(a) * len), (int16_t)((float)o[1] + sp_sin(a) * len) };
                bolt4(o, e, 4, tick * 13u + (uint32_t)k * 23u, scale_f(cfg->orb, 0.4f + 0.6f * orb_zap), true);
            }
        }
        sp_disc(o[0], o[1], 6, cfg->orb);
        sp_disc(o[0], o[1], 3, SP_WHITE);
    }

    for (int i = 0; i < NPART; i++) {
        const part_t *p = &parts[i];
        if (p->life <= 0)
            continue;
        sp_disc_add((int)p->x + off_x, (int)p->y + off_y, p->size,
                    scale_f(p->white ? SP_WHITE : sp_th.accent, p->life / 0.9f));
    }

    if (flash > 0.008f)
        sp_fill_add(0, 0, SP_W, SP_H, scale_f(RGB(235, 248, 255), flash));

    int tenths = (int)(speed / cfg->base * 10.0f + 0.5f);
    if (dead)
        tenths = (int)(fminf(cfg->max, cfg->base + elapsed * cfg->ramp) / cfg->base * 10.0f + 0.5f);
    sp_hud_row("GATES", sp_fmt("%d", cleared), "SPEED", sp_fmt("%d.%dx", tenths / 10, tenths % 10), NULL, NULL);
    if (banner_t > 0)
        sp_banner(SP_W / 2, 48, sp_fmt("%d GATES!", banner_n), SP_WHITE);
    else if (hint_t > 0 && !dead)
        sp_banner(SP_W / 2, 48, "< ROLL THE TUNNEL >", sp_th.bright);
}

static int32_t score(void) { return cleared; }
static const char *verdict(void) { return "CRASHED"; }

/* the card: a small tunnel with one barrier coming */
static void icon(int cx, int cy, float t)
{
    enum { N = 8, RINGS = 5 };
    float ph = fmodf(t * 1.6f, 1.0f), rot = t * 0.5f;
    int16_t a[2 * N], b[2 * N];
    for (int k = RINGS; k >= 0; k--) {
        float z = 1.0f + (float)k - ph;
        if (z < 0.98f) z = 0.98f;
        float r = 44.0f / z;
        px_t c = scale_f(sp_th.accent, 0.9f / z + 0.1f);
        for (int s = 0; s < N; s++) {
            float w = rot + (float)s * (SP_TAU / N);
            a[2 * s] = (int16_t)((float)cx + sp_cos(w) * r);
            a[2 * s + 1] = (int16_t)((float)cy + sp_sin(w) * r);
        }
        sp_poly_add(a, N, c);
        if (k < RINGS)
            for (int s = 0; s < N; s++)
                sp_line_add(a[2 * s], a[2 * s + 1], b[2 * s], b[2 * s + 1], sp_scale(c, 150));
        for (int s = 0; s < 2 * N; s++)
            b[s] = a[s];
    }
    /* a half wall, turning as it comes */
    float gz = 6.0f - fmodf(t * 2.2f, 5.0f), gr = 44.0f / gz, ga = t * 1.3f;
    int16_t g[2 * 10];
    for (int i = 0; i <= 4; i++) {
        float w = ga + SP_PI * (float)i / 4;
        g[2 * i] = (int16_t)((float)cx + sp_cos(w) * gr);
        g[2 * i + 1] = (int16_t)((float)cy + sp_sin(w) * gr);
        g[2 * (9 - i)] = (int16_t)((float)cx + sp_cos(w) * gr * R_IN);
        g[2 * (9 - i) + 1] = (int16_t)((float)cy + sp_sin(w) * gr * R_IN);
    }
    fill_add_poly(g, 10, scale_f(sp_th.accent, 0.5f / gz + 0.15f));
    sp_poly_add(g, 10, scale_f(sp_th.bright, 1.2f / gz + 0.2f));
    sp_glow_dot(cx, cy + 36, 3, SP_GOLD);
}

#ifdef SP_HOST
/* for the self-playing test: the roll, the speed, and the next barrier */
bool warprush_peek(float *roll_out, float *speed_out, float *rollspeed, float *z, float *ang, float *rot, int *kind)
{
    const gate_t *best = NULL;
    for (int i = 0; i < MAXG; i++)
        if (gates[i].on && !gates[i].cleared && gates[i].z >= Z_PLAYER && (!best || gates[i].z < best->z))
            best = &gates[i];
    *roll_out = roll;
    *speed_out = speed;
    *rollspeed = cfg ? cfg->roll : 1;
    if (!best || dead)
        return false;
    *z = best->z - Z_PLAYER;
    *ang = best->ang;
    *rot = best->rot;
    *kind = best->kind;
    return true;
}
#endif

const sp_game_t game_warprush = {
    .name = "WARPRUSH", .sub = "3D NEON TUNNEL",
    .help = { "STICK LEFT/RIGHT: ROLL TUNNEL", "OR A = LEFT, B = RIGHT", "FLY THROUGH THE GAPS" },
    .unit = " GATES", .decimals = 0,
    .start = start, .update = update, .draw = draw, .score = score,
    .verdict = verdict, .icon = icon,
};
