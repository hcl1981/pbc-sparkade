/* vectorjet.c -- VECTORJET: 3D RAIL SHOOTER.
 *
 * A wireframe delta fighter flies into a canyon of grid lines. The twin
 * lasers fire by themselves; crystal drones come in formations and shoot
 * back, lightning pylons and arc bars must be flown around, gold rings mend
 * the shield and charge the chain lock, which zaps every drone in sight.
 *
 * World units as in the original: x right, y up, z into the screen; the
 * ship sits at z = 10, things appear at z = 210.
 */
#include <math.h>
#include "../sp.h"

#define MAX_X   11.5f
#define MIN_Y   (-4.2f)
#define MAX_Y   5.6f
#define SHIP_Z  10.0f
#define FAR_Z   210.0f
#define FLOOR_Y (-6.2f)
#define GRID    14.0f
#define FOV     187.0f          /* 0.78 of the short side */
#define CX      120
#define CY      136             /* the horizon */

#define COL_RED    RGB(255, 42, 70)
#define COL_HEAVY  RGB(255, 153, 0)
#define COL_GOLD   RGB(255, 225, 77)

enum { N_ENEMY = 32, N_PSHOT = 32, N_ESHOT = 20, N_OBST = 12, N_RING = 4,
       N_ARC = 32, N_SPARK = 128, N_STAR = 48,
       N_ITEM = N_ENEMY + N_PSHOT + N_ESHOT + N_OBST + N_RING };

typedef struct { float x, y, z, base_x, spin, sway_amp, sway_spd, phase; int8_t hp; bool heavy, fired; } enemy_t;
typedef struct { float x, y, z; uint16_t seed; } pshot_t;
typedef struct { float x, y, z, vx, vy; } eshot_t;
typedef struct { float x, y, z; bool hbar; } obst_t;
typedef struct { float x, y, z; bool passed; } ring_t;
typedef struct { float x1, y1, z1, x2, y2, z2, life; } arc_t;
typedef struct { float x, y, vx, vy, life; px_t col; uint8_t size; } spark_t;
typedef struct { float x, y, z; } star_t;
typedef struct { float z; uint8_t type, idx; } item_t;
enum { T_OBST, T_RING, T_ENEMY, T_ESHOT, T_PSHOT };

typedef struct {
    /* the mode */
    float flight_speed, spawn_interval, fire_chance, jagged, bolt_rate;
    px_t sky_top, sky_mid;
    /* the ship */
    float x, y, tx, ty, roll, pitch, invuln, fire_t, charge;
    int shield;
    /* the run */
    float score, world_off, spawn_t, ring_t, dying_t, time, intro_t;
    int seg, kills;
    bool dying, over;
    /* effects */
    float shake, flash;
    px_t flash_col;
    int shake_x, shake_y;
    /* things */
    int n_enemy, n_pshot, n_eshot, n_obst, n_ring, n_arc, n_spark;
    enemy_t enemy[N_ENEMY];
    pshot_t pshot[N_PSHOT];
    eshot_t eshot[N_ESHOT];
    obst_t obst[N_OBST];
    ring_t ring[N_RING];
    arc_t arc[N_ARC];
    spark_t spark[N_SPARK];
    star_t star[N_STAR];
    item_t item[N_ITEM];
} vj_t;

static vj_t *G;
static float cam_x, cam_y;      /* set once per frame */

#ifdef SP_HOST
int vectorjet_god;              /* the test: no damage, for long runs */
#endif

/* ---- projection ------------------------------------------------------------- */
typedef struct { int x, y; float s; } pt_t;

static bool project(float wx, float wy, float wz, pt_t *p)
{
    if (wz <= 0.6f)
        return false;
    float s = FOV / wz;
    p->x = CX + G->shake_x + (int)floorf((wx - cam_x) * s + 0.5f);
    p->y = CY + G->shake_y - (int)floorf((wy - cam_y) * s + 0.5f);
    p->s = s;
    return true;
}

static inline float fog_of(float z) { return sp_clampf(1.0f - z / FAR_Z, 0.1f, 1.0f); }

/* ---- lines of light --------------------------------------------------------- */
/* A line with a core of one colour in a halo of another (the page strokes
 * its bolts white in the mode's colour). lvl 0: the core only. */
static void beam(int x0, int y0, int x1, int y1, px_t halo, px_t core, int lvl)
{
    if (lvl > 0) {
        int dx = x1 > x0 ? x1 - x0 : x0 - x1, dy = y1 > y0 ? y1 - y0 : y0 - y1;
        int ox = dx >= dy ? 0 : 1, oy = dx >= dy ? 1 : 0;
        px_t h1 = sp_scale(halo, 120);
        sp_line_add(x0 - ox, y0 - oy, x1 - ox, y1 - oy, h1);
        sp_line_add(x0 + ox, y0 + oy, x1 + ox, y1 + oy, h1);
        if (lvl > 1) {
            px_t h2 = sp_scale(halo, 44);
            sp_line_add(x0 - 2 * ox, y0 - 2 * oy, x1 - 2 * ox, y1 - 2 * oy, h2);
            sp_line_add(x0 + 2 * ox, y0 + 2 * oy, x1 + 2 * ox, y1 + 2 * oy, h2);
        }
    }
    sp_line_add(x0, y0, x1, y1, core);
}

static void bolt(int x0, int y0, int x1, int y1, float jag, int steps, uint32_t seed,
                 px_t halo, px_t core, int lvl)
{
    float dx = (float)(x1 - x0), dy = (float)(y1 - y0);
    float len = sqrtf(dx * dx + dy * dy);
    if (len < 1.0f)
        return;
    float nx = -dy / len, ny = dx / len;
    int px = x0, py = y0;
    for (int i = 1; i <= steps; i++) {
        int qx = x1, qy = y1;
        if (i < steps) {
            float t = (float)i / (float)steps;
            float env = sp_sin(t * SP_PI);
            uint32_t h = sp_hash(seed * 131u + (uint32_t)i * 7919u);
            float n = ((float)(h & 1023) / 511.5f - 1.0f) * jag * env;
            qx = x0 + (int)(dx * t + nx * n);
            qy = y0 + (int)(dy * t + ny * n);
        }
        beam(px, py, qx, qy, halo, core, lvl);
        px = qx; py = qy;
    }
}

static inline int fog_lvl(float fog) { return fog > 0.6f ? 2 : fog > 0.3f ? 1 : 0; }

/* ---- effects ---------------------------------------------------------------- */
static void explode(float wx, float wy, float wz, px_t col, int count)
{
    pt_t p;
    cam_x = G->x * 0.42f;
    cam_y = G->y * 0.38f + 1.4f;
    if (!project(wx, wy, wz, &p))
        return;
    for (int i = 0; i < count && G->n_spark < N_SPARK; i++) {
        spark_t *s = &G->spark[G->n_spark++];
        float a = sp_rndf() * SP_TAU;
        float spd = (70.0f + sp_rndf() * 210.0f) * 0.667f;
        s->x = (float)(p.x - G->shake_x);
        s->y = (float)(p.y - G->shake_y);
        s->vx = sp_cos(a) * spd;
        s->vy = sp_sin(a) * spd;
        s->life = 0.26f + sp_rndf() * 0.36f;
        s->col = i % 3 == 0 ? SP_WHITE : col;
        s->size = (uint8_t)(1 + sp_rnd(3));
    }
}

static void flash(float a, px_t col)
{
    G->flash = a;
    G->flash_col = col;
}

/* ---- the game --------------------------------------------------------------- */
static void start(int mode)
{
    static const struct { float speed, spawn, fire, jag, rate; px_t top, mid; } M[3] = {
        {  76, 1.05f, 0.35f, 1.0f, 14, RGB(3, 8, 22),  RGB(10, 34, 72) },
        {  96, 0.78f, 0.52f, 1.5f, 19, RGB(17, 3, 8),  RGB(58, 10, 26) },
        { 116, 0.58f, 0.72f, 2.0f, 25, RGB(9, 3, 19),  RGB(40, 10, 72) },
    };
    G = sp_alloc(sizeof *G);
    if (!G)
        return;
    mode = sp_clampi(mode, 0, 2);
    G->flight_speed = M[mode].speed;
    G->spawn_interval = M[mode].spawn;
    G->fire_chance = M[mode].fire;
    G->jagged = M[mode].jag;
    G->bolt_rate = M[mode].rate;
    G->sky_top = M[mode].top;
    G->sky_mid = M[mode].mid;
    G->shield = 4;
    G->charge = 40;
    G->spawn_t = 0.6f;
    G->ring_t = 4.0f;
    G->intro_t = 1.3f;
    for (int i = 0; i < N_STAR; i++) {
        G->star[i].x = (sp_rndf() - 0.5f) * 140.0f;
        G->star[i].y = -15.0f + sp_rndf() * 65.0f;
        G->star[i].z = 10.0f + sp_rndf() * FAR_Z;
    }
    sp_sweep(220, 740, 100);
}

static void spawn_wave(void)
{
    if (sp_rndf() < 0.62f) {
        /* a formation of one to three crystal drones */
        int count = 1 + (sp_rndf() < 0.5f ? 1 : 0) + (G->score > 2500 && sp_rndf() < 0.45f ? 1 : 0);
        float bx = (sp_rndf() - 0.5f) * 14.0f;
        float by = -1.5f + sp_rndf() * 5.2f;
        for (int i = 0; i < count && G->n_enemy < N_ENEMY; i++) {
            enemy_t *e = &G->enemy[G->n_enemy++];
            e->heavy = sp_rndf() < 0.28f;
            e->base_x = sp_clampf(bx + ((float)i - (float)(count - 1) * 0.5f) * 4.2f, -MAX_X + 1.5f, MAX_X - 1.5f);
            e->x = e->base_x;
            e->y = sp_clampf(by + (float)(i % 2) * 1.4f, MIN_Y + 1.2f, MAX_Y - 1.2f);
            e->z = FAR_Z + (float)i * 14.0f;
            e->hp = e->heavy ? 3 : 1;
            e->spin = sp_rndf() * SP_TAU;
            e->sway_amp = e->heavy ? 1.2f : 2.6f;
            e->sway_spd = 1.4f + sp_rndf() * 1.3f;
            e->phase = (float)sp_rnd(8);
            e->fired = false;
        }
    } else if (G->n_obst < N_OBST) {
        /* a lightning pylon or an arc bar across the canyon */
        obst_t *o = &G->obst[G->n_obst++];
        o->hbar = sp_rndf() < 0.42f;
        o->z = FAR_Z;
        if (o->hbar) {
            o->x = 0;
            o->y = -2.2f + sp_rndf() * 6.2f;
        } else {
            o->x = (sp_rndf() - 0.5f) * (MAX_X * 1.55f);
            o->y = 0;
        }
    }
}

static void damage(void)
{
    if (G->invuln > 0 || G->dying)
        return;
#ifdef SP_HOST
    if (vectorjet_god)
        return;
#endif
    G->shield--;
    G->invuln = 1.45f;
    G->shake = 14;
    flash(0.48f, COL_RED);
    if (G->shield <= 0) {
        G->dying = true;
        G->dying_t = 1.0f;
        explode(G->x, G->y, SHIP_Z, COL_RED, 40);
        sp_sfx_die();
    } else
        sp_sfx_bad();
}

static void chain_lock(void)
{
    if (G->dying || G->charge < 100.0f)
        return;
    G->charge = 0;
    G->shake = 12;
    flash(0.35f, COL_GOLD);
    sp_snd_flush();
    sp_sweep(220, 1420, 120);
    sp_sweep(880, 160, 60);

    /* lightning from the ship to the farthest drone, then on to each nearer one */
    float px = G->x, py = G->y, pz = SHIP_Z + 2.0f;
    for (;;) {
        int best = -1;
        for (int i = 0; i < G->n_enemy; i++) {
            const enemy_t *e = &G->enemy[i];
            if (e->z > SHIP_Z + 4.0f && e->z < FAR_Z - 15.0f && (best < 0 || e->z > G->enemy[best].z))
                best = i;
        }
        if (best < 0)
            break;
        enemy_t *e = &G->enemy[best];
        if (G->n_arc < N_ARC) {
            arc_t *a = &G->arc[G->n_arc++];
            a->x1 = px; a->y1 = py; a->z1 = pz;
            a->x2 = e->x; a->y2 = e->y; a->z2 = e->z;
            a->life = 0.45f;
        }
        px = e->x; py = e->y; pz = e->z;
        explode(e->x, e->y, e->z, COL_GOLD, 12);
        G->kills++;
        G->score += e->heavy ? 350 : 180;
        *e = G->enemy[--G->n_enemy];
    }
    G->n_eshot = 0;             /* and the shots on their way are gone */
}

static bool update(const sp_in_t *in, float dt)
{
    if (!G)
        return false;
    G->time += dt;
    if (G->intro_t > 0) G->intro_t -= dt;
    if (G->shake > 0) G->shake = G->shake - dt * 28.0f > 0 ? G->shake - dt * 28.0f : 0;
    if (G->flash > 0) G->flash = G->flash - dt * 1.9f > 0 ? G->flash - dt * 1.9f : 0;
    if (G->shake > 0.3f) {
        G->shake_x = (int)((sp_rndf() - 0.5f) * G->shake * 0.667f);
        G->shake_y = (int)((sp_rndf() - 0.5f) * G->shake * 0.667f);
    } else
        G->shake_x = G->shake_y = 0;

    /* the ground and the stars rush past */
    float star_spd = G->dying ? 38.0f : G->flight_speed;
    G->world_off += star_spd * dt;
    while (G->world_off >= GRID) { G->world_off -= GRID; G->seg++; }
    for (int i = 0; i < N_STAR; i++) {
        star_t *st = &G->star[i];
        st->z -= star_spd * dt;
        if (st->z <= 2.0f) {
            st->z = FAR_Z;
            st->x = (sp_rndf() - 0.5f) * 140.0f;
            st->y = -15.0f + sp_rndf() * 65.0f;
        }
    }
    float damp = 1.0f - 3.7f * dt;
    if (damp < 0) damp = 0;
    for (int i = G->n_spark - 1; i >= 0; i--) {
        spark_t *s = &G->spark[i];
        s->x += s->vx * dt; s->y += s->vy * dt;
        s->vx *= damp; s->vy *= damp;
        s->life -= dt;
        if (s->life <= 0)
            *s = G->spark[--G->n_spark];
    }
    for (int i = G->n_arc - 1; i >= 0; i--) {
        G->arc[i].life -= dt;
        if (G->arc[i].life <= 0)
            G->arc[i] = G->arc[--G->n_arc];
    }

    if (G->dying) {
        G->dying_t -= dt;
        if (G->dying_t <= 0) {
            G->over = true;
            return false;
        }
        return true;
    }

    if (G->invuln > 0) G->invuln = G->invuln > dt ? G->invuln - dt : 0;

    /* steering: the stick moves the point the ship eases to */
    if (in->dx) G->tx = sp_clampf(G->tx + (float)in->dx * 22.0f * dt, -MAX_X, MAX_X);
    if (in->dy) G->ty = sp_clampf(G->ty - (float)in->dy * 15.0f * dt, MIN_Y, MAX_Y);
    float k = dt * 11.0f < 1.0f ? dt * 11.0f : 1.0f;
    float ox = G->x, oy = G->y;
    G->x += (G->tx - G->x) * k;
    G->y += (G->ty - G->y) * k;
    float vx = (G->x - ox) / dt, vy = (G->y - oy) / dt;
    float kr = dt * 10.0f < 1.0f ? dt * 10.0f : 1.0f;
    G->roll += (sp_clampf(-vx * 0.042f, -0.68f, 0.68f) - G->roll) * kr;
    G->pitch += (sp_clampf(vy * 0.028f, -0.35f, 0.35f) - G->pitch) * kr;

    if (in->pressed & SP_B)
        chain_lock();

    G->score += dt * 35.0f;

    /* the twin lasers fire by themselves */
    G->fire_t -= dt;
    if (G->fire_t <= 0) {
        G->fire_t = 0.16f;
        for (int s = -1; s <= 1; s += 2)
            if (G->n_pshot < N_PSHOT) {
                pshot_t *p = &G->pshot[G->n_pshot++];
                p->x = G->x + (float)s * 1.45f;
                p->y = G->y - 0.1f;
                p->z = SHIP_Z + 2.0f;
                p->seed = (uint16_t)sp_rnd(999);
            }
        sp_sweep(860, 300, 12);
    }

    G->spawn_t -= dt;
    if (G->spawn_t <= 0) {
        spawn_wave();
        float ramp = 1.0f - G->score / 25000.0f;
        G->spawn_t = G->spawn_interval * (ramp > 0.55f ? ramp : 0.55f);
    }
    G->ring_t -= dt;
    if (G->ring_t <= 0) {
        if (G->n_ring < N_RING) {
            ring_t *r = &G->ring[G->n_ring++];
            r->x = (sp_rndf() - 0.5f) * 14.0f;
            r->y = -1.5f + sp_rndf() * 4.8f;
            r->z = FAR_Z;
            r->passed = false;
        }
        G->ring_t = 5.5f + sp_rndf() * 3.0f;
    }

    float bonus = G->score * 0.0015f;
    float spd = G->flight_speed + (bonus < 35.0f ? bonus : 35.0f);

    /* the ship's shots */
    for (int i = G->n_pshot - 1; i >= 0; i--) {
        pshot_t *s = &G->pshot[i];
        s->z += 220.0f * dt;
        bool gone = s->z > FAR_Z;
        for (int j = G->n_enemy - 1; j >= 0 && !gone; j--) {
            enemy_t *e = &G->enemy[j];
            float dx = s->x - e->x, dy = s->y - e->y, r = e->heavy ? 2.5f : 1.9f;
            if (fabsf(s->z - e->z) < 9.5f && dx * dx + dy * dy < r * r) {
                gone = true;
                if (--e->hp <= 0) {
                    explode(e->x, e->y, e->z, e->heavy ? COL_HEAVY : COL_RED, 18);
                    G->kills++;
                    G->score += e->heavy ? 350 : 150;
                    G->charge += e->heavy ? 22 : 12;
                    if (G->charge > 100.0f) G->charge = 100.0f;
                    if (G->shake < 4.5f) G->shake = 4.5f;
                    sp_sfx_hit();
                    *e = G->enemy[--G->n_enemy];
                } else
                    explode(s->x, s->y, s->z, SP_WHITE, 6);
            }
        }
        if (gone)
            *s = G->pshot[--G->n_pshot];
    }

    /* the drones */
    for (int i = G->n_enemy - 1; i >= 0; i--) {
        enemy_t *e = &G->enemy[i];
        e->z -= spd * 0.85f * dt;
        e->spin += dt * 3.2f;
        if (e->spin > SP_TAU) e->spin -= SP_TAU;
        e->x = e->base_x + sp_sin(G->time * e->sway_spd + e->phase) * e->sway_amp;

        /* one plasma bolt at the ship from the middle distance */
        if (!e->fired && e->z < 115.0f && e->z > 60.0f && sp_rndf() < G->fire_chance * dt * 3.5f
            && G->n_eshot < N_ESHOT) {
            e->fired = true;
            float tf = (e->z - SHIP_Z) / (spd * 1.45f);
            if (tf < 0.4f) tf = 0.4f;
            eshot_t *s = &G->eshot[G->n_eshot++];
            s->x = e->x; s->y = e->y; s->z = e->z - 2.0f;
            s->vx = (G->x - e->x) / tf * 0.65f;
            s->vy = (G->y - e->y) / tf * 0.65f;
        }

        float dx = e->x - G->x, dy = e->y - G->y;
        if (fabsf(e->z - SHIP_Z) < 4.0f && dx * dx + dy * dy < 2.2f * 2.2f) {
            explode(e->x, e->y, e->z, COL_RED, 20);
            *e = G->enemy[--G->n_enemy];
            damage();
            continue;
        }
        if (e->z < 2.0f)
            *e = G->enemy[--G->n_enemy];
    }

    /* their shots */
    for (int i = G->n_eshot - 1; i >= 0; i--) {
        eshot_t *s = &G->eshot[i];
        s->z -= spd * 1.45f * dt;
        s->x += s->vx * dt;
        s->y += s->vy * dt;
        float dx = s->x - G->x, dy = s->y - G->y;
        if (fabsf(s->z - SHIP_Z) < 3.4f && dx * dx + dy * dy < 1.7f * 1.7f) {
            *s = G->eshot[--G->n_eshot];
            damage();
            continue;
        }
        if (s->z < 2.0f)
            *s = G->eshot[--G->n_eshot];
    }

    /* pylons (2.3 wide) and arc bars (1.2 high) */
    for (int i = G->n_obst - 1; i >= 0; i--) {
        obst_t *o = &G->obst[i];
        o->z -= spd * dt;
        if (fabsf(o->z - SHIP_Z) < 3.2f) {
            if (!o->hbar && fabsf(G->x - o->x) < 2.3f * 0.5f + 1.15f)
                damage();
            else if (o->hbar && fabsf(G->y - o->y) < 1.2f * 0.5f + 0.9f)
                damage();
        }
        if (o->z < 2.0f)
            *o = G->obst[--G->n_obst];
    }

    /* gold rings (radius 2.9) */
    for (int i = G->n_ring - 1; i >= 0; i--) {
        ring_t *r = &G->ring[i];
        r->z -= spd * dt;
        if (!r->passed && r->z <= SHIP_Z + 2.2f && r->z >= SHIP_Z - 3.2f) {
            float dx = G->x - r->x, dy = G->y - r->y;
            if (dx * dx + dy * dy < 3.5f * 3.5f) {
                r->passed = true;
                G->score += 350;
                G->charge += 35;
                if (G->charge > 100.0f) G->charge = 100.0f;
                if (G->shield < 4) G->shield++;
                flash(0.18f, COL_GOLD);
                sp_sweep(520, 1040, 50);
                sp_sweep(780, 1560, 60);
            }
        }
        if (r->z < 2.0f)
            *r = G->ring[--G->n_ring];
    }
    return true;
}

/* ---- drawing ---------------------------------------------------------------- */
static void draw_sky(void)
{
    /* dark at the top, the mode's colour at the horizon, black at the bottom */
    for (int y = 0; y < SP_H; y += 4) {
        px_t c;
        if (y < CY)
            c = sp_mix(G->sky_top, G->sky_mid, y * 256 / CY);
        else
            c = sp_mix(G->sky_mid, RGB(2, 4, 10), (y - CY) * 256 / (SP_H - CY));
        sp_fill(0, y, SP_W, 4, c);
    }
}

static void draw_world(void)
{
    pt_t a, b, c;
    for (int i = 0; i < N_STAR; i++) {
        const star_t *st = &G->star[i];
        if (!project(st->x, st->y, st->z, &a))
            continue;
        float al = sp_clampf(1.0f - st->z / FAR_Z, 0.1f, 0.85f);
        px_t col = sp_scale(sp_th.bright, (int)(al * 256.0f));
        if (a.s > 6.0f) sp_fill_add(a.x, a.y, 2, 2, col);
        else sp_px_add(a.x, a.y, col);
    }

    /* the canyon floor: lines into the depth ... */
    px_t edge = sp_scale(sp_th.accent, 90), mid = sp_scale(sp_th.accent, 44);
    for (int gx = -24; gx <= 24; gx += 4)
        if (project((float)gx, FLOOR_Y, 2.5f, &a) && project((float)gx, FLOOR_Y, FAR_Z, &b))
            sp_line_add(a.x, a.y, b.x, b.y, gx >= 16 || gx <= -16 ? edge : mid);
    /* ... lines across, and the ribs of the canyon walls on both sides */
    for (int n = 15; n >= 1; n--) {
        float z = (float)n * GRID - G->world_off;
        if (z < 2.5f)
            continue;
        float fog = 1.0f - z / FAR_Z;
        if (fog < 0.05f) fog = 0.05f;
        if (project(-24, FLOOR_Y, z, &a) && project(24, FLOOR_Y, z, &b))
            sp_line_add(a.x, a.y, b.x, b.y, sp_scale(sp_th.accent, (int)(72.0f * fog)));
        float peak = 5.5f + fabsf(sp_sin((float)((G->seg + n) % 1000) * 1.7f)) * 9.5f;
        px_t rib = sp_scale(sp_th.accent, (int)(120.0f * fog));
        for (int side = -1; side <= 1; side += 2)
            if (project((float)side * 15, FLOOR_Y, z, &a) && project((float)side * 22, FLOOR_Y + peak, z, &b)
                && project((float)side * 34, FLOOR_Y, z, &c)) {
                sp_line_add(a.x, a.y, b.x, b.y, rib);
                sp_line_add(b.x, b.y, c.x, c.y, rib);
            }
    }
}

static void draw_enemy(const enemy_t *e, float fog)
{
    pt_t p;
    if (!project(e->x, e->y, e->z, &p))
        return;
    float sz = (e->heavy ? 2.1f : 1.4f) * p.s;
    if (sz < 3.0f) sz = 3.0f;
    if (sz > 300.0f) sz = 300.0f;
    if (p.x < -400 || p.x > SP_W + 400 || p.y < -400 || p.y > SP_H + 400)
        return;
    px_t col = e->heavy ? COL_HEAVY : COL_RED;
    float cs = sp_cos(e->spin), sn = sp_sin(e->spin), w = sz * 0.85f;
    /* a spinning diamond: top, right, bottom, left */
    int16_t q[8] = {
        (int16_t)(p.x + (int)(sz * sn)),  (int16_t)(p.y - (int)(sz * cs)),
        (int16_t)(p.x + (int)(w * cs)),   (int16_t)(p.y + (int)(w * sn)),
        (int16_t)(p.x - (int)(sz * sn)),  (int16_t)(p.y + (int)(sz * cs)),
        (int16_t)(p.x - (int)(w * cs)),   (int16_t)(p.y - (int)(w * sn)),
    };
    if (sz >= 5.0f)
        sp_poly_fill(q, 4, sp_scale(col, (int)(70.0f * fog)));
    if (fog > 0.45f)
        sp_glow_poly(q, 4, col);
    else
        sp_poly_add(q, 4, sp_scale(col, 96 + (int)(350.0f * fog)));
    /* the core: a white bar and a white dot */
    px_t wh = sp_scale(SP_WHITE, 120 + (int)(136.0f * fog));
    sp_line(q[6], q[7], q[2], q[3], wh);
    int r = (int)(sz * 0.25f);
    if (r >= 1) sp_disc(p.x, p.y, r, wh);
}

static void draw_obst(const obst_t *o, float fog)
{
    pt_t a, b;
    uint32_t tick = (uint32_t)(G->time * G->bolt_rate);
    px_t halo = sp_scale(COL_RED, (int)(256.0f * fog)), core = sp_scale(SP_WHITE, (int)(256.0f * fog));
    int lvl = fog_lvl(fog);
    if (o->hbar) {
        if (!project(-MAX_X - 2.0f, o->y, o->z, &a) || !project(MAX_X + 2.0f, o->y, o->z, &b))
            return;
        if (a.y < -40 || a.y > SP_H + 40)
            return;
        bolt(a.x, a.y, b.x, b.y, 4.0f * G->jagged, 8, tick + (uint32_t)(int)(o->y * 10.0f + 100.0f),
             halo, core, lvl);
    } else {
        if (!project(o->x, FLOOR_Y, o->z, &a) || !project(o->x, FLOOR_Y + 13.0f, o->z, &b))
            return;
        int pw = (int)(2.3f * a.s);
        if (pw < 2) pw = 2;
        int x0 = a.x - pw / 2, x1 = x0 + pw;
        if (x1 < -20 || x0 > SP_W + 20)
            return;
        int top = b.y < -20 ? -20 : b.y, bot = a.y > SP_H + 20 ? SP_H + 20 : a.y;
        sp_fill_add(x0, top, pw, bot - top, sp_scale(COL_RED, (int)(62.0f * fog)));
        uint32_t seed = tick + (uint32_t)(int)(o->x * 10.0f + 200.0f);
        bolt(x0, bot, x0, top, 2.0f * G->jagged, 5, seed, halo, core, lvl);
        bolt(x1, bot, x1, top, 2.0f * G->jagged, 5, seed + 7, halo, core, lvl);
    }
}

static void draw_ring(const ring_t *r, float fog)
{
    pt_t p;
    if (!project(r->x, r->y, r->z, &p))
        return;
    int rad = (int)(2.9f * p.s);
    if (rad < 4) rad = 4;
    if (rad > 400)
        return;
    if (r->passed) fog *= 0.45f;
    px_t gold = sp_scale(COL_GOLD, (int)(256.0f * fog));
    if (fog > 0.4f) {
        sp_glow_circle(p.x, p.y, rad, gold);
        sp_circle_add(p.x, p.y, rad, sp_scale(SP_WHITE, (int)(150.0f * fog)));
    } else
        sp_circle_add(p.x, p.y, rad, gold);
}

static void draw_eshot(const eshot_t *s)
{
    pt_t p;
    if (!project(s->x, s->y, s->z, &p))
        return;
    int r = (int)(0.55f * p.s);
    if (r < 2) r = 2;
    if (r > 40) r = 40;
    sp_disc_add(p.x, p.y, r * 2, sp_scale(RGB(255, 50, 80), 100));
    sp_disc(p.x, p.y, r, RGB(255, 59, 82));
    sp_disc(p.x, p.y, r / 2, SP_WHITE);
}

static void draw_pshot(const pshot_t *s, float fog)
{
    pt_t a, b;
    if (!project(s->x, s->y, s->z, &a) || !project(s->x, s->y, s->z + 7.5f, &b))
        return;
    uint32_t tick = (uint32_t)(G->time * G->bolt_rate);
    int f = (int)(256.0f * fog);
    if (fog > 0.5f)
        bolt(a.x, a.y, b.x, b.y, 1.7f, 3, tick + s->seed, sp_th.accent, SP_WHITE, 2);
    else
        beam(a.x, a.y, b.x, b.y, sp_scale(sp_th.accent, f + 60), sp_scale(sp_th.bright, f + 100), fog > 0.25f);
}

static void draw_things(void)
{
    /* everything by depth, far first */
    int n = 0;
    item_t *it = G->item;
    for (int i = 0; i < G->n_obst; i++)  it[n++] = (item_t){ G->obst[i].z, T_OBST, (uint8_t)i };
    for (int i = 0; i < G->n_ring; i++)  it[n++] = (item_t){ G->ring[i].z, T_RING, (uint8_t)i };
    for (int i = 0; i < G->n_enemy; i++) it[n++] = (item_t){ G->enemy[i].z, T_ENEMY, (uint8_t)i };
    for (int i = 0; i < G->n_eshot; i++) it[n++] = (item_t){ G->eshot[i].z, T_ESHOT, (uint8_t)i };
    for (int i = 0; i < G->n_pshot; i++) it[n++] = (item_t){ G->pshot[i].z, T_PSHOT, (uint8_t)i };
    for (int i = 1; i < n; i++) {
        item_t t = it[i];
        int j = i - 1;
        for (; j >= 0 && it[j].z < t.z; j--)
            it[j + 1] = it[j];
        it[j + 1] = t;
    }
    for (int i = 0; i < n; i++) {
        float fog = fog_of(it[i].z);
        switch (it[i].type) {
        case T_OBST:  draw_obst(&G->obst[it[i].idx], fog); break;
        case T_RING:  draw_ring(&G->ring[it[i].idx], fog); break;
        case T_ENEMY: draw_enemy(&G->enemy[it[i].idx], fog); break;
        case T_ESHOT: draw_eshot(&G->eshot[it[i].idx]); break;
        default:      draw_pshot(&G->pshot[it[i].idx], fog); break;
        }
    }

    /* the chain lock's lightning */
    uint32_t tick = (uint32_t)(G->time * G->bolt_rate);
    for (int i = 0; i < G->n_arc; i++) {
        const arc_t *a = &G->arc[i];
        pt_t p, q;
        if (!project(a->x1, a->y1, a->z1, &p) || !project(a->x2, a->y2, a->z2, &q))
            continue;
        int al = (int)(a->life / 0.45f * 256.0f);
        bolt(p.x, p.y, q.x, q.y, 8.0f * G->jagged, 7, tick + (uint32_t)(a->life * 40.0f) + (uint32_t)i * 13u,
             sp_scale(COL_GOLD, al), sp_scale(SP_WHITE, al), al > 90 ? 2 : 1);
    }
}

/* the delta fighter: nose, canopy, keel, wingtips, engine roots */
static const float ship_v[7][3] = {
    { 0, 0.15f, 2.2f }, { 0, 0.65f, -0.8f }, { 0, -0.35f, -1.2f },
    { -2.35f, -0.15f, -1.1f }, { 2.35f, -0.15f, -1.1f },
    { -0.75f, 0.12f, -1.35f }, { 0.75f, 0.12f, -1.35f },
};

static void ship_face(const pt_t *v, int i, int j, int k, px_t fill, px_t stroke, bool glow)
{
    sp_tri(v[i].x, v[i].y, v[j].x, v[j].y, v[k].x, v[k].y, fill);
    const int e[4] = { i, j, k, i };
    for (int n = 0; n < 3; n++) {
        const pt_t *a = &v[e[n]], *b = &v[e[n + 1]];
        if (glow) sp_glow_line(a->x, a->y, b->x, b->y, stroke);
        else sp_line(a->x, a->y, b->x, b->y, stroke);
    }
}

static void draw_fighter(void)
{
    if (G->dying)
        return;
    if (G->invuln > 0 && (int)(G->time * 16.0f) % 2 == 0)
        return;
    pt_t v[7];
    float cr = sp_cos(G->roll), sr = sp_sin(G->roll), cp = sp_cos(G->pitch), sn = sp_sin(G->pitch);
    for (int i = 0; i < 7; i++) {
        float py = ship_v[i][1] * cp - ship_v[i][2] * sn;
        float pz = ship_v[i][1] * sn + ship_v[i][2] * cp;
        float rx = ship_v[i][0] * cr - py * sr;
        float ry = ship_v[i][0] * sr + py * cr;
        if (!project(G->x + rx, G->y + ry, SHIP_Z + pz, &v[i]))
            return;
    }
    ship_face(v, 0, 3, 5, RGB(12, 26, 56), sp_th.accent, true);
    ship_face(v, 0, 4, 6, RGB(12, 26, 56), sp_th.accent, true);
    ship_face(v, 0, 5, 1, RGB(20, 46, 92), sp_th.bright, false);
    ship_face(v, 0, 6, 1, RGB(20, 46, 92), sp_th.bright, false);
    ship_face(v, 5, 6, 1, RGB(8, 16, 36), SP_WHITE, false);
    ship_face(v, 5, 6, 2, RGB(6, 12, 28), sp_th.accent, false);

    /* the two engines' flames */
    for (int i = 5; i <= 6; i++) {
        float fr = (7.0f + sp_sin(G->time * 40.0f + (float)i) * 2.2f) * 0.667f;
        sp_disc_add(v[i].x, v[i].y + 1, (int)(fr * 1.6f), sp_scale(sp_th.accent, 110));
        sp_disc(v[i].x, v[i].y + 1, (int)(fr * 0.65f), SP_WHITE);
    }

    /* two aiming frames ahead of the ship, one deeper than the other */
    static const struct { float z; int sz, al; } ret[2] = { { 92, 8, 108 }, { 44, 13, 174 } };
    for (int n = 0; n < 2; n++) {
        pt_t r;
        if (!project(G->x, G->y, ret[n].z, &r))
            continue;
        px_t c = sp_scale(sp_th.bright, ret[n].al);
        int s = ret[n].sz, b = s * 38 / 100;
        for (int sx = -1; sx <= 1; sx += 2)
            for (int sy = -1; sy <= 1; sy += 2) {
                int x = r.x + sx * s, y = r.y + sy * s;
                sp_line_add(x, y, x - sx * b, y, c);
                sp_line_add(x, y - sy, x, y - sy * b, c);
            }
    }
}

static void draw(void)
{
    if (!G) {
        sp_clear(sp_th.bg);
        sp_text_c(SP_F_M, SP_W / 2, 130, "NO MEMORY", SP_RED);
        return;
    }
    cam_x = G->x * 0.42f;
    cam_y = G->y * 0.38f + 1.4f;
    draw_sky();
    draw_world();
    draw_things();
    draw_fighter();

    for (int i = 0; i < G->n_spark; i++) {
        const spark_t *s = &G->spark[i];
        int a = (int)(s->life / 0.62f * 256.0f);
        sp_fill_add((int)s->x + G->shake_x - s->size / 2, (int)s->y + G->shake_y - s->size / 2,
                    s->size, s->size, sp_scale(s->col, a > 256 ? 256 : a));
    }
    if (G->flash > 0.02f)
        sp_fill_add(0, 0, SP_W, SP_H, sp_scale(G->flash_col, (int)(G->flash * 150.0f)));

    /* the head-up display: score, shield, chain lock */
    sp_hud_row("SCORE", sp_fmt("%d", (int)G->score), "SHIELD", "", "LOCK",
               G->charge >= 100.0f ? "READY" : sp_fmt("%d%%", (int)G->charge));
    for (int i = 0; i < 4; i++) {
        int x = 96 + i * 13, y = 27;
        if (i < G->shield) {
            sp_fill(x, y, 10, 5, sp_th.accent);
            sp_frame(x - 1, y - 1, 12, 7, sp_scale(sp_th.accent, 90));
        } else
            sp_frame(x, y, 10, 5, sp_th.dim);
    }
    if (G->over)
        return;
    if (G->charge >= 100.0f && !G->dying) {
        if ((int)(G->time * 3.0f) % 3 != 2)
            sp_banner(SP_W / 2, 246, "B: CHAIN LOCK!", COL_GOLD);
    } else {
        sp_text_r(SP_F_S, 86, 260, "LOCK", SP_MUTED);
        sp_bar(92, 263, 90, 4, G->charge / 100.0f, COL_GOLD);
    }
    if (G->intro_t > 0)
        sp_banner(SP_W / 2, 62, "LAUNCH!", sp_th.bright);
}

static int32_t score(void) { return G ? (int32_t)G->score : 0; }

static const char *verdict(void) { return "HULL BREACHED"; }

/* the card: the grid running towards the horizon, the fighter, a drone */
static void icon(int cx, int cy, float t)
{
    int hy = cy - 8, by = cy + 46;
    for (int i = -5; i <= 5; i++) {
        /* from the horizon to the lower edge, cut at the card's sides */
        int x0 = i * 6, x1 = i * 36, y1 = by;
        int ax = x1 < 0 ? -x1 : x1;
        if (ax > 98) {
            y1 = hy + (by - hy) * (98 - (ax / 6)) / (ax - ax / 6);
            x1 = x1 < 0 ? -98 : 98;
        }
        sp_line_add(cx + x0, hy, cx + x1, y1, sp_th.dim);
    }
    float off = t * 1.5f - floorf(t * 1.5f);
    for (int n = 1; n <= 6; n++) {
        int y = hy + (int)(54.0f / ((float)n - off + 0.01f));
        if (y > hy && y <= by)
            sp_line_add(cx - 98, y, cx + 98, y, sp_scale(sp_th.accent, 30 + (y - hy) * 2));
    }
    sp_line_add(cx - 98, hy, cx + 98, hy, sp_th.dim);

    /* a drone ahead */
    float sp = t * 3.2f;
    int ex = cx + (int)(sp_sin(t * 1.3f) * 40.0f), ey = cy - 26;
    int16_t q[8] = {
        (int16_t)(ex + (int)(9 * sp_sin(sp))), (int16_t)(ey - (int)(9 * sp_cos(sp))),
        (int16_t)(ex + (int)(7 * sp_cos(sp))), (int16_t)(ey + (int)(7 * sp_sin(sp))),
        (int16_t)(ex - (int)(9 * sp_sin(sp))), (int16_t)(ey + (int)(9 * sp_cos(sp))),
        (int16_t)(ex - (int)(7 * sp_cos(sp))), (int16_t)(ey - (int)(7 * sp_sin(sp))),
    };
    sp_glow_poly(q, 4, COL_RED);
    sp_disc(ex, ey, 2, SP_WHITE);

    /* the fighter from behind, banking as it sways */
    float sway = sp_sin(t * 0.8f);
    int sx = cx + (int)(sway * 34.0f), sy = cy + 22;
    int roll = (int)(sp_cos(t * 0.8f) * 6.0f);
    int lx = sx - 26, ly = sy + 5 + roll, rx = sx + 26, ry = sy + 5 - roll;
    /* lasers */
    if ((int)(t * 6.0f) & 1) {
        sp_line_add(sx - 12, sy, sx - 5 + (cx - sx) / 6, hy - 6, sp_th.bright);
        sp_line_add(sx + 12, sy, sx + 5 + (cx - sx) / 6, hy - 6, sp_th.bright);
    }
    sp_tri(sx, sy - 9, lx, ly, rx, ry, RGB(12, 26, 56));
    sp_glow_line(lx, ly, sx, sy - 9, sp_th.accent);
    sp_glow_line(rx, ry, sx, sy - 9, sp_th.accent);
    sp_glow_line(lx, ly, sx, sy + 9, sp_th.accent);
    sp_glow_line(rx, ry, sx, sy + 9, sp_th.accent);
    sp_line(sx - 8, sy + 3, sx, sy - 9, SP_WHITE);
    sp_line(sx + 8, sy + 3, sx, sy - 9, SP_WHITE);
    sp_line(sx - 8, sy + 3, sx + 8, sy + 3, SP_WHITE);
    sp_glow_dot(sx - 8, sy + 4, 1, sp_th.bright);
    sp_glow_dot(sx + 8, sy + 4, 1, sp_th.bright);
}

#ifdef SP_HOST
/* the test's pilot: flies around what hurts, through rings, at drones */
uint32_t vectorjet_autopilot(void)
{
    if (!G || G->dying)
        return 0;
    float spd = G->flight_speed + (G->score * 0.0015f < 35.0f ? G->score * 0.0015f : 35.0f);
    float wx = G->tx, wy = G->ty;
    bool have = false;
    float best = 1e9f;
    /* a target: the nearest ring, else the nearest drone still ahead */
    for (int i = 0; i < G->n_ring; i++)
        if (!G->ring[i].passed && G->ring[i].z > SHIP_Z && G->ring[i].z < 150.0f && G->ring[i].z < best) {
            best = G->ring[i].z; wx = G->ring[i].x; wy = G->ring[i].y; have = true;
        }
    if (!have)
        for (int i = 0; i < G->n_enemy; i++)
            if (G->enemy[i].z > 40.0f && G->enemy[i].z < best) {
                best = G->enemy[i].z; wx = G->enemy[i].x; wy = G->enemy[i].y; have = true;
            }
    /* what is in the way */
    for (int i = 0; i < G->n_obst; i++) {
        const obst_t *o = &G->obst[i];
        float tt = (o->z - SHIP_Z) / spd;
        if (tt > 1.4f || o->z < SHIP_Z - 4.0f)
            continue;
        if (o->hbar) {
            if (fabsf(wy - o->y) < 2.6f)
                wy = o->y > 0.7f ? o->y - 3.2f : o->y + 3.2f;
        } else if (fabsf(wx - o->x) < 3.4f)
            wx = o->x > 0 ? o->x - 4.2f : o->x + 4.2f;
    }
    for (int i = 0; i < G->n_eshot; i++) {
        const eshot_t *s = &G->eshot[i];
        float tt = (s->z - SHIP_Z) / (spd * 1.45f);
        if (tt > 0.7f || tt < -0.1f)
            continue;
        float ax = s->x + s->vx * tt, ay = s->y + s->vy * tt;
        if (fabsf(ax - wx) < 2.6f && fabsf(ay - wy) < 2.6f)
            wx = ax > 0 ? ax - 3.6f : ax + 3.6f;
    }
    for (int i = 0; i < G->n_enemy; i++) {
        const enemy_t *e = &G->enemy[i];
        if (e->z < 38.0f && e->z > SHIP_Z - 4.0f && fabsf(e->x - wx) < 3.6f && fabsf(e->y - wy) < 3.2f)
            wy = e->y > 0.7f ? e->y - 4.0f : e->y + 4.0f;
    }
    uint32_t b = 0;
    if (wx > G->tx + 0.4f) b |= SP_RIGHT;
    if (wx < G->tx - 0.4f) b |= SP_LEFT;
    if (wy > G->ty + 0.4f) b |= SP_UP;
    if (wy < G->ty - 0.4f) b |= SP_DOWN;
    static int tap;
    if (G->charge >= 100.0f && G->n_enemy >= 2 && (++tap & 7) == 0)
        b |= SP_B;
    return b;
}
int vectorjet_kills(void) { return G ? G->kills : 0; }
#endif

const sp_game_t game_vectorjet = {
    .name = "VECTORJET", .sub = "3D RAIL SHOOTER",
    .help = { "STICK: FLY - LASERS AUTO-FIRE", "GOLD RINGS: SHIELD + LOCK", "B: CHAIN LOCK WHEN READY" },
    .unit = "", .decimals = 0,
    .start = start, .update = update, .draw = draw, .score = score,
    .verdict = verdict, .icon = icon,
};
