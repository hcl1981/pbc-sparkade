/* zapbrick.c -- ZAPBRICK: ARC BREAKER.
 *
 * The page's chain-lightning brick breaker (original/zapbrick.html) brought
 * to 240 x 280: every length is 2/3 of the page at 360 x 420. Bricks are
 * rectangles of live lightning, golden capacitors arc over to their
 * neighbours, capsules give 3x ORB, CHAIN, WIDE and LASER.
 */
#include <math.h>
#include <string.h>
#include "../sp.h"

#define COLS 9
#define ROWS 8
#define SC   (2.0f / 3.0f)          /* page pixels -> ours */

/* the arena: rails at x = 2 and 237 and y = 44 */
#define AL   3.0f
#define AR   237.0f
#define AT   45.0f
#define BX0  5                      /* bricks: 22 x 12, 4 apart */
#define BY0  54
#define BW   22
#define BH   12
#define PX   26
#define PYS  16
#define PADY 260.0f
#define BR   5.0f                   /* the orb */
#define MAXBALL 8
#define TRAIL 8
#define NPART 160
#define NCHAIN 16
#define NIMPACT 16
#define NLASER 16
#define NDROP 4
#define NMOTE 16

enum { K_NONE, K_STD, K_ARMOR, K_VOLT };
enum { P_MULTI, P_CHAIN, P_WIDE, P_LASER };

typedef struct {
    float speed, maxspeed, padw, drop;
    int hz;                         /* flicker */
    int jag, nseg;                  /* of a brick's edges */
    px_t a, b, armor, orb;
} cfg_t;

static const cfg_t cfgs[3] = {
    { 310 * SC, 470 * SC, 0.28f * 234, 0.22f, 16, 1, 4,
      RGB(20, 145, 225), RGB(0, 200, 195), RGB(155, 220, 255), RGB(255, 209, 102) },
    { 380 * SC, 550 * SC, 0.245f * 234, 0.24f, 24, 2, 4,
      RGB(235, 38, 72), RGB(245, 128, 30), RGB(255, 165, 175), RGB(56, 242, 255) },
    { 450 * SC, 630 * SC, 0.215f * 234, 0.26f, 34, 2, 6,
      RGB(175, 58, 245), RGB(235, 48, 175), RGB(228, 170, 255), RGB(0, 245, 212) },
};

#define C_VOLT  RGB(255, 206, 48)
#define C_CHAIN RGB(255, 224, 102)

static const char *const pw_label[4] = { "3X ORB", "CHAIN", "WIDE", "LASER" };
static const px_t pw_col[4] = { RGB(56, 189, 248), RGB(255, 224, 102), RGB(52, 211, 153), RGB(255, 77, 109) };

typedef struct { uint8_t kind, hp; float flash; } brick_t;
typedef struct {
    float x, y, vx, vy;
    bool stuck;
    uint8_t tn;
    int16_t tx[TRAIL], ty[TRAIL];
} ball_t;
typedef struct { float x, y; uint8_t type; } drop_t;
typedef struct { float x, y; } laser_t;
typedef struct { int16_t x0, y0, x1, y1; float life, max; uint16_t seed; uint8_t gold; } bolt_t;
typedef struct { float x, y, vx, vy, life, max; px_t col; } part_t;
typedef struct { float x, y, vx, vy, ph; } mote_t;

static const cfg_t *cfg;
static int mode_now;
static brick_t bricks[ROWS][COLS];
static int nbricks;
static ball_t balls[MAXBALL];
static int nballs;
static drop_t drops[NDROP];
static int ndrops;
static laser_t lasers[NLASER];
static int nlasers;
static bolt_t chains[NCHAIN], impacts[NIMPACT], ambient;
static part_t *parts;               /* NPART, from sp_alloc */
static int npart;
static mote_t motes[NMOTE];

static int level, pts, lives, combo;
static float tm, flash, shake, amb_t;
static float wide_t, chain_t, laser_t_, laser_cd;
static float pad_x, pad_w, pad_v;
static int pad_dir;
static bool over;
static char ban_txt[24];
static float ban_t;
static px_t ban_col;
static float snd_free;
static int snd_prio;

/* ---- sound: one voice, so the more important effect wins --------------------- */
static bool snd(int ms, int prio)
{
    if (tm < snd_free) {
        if (prio < snd_prio)
            return false;
        sp_snd_flush();
    }
    snd_free = tm + (float)ms * 0.001f;
    snd_prio = prio;
    return true;
}

static void snd_paddle(void) { if (snd(55, 1)) sp_sweep(240, 380, 55); }

static void snd_brick(void)
{
    static const uint16_t base[13] = { 320, 339, 360, 381, 404, 428, 454, 481, 510, 541, 573, 607, 644 };
    unsigned b = base[combo > 12 ? 12 : combo];
    if (snd(60, 1)) sp_sweep(b, b * 27 / 20, 60);
}

static void snd_chain(void)
{
    if (!snd(126, 2))
        return;
    for (unsigned i = 0; i < 9; i++) {
        sp_tone(220 - i * 12 + (i & 1) * 92, 9);
        sp_noise(5);
    }
}

static void snd_laser(void) { if (snd(40, 0)) sp_sweep(880, 280, 40); }
static void snd_power(void) { if (snd(140, 2)) { sp_tone(440, 45); sp_tone(587, 45); sp_tone(880, 50); } }
static void snd_lose(void)  { if (snd(360, 3)) sp_sweep(260, 42, 360); }
static void snd_clear(void)
{
    if (snd(280, 3)) { sp_tone(330, 65); sp_tone(440, 65); sp_tone(554, 65); sp_tone(659, 85); }
}

/* ---- small things ------------------------------------------------------------- */
static void banner(const char *s, px_t c)
{
    strncpy(ban_txt, s, sizeof ban_txt - 1);
    ban_txt[sizeof ban_txt - 1] = 0;
    ban_col = c;
    ban_t = 1.4f;
}

static void spark(float x, float y, float spd, float life, float max, px_t col)
{
    if (npart >= NPART || !parts)
        return;
    float a = sp_rndf() * SP_TAU;
    part_t *p = &parts[npart++];
    p->x = x; p->y = y;
    p->vx = sp_cos(a) * spd; p->vy = sp_sin(a) * spd;
    p->life = life; p->max = max; p->col = col;
}

static void impact_sparks(float x, float y, px_t col, int n)
{
    for (int i = 0; i < n; i++)
        spark(x, y, (60 + sp_rndf() * 140) * SC, 0.18f + sp_rndf() * 0.18f, 0.36f, col);
}

static void add_bolt(bolt_t *pool, int n, float x0, float y0, float x1, float y1, float life, bool gold)
{
    bolt_t *b = &pool[0];
    for (int i = 0; i < n; i++) {
        if (pool[i].life <= 0) { b = &pool[i]; break; }
        if (pool[i].life < b->life) b = &pool[i];
    }
    b->x0 = (int16_t)x0; b->y0 = (int16_t)y0; b->x1 = (int16_t)x1; b->y1 = (int16_t)y1;
    b->life = b->max = life;
    b->seed = (uint16_t)sp_rand();
    b->gold = gold;
}

static inline float brick_cx(int c) { return (float)(BX0 + c * PX) + BW * 0.5f; }
static inline float brick_cy(int r) { return (float)(BY0 + r * PYS) + BH * 0.5f; }

/* ---- levels: the page's six patterns ------------------------------------------- */
static void build_level(int lvl)
{
    ndrops = nlasers = 0;
    nbricks = 0;
    int pat = (lvl - 1) % 6;
    for (int r = 0; r < ROWS; r++) {
        for (int c = 0; c < COLS; c++) {
            brick_t *b = &bricks[r][c];
            b->kind = K_NONE; b->hp = 0; b->flash = 0;
            bool place = true;
            if (pat == 1) {                         /* diamond */
                int dc = c > 4 ? c - 4 : 4 - c;
                int dr2 = 2 * r - 7;                /* 2 * (r - 3.5) */
                if (dr2 < 0) dr2 = -dr2;
                place = 2 * dc + dr2 <= 9;
            } else if (pat == 2)                    /* twin cores */
                place = c != 4 && !(r == 0 && (c == 0 || c == 8));
            else if (pat == 3)                      /* chevron */
                place = (r + c) % 2 == 0 || r == 0 || r == ROWS - 1;
            else if (pat == 4)                      /* fortress ring */
                place = !(r >= 2 && r <= 5 && c >= 3 && c <= 5);
            else if (pat == 5)                      /* stripes */
                place = r % 2 == 0 || c % 2 == 1;
            if (!place)
                continue;
            b->kind = K_STD; b->hp = 1;
            if (sp_rndf() < 0.14f)
                b->kind = K_VOLT;
            else if (r < 2 + lvl / 3 && sp_rndf() < 0.35f + (float)lvl * 0.04f) {
                b->kind = K_ARMOR;
                b->hp = lvl >= 4 ? 3 : 2;
            }
            nbricks++;
        }
    }
}

static void ball_on_paddle(void)
{
    nballs = 1;
    ball_t *b = &balls[0];
    b->x = pad_x; b->y = PADY - 11;
    b->vx = b->vy = 0;
    b->stuck = true;
    b->tn = 0;
}

static void launch(void)
{
    float spd = cfg->speed + (float)(level - 1) * 18 * SC;
    if (spd > cfg->maxspeed) spd = cfg->maxspeed;
    bool any = false;
    for (int i = 0; i < nballs; i++) {
        ball_t *b = &balls[i];
        if (!b->stuck)
            continue;
        b->stuck = false;
        float ang = -SP_PI * 0.5f + (sp_rndf() - 0.5f) * 0.5f;
        b->vx = sp_cos(ang) * spd;
        b->vy = sp_sin(ang) * spd;
        any = true;
    }
    if (any)
        snd_paddle();
}

/* ---- a brick is hit -------------------------------------------------------------- */
static void damage(int r, int c, int depth)
{
    brick_t *b = &bricks[r][c];
    if (b->kind == K_NONE)
        return;
    b->hp--;
    b->flash = 1.0f;
    float cx = brick_cx(c), cy = brick_cy(r);

    if (b->hp > 0) {
        snd_brick();
        for (int i = 0; i < 6; i++)
            spark(cx, cy, 110 * SC, 0.25f, 0.25f, SP_WHITE);
        return;
    }

    int kind = b->kind;
    b->kind = K_NONE;
    nbricks--;
    add_bolt(impacts, NIMPACT, cx - 8, cy, cx + (sp_rndf() - 0.5f) * 12, cy + (sp_rndf() - 0.5f) * 18, 0.2f, false);
    add_bolt(impacts, NIMPACT, cx + 8, cy, cx + (sp_rndf() - 0.5f) * 12, cy + (sp_rndf() - 0.5f) * 18, 0.2f, false);
    combo++;
    int bonus = combo * 15;
    pts += (kind == K_VOLT ? 250 : kind == K_ARMOR ? 200 : 100) + (bonus > 200 ? 200 : bonus);

    for (int i = 0; i < 12; i++)
        spark(cx, cy, (60 + sp_rndf() * 190) * SC, 0.35f + sp_rndf() * 0.25f, 0.6f,
              kind == K_VOLT ? C_CHAIN : (i & 1) ? sp_th.accent : SP_WHITE);

    if (sp_rndf() < cfg->drop && ndrops < NDROP) {
        drop_t *d = &drops[ndrops++];
        d->x = cx; d->y = cy;
        d->type = (uint8_t)sp_rnd(4);
    }

    /* the cascade: a capacitor, or any brick while CHAIN is on */
    bool chain = (kind == K_VOLT || (chain_t > 0 && depth == 0)) && depth < 3;
    if (chain && nbricks > 0) {
        snd_chain();
        if (shake < 0.14f) shake = 0.14f;
        int jump = kind == K_VOLT ? 3 : 2, n = 0;
        int8_t tr[3], tc[3];
        for (int k = 0; k < jump; k++) {            /* the nearest ones, within 150 page pixels */
            float best = 100.0f * 100.0f;
            int br = -1, bc = -1;
            for (int rr = 0; rr < ROWS; rr++)
                for (int cc = 0; cc < COLS; cc++) {
                    if (bricks[rr][cc].kind == K_NONE)
                        continue;
                    bool used = false;
                    for (int j = 0; j < n; j++)
                        if (tr[j] == rr && tc[j] == cc) used = true;
                    if (used)
                        continue;
                    float dx = (float)((cc - c) * PX), dy = (float)((rr - r) * PYS);
                    float d = dx * dx + dy * dy;
                    if (d < best) { best = d; br = rr; bc = cc; }
                }
            if (br < 0)
                break;
            tr[n] = (int8_t)br; tc[n] = (int8_t)bc; n++;
        }
        for (int j = 0; j < n; j++) {
            add_bolt(chains, NCHAIN, cx, cy, brick_cx(tc[j]), brick_cy(tr[j]), 0.28f, kind == K_VOLT);
            damage(tr[j], tc[j], depth + 1);
        }
    } else
        snd_brick();
}

/* ---- start ------------------------------------------------------------------------ */
static void start(int mode)
{
    mode_now = sp_clampi(mode, 0, 2);
    cfg = &cfgs[mode_now];
    parts = sp_alloc(sizeof(part_t) * NPART);
    npart = 0;
    level = 1; pts = 0; lives = 3; combo = 0;
    tm = 0; flash = 0; shake = 0; amb_t = 1.6f;
    wide_t = chain_t = laser_t_ = laser_cd = 0;
    pad_x = (AL + AR) * 0.5f; pad_w = cfg->padw; pad_v = 0; pad_dir = 0;
    over = false;
    snd_free = 0; snd_prio = 0;
    memset(chains, 0, sizeof chains);
    memset(impacts, 0, sizeof impacts);
    memset(&ambient, 0, sizeof ambient);
    for (int i = 0; i < NMOTE; i++) {
        mote_t *m = &motes[i];
        m->x = sp_rndf() * SP_W; m->y = sp_rndf() * SP_H;
        m->vx = (sp_rndf() - 0.5f) * 0.02f * SP_W;
        m->vy = (-0.008f - sp_rndf() * 0.018f) * SP_H;
        m->ph = sp_rndf() * SP_TAU;
    }
    build_level(level);
    ball_on_paddle();
    static const char *const names[3] = { "NORMAL - LEVEL 1", "FAST - LEVEL 1", "EXTREME - LEVEL 1" };
    banner(names[mode_now], sp_th.bright);
}

static void next_level(void)
{
    level++;
    snd_clear();
    flash = 0.45f;
    wide_t = chain_t = laser_t_ = 0;
    build_level(level);
    ball_on_paddle();
    banner(sp_fmt("LEVEL %d!", level), C_CHAIN);
}

/* ---- one ball, one small step ------------------------------------------------------ */
static void ball_step(ball_t *b, float h)
{
    b->x += b->vx * h;
    b->y += b->vy * h;

    if (b->x - BR < AL) {
        b->x = AL + BR; b->vx = fabsf(b->vx);
        impact_sparks(AL, b->y, sp_th.accent, 6);
    }
    if (b->x + BR > AR) {
        b->x = AR - BR; b->vx = -fabsf(b->vx);
        impact_sparks(AR, b->y, sp_th.accent, 6);
    }
    if (b->y - BR < AT) {
        b->y = AT + BR; b->vy = fabsf(b->vy);
        impact_sparks(b->x, AT, sp_th.accent, 6);
    }

    /* the paddle: where it is hit sets the angle */
    if (b->vy > 0 && b->y + BR >= PADY - 5 && b->y - BR <= PADY + 7 &&
        b->x >= pad_x - pad_w * 0.5f - BR && b->x <= pad_x + pad_w * 0.5f + BR) {
        float hit = sp_clampf((b->x - pad_x) / (pad_w * 0.5f), -1, 1);
        float spd = sqrtf(b->vx * b->vx + b->vy * b->vy) * 1.006f;
        if (spd > cfg->maxspeed) spd = cfg->maxspeed;
        float ang = -SP_PI * 0.5f + hit * 1.12f;
        b->vx = sp_cos(ang) * spd;
        b->vy = sp_sin(ang) * spd;
        b->y = PADY - 5 - BR;
        combo = 0;
        impact_sparks(b->x, PADY - 3, SP_WHITE, 9);
        add_bolt(impacts, NIMPACT, b->x, PADY, b->x + (sp_rndf() - 0.5f) * 30, PADY - 17, 0.16f, false);
        snd_paddle();
    }

    /* bricks: only those the orb can touch */
    int r0 = (int)floorf((b->y - BR - BY0) / PYS), r1 = (int)floorf((b->y + BR - BY0) / PYS);
    int c0 = (int)floorf((b->x - BR - BX0) / PX), c1 = (int)floorf((b->x + BR - BX0) / PX);
    if (r1 < 0 || r0 >= ROWS || c1 < 0 || c0 >= COLS)
        return;
    if (r0 < 0) r0 = 0;
    if (c0 < 0) c0 = 0;
    if (r1 > ROWS - 1) r1 = ROWS - 1;
    if (c1 > COLS - 1) c1 = COLS - 1;
    for (int r = r1; r >= r0; r--)
        for (int c = c1; c >= c0; c--) {
            if (bricks[r][c].kind == K_NONE)
                continue;
            float bx = (float)(BX0 + c * PX), by = (float)(BY0 + r * PYS);
            float nx = sp_clampf(b->x, bx, bx + BW), ny = sp_clampf(b->y, by, by + BH);
            float dx = b->x - nx, dy = b->y - ny;
            float d2 = dx * dx + dy * dy;
            if (d2 > BR * BR)
                continue;
            if (d2 > 0.0001f) {
                /* away from the brick, and out of it, so one touch is one hit */
                if (fabsf(dx) > fabsf(dy)) b->vx = dx > 0 ? fabsf(b->vx) : -fabsf(b->vx);
                else                       b->vy = dy > 0 ? fabsf(b->vy) : -fabsf(b->vy);
                float d = sqrtf(d2), push = (BR - d + 0.2f) / d;
                b->x += dx * push; b->y += dy * push;
            } else
                b->vy = -b->vy;
            if (fabsf(b->vy) < 95 * SC) b->vy = (b->vy >= 0 ? 1 : -1) * 95 * SC;
            damage(r, c, 0);
            return;
        }
}

/* ---- update ------------------------------------------------------------------------ */
static void age_bolts(bolt_t *p, int n, float dt)
{
    for (int i = 0; i < n; i++)
        if (p[i].life > 0) p[i].life -= dt;
}

static bool update(const sp_in_t *in, float dt)
{
    if (over)
        return false;
    tm += dt;
    flash -= dt * 2.2f; if (flash < 0) flash = 0;
    shake -= dt; if (shake < 0) shake = 0;
    if (ban_t > 0) ban_t -= dt;

    float damp = 1.0f - 3.7f * dt;              /* 0.94 per frame of the page */
    if (damp < 0) damp = 0;
    for (int i = npart - 1; i >= 0; i--) {
        part_t *p = &parts[i];
        p->x += p->vx * dt; p->y += p->vy * dt;
        p->vx *= damp; p->vy *= damp;
        p->life -= dt;
        if (p->life <= 0) parts[i] = parts[--npart];
    }
    age_bolts(chains, NCHAIN, dt);
    age_bolts(impacts, NIMPACT, dt);
    age_bolts(&ambient, 1, dt);
    for (int i = 0; i < NMOTE; i++) {
        mote_t *m = &motes[i];
        m->x += m->vx * dt; m->y += m->vy * dt;
        if (m->y < -4) { m->y = SP_H + 4; m->x = sp_rndf() * SP_W; }
        if (m->x < -4) m->x = SP_W + 4; else if (m->x > SP_W + 4) m->x = -4;
    }
    amb_t -= dt;
    if (amb_t <= 0) {                           /* a distant arc at one of the rails */
        amb_t = 1.5f + sp_rndf() * 2.6f;
        bool left = sp_rnd(2) == 0;
        float y1 = AT + sp_rndf() * (SP_H * 0.65f);
        float x1 = left ? AL + 6 + sp_rndf() * 26 : AR - 6 - sp_rndf() * 26;
        add_bolt(&ambient, 1, x1, y1, left ? AL - 1 : AR, y1 + (sp_rndf() - 0.5f) * 93, 0.22f, false);
    }
    for (int r = 0; r < ROWS; r++)
        for (int c = 0; c < COLS; c++)
            if (bricks[r][c].flash > 0) {
                bricks[r][c].flash -= dt * 5;
                if (bricks[r][c].flash < 0) bricks[r][c].flash = 0;
            }

    if (wide_t > 0)   { wide_t -= dt;   if (wide_t < 0) wide_t = 0; }
    if (chain_t > 0)  { chain_t -= dt;  if (chain_t < 0) chain_t = 0; }
    if (laser_t_ > 0) { laser_t_ -= dt; if (laser_t_ < 0) laser_t_ = 0; }

    float target = cfg->padw * (wide_t > 0 ? 1.48f : 1.0f);
    float k = dt * 10; if (k > 1) k = 1;
    pad_w += (target - pad_w) * k;

    /* the paddle: slow at first for aiming, then a little faster than the page's keys
     * (there is no mouse here) */
    int dir = in->dx;
    if (dir) {
        if (dir != pad_dir) pad_v = 60;
        pad_v += 1100 * dt;
        if (pad_v > 330) pad_v = 330;
        pad_x += (float)dir * pad_v * dt;
    } else
        pad_v = 0;
    pad_dir = dir;
    float half = pad_w * 0.5f;
    pad_x = sp_clampf(pad_x, AL + half, AR - half);

    if (in->pressed & (SP_B | SP_C))
        launch();

    bool flying = false;
    for (int i = 0; i < nballs; i++)
        if (!balls[i].stuck) flying = true;

    /* twin lasers fire by themselves */
    if (laser_t_ > 0 && flying) {
        laser_cd -= dt;
        if (laser_cd <= 0) {
            laser_cd = 0.28f;
            for (int s = -1; s <= 1; s += 2)
                if (nlasers < NLASER) {
                    lasers[nlasers].x = pad_x + (float)s * pad_w * 0.42f;
                    lasers[nlasers].y = PADY - 7;
                    nlasers++;
                }
            snd_laser();
        }
    }
    for (int i = nlasers - 1; i >= 0; i--) {
        laser_t *l = &lasers[i];
        bool gone = false;
        for (int s = 0; s < 4 && !gone; s++) {
            l->y -= 760 * SC * dt * 0.25f;
            if (l->y < AT) { gone = true; break; }
            int c = (int)floorf((l->x - BX0) / PX), r = (int)floorf((l->y - BY0) / PYS);
            if (r >= 0 && r < ROWS && c >= 0 && c < COLS && bricks[r][c].kind != K_NONE &&
                l->x <= (float)(BX0 + c * PX + BW) && l->y <= (float)(BY0 + r * PYS + BH)) {
                damage(r, c, 0);
                gone = true;
            }
        }
        if (gone) lasers[i] = lasers[--nlasers];
    }

    /* capsules */
    for (int i = ndrops - 1; i >= 0; i--) {
        drop_t *d = &drops[i];
        d->y += 175 * SC * dt;
        if (d->y > SP_H + 20) { drops[i] = drops[--ndrops]; continue; }
        if (fabsf(d->y - PADY) < 12 && fabsf(d->x - pad_x) < pad_w * 0.5f + 9) {
            snd_power();
            banner(pw_label[d->type], pw_col[d->type]);
            if (d->type == P_WIDE) wide_t = 12;
            else if (d->type == P_CHAIN) chain_t = 10;
            else if (d->type == P_LASER) laser_t_ = 9;
            else {
                int cur = nballs;
                float cs = sp_cos(0.32f), sn = sp_sin(0.32f);
                for (int j = 0; j < cur && nballs < 7; j++) {
                    ball_t *src = &balls[j];
                    if (src->stuck)
                        continue;
                    for (int s = -1; s <= 1; s += 2) {
                        if (nballs >= MAXBALL)
                            break;
                        ball_t *nb = &balls[nballs++];
                        *nb = *src;
                        nb->tn = 0;
                        nb->vx = src->vx * cs - src->vy * sn * (float)s;
                        nb->vy = src->vy * cs + src->vx * sn * (float)s;
                    }
                }
            }
            drops[i] = drops[--ndrops];
        }
    }

    /* the orbs */
    for (int i = nballs - 1; i >= 0; i--) {
        ball_t *b = &balls[i];
        if (b->stuck) {
            b->x = pad_x; b->y = PADY - 11;
            continue;
        }
        float spd = sqrtf(b->vx * b->vx + b->vy * b->vy);
        int n = (int)(spd * dt / 2.5f) + 1;
        float h = dt / (float)n;
        for (int s = 0; s < n; s++)
            ball_step(b, h);
        if (b->tn < TRAIL) b->tn++;
        for (int j = TRAIL - 1; j > 0; j--) { b->tx[j] = b->tx[j - 1]; b->ty[j] = b->ty[j - 1]; }
        b->tx[0] = (int16_t)b->x; b->ty[0] = (int16_t)b->y;
        if (b->y - BR > SP_H + 13)
            balls[i] = balls[--nballs];
    }

    if (nballs == 0) {
        lives--;
        snd_lose();
        shake = 0.3f;
        flash = 0.45f;
        if (lives <= 0) {
            over = true;
            return false;
        }
        wide_t = chain_t = laser_t_ = 0;
        ball_on_paddle();
        banner(sp_fmt("%d LEFT", lives), RGB(255, 77, 109));
        return true;
    }
    if (nbricks == 0)
        next_level();
    return true;
}

/* ---- drawing ------------------------------------------------------------------------- */
static int ox, oy;                              /* the shake */

static inline void pset(int x, int y, px_t c)
{
    if ((unsigned)x < SP_W && (unsigned)y < SP_H)
        sp_fb[y * SP_W + x] = c;
}

static inline void padd(int x, int y, px_t c)
{
    if ((unsigned)x < SP_W && (unsigned)y < SP_H) {
        px_t *p = sp_fb + y * SP_W + x;
        *p = sp_add(*p, c);
    }
}

/* A cheap bolt: `nseg` pieces, the core plain (or added when `add`), a halo
 * of one pixel on both sides when `halo` is not black. */
static void zbolt(int x0, int y0, int x1, int y1, int nseg, int jag, uint32_t seed, px_t core, px_t halo, bool add)
{
    float dx = (float)(x1 - x0), dy = (float)(y1 - y0);
    float len = sqrtf(dx * dx + dy * dy);
    if (len < 1)
        return;
    float nx = -dy / len, ny = dx / len;
    bool flat = fabsf(dx) >= fabsf(dy);
    int ax = x0, ay = y0;
    for (int i = 1; i <= nseg; i++) {
        float t = (float)i / (float)nseg, off = 0;
        if (i < nseg) {
            uint32_t h = sp_hash(seed + (uint32_t)i * 7919u);
            off = ((float)(h & 1023) / 511.5f - 1.0f) * (float)jag;
        }
        int bx = (int)((float)x0 + dx * t + nx * off), by = (int)((float)y0 + dy * t + ny * off);
        if (halo) {
            if (flat) { sp_line_add(ax, ay - 1, bx, by - 1, halo); sp_line_add(ax, ay + 1, bx, by + 1, halo); }
            else      { sp_line_add(ax - 1, ay, bx - 1, by, halo); sp_line_add(ax + 1, ay, bx + 1, by, halo); }
        }
        if (add) sp_line_add(ax, ay, bx, by, core);
        else     sp_line(ax, ay, bx, by, core);
        ax = bx; ay = by;
    }
}

/* One side of a brick as lightning: `len` + 1 pixels along x (or y), bent at
 * nseg - 1 points by up to `jag`. `out` is the side the wide halo lies on. */
static void edge(int x, int y, int len, bool vert, uint32_t h, int jag, int nseg, int out,
                 px_t core, px_t h1, px_t h2)
{
    int o[8];
    o[0] = 0; o[nseg] = 0;
    for (int k = 1; k < nseg; k++) {
        o[k] = (int)((h & 7) * (uint32_t)(2 * jag + 1) >> 3) - jag;
        h >>= 3;
    }
    for (int i = 0; i <= len; i++) {
        int k = i * nseg / len;
        if (k >= nseg) k = nseg - 1;
        int f = i * nseg - k * len;
        int off = (o[k] * (len - f) + o[k + 1] * f + len * 8 + len / 2) / len - 8;
        if (vert) {
            int xx = x + off, yy = y + i;
            pset(xx, yy, core);
            padd(xx - 1, yy, h1); padd(xx + 1, yy, h1);
            padd(xx + 2 * out, yy, h2);
        } else {
            int xx = x + i, yy = y + off;
            pset(xx, yy, core);
            padd(xx, yy - 1, h1); padd(xx, yy + 1, h1);
            padd(xx, yy + 2 * out, h2);
        }
    }
}

static void draw_bricks(void)
{
    px_t col_core[5], col_h1[5], col_h2[5], col_tint[5];
    const px_t base[5] = { cfg->a, cfg->b, cfg->armor, C_VOLT, SP_WHITE };
    static const uint8_t tint[5] = { 24, 32, 32, 44, 88 };
    for (int i = 0; i < 5; i++) {
        col_core[i] = sp_mix(base[i], SP_WHITE, 90);
        col_h1[i] = sp_scale(base[i], 112);
        col_h2[i] = sp_scale(base[i], 48);
        col_tint[i] = sp_scale(base[i], tint[i]);
    }
    float hz = (float)cfg->hz * 0.72f;
    int jv = 1;
    for (int r = 0; r < ROWS; r++)
        for (int c = 0; c < COLS; c++) {
            const brick_t *b = &bricks[r][c];
            if (b->kind == K_NONE)
                continue;
            int key = b->flash > 0.1f ? 4 : b->kind == K_VOLT ? 3 : b->kind == K_ARMOR ? 2 : (r + c) & 1;
            int x = BX0 + c * PX + ox, y = BY0 + r * PYS + oy;
            int x1 = x + BW - 1, y1 = y + BH - 1;
            px_t core = col_core[key], h1 = col_h1[key], h2 = col_h2[key];
            sp_fill_add(x + 1, y + 1, BW - 2, BH - 2, col_tint[key]);

            /* every brick flickers on its own beat */
            uint32_t tick = (uint32_t)(tm * hz + (float)r * 4.3f + (float)c * 6.7f);
            uint32_t seed = (uint32_t)(r * 731 + c * 197) + tick * 137u;
            int jh = cfg->jag;
            edge(x, y, BW - 1, false, sp_hash(seed + 1), jh, cfg->nseg, -1, core, h1, h2);
            edge(x, y1, BW - 1, false, sp_hash(seed + 2), jh, cfg->nseg, 1, core, h1, h2);
            edge(x, y, BH - 1, true, sp_hash(seed + 3), jv, mode_now ? 4 : 2, -1, core, h1, h2);
            edge(x1, y, BH - 1, true, sp_hash(seed + 4), jv, mode_now ? 4 : 2, 1, core, h1, h2);
            pset(x, y, SP_WHITE); pset(x1, y, SP_WHITE); pset(x, y1, SP_WHITE); pset(x1, y1, SP_WHITE);

            uint32_t hh = sp_hash(seed + 5);
            int m1 = (int)(hh & 3) - 1, m2 = (int)(hh >> 2 & 3) - 1;    /* -1 .. 2 */
            int cx = x + BW / 2, cy = y + BH / 2;
            if (b->kind == K_VOLT) {
                /* the capacitor: a glowing core and crossed arcs */
                float pulse = 0.85f + 0.25f * sp_sin(tm * 11 + (float)c);
                sp_disc_add(cx, cy, (int)(5.3f * pulse + 0.5f), sp_scale(C_VOLT, 100));
                sp_line(x + 2, y + 2, cx + m1, cy + m2, core); sp_line(cx + m1, cy + m2, x1 - 2, y1 - 2, core);
                sp_line(x + 2, y1 - 2, cx + m2, cy - m1, core); sp_line(cx + m2, cy - m1, x1 - 2, y + 2, core);
                int rr = pulse > 1.0f ? 2 : 1;
                sp_fill(cx - rr + 1, cy - rr, 2 * rr - 1, 2 * rr + 1, SP_WHITE);
                sp_fill(cx - rr, cy - rr + 1, 2 * rr + 1, 2 * rr - 1, SP_WHITE);
            } else if (b->kind == K_ARMOR && b->hp >= 3) {
                sp_line(x + 2, y + 2, cx + m1, cy + m2 / 2, core); sp_line(cx + m1, cy + m2 / 2, x1 - 2, y1 - 2, core);
                sp_line(x + 2, y1 - 2, cx + m2, cy - m1 / 2, core); sp_line(cx + m2, cy - m1 / 2, x1 - 2, y + 2, core);
            } else if (b->kind == K_ARMOR && b->hp == 2) {
                int q = (int)(hh >> 4 & 3) - 1;
                sp_line(x + 2, cy, x + 7, cy + (m1 > 0 ? 1 : m1), core);
                sp_line(x + 7, cy + (m1 > 0 ? 1 : m1), x + 14, cy + (q > 0 ? 1 : q), core);
                sp_line(x + 14, cy + (q > 0 ? 1 : q), x1 - 2, cy, core);
            }
        }
}

static void draw_rings(void)
{
    static const float rad[2] = { 50, 107 }, step[2] = { 0.05f, 0.026f };
    for (int k = 0; k < 2; k++) {
        float rot = tm * (k ? -0.14f : 0.18f) + (float)k;
        for (float a = 0; a < 0.34f; a += step[k])          /* one dash, eleven times around */
            for (int j = 0; j < 11; j++) {
                float an = rot + a + (float)j * (SP_TAU / 11);
                sp_px_add(120 + ox + (int)(rad[k] * sp_cos(an)), 146 + oy + (int)(rad[k] * sp_sin(an)), sp_th.faint);
            }
    }
}

static void draw_lives(void)
{
    /* the page's row of lightning signs, in the LIVES box */
    for (int i = 0; i < lives && i < 4; i++) {
        int x = 97 + i * 12, y = 24;
        for (int d = 0; d < 2; d++) {
            sp_line(x + 5 + d, y, x + 1 + d, y + 6, SP_GOLD);
            sp_line(x + 1 + d, y + 6, x + 5 + d, y + 5, SP_GOLD);
            sp_line(x + 5 + d, y + 5, x + 1 + d, y + 11, SP_GOLD);
        }
    }
    if (lives <= 0)
        sp_text(SP_F_M, 94, 23, "-", SP_GOLD);
}

static void draw(void)
{
    sp_backdrop(0);
    if (!cfg)
        return;
    uint32_t flick = (uint32_t)(tm * (float)cfg->hz);
    px_t acc = sp_th.accent, bright = sp_th.bright;

    if (ambient.life > 0) {
        int a = (int)(ambient.life / ambient.max * 120);
        zbolt(ambient.x0, ambient.y0, ambient.x1, ambient.y1, 5, 9, ambient.seed + flick * 7,
              sp_scale(acc, a), 0, true);
    }
    for (int i = 0; i < NMOTE; i++) {
        const mote_t *m = &motes[i];
        float tw = 0.3f + 0.7f * fabsf(sp_sin(tm * 2 + m->ph));
        px_t c = sp_scale(bright, (int)(tw * 90));
        sp_px_add((int)m->x, (int)m->y, c);
        if (i & 1) sp_px_add((int)m->x + 1, (int)m->y, c);
    }

    ox = oy = 0;
    if (shake > 0) {
        float m = 5.3f * (shake / 0.3f);
        ox = (int)((sp_rndf() * 2 - 1) * m);
        oy = (int)((sp_rndf() * 2 - 1) * m);
    }

    draw_rings();

    /* the rails: live lightning along three sides */
    {
        px_t core = sp_mix(acc, bright, 110), halo = sp_scale(acc, 90);
        int jag = mode_now + 2;
        zbolt(2 + ox, SP_H + oy, 2 + ox, 44 + oy, 9, jag, flick * 5 + 11, core, halo, false);
        zbolt(2 + ox, 44 + oy, 237 + ox, 44 + oy, 9, jag, flick * 5 + 23, core, halo, false);
        zbolt(237 + ox, 44 + oy, 237 + ox, SP_H + oy, 9, jag, flick * 5 + 37, core, halo, false);
        for (int s = 0; s < 2; s++) {
            int nx = (s ? 237 : 2) + ox, ny = 44 + oy;
            sp_disc_add(nx, ny, 4, sp_scale(acc, 110));
            sp_fill(nx - 1, ny - 1, 3, 3, SP_WHITE);
        }
    }

    draw_bricks();

    for (int i = 0; i < NCHAIN; i++) {
        const bolt_t *b = &chains[i];
        if (b->life <= 0)
            continue;
        int a = (int)(b->life / b->max * 256);
        px_t c = sp_mix(b->gold ? RGB(255, 200, 60) : acc, SP_WHITE, 70);
        sp_bolt(b->x0 + ox, b->y0 + oy, b->x1 + ox, b->y1 + oy, 5, b->seed + flick * 13, sp_scale(c, a));
    }
    for (int i = 0; i < NIMPACT; i++) {
        const bolt_t *b = &impacts[i];
        if (b->life <= 0)
            continue;
        int a = (int)(b->life / b->max * 256);
        zbolt(b->x0 + ox, b->y0 + oy, b->x1 + ox, b->y1 + oy, 4, 4, b->seed + flick * 11,
              sp_scale(bright, a), sp_scale(acc, a * 100 >> 8), false);
    }

    /* capsules */
    for (int i = 0; i < ndrops; i++) {
        const drop_t *d = &drops[i];
        const char *s = pw_label[d->type];
        int w = sp_text_w(SP_F_S, s) + 8, x = (int)d->x - w / 2 + ox, y = (int)d->y - 6 + oy;
        if (x < 4) x = 4;
        if (x + w > 236) x = 236 - w;
        sp_fill(x, y, w, 13, RGB(5, 10, 24));
        sp_frame(x, y, w, 13, pw_col[d->type]);
        sp_frame(x - 1, y - 1, w + 2, 15, sp_scale(pw_col[d->type], 70));
        sp_text(SP_F_S, x + 4, y + 2, s, pw_col[d->type]);
    }

    for (int i = 0; i < nlasers; i++) {
        int x = (int)lasers[i].x + ox, y = (int)lasers[i].y + oy;
        sp_fill_add(x - 1, y, 3, 12, RGB(120, 14, 34));
        sp_fill(x, y, 1, 12, RGB(255, 200, 210));
    }

    /* the paddle: two electrodes and the arcs between them */
    {
        int pl = (int)(pad_x - pad_w * 0.5f) + ox, pr = (int)(pad_x + pad_w * 0.5f) + ox, py = (int)PADY + oy;
        sp_fill_add(pl + 4, py - 4, pr - pl - 8, 8, sp_scale(acc, 40));
        zbolt(pl + 6, py + 2, pr - 6, py + 2, 5, 2, flick * 17 + 31, sp_scale(acc, 190), 0, true);
        zbolt(pl + 6, py - 1, pr - 6, py - 1, 7, 3, flick * 17, bright, sp_scale(acc, 150), false);
        sp_fill(pl, py - 5, 6, 11, acc);
        sp_fill(pr - 6, py - 5, 6, 11, acc);
        sp_fill_add(pl - 1, py - 6, 8, 13, sp_scale(acc, 60));
        sp_fill_add(pr - 7, py - 6, 8, 13, sp_scale(acc, 60));
        sp_fill(pl + 4, py - 3, 2, 6, SP_WHITE);
        sp_fill(pr - 6, py - 3, 2, 6, SP_WHITE);
        if (laser_t_ > 0) {
            sp_fill(pl + 1, py - 10, 4, 5, RGB(255, 77, 109));
            sp_fill(pr - 5, py - 10, 4, 5, RGB(255, 77, 109));
        }
    }

    /* the orbs and their trails */
    {
        px_t orb = chain_t > 0 ? C_CHAIN : cfg->orb;
        for (int i = 0; i < nballs; i++) {
            const ball_t *b = &balls[i];
            int bx = (int)b->x + ox, by = (int)b->y + oy;
            if (!b->stuck && b->tn > 1) {
                for (int k = b->tn - 1; k >= 1; k--) {
                    int t = TRAIL - k;                      /* 1 .. 7: the newest is the widest */
                    px_t c = sp_scale(orb, t * t * 2 + 8);
                    int x = b->tx[k] + ox, y = b->ty[k] + oy;
                    sp_disc_add(x, y, t / 2, c);
                    sp_disc_add((x + b->tx[k - 1] + ox) / 2, (y + b->ty[k - 1] + oy) / 2, t / 2, c);
                }
                int tail = b->tn > 5 ? 5 : b->tn - 1;
                zbolt(b->tx[tail] + ox, b->ty[tail] + oy, bx, by, 3, 3, flick * 13 + (uint32_t)i * 7,
                      sp_scale(orb, 200), 0, true);
            }
            sp_disc_add(bx, by, 11, sp_scale(orb, 24));
            sp_glow_dot(bx, by, 5, orb);
            sp_disc(bx, by, 2, SP_WHITE);
        }
    }

    for (int i = 0; i < npart; i++) {
        const part_t *p = &parts[i];
        int a = (int)(p->life / p->max * 256);
        if (a > 256) a = 256;
        sp_fill_add((int)p->x + ox, (int)p->y + oy, 2, 2, sp_scale(p->col, a));
    }

    if (flash > 0.02f)
        sp_fill_add(0, 0, SP_W, SP_H, sp_scale(RGB(235, 248, 255), (int)(flash * 256)));

    /* the page's HUD does not shake */
    const char *sc = pts < 1000 ? sp_fmt("%d", pts)
                   : pts < 1000000 ? sp_fmt("%d,%03d", pts / 1000, pts % 1000)
                   : sp_fmt("%d", pts);
    sp_hud_row("SCORE", sc, "LIVES", "", "LEVEL", sp_fmt("%d", level));
    draw_lives();

    if (ban_t > 0)
        sp_banner(SP_W / 2, 188, ban_txt, ban_col);
    if (!over && nballs && balls[0].stuck)
        sp_text_c(SP_F_S, SP_W / 2, 216, "PRESS B TO LAUNCH", SP_TEXT);
}

static int32_t score(void) { return pts; }
static const char *verdict(void) { return "GAME OVER"; }

/* ---- the card in the launcher ----------------------------------------------------------- */
static void icon(int cx, int cy, float t)
{
    const int bw = 22, bh = 9, px = 26, py = 13, x0 = cx - 89, y0 = cy - 44;
    float cyc = t * 0.5f;
    int phase = (int)cyc;
    float f = cyc - (float)phase;                           /* 0 .. 1: up and down once */
    uint32_t h = sp_hash((uint32_t)phase * 31u + 5u);
    int vc = 1 + (int)(h % 5), vr = 1 + (int)(h >> 8 & 1);  /* this cycle's capacitor */
    bool zap = f > 0.5f && f < 0.72f;
    bool gone = f >= 0.5f;
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 7; c++) {
            int x = x0 + c * px, y = y0 + r * py;
            bool volt = r == vr && c == vc;
            bool near = r == vr && (c == vc - 1 || c == vc + 1);
            if (gone && (volt || near))
                continue;
            px_t col = volt ? C_VOLT : (r + c) & 1 ? sp_mix(sp_th.accent, SP_GREEN, 110) : sp_th.accent;
            sp_fill_add(x + 1, y + 1, bw - 2, bh - 2, sp_scale(col, volt ? 60 : 30));
            sp_frame(x, y, bw, bh, col);
            if (volt) {
                sp_line(x + 2, y + 2, x + bw - 3, y + bh - 3, col);
                sp_line(x + 2, y + bh - 3, x + bw - 3, y + 2, col);
            }
        }
    int vx = x0 + vc * px + bw / 2, vy = y0 + vr * py + bh / 2;
    if (zap) {
        uint32_t s = (uint32_t)(t * 20);
        sp_bolt(vx, vy, vx - px, vy, 4, s, SP_GOLD);
        sp_bolt(vx, vy, vx + px, vy, 4, s + 9, SP_GOLD);
    }
    /* the orb flies up to the capacitor and back */
    float u = f < 0.5f ? f * 2 : 2 - f * 2;
    int padx = cx + (int)(50 * sp_sin((float)phase * 2.1f));
    int pyy = cy + 40;
    int bx = padx + (int)((float)(vx - padx) * u), by = pyy - 8 + (int)((float)(vy + 8 - (pyy - 8)) * u);
    sp_fill_add(padx - 16, pyy - 2, 32, 5, sp_scale(sp_th.accent, 60));
    sp_line(padx - 14, pyy, padx + 14, pyy, sp_th.bright);
    sp_fill(padx - 18, pyy - 3, 4, 7, sp_th.accent);
    sp_fill(padx + 14, pyy - 3, 4, 7, sp_th.accent);
    sp_glow_dot(bx, by, 3, SP_GOLD);
}

#ifdef SP_HOST
/* for the test that plays by itself: where the paddle is, and where the
 * lowest falling orb will arrive. Returns 1 while an orb waits on the paddle. */
int zapbrick_probe(float *padx, float *aim, float *bally);
int zapbrick_probe(float *padx, float *aim, float *bally)
{
    *padx = pad_x; *aim = pad_x; *bally = 0;
    float besty = -1;
    for (int i = 0; i < nballs; i++) {
        const ball_t *b = &balls[i];
        if (b->stuck)
            return 1;
        if (b->vy <= 0 || b->y > PADY)
            continue;
        float eta = -(PADY - 10 - b->y) / b->vy;    /* the soonest one */
        if (besty > -1 && eta < besty)
            continue;
        besty = eta;
        float x = b->x + b->vx * (PADY - 10 - b->y) / b->vy;
        for (int k = 0; k < 8; k++) {
            if (x < AL + BR) x = 2 * (AL + BR) - x;
            else if (x > AR - BR) x = 2 * (AR - BR) - x;
            else break;
        }
        *aim = x; *bally = b->y;
    }
    return 0;
}
#endif

#ifdef SP_HOST
/* for long test runs: more lives, and what level the game is in */
int zapbrick_cheat(int more_lives);
int zapbrick_cheat(int more_lives) { lives += more_lives; return level; }
#endif

const sp_game_t game_zapbrick = {
    .name = "ZAPBRICK", .sub = "ARC BREAKER",
    .help = { "STICK: MOVE THE PADDLE", "B: LAUNCH THE ORB", "GOLD BRICKS CHAIN LIGHTNING" },
    .unit = "", .decimals = 0,
    .start = start, .update = update, .draw = draw, .score = score,
    .verdict = verdict, .icon = icon,
};
