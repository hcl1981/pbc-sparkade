/* bastionz.c -- BASTION Z: 360 ARC CORE.
 *
 * A core in the middle, enemies dive at it from all sides. Joystick left
 * and right turn an aiming beam (right is clockwise), B fires chain
 * lightning at the nearest enemy inside the beam's cone (it jumps on to
 * neighbours), A releases the EMP nova once it is charged.
 *
 * Lengths are the original's times 0.6 (360 x 420 page -> 240 x 236 field).
 */
#include <math.h>
#include <stdio.h>
#include "../sp.h"

#define SC       0.6f
#define CX       120
#define CY       152
#define CORE_R   19.0f
#define SPAWN_R  196.0f         /* hypot(w, h) * 0.54 + 28, scaled: off screen everywhere */
#define CHAIN_D  93.0f          /* 155 */
#define CONE     0.436f         /* half angle of the lock-on cone (25 deg, as on the page) */
#define AIM_W    4.6f           /* rad/s the beam turns */

enum { K_SHARD, K_SPIRAL, K_SPLIT, K_ARMOR, K_MINI };

typedef struct {
    float x, y, r, speed, swirl, spin, flash;
    uint8_t kind, hp, mark;
} enemy_t;
typedef struct { float x0, y0, x1, y1, life, max; uint32_t seed; uint8_t gold; } bolt_t;
typedef struct { float r, max_r, life, max; px_t col; } wave_t;
typedef struct { float x, y, vx, vy, life; px_t col; } part_t;
typedef struct { float x, y, life; int pts; uint8_t gold; } pop_t;

#define MAX_E 40
#define MAX_B 24
#define MAX_W 4
#define MAX_P 96
#define MAX_POP 8

static const struct {
    float spawn, speed, beat;
    int shields, jumps, jag, flicker;
    uint8_t dr, dg, db;         /* the "danger" colour of plain enemies */
    uint8_t or_, og, ob;        /* the EMP arc while charging */
} cfgs[3] = {
    { 1.05f,  76 * SC, 60.0f / 134, 5, 2, 5, 18, 255, 59, 92,   255, 209, 102 },
    { 0.78f, 102 * SC, 60.0f / 148, 4, 2, 6, 26, 255, 224, 102, 56, 242, 255 },
    { 0.56f, 128 * SC, 60.0f / 160, 3, 3, 8, 34, 255, 42, 85,   0, 245, 212 },
};

static enemy_t en[MAX_E];
static bolt_t bolts[MAX_B];
static wave_t waves[MAX_W];
static part_t parts[MAX_P];
static pop_t pops[MAX_POP];
static int n_en, n_bolt, part_next, pop_next;

static int md, pts, wave, wave_kills, wave_target, shields, combo, lock;
static float combo_t, emp, spawn_t, tm, radar, beat_t, pulse, flash, shake;
static float aim, banner_t, dead_t;
static char banner[20];
static px_t banner_col;
static int shx, shy;            /* this frame's shake */

#define GOLD2 RGB(255, 224, 90)

static void say(const char *s, px_t c)
{
    snprintf(banner, sizeof banner, "%s", s);
    banner_col = c;
    banner_t = 1.4f;
}

static void add_bolt(float x0, float y0, float x1, float y1, float life, bool gold)
{
    if (n_bolt >= MAX_B)
        return;
    bolts[n_bolt++] = (bolt_t){ x0, y0, x1, y1, life, life, sp_rand(), gold };
}

static void add_wave(float max_r, float life, px_t col)
{
    for (int i = 0; i < MAX_W; i++)
        if (waves[i].life <= 0) {
            waves[i] = (wave_t){ CORE_R, max_r, life, life, col };
            return;
        }
}

static void burst(float x, float y, int n, float v0, float v1, px_t col)
{
    for (int i = 0; i < n; i++) {
        float a = sp_rndf() * SP_TAU, v = sp_rnd_range(v0, v1);
        part_t *p = &parts[part_next];
        part_next = (part_next + 1) % MAX_P;
        *p = (part_t){ x, y, sp_cos(a) * v, sp_sin(a) * v, sp_rnd_range(0.35f, 0.65f),
                       (i & 1) ? col : SP_WHITE };
    }
}

static void spawn(int kind, float x, float y)
{
    if (n_en >= MAX_E)
        return;
    if (kind < 0) {
        float a = sp_rndf() * SP_TAU, r = sp_rndf();
        x = CX + sp_cos(a) * SPAWN_R;
        y = CY + sp_sin(a) * SPAWN_R;
        if (wave >= 3 && r < 0.2f) kind = K_ARMOR;
        else if (wave >= 2 && r < 0.42f) kind = K_SPLIT;
        else if (r < 0.65f) kind = K_SPIRAL;
        else kind = K_SHARD;
    }
    float spd = cfgs[md].speed * (1 + (float)(wave - 1) * 0.085f);
    int hp = 1;
    float rad = 14;
    switch (kind) {
    case K_ARMOR:  hp = 3; rad = 21; spd *= 0.62f; break;
    case K_SPLIT:  rad = 17; spd *= 0.85f; break;
    case K_SPIRAL: rad = 13; spd *= 0.95f; break;
    case K_MINI:   rad = 10; spd *= 1.25f; break;
    }
    enemy_t *e = &en[n_en++];
    *e = (enemy_t){ .x = x, .y = y, .r = rad * SC, .speed = spd, .spin = sp_rndf() * SP_TAU,
                    .kind = (uint8_t)kind, .hp = (uint8_t)hp };
    if (kind == K_SPIRAL)
        e->swirl = sp_rnd(2) ? 0.72f : -0.72f;
}

static void kill(int i, bool by_emp)
{
    enemy_t e = en[i];
    en[i] = en[--n_en];

    if (combo < 12) combo++;
    combo_t = 2.4f;
    int p = (e.kind == K_ARMOR ? 300 : e.kind == K_SPLIT ? 180 : 100) * combo;
    pts += p;
    if (!by_emp) {
        emp += e.kind == K_ARMOR ? 14.0f : 6.5f;
        if (emp >= 100) {
            if (emp - (e.kind == K_ARMOR ? 14.0f : 6.5f) < 100)
                sp_sfx_pick();
            emp = 100;
        }
    }
    burst(e.x, e.y, by_emp ? 5 : 9, 60 * SC, 270 * SC, sp_th.accent);
    pops[pop_next] = (pop_t){ e.x, e.y, 0.75f, p, combo >= 4 };
    pop_next = (pop_next + 1) % MAX_POP;

    if (e.kind == K_SPLIT && !by_emp)
        for (int k = 0; k < 2; k++) {
            float a = sp_rndf() * SP_TAU;
            spawn(K_MINI, e.x + sp_cos(a) * 26 * SC, e.y + sp_sin(a) * 26 * SC);
        }

    if (++wave_kills >= wave_target) {
        wave++;
        wave_kills = 0;
        wave_target = 14 + wave * 5;
        sp_tone(659, 55); sp_tone(880, 55); sp_tone(1319, 110);
        flash = 0.32f;
        say(sp_fmt("WAVE %d", wave), sp_th.bright);
    }
}

static float wrap(float a)
{
    while (a > SP_PI) a -= SP_TAU;
    while (a < -SP_PI) a += SP_TAU;
    return a;
}

/* The enemy the beam points at: on screen, inside the cone (or touched by
 * the beam itself), the one nearest to the core. */
static int find_lock(void)
{
    float ax = sp_cos(aim), ay = sp_sin(aim), best = 1e9f;
    int hit = -1;
    for (int i = 0; i < n_en; i++) {
        const enemy_t *e = &en[i];
        if (e->x < 4 || e->x > SP_W - 4 || e->y < 46 || e->y > SP_H - 4)
            continue;
        float dx = e->x - CX, dy = e->y - CY;
        float along = dx * ax + dy * ay, side = fabsf(dx * ay - dy * ax);
        if (along <= 0)
            continue;
        float d = sqrtf(dx * dx + dy * dy);
        if (fabsf(wrap(atan2f(dy, dx) - aim)) > CONE && side > e->r + 4)
            continue;
        if (d < best) { best = d; hit = i; }
    }
    return hit;
}

static void fire(void)
{
    int t = find_lock();
    if (t < 0) {                /* a miss still arcs out, and costs the combo */
        add_bolt(CX, CY, CX + sp_cos(aim) * 150, CY + sp_sin(aim) * 150, 0.16f, false);
        sp_sweep(1300, 800, 20);
        combo = 1;
        return;
    }
    enemy_t *cur = &en[t];
    add_bolt(CX, CY, cur->x, cur->y, 0.22f, false);
    cur->hp--; cur->flash = 1; cur->mark = 1;

    bool chained = false;
    for (int j = 0; j < cfgs[md].jumps; j++) {
        enemy_t *nx = NULL;
        float min = CHAIN_D * CHAIN_D;
        for (int i = 0; i < n_en; i++) {
            enemy_t *c = &en[i];
            if (c->mark)
                continue;
            float d = (c->x - cur->x) * (c->x - cur->x) + (c->y - cur->y) * (c->y - cur->y);
            if (d < min) { min = d; nx = c; }
        }
        if (!nx)
            break;
        chained = true;
        add_bolt(cur->x, cur->y, nx->x, nx->y, 0.24f, true);
        nx->hp--; nx->flash = 1; nx->mark = 1;
        cur = nx;
    }
    if (chained) {
        sp_sweep(2200, 700, 44);
        if (shake < 0.1f) shake = 0.1f;
    } else
        sp_sweep(1600, 700, 28);
    if (pulse < 0.7f) pulse = 0.7f;

    /* from the back: kill() moves the last one into the gap, minis come behind */
    for (int i = n_en - 1; i >= 0; i--)
        if (en[i].mark) {
            en[i].mark = 0;
            if (en[i].hp == 0)
                kill(i, false);
        }
}

static void nova(void)
{
    emp = 0;
    sp_noise(40); sp_sweep(2400, 160, 300);
    flash = 0.75f;
    shake = 0.45f;
    add_wave(230, 0.55f, GOLD2);
    for (int k = 0; k < 12; k++) {
        float a = (float)k / 12 * SP_TAU + sp_rndf() * 0.2f;
        add_bolt(CX, CY, CX + sp_cos(a) * 170, CY + sp_sin(a) * 170, 0.35f, true);
    }
    while (n_en)
        kill(n_en - 1, true);
    say("EMP NOVA!", GOLD2);
}

static void start(int mode)
{
    md = mode;
    pts = 0; wave = 1; wave_kills = 0; wave_target = 14;
    shields = cfgs[md].shields;
    combo = 1; combo_t = 0; emp = 0;
    spawn_t = 0.6f; tm = 0; radar = 0; beat_t = 0;
    pulse = 0.8f; flash = 0.28f; shake = 0;
    aim = -SP_PI / 2; dead_t = 0; lock = -1;
    n_en = n_bolt = part_next = pop_next = 0;
    for (int i = 0; i < MAX_W; i++) waves[i].life = 0;
    for (int i = 0; i < MAX_P; i++) parts[i].life = 0;
    for (int i = 0; i < MAX_POP; i++) pops[i].life = 0;
    say("WAVE 1", sp_th.bright);
}

static bool update(const sp_in_t *in, float dt)
{
    tm += dt;
    radar -= dt * 42 * SC;
    if (radar < 0) radar += 80 * SC;
    pulse = fmaxf(0, pulse - dt * 4.5f);
    flash = fmaxf(0, flash - dt * 2.2f);
    shake = fmaxf(0, shake - dt);
    banner_t -= dt;

    for (int i = n_bolt - 1; i >= 0; i--)
        if ((bolts[i].life -= dt) <= 0)
            bolts[i] = bolts[--n_bolt];
    for (int i = 0; i < MAX_W; i++)
        if (waves[i].life > 0) waves[i].life -= dt;
    float damp = fmaxf(0, 1 - 3.7f * dt);       /* 0.94 per frame at 60 Hz */
    for (int i = 0; i < MAX_P; i++) {
        part_t *p = &parts[i];
        if (p->life <= 0) continue;
        p->x += p->vx * dt; p->y += p->vy * dt;
        p->vx *= damp; p->vy *= damp;
        p->life -= dt;
    }
    for (int i = 0; i < MAX_POP; i++)
        if (pops[i].life > 0) { pops[i].y -= 32 * SC * dt; pops[i].life -= dt; }

    if (dead_t > 0) {           /* the core has burst: let it be seen, then end */
        dead_t -= dt;
        return dead_t > 0;
    }

    beat_t += dt;
    if (beat_t >= cfgs[md].beat) { beat_t -= cfgs[md].beat; pulse = 1; }

    if (combo_t > 0 && (combo_t -= dt) <= 0)
        combo = 1;

    /* left and right turn the beam: right is clockwise */
    if (in->dx)
        aim = wrap(aim + (float)in->dx * AIM_W * dt);

    if (in->pressed & SP_B)     /* one press, one shot: holding B does nothing */
        fire();
    if ((in->pressed & SP_A) && emp >= 100)
        nova();

    if ((spawn_t -= dt) <= 0) {
        spawn(-1, 0, 0);
        float wf = fmaxf(0.36f, 1 - (float)(wave - 1) * 0.08f);
        spawn_t = cfgs[md].spawn * wf * sp_rnd_range(0.75f, 1.25f);
    }

    for (int i = n_en - 1; i >= 0; i--) {
        enemy_t *e = &en[i];
        e->spin += dt * 3.5f;
        e->flash = fmaxf(0, e->flash - dt * 6);
        float dx = CX - e->x, dy = CY - e->y;
        float dist = sqrtf(dx * dx + dy * dy);
        if (dist < 1) dist = 1;
        float nx = dx / dist, ny = dy / dist;
        e->x += (nx - ny * e->swirl) * e->speed * dt;
        e->y += (ny + nx * e->swirl) * e->speed * dt;

        if (dist < CORE_R + e->r) {
            en[i] = en[--n_en];
            shields--;
            combo = 1;
            flash = 0.62f;
            shake = 0.35f;
            add_wave(150 * SC, 0.35f, SP_RED);
            if (shields <= 0) {
                sp_sfx_die();
                burst(CX, CY, 40, 40, 190, sp_th.accent);
                add_wave(200, 0.7f, sp_th.bright);
                flash = 0.9f;
                shake = 0.6f;
                dead_t = 0.8f;
                lock = -1;
                return true;
            }
            sp_sfx_bad();
        }
    }
    lock = find_lock();
    return true;
}

/* ---- drawing ---------------------------------------------------------------- */
static void ngon(int16_t *xy, float x, float y, float r, int n, float rot)
{
    for (int k = 0; k < n; k++) {
        float a = (float)k / (float)n * SP_TAU + rot;
        xy[2 * k] = (int16_t)(x + sp_cos(a) * r + 0.5f);
        xy[2 * k + 1] = (int16_t)(y + sp_sin(a) * r + 0.5f);
    }
}

static px_t enemy_col(int kind)
{
    if (kind == K_ARMOR) return RGB(255, 165, 35);
    if (kind == K_SPLIT) return RGB(255, 70, 210);
    return RGB(cfgs[md].dr, cfgs[md].dg, cfgs[md].db);
}

static void draw_core(int cx, int cy, float r, float t, uint32_t tick, bool alive)
{
    sp_disc_add(cx, cy, (int)(r * 1.9f), sp_scale(sp_th.accent, 26));
    sp_disc_add(cx, cy, (int)(r * 1.4f), sp_scale(sp_th.accent, 44));
    if (!alive)
        return;
    int16_t xy[12];
    ngon(xy, (float)cx, (float)cy, r, 6, t * 0.6f);
    sp_poly_fill(xy, 6, RGB(6, 16, 36));
    /* the crackling rim: every side a small bolt of three pieces */
    for (int i = 0; i < 6; i++) {
        int x0 = xy[2 * i], y0 = xy[2 * i + 1];
        int x1 = xy[2 * ((i + 1) % 6)], y1 = xy[2 * ((i + 1) % 6) + 1];
        int px = x0, py = y0;
        for (int k = 1; k <= 3; k++) {
            int qx = x0 + (x1 - x0) * k / 3, qy = y0 + (y1 - y0) * k / 3;
            if (k < 3) {
                uint32_t h = sp_hash(tick * 19u + (uint32_t)i * 37u + (uint32_t)k);
                qx += (int)(h & 7) - 3 + ((cx - qx) * ((int)(h >> 4 & 3) - 1)) / 8;
                qy += (int)(h >> 8 & 7) - 3;
            }
            sp_glow_line(px, py, qx, qy, sp_th.accent);
            px = qx; py = qy;
        }
    }
}

static void draw(void)
{
    const float maxr = 215;
    uint32_t tick = (uint32_t)(tm * (float)cfgs[md].flicker);
    sp_backdrop(0);

    shx = shy = 0;
    if (shake > 0) {
        int m = (int)(10 * SC * shake / 0.35f) + 1;
        shx = sp_rnd(2 * m + 1) - m;
        shy = sp_rnd(2 * m + 1) - m;
    }
    int cx = CX + shx, cy = CY + shy;

    /* radar: rings running inwards, six slowly turning rays */
    for (float r = CORE_R + radar; r < maxr; r += 80 * SC) {
        int f = (int)((1 - r / maxr) * (90 + pulse * 40));
        sp_circle_add(cx, cy, (int)r, sp_scale(sp_th.accent, f));
    }
    for (int i = 0; i < 6; i++) {
        float a = (float)i / 6 * SP_TAU + tm * 0.04f, c = sp_cos(a), s = sp_sin(a);
        sp_line_add(cx + (int)(c * CORE_R), cy + (int)(s * CORE_R),
                    cx + (int)(c * maxr), cy + (int)(s * maxr), sp_th.faint);
    }

    /* the aiming beam and its cone */
    if (dead_t <= 0) {
        float c = sp_cos(aim), s = sp_sin(aim);
        for (int k = -1; k <= 1; k += 2) {
            float a = aim + (float)k * CONE, ec = sp_cos(a), es = sp_sin(a);
            sp_line_add(cx + (int)(ec * 30), cy + (int)(es * 30),
                        cx + (int)(ec * 180), cy + (int)(es * 180), sp_th.faint);
        }
        for (int d = 28; d < 180; d += 10)      /* dashes */
            sp_line_add(cx + (int)(c * (float)d), cy + (int)(s * (float)d),
                        cx + (int)(c * (float)(d + 5)), cy + (int)(s * (float)(d + 5)),
                        lock >= 0 ? sp_th.accent : sp_th.dim);
        int16_t tri[6];
        ngon(tri, (float)cx + c * 30, (float)cy + s * 30, 4, 3, aim);
        sp_poly_fill(tri, 3, sp_th.bright);
    }

    for (int i = 0; i < MAX_W; i++) {
        const wave_t *w = &waves[i];
        if (w->life <= 0) continue;
        float t = 1 - w->life / w->max;
        int r = (int)(w->r + (w->max_r - w->r) * t);
        px_t c = sp_scale(w->col, (int)((1 - t) * 220));
        sp_glow_circle(cx, cy, r, c);
        if (t < 0.6f)
            sp_circle_add(cx, cy, r - 1, c);
    }

    for (int i = 0; i < n_en; i++) {
        const enemy_t *e = &en[i];
        int ex = (int)e->x + shx, ey = (int)e->y + shy;
        if (ex < -30 || ex > SP_W + 30 || ey < -30 || ey > SP_H + 30)
            continue;
        px_t col = enemy_col(e->kind);
        int16_t xy[12];
        int sides = e->kind == K_ARMOR ? 6 : e->kind == K_SPLIT ? 4 : 3;
        sp_disc_add(ex, ey, (int)(e->r * 1.7f), sp_scale(col, 50));
        ngon(xy, (float)ex, (float)ey, e->r, sides, e->spin);
        sp_poly_fill(xy, sides, e->flash > 0.1f ? SP_WHITE : RGB(10, 12, 24));
        sp_glow_poly(xy, sides, col);
        if (e->kind == K_ARMOR && e->hp > 1)
            sp_text_c(SP_F_S, ex, ey - 5, e->hp == 3 ? "3" : "2", SP_WHITE);
        if (i == lock) {        /* lock-on brackets */
            int q = (int)e->r + 5;
            for (int k = 0; k < 4; k++) {
                int sx = (k & 1) ? 1 : -1, sy = (k & 2) ? 1 : -1;
                sp_line(ex + sx * q, ey + sy * q, ex + sx * (q - 4), ey + sy * q, SP_WHITE);
                sp_line(ex + sx * q, ey + sy * q, ex + sx * q, ey + sy * (q - 4), SP_WHITE);
            }
        }
    }

    for (int i = 0; i < n_bolt; i++) {
        const bolt_t *b = &bolts[i];
        int a = (int)(b->life / b->max * 256);
        px_t c = sp_scale(b->gold ? GOLD2 : sp_th.accent, a < 60 ? 60 : a);
        sp_bolt((int)b->x0 + shx, (int)b->y0 + shy, (int)b->x1 + shx, (int)b->y1 + shy,
                cfgs[md].jag, b->seed + tick * 13u, c);
    }

    float cr = CORE_R * (1 + pulse * 0.07f);
    if (dead_t <= 0 && emp > 0) {       /* the charge, as an arc around the core */
        px_t c = emp >= 100 ? GOLD2 : sp_scale(RGB(cfgs[md].or_, cfgs[md].og, cfgs[md].ob), 190);
        int n = (int)(emp * 0.48f), rr = (int)cr + 6;
        float pa = -SP_PI / 2;
        int px = cx + (int)(sp_cos(pa) * (float)rr), py = cy + (int)(sp_sin(pa) * (float)rr);
        for (int k = 1; k <= n; k++) {
            float a = -SP_PI / 2 + (float)k / 48 * SP_TAU;
            int qx = cx + (int)(sp_cos(a) * (float)rr), qy = cy + (int)(sp_sin(a) * (float)rr);
            sp_line(px, py, qx, qy, c);
            sp_line(px, py + 1, qx, qy + 1, c);
            px = qx; py = qy;
        }
    }
    draw_core(cx, cy, cr, tm, tick, dead_t <= 0 && shields > 0);
    if (dead_t <= 0 && shields > 0)
        sp_disc(cx, cy, 5 + (int)(pulse * 2.5f), SP_WHITE);

    for (int i = 0; i < MAX_P; i++) {
        const part_t *p = &parts[i];
        if (p->life <= 0) continue;
        int a = (int)(p->life / 0.65f * 256);
        sp_fill_add((int)p->x + shx, (int)p->y + shy, 2, 2, sp_scale(p->col, a > 256 ? 256 : a));
    }
    for (int i = 0; i < MAX_POP; i++) {
        const pop_t *p = &pops[i];
        if (p->life <= 0) continue;
        int x = sp_clampi((int)p->x, 24, SP_W - 24), y = sp_clampi((int)p->y - 10, 58, SP_H - 34);
        sp_text_c(SP_F_S, x, y, sp_fmt("+%d", p->pts),
                  sp_scale(p->gold ? GOLD2 : SP_WHITE, (int)(p->life / 0.75f * 256)));
    }

    if (flash > 0.02f) {
        int v = (int)(flash * 150);
        sp_fill_add(0, 0, SP_W, SP_H, RGB(v, v, v));
    }

    /* ---- HUD ---- */
    char sc[12], cb[8];
    if (pts < 1000000)
        snprintf(sc, sizeof sc, "%d", pts);
    else                        /* seven digits do not fit the box */
        snprintf(sc, sizeof sc, "%d.%02dM", pts / 1000000, pts / 10000 % 100);
    snprintf(cb, sizeof cb, "%dx", combo);
    sp_hud_row("SCORE", sc, "COMBO", cb, "SHIELD", "");
    for (int i = 0; i < shields; i++) {         /* the page's row of bolts */
        int x = 165 + i * 10, y = 25;
        for (int o = 0; o < 2; o++) {
            sp_line(x + 4 + o, y, x + o, y + 5, GOLD2);
            sp_line(x + o, y + 5, x + 5 + o, y + 4, GOLD2);
            sp_line(x + 5 + o, y + 4, x + 1 + o, y + 10, GOLD2);
        }
    }
    sp_text(SP_F_S, 16, 47, sp_fmt("WAVE %d", wave), SP_MUTED);

    if (dead_t <= 0 && shields > 0) {
        bool ready = emp >= 100;
        px_t c = ready ? GOLD2 : sp_th.accent;
        if (ready) {
            if ((int)(tm * 4) & 1)
                sp_text_c(SP_F_S, SP_W / 2, 251, "EMP NOVA READY: A", GOLD2);
        } else
            sp_text_c(SP_F_S, SP_W / 2, 251, sp_fmt("EMP %d%%", (int)emp), SP_MUTED);
        sp_bar(70, 263, 100, 4, emp / 100, c);
    }
    if (banner_t > 0)
        sp_banner(SP_W / 2, 66, banner, banner_col);
}

static int32_t score(void) { return pts; }
static const char *verdict(void) { return "CORE BREACHED"; }

static void icon(int cx, int cy, float t)
{
    uint32_t tick = (uint32_t)(t * 14);
    int16_t xy[12];
    sp_disc_add(cx, cy, 22, sp_scale(sp_th.accent, 30));
    ngon(xy, (float)cx, (float)cy, 13, 6, t * 0.6f);
    sp_poly_fill(xy, 6, RGB(6, 16, 36));
    sp_glow_poly(xy, 6, sp_th.accent);
    sp_disc(cx, cy, 4, SP_WHITE);
    static const px_t cols[3] = { SP_RED, RGB(255, 70, 210), RGB(255, 165, 35) };
    int struck = (int)(t * 1.6f) % 5;
    for (int i = 0; i < 5; i++) {
        float ph = t * 0.22f + (float)i * 0.37f;
        ph -= floorf(ph);
        float a = (float)i * 1.9f + 0.4f, d = 92 - ph * 66;
        int ex = cx + (int)(sp_cos(a) * d), ey = cy + (int)(sp_sin(a) * d * 0.5f);
        int sides = i % 3 == 2 ? 6 : i % 3 == 1 ? 4 : 3;
        ngon(xy, (float)ex, (float)ey, sides == 6 ? 7 : 5, sides, t * 3.5f + (float)i);
        sp_glow_poly(xy, sides, cols[i % 3]);
        if (i == struck)
            sp_bolt(cx, cy, ex, ey, 4, tick, sp_th.bright);
    }
}

#ifdef SP_HOST
/* for the self-playing test: the angle to the most urgent enemy on screen,
 * the beam's angle, whether something is locked, whether the EMP is ready */
int bastionz_probe(float *want, float *beam, int *ready, int *count)
{
    float best = 1e9f;
    int hit = 0;
    for (int i = 0; i < n_en; i++) {
        float dx = en[i].x - CX, dy = en[i].y - CY, d = dx * dx + dy * dy;
        if (en[i].x < 0 || en[i].x > SP_W || en[i].y < 44 || en[i].y > SP_H)
            continue;
        if (d < best) { best = d; *want = atan2f(dy, dx); hit = 1; }
    }
    *beam = aim;
    *ready = emp >= 100;
    *count = n_en;
    return hit | (lock >= 0 ? 2 : 0);
}
#endif

const sp_game_t game_bastionz = {
    .name = "BASTION Z", .sub = "360 ARC CORE",
    .help = { "LEFT/RIGHT: TURN THE BEAM", "B: CHAIN LIGHTNING", "A: EMP NOVA WHEN CHARGED" },
    .unit = "", .decimals = 0,
    .start = start, .update = update, .draw = draw, .score = score,
    .verdict = verdict, .icon = icon,
};
