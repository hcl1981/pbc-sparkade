/* cavex.c -- CAVEX: CAVERN THRUST LABYRINTH.
 *
 * A thrust ship in a cave: turn it left and right, burn the engine against
 * gravity, do not hit the rock too hard. Land softly and upright on the
 * REFUEL pads (they are checkpoints) and on the EXIT pad. Energy cores give
 * points and fuel, laser gates pulse.
 *
 * The page lets the player pick one of three sectors; here they are flown one
 * after the other as one run, and the score is the sum of what the page would
 * have sent to its board for each of them. The page's CHECKPOINT button may be
 * used without end; here a flight has three ships, in every mode, so that
 * it can be lost as every other game.
 *
 * All physics run in the page's world units (a cell of the map is 68); only
 * the drawing is scaled to the panel.
 */
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "../sp.h"

#define CELL    68.0f
#define SHIP_R  13.5f
#define ROWS    16
#define COLS    26
#define WORLD_W (COLS * CELL)
#define WORLD_H (ROWS * CELL)
#define SC      0.6f                        /* world -> pixels */
#define VCX     120                         /* where the camera's centre is on the panel */
#define VCY     164
#define UP_ANG  (-SP_PI * 0.5f)

typedef struct {
    float gravity, thrust, rot, burn;
    float max_shield, bump_mult, safe_land, laser_period, mult;
} cfg_t;

static const cfg_t cfgs[3] = {
    { 165, 410, 3.4f,  4.5f, 100, 0.24f, 148, 3.6f, 1.0f },
    { 225, 515, 3.85f, 6.0f, 75,  0.42f, 132, 2.7f, 1.35f },
    { 285, 625, 4.2f,  7.5f, 1,   2.0f,  118, 2.1f, 1.75f },
};

/* # rock, . open, S start pad, P refuel + checkpoint pad, F exit pad,
 * C energy core, L laser gate */
static const char *const maps[3][ROWS] = {
    {
        "##########################",
        "#........C....#..........#",
        "#.............#....C.....#",
        "#...####......#......F...#",
        "#...####..C......#########",
        "#................#.......#",
        "#........#####...L.......#",
        "#...P....#####...#..C....#",
        "######...#####...#.####..#",
        "#........#.......#.####..#",
        "#...C....#..####.........#",
        "#........#..####.........#",
        "#........#..####...###...#",
        "#........C.........###...#",
        "#..S.........###......C..#",
        "##########################",
    },
    {
        "##########################",
        "#..C........#......C.....#",
        "#...........#............#",
        "#..#####....L...#####....#",
        "#...............#####.C..#",
        "#...........#............#",
        "#....P......#...##.......#",
        "########....#...##....####",
        "#...........#............#",
        "#..C...######.....P...C..#",
        "#......######..######....#",
        "#..##..######..#######..L#",
        "#......C....#..#######...#",
        "#.......#####..#####.....#",
        "#..S....#####.........F..#",
        "##########################",
    },
    {
        "##########################",
        "#.....C......#...........#",
        "#............L.....C.....#",
        "#....................F...#",
        "#............#...#########",
        "#....P..######...........#",
        "#...####...........C.....#",
        "#..L.###.................#",
        "#......###########.......#",
        "#..C...###############.L.#",
        "#......#.............#...#",
        "#####..#.####....C...#...#",
        "#........####...L....#.C.#",
        "#........####........#...#",
        "#..S.....####.........P..#",
        "##########################",
    },
};
static const char *const sector_name[3] = { "01 DEEP SHAFT", "02 VOLT MAZE", "03 CORE ABYSS" };

#define C_PAD   RGB(79, 255, 226)           /* refuel pads, checkpoint messages */
#define C_EXIT  RGB(57, 255, 20)
#define C_CORE  RGB(255, 225, 77)
#define C_HURT  RGB(255, 66, 91)

#define N_EDGE  720
#define N_DRAW  420
#define N_PAD   6
#define N_CORE  12
#define N_LASER 6
#define N_SPARK 110
#define N_POP   4

typedef struct { float x1, y1, x2, y2; } edge_t;
typedef struct { float x, y, hw; char kind; bool visited; } pad_t;
typedef struct { float x, y; bool got; } core_t;
typedef struct { float x1, y1, x2, y2, phase; bool active, warn; } laser_t;
typedef struct { float x, y, vx, vy, life, max; px_t col; } spark_t;
typedef struct { float x, y, life; const char *text; px_t col; } pop_t;

enum { PLAYING, DYING, CLEARED };

typedef struct {
    const cfg_t *cfg;
    int mode, sector, state;
    int ships;                              /* left for the whole flight */
    float state_t;
    float global_t, run_time, score;
    int32_t bank;                           /* the sectors already flown */
    float shake, flash, bump_cd, dry_t, snd_t;
    bool thrusting;
    int bonus_time, bonus_fuel, bonus_total, cores_got;

    /* the ship */
    float x, y, vx, vy, angle, fuel, shield;
    pad_t *landed;
    float resp_x, resp_y;
    pad_t *cp;
    float cam_x, cam_y;
    int sh_x, sh_y;

    const char *banner, *banner2;
    px_t banner_col;
    float banner_t;

    int n_edge, n_draw, n_pad, n_core, n_laser;
    pad_t pad[N_PAD];
    core_t core[N_CORE];
    laser_t laser[N_LASER];
    pop_t pop[N_POP];
    spark_t spark[N_SPARK];
    edge_t edge[N_EDGE];                    /* what the ship hits, cell by cell as on the page */
    edge_t dedge[N_DRAW];                   /* the same, straight runs joined: what is drawn */
} game_t;

static game_t *G;
static int32_t final_score;
static const char *final_why;

/* ---- building a sector --------------------------------------------------- */
static bool solid(int r, int c)
{
    if (r < 0 || r >= ROWS || c < 0 || c >= COLS)
        return true;
    return maps[G->sector][r][c] == '#';
}

/* The outline of a rock cell, convex corners that face open space cut off.
 * Returns the number of points (4 .. 8); *open gets the open sides (bit 0 up,
 * 1 down, 2 left, 3 right). */
static int cell_poly(int r, int c, float pts[8][2], int *open)
{
    bool nu = !solid(r - 1, c), nd = !solid(r + 1, c), nl = !solid(r, c - 1), nr = !solid(r, c + 1);
    float x0 = (float)c * CELL, y0 = (float)r * CELL, x1 = x0 + CELL, y1 = y0 + CELL;
    const float chf = CELL * 0.28f;
    int n = 0;
#define PT(X, Y) do { pts[n][0] = (X); pts[n][1] = (Y); n++; } while (0)
    if (nu && nl) { PT(x0, y0 + chf); PT(x0 + chf, y0); } else PT(x0, y0);
    if (nu && nr) { PT(x1 - chf, y0); PT(x1, y0 + chf); } else PT(x1, y0);
    if (nd && nr) { PT(x1, y1 - chf); PT(x1 - chf, y1); } else PT(x1, y1);
    if (nd && nl) { PT(x0 + chf, y1); PT(x0, y1 - chf); } else PT(x0, y1);
#undef PT
    if (open)
        *open = (nu ? 1 : 0) | (nd ? 2 : 0) | (nl ? 4 : 0) | (nr ? 8 : 0);
    return n;
}

static void build_sector(void)
{
    game_t *g = G;
    g->n_edge = g->n_draw = g->n_pad = g->n_core = g->n_laser = 0;
    g->landed = g->cp = NULL;
    float sx = CELL * 3.0f, sy = CELL * 14.0f;

    for (int r = 0; r < ROWS; r++) {
        for (int c = 0; c < COLS; c++) {
            char ch = maps[g->sector][r][c];
            float x0 = (float)c * CELL, y0 = (float)r * CELL, x1 = x0 + CELL, y1 = y0 + CELL;
            float cx = x0 + CELL * 0.5f, cy = y0 + CELL * 0.5f;
            if (ch == '#') {
                float pts[8][2];
                int open, n = cell_poly(r, c, pts, &open);
                for (int i = 0; i < n; i++) {
                    float *a = pts[i], *b = pts[(i + 1) % n];
                    float mx = (a[0] + b[0]) * 0.5f, my = (a[1] + b[1]) * 0.5f;
                    bool top = fabsf(my - y0) < 0.5f, bot = fabsf(my - y1) < 0.5f;
                    bool lef = fabsf(mx - x0) < 0.5f, rig = fabsf(mx - x1) < 0.5f;
                    if ((top && !(open & 1)) || (bot && !(open & 2)) || (lef && !(open & 4)) || (rig && !(open & 8)))
                        continue;
                    if (g->n_edge < N_EDGE)
                        g->edge[g->n_edge++] = (edge_t){ a[0], a[1], b[0], b[1] };
                }
            } else if (ch == 'S' || ch == 'P' || ch == 'F') {
                if (g->n_pad < N_PAD) {
                    pad_t *p = &g->pad[g->n_pad++];
                    *p = (pad_t){ cx, y1 - 6.0f, CELL * 0.44f, ch, ch == 'S' };
                    if (ch == 'S') {
                        sx = cx;
                        sy = y1 - 6.0f - SHIP_R - 1.0f;
                        g->landed = p;
                    }
                }
            } else if (ch == 'C') {
                if (g->n_core < N_CORE)
                    g->core[g->n_core++] = (core_t){ cx, cy, false };
            } else if (ch == 'L') {
                /* from rock to rock along the narrower way */
                int u = r, d = r, l = c, ri = c;
                while (u > 0 && !solid(u - 1, c)) u--;
                while (d < ROWS - 1 && !solid(d + 1, c)) d++;
                while (l > 0 && !solid(r, l - 1)) l--;
                while (ri < COLS - 1 && !solid(r, ri + 1)) ri++;
                bool horiz = (ri - l) <= (d - u);
                if (g->n_laser < N_LASER)
                    g->laser[g->n_laser++] = (laser_t){
                        horiz ? (float)l * CELL : cx, horiz ? cy : (float)u * CELL,
                        horiz ? (float)(ri + 1) * CELL : cx, horiz ? cy : (float)(d + 1) * CELL,
                        fmodf((float)r * 0.7f + (float)c * 1.1f, 3.14f), false, false };
            }
        }
    }

    /* for drawing: join the straight pieces of neighbouring cells */
    int n = g->n_edge < N_DRAW ? g->n_edge : N_DRAW;
    edge_t *e = g->dedge;
    memcpy(e, g->edge, sizeof(edge_t) * (size_t)n);
    for (int i = 0; i < n; i++) {
        bool again = true;
        while (again) {
            again = false;
            bool hi = e[i].y1 == e[i].y2, vi = e[i].x1 == e[i].x2;
            if (!hi && !vi)
                break;
            for (int j = 0; j < n; j++) {
                if (j == i || e[j].x1 != e[i].x2 || e[j].y1 != e[i].y2)
                    continue;
                if (hi ? (e[j].y1 != e[j].y2 || (e[j].x2 > e[j].x1) != (e[i].x2 > e[i].x1))
                       : (e[j].x1 != e[j].x2 || (e[j].y2 > e[j].y1) != (e[i].y2 > e[i].y1)))
                    continue;
                e[i].x2 = e[j].x2;
                e[i].y2 = e[j].y2;
                e[j] = e[--n];
                if (i == n) {               /* the piece we were growing was the last one */
                    i = j;
                }
                again = true;
                break;
            }
        }
    }
    g->n_draw = n;

    g->x = sx; g->y = sy;
    g->resp_x = sx; g->resp_y = sy;
}

static void show_banner(const char *a, const char *b, px_t col, float dur)
{
    G->banner = a;
    G->banner2 = b;
    G->banner_col = col;
    G->banner_t = dur;
}

static void reset_ship(float x, float y, pad_t *pad)
{
    game_t *g = G;
    g->x = x; g->y = y; g->vx = g->vy = 0;
    g->angle = UP_ANG;
    g->fuel = 100;
    g->shield = g->cfg->max_shield;
    if (pad)
        g->landed = pad;
    g->cam_x = x; g->cam_y = y;
    g->dry_t = 0;
    g->thrusting = false;
}

static void start_sector(int s)
{
    game_t *g = G;
    g->sector = s;
    build_sector();
    g->state = PLAYING;
    g->run_time = 0; g->score = 0; g->shake = 0; g->flash = 0; g->bump_cd = 0;
    memset(g->spark, 0, sizeof g->spark);
    memset(g->pop, 0, sizeof g->pop);
    reset_ship(g->x, g->y, NULL);
    show_banner(sector_name[s], "FIND THE EXIT PAD!", sp_th.bright, 2.0f);
}

static void start(int mode)
{
    final_score = 0;
    final_why = NULL;
    G = sp_alloc(sizeof(game_t));
    if (!G)
        return;
    G->mode = mode;
    G->cfg = &cfgs[mode];
    G->ships = 3;
    start_sector(0);
}

/* ---- effects ------------------------------------------------------------- */
static void add_spark(float x, float y, float vx, float vy, float life, float max, px_t col)
{
    for (int i = 0; i < N_SPARK; i++) {
        spark_t *p = &G->spark[i];
        if (p->life <= 0) {
            *p = (spark_t){ x, y, vx, vy, life, max, col };
            return;
        }
    }
}

static void emit_sparks(float x, float y, px_t col, int n, float spd)
{
    for (int i = 0; i < n; i++) {
        float a = sp_rndf() * SP_TAU;
        float v = (0.3f + sp_rndf() * 0.85f) * spd;
        add_spark(x, y, sp_cos(a) * v, sp_sin(a) * v, 0.25f + sp_rndf() * 0.3f, 0.55f, col);
    }
}

static void add_pop(float x, float y, const char *text, px_t col, float life)
{
    pop_t *best = &G->pop[0];
    for (int i = 0; i < N_POP; i++)
        if (G->pop[i].life < best->life)
            best = &G->pop[i];
    *best = (pop_t){ x, y, life, text, col };
}

static void snd_core(void) { sp_tone(587, 40); sp_tone(880, 40); sp_tone(1175, 70); }
static void snd_land(bool exit_pad)
{
    static const uint16_t a[5] = { 440, 554, 659, 880, 1109 }, b[3] = { 330, 440, 554 };
    sp_snd_flush();
    if (exit_pad)
        for (int i = 0; i < 5; i++) sp_tone(a[i], i == 4 ? 140 : 60);
    else
        for (int i = 0; i < 3; i++) sp_tone(b[i], i == 2 ? 110 : 60);
}
static void snd_bump(void) { sp_snd_flush(); sp_sweep(330, 110, 80); }
static void snd_boom(void) { sp_snd_flush(); sp_noise(90); sp_sweep(380, 48, 400); }

/* ---- the end of a flight ------------------------------------------------- */
static void destroy(const char *why)
{
    game_t *g = G;
    emit_sparks(g->x, g->y, SP_WHITE, 22, 260);
    emit_sparks(g->x, g->y, sp_th.accent, 24, 220);
    g->state = DYING;
    g->state_t = 0;
    g->thrusting = false;
    if (g->shake < 0.4f) g->shake = 0.4f;
    final_why = why;
    snd_boom();
}

static void extract(void)
{
    game_t *g = G;
    g->state = CLEARED;
    g->state_t = 0;
    g->thrusting = false;
    g->cores_got = 0;
    for (int i = 0; i < g->n_core; i++)
        if (g->core[i].got) g->cores_got++;
    int tb = (int)floorf((90.0f - g->run_time) * 40.0f + 0.5f);
    if (tb < 200) tb = 200;
    int fb = (int)floorf(g->fuel * 15.0f + 0.5f);
    g->bonus_time = tb;
    g->bonus_fuel = fb;
    g->bonus_total = (int)floorf((g->score + 1500.0f + (float)tb + (float)fb) * g->cfg->mult + 0.5f);
    g->bank += g->bonus_total;
    g->score = 0;
    snd_land(true);
}

/* ---- one frame of time ---------------------------------------------------- */
static bool update(const sp_in_t *in, float dt)
{
    game_t *g = G;
    if (!g)
        return !(in->pressed & SP_B);
    const cfg_t *c = g->cfg;

    g->global_t += dt;
    if (g->banner_t > 0) g->banner_t -= dt;
    if (g->shake > 0) g->shake = fmaxf(0, g->shake - dt * 2.2f);
    if (g->flash > 0) g->flash = fmaxf(0, g->flash - dt * 2.4f);
    if (g->bump_cd > 0) g->bump_cd -= dt;
    g->sh_x = g->shake > 0 ? (int)((sp_rndf() - 0.5f) * g->shake * 16.0f * SC) : 0;
    g->sh_y = g->shake > 0 ? (int)((sp_rndf() - 0.5f) * g->shake * 16.0f * SC) : 0;

    float damp = powf(0.94f, dt * 60.0f);   /* the page: 0.94 per frame */
    for (int i = 0; i < N_SPARK; i++) {
        spark_t *p = &g->spark[i];
        if (p->life <= 0) continue;
        p->life -= dt;
        p->x += p->vx * dt; p->y += p->vy * dt;
        p->vx *= damp; p->vy *= damp;
    }
    for (int i = 0; i < N_POP; i++)
        if (g->pop[i].life > 0) {
            g->pop[i].life -= dt;
            g->pop[i].y -= 28.0f * dt;
        }

    /* the gates pulse whatever happens to the ship */
    for (int i = 0; i < g->n_laser; i++) {
        laser_t *lz = &g->laser[i];
        float cyc = fmodf(g->global_t + lz->phase, c->laser_period) / c->laser_period;
        lz->active = cyc < 0.48f;
        lz->warn = cyc >= 0.85f;
    }

    if (g->state == DYING) {
        g->state_t += dt;
        if (g->state_t < 1.1f)
            return true;
        if (g->cp && --g->ships > 0) {
            /* the page's CHECKPOINT button: back to the last refuel pad for 250 points.
             * Not without end as there: three ships for a flight, in every mode */
            g->state = PLAYING;
            g->shake = g->flash = g->bump_cd = 0;
            g->score = fmaxf(0, g->score - 250.0f);
            reset_ship(g->resp_x, g->resp_y, g->cp);
            show_banner("BACK AT CHECKPOINT", g->ships == 1 ? "LAST SHIP  -250" : "2 SHIPS LEFT  -250", C_PAD, 2.0f);
            final_why = NULL;
            return true;
        }
        final_score = g->bank + (int32_t)floorf(g->score);
        return false;
    }
    if (g->state == CLEARED) {
        g->state_t += dt;
        if (g->state_t > 4.0f || (g->state_t > 0.8f && (in->pressed & SP_B))) {
            if (g->sector >= 2) {
                final_score = g->bank;
                final_why = "EXTRACTED!";
                return false;
            }
            start_sector(g->sector + 1);
        }
        return true;
    }

    g->run_time += dt;

    /* turning: free in the air, a slight tilt on a pad */
    int rot = in->dx;
    if (!g->landed) {
        g->angle += (float)rot * c->rot * dt;
        if (g->angle > SP_PI) g->angle -= SP_TAU;
        if (g->angle < -SP_PI) g->angle += SP_TAU;
    } else if (rot) {
        g->angle += (float)rot * c->rot * 0.5f * dt;
        g->angle = sp_clampf(g->angle, UP_ANG - 0.5f, UP_ANG + 0.5f);
    }

    /* the engine */
    bool want = (in->held & (SP_B | SP_UP)) != 0;
    bool thrusting = want && g->fuel > 0;
    g->thrusting = thrusting;
    if (thrusting) {
        g->landed = NULL;
        float ca = sp_cos(g->angle), sa = sp_sin(g->angle);
        g->vx += ca * c->thrust * dt;
        g->vy += sa * c->thrust * dt;
        g->fuel = fmaxf(0, g->fuel - c->burn * dt);
        if (sp_rndf() < 0.85f * dt * 60.0f) {
            float a = g->angle + SP_PI + (sp_rndf() - 0.5f) * 0.5f;
            float v = 120.0f + sp_rndf() * 110.0f;
            add_spark(g->x - ca * 14.0f, g->y - sa * 14.0f, sp_cos(a) * v, sp_sin(a) * v,
                      0.22f, 0.22f, sp_rnd(2) ? C_CORE : sp_th.bright);
        }
        g->snd_t -= dt;
        if (g->snd_t <= 0) {                /* the engine's rumble */
            g->snd_t = 0.085f;
            sp_tone(96u + (unsigned)sp_rnd(40), 22);
        }
    } else {
        g->snd_t = 0;
    }

    /* gravity and a little drag; or rest on a pad and fill up */
    if (!g->landed) {
        g->vy += c->gravity * dt;
        float drag = powf(0.84f, dt);
        g->vx *= drag; g->vy *= drag;
        g->x += g->vx * dt;
        g->y += g->vy * dt;
    } else if (g->landed->kind == 'P' || g->landed->kind == 'S') {
        g->fuel = fminf(100.0f, g->fuel + 38.0f * dt);
        g->shield = fminf(c->max_shield, g->shield + 28.0f * dt);
    }

    /* 1. touching down on a pad: upright and gentle */
    for (int i = 0; i < g->n_pad; i++) {
        pad_t *pad = &g->pad[i];
        if (fabsf(g->x - pad->x) <= pad->hw - 2.0f && g->y + SHIP_R >= pad->y && g->y < pad->y + 8.0f && g->vy >= 0) {
            float ad = g->angle - UP_ANG;
            while (ad > SP_PI) ad -= SP_TAU;
            while (ad < -SP_PI) ad += SP_TAU;
            float spd = sqrtf(g->vx * g->vx + g->vy * g->vy);
            if (fabsf(ad) < 0.48f && spd <= c->safe_land) {
                g->y = pad->y - SHIP_R;
                g->vx = g->vy = 0;
                g->angle = UP_ANG;
                if (g->landed != pad) {
                    g->landed = pad;
                    if (pad->kind == 'F') {
                        extract();
                        return true;
                    }
                    if (pad->kind == 'P') {
                        g->resp_x = pad->x; g->resp_y = pad->y - SHIP_R - 1.0f;
                        g->cp = pad;
                        if (!pad->visited) {
                            pad->visited = true;
                            g->score += 500.0f;
                            add_pop(pad->x, pad->y - 62.0f, "CHECKPOINT +500", C_PAD, 1.2f);
                            show_banner("REFUELING", "CHECKPOINT SAVED", C_PAD, 1.4f);
                            snd_land(false);
                        } else {
                            show_banner("REFUELING", NULL, C_PAD, 0.9f);
                        }
                    }
                }
            }
        }
    }

    /* 2. the rock: a circle against the cells' edges */
    for (int i = 0; i < g->n_edge; i++) {
        const edge_t *e = &g->edge[i];
        float dx = e->x2 - e->x1, dy = e->y2 - e->y1;
        float len2 = dx * dx + dy * dy;
        float t = ((g->x - e->x1) * dx + (g->y - e->y1) * dy) / len2;
        t = sp_clampf(t, 0, 1);
        float cx = e->x1 + dx * t, cy = e->y1 + dy * t;
        float nx = g->x - cx, ny = g->y - cy;
        float d2 = nx * nx + ny * ny;
        if (d2 >= SHIP_R * SHIP_R)
            continue;
        float d = sqrtf(d2);
        if (d <= 0.0001f)
            continue;
        float ux = nx / d, uy = ny / d;
        g->x = cx + ux * SHIP_R;
        g->y = cy + uy * SHIP_R;
        float vn = g->vx * ux + g->vy * uy;
        if (vn < 0) {
            float impact = -vn;
            g->vx -= 1.48f * vn * ux;
            g->vy -= 1.48f * vn * uy;
            g->vx *= 0.85f; g->vy *= 0.85f;
            if (impact > 42.0f && g->bump_cd <= 0) {
                g->bump_cd = 0.22f;
                g->shield -= impact * c->bump_mult;
                g->shake = fminf(0.45f, impact * 0.003f);
                emit_sparks(cx, cy, C_HURT, 10, 180);
                if (g->shield <= 0) {
                    destroy("HULL DESTROYED");
                    return true;
                }
                snd_bump();
            }
        }
    }

    /* 3. energy cores */
    for (int i = 0; i < g->n_core; i++) {
        core_t *co = &g->core[i];
        if (co->got) continue;
        float dx = g->x - co->x, dy = g->y - co->y;
        if (dx * dx + dy * dy < (12.0f + SHIP_R) * (12.0f + SHIP_R)) {
            co->got = true;
            g->score += 400.0f;
            g->fuel = fminf(100.0f, g->fuel + 18.0f);
            emit_sparks(co->x, co->y, C_CORE, 14, 200);
            add_pop(co->x, co->y - 14.0f, "+400 +FUEL", C_CORE, 0.9f);
            snd_core();
        }
    }

    /* 4. laser gates */
    for (int i = 0; i < g->n_laser; i++) {
        const laser_t *lz = &g->laser[i];
        if (!lz->active || g->bump_cd > 0) continue;
        float dx = lz->x2 - lz->x1, dy = lz->y2 - lz->y1, len2 = dx * dx + dy * dy;
        float t = sp_clampf(((g->x - lz->x1) * dx + (g->y - lz->y1) * dy) / len2, 0, 1);
        float cx = lz->x1 + dx * t, cy = lz->y1 + dy * t;
        float ex = g->x - cx, ey = g->y - cy;
        if (ex * ex + ey * ey < (SHIP_R + 3.0f) * (SHIP_R + 3.0f)) {
            g->bump_cd = 0.38f;
            g->shield -= 45.0f;
            g->shake = 0.4f; g->flash = 0.3f;
            emit_sparks(cx, cy, SP_RED, 16, 220);
            if (g->shield <= 0) {
                destroy("HULL DESTROYED");
                return true;
            }
            snd_bump();
        }
    }

    /* Not on the page (there the player presses R): a ship that lies
     * somewhere with an empty tank is lost. */
    if (g->fuel <= 0 && !g->landed) {
        if (g->dry_t == 0)
            show_banner("NO FUEL!", NULL, SP_RED, 2.0f);
        g->dry_t += dt;
        if (g->dry_t > 5.0f) {
            destroy("OUT OF FUEL");
            return true;
        }
    } else {
        g->dry_t = 0;
    }

    /* the camera follows, looking a little ahead */
    float k = fminf(1.0f, dt * 6.5f);
    g->cam_x += (g->x + g->vx * 0.28f - g->cam_x) * k;
    g->cam_y += (g->y + g->vy * 0.24f - g->cam_y) * k;
    return true;
}

/* ---- drawing -------------------------------------------------------------- */
static float ox, oy;                        /* world (0, 0) on the panel */
static inline int WX(float x) { return (int)floorf(x * SC + ox + 0.5f); }
static inline int WY(float y) { return (int)floorf(y * SC + oy + 0.5f); }

static void background(void)
{
    for (int y = 0; y < SP_H; y += 4) {
        int d = y + 2 - VCY;
        if (d < 0) d = -d;
        int t = 256 - d * 256 / 150;
        if (t < 0) t = 0;
        sp_fill(0, y, SP_W, 4, sp_mix(sp_th.bg, sp_th.bg2, 110 + (t * t >> 8) * 146 / 256));
    }
}

static void edge_line(int x0, int y0, int x1, int y1)
{
    if (x0 == x1) {                         /* long runs: keep to the panel */
        if ((y0 < -3 && y1 < -3) || (y0 > SP_H + 3 && y1 > SP_H + 3)) return;
        y0 = sp_clampi(y0, -3, SP_H + 3); y1 = sp_clampi(y1, -3, SP_H + 3);
    } else if (y0 == y1) {
        if ((x0 < -3 && x1 < -3) || (x0 > SP_W + 3 && x1 > SP_W + 3)) return;
        x0 = sp_clampi(x0, -3, SP_W + 3); x1 = sp_clampi(x1, -3, SP_W + 3);
    }
    sp_glow_line(x0, y0, x1, y1, sp_th.accent);
    sp_line(x0, y0, x1, y1, sp_th.bright);
}

static void draw_world(void)
{
    game_t *g = G;
    const float cs = CELL * SC;
    px_t rock = sp_scale(sp_th.bg, 150);
    px_t strut = sp_scale(sp_th.accent, 34);

    int c0 = sp_clampi((int)floorf(-ox / cs), 0, COLS - 1);
    int c1 = sp_clampi((int)floorf(((float)SP_W - ox) / cs), 0, COLS - 1);
    int r0 = sp_clampi((int)floorf(-oy / cs), 0, ROWS - 1);
    int r1 = sp_clampi((int)floorf(((float)SP_H - oy) / cs), 0, ROWS - 1);

    /* rock */
    for (int r = r0; r <= r1; r++) {
        int ya = WY((float)r * CELL), yb = WY((float)(r + 1) * CELL);
        for (int c = c0; c <= c1; c++) {
            if (maps[g->sector][r][c] != '#')
                continue;
            float pts[8][2];
            int n = cell_poly(r, c, pts, NULL);
            int xa = WX((float)c * CELL), xb = WX((float)(c + 1) * CELL);
            if (n == 4) {
                sp_fill(xa, ya, xb - xa, yb - ya, rock);
                sp_line_add(xa, ya, xb, yb, strut);
            } else {
                int16_t xy[16];
                for (int i = 0; i < n; i++) {
                    xy[i * 2] = (int16_t)WX(pts[i][0]);
                    xy[i * 2 + 1] = (int16_t)WY(pts[i][1]);
                }
                sp_poly_fill(xy, n, rock);
                sp_line_add(xy[0], xy[1], xy[(n / 2) * 2], xy[(n / 2) * 2 + 1], strut);
            }
        }
    }

    /* the grid of the cells */
    int wx0 = WX(0), wx1 = WX(WORLD_W), wy0 = WY(0), wy1 = WY(WORLD_H);
    int gx0 = wx0 < 0 ? 0 : wx0, gx1 = wx1 > SP_W ? SP_W : wx1;
    int gy0 = wy0 < 0 ? 0 : wy0, gy1 = wy1 > SP_H ? SP_H : wy1;
    for (int c = c0; c <= c1 + 1; c++)
        sp_fill_add(WX((float)c * CELL), gy0, 1, gy1 - gy0, sp_th.faint);
    for (int r = r0; r <= r1 + 1; r++)
        sp_fill_add(gx0, WY((float)r * CELL), gx1 - gx0, 1, sp_th.faint);

    /* the glowing edges */
    float vx0 = -ox / SC - 6.0f, vx1 = ((float)SP_W - ox) / SC + 6.0f;
    float vy0 = -oy / SC - 6.0f, vy1 = ((float)SP_H - oy) / SC + 6.0f;
    for (int i = 0; i < g->n_draw; i++) {
        const edge_t *e = &g->dedge[i];
        if ((e->x1 < vx0 && e->x2 < vx0) || (e->x1 > vx1 && e->x2 > vx1) ||
            (e->y1 < vy0 && e->y2 < vy0) || (e->y1 > vy1 && e->y2 > vy1))
            continue;
        edge_line(WX(e->x1), WY(e->y1), WX(e->x2), WY(e->y2));
    }

    /* laser gates */
    for (int i = 0; i < g->n_laser; i++) {
        const laser_t *lz = &g->laser[i];
        if ((lz->x1 < vx0 && lz->x2 < vx0) || (lz->x1 > vx1 && lz->x2 > vx1) ||
            (lz->y1 < vy0 && lz->y2 < vy0) || (lz->y1 > vy1 && lz->y2 > vy1))
            continue;
        int x0 = WX(lz->x1), y0 = WY(lz->y1), x1 = WX(lz->x2), y1 = WY(lz->y2);
        if (lz->active) {
            sp_glow_line(x0, y0, x1, y1, SP_RED);
            sp_line(x0, y0, x1, y1, SP_WHITE);
        } else if (lz->warn) {
            px_t col = sp_scale(C_CORE, 180);
            if (y0 == y1)
                for (int x = x0; x < x1; x += 6) sp_fill_add(x, y0, 3, 1, col);
            else
                for (int y = y0; y < y1; y += 6) sp_fill_add(x0, y, 1, 3, col);
        }
        px_t col = lz->active ? SP_RED : C_CORE;
        sp_disc(x0, y0, 2, col);
        sp_disc(x1, y1, 2, col);
    }

    /* pads */
    int pulse = (int)(256.0f * 0.7f * (0.65f + 0.35f * sp_sin(g->global_t * 6.0f)));
    for (int i = 0; i < g->n_pad; i++) {
        const pad_t *p = &g->pad[i];
        if (p->x < vx0 - 40.0f || p->x > vx1 + 40.0f || p->y < vy0 - 10.0f || p->y > vy1 + 40.0f)
            continue;
        px_t col = p->kind == 'F' ? C_EXIT : p->kind == 'P' ? C_PAD : sp_th.bright;
        int xa = WX(p->x - p->hw), xb = WX(p->x + p->hw), y = WY(p->y);
        sp_fill(xa, y - 1, xb - xa + 1, 2, col);
        sp_fill_add(xa, y - 2, xb - xa + 1, 1, sp_scale(col, 90));
        sp_fill_add(xa, y + 1, xb - xa + 1, 1, sp_scale(col, 90));
        sp_fill_add(xa, y - 8, 1, 7, sp_scale(col, pulse));
        sp_fill_add(xb, y - 8, 1, 7, sp_scale(col, pulse));
        if (y - 20 >= 54)                   /* not under the bars at the top */
            sp_text_c(SP_F_S, (xa + xb) / 2 + 1, y - 20, p->kind == 'F' ? "EXIT" : p->kind == 'P' ? "REFUEL" : "START", col);
    }

    /* energy cores */
    float ca = sp_cos(g->global_t * 2.8f) * 12.0f * SC, sa = sp_sin(g->global_t * 2.8f) * 12.0f * SC;
    for (int i = 0; i < g->n_core; i++) {
        const core_t *co = &g->core[i];
        if (co->got || co->x < vx0 - 12.0f || co->x > vx1 + 12.0f || co->y < vy0 - 12.0f || co->y > vy1 + 12.0f)
            continue;
        int x = WX(co->x), y = WY(co->y);
        int16_t xy[8] = { (int16_t)(x + (int)ca), (int16_t)(y + (int)sa), (int16_t)(x - (int)sa), (int16_t)(y + (int)ca),
                          (int16_t)(x - (int)ca), (int16_t)(y - (int)sa), (int16_t)(x + (int)sa), (int16_t)(y - (int)ca) };
        sp_glow_poly(xy, 4, C_CORE);
        sp_fill(x - 1, y - 1, 3, 3, SP_WHITE);
    }
}

static void draw_ship(void)
{
    game_t *g = G;
    static const float hull[7][2] = { { 16, 0 }, { -10, -11 }, { -6, -4 }, { -10, -4 }, { -10, 4 }, { -6, 4 }, { -10, 11 } };
    float c = sp_cos(g->angle) * SC, s = sp_sin(g->angle) * SC;
    float px = g->x * SC + ox, py = g->y * SC + oy;
#define RX(X, Y) ((int)floorf(px + (X) * c - (Y) * s + 0.5f))
#define RY(X, Y) ((int)floorf(py + (X) * s + (Y) * c + 0.5f))
    if (g->thrusting) {
        float fl = 16.0f + sp_rndf() * 14.0f;
        sp_tri(RX(-11, -5), RY(-11, -5), RX(-11 - fl, 0), RY(-11 - fl, 0), RX(-11, 5), RY(-11, 5), sp_scale(C_CORE, 218));
        sp_tri(RX(-11, -2.5f), RY(-11, -2.5f), RX(-11 - fl * 0.55f, 0), RY(-11 - fl * 0.55f, 0),
               RX(-11, 2.5f), RY(-11, 2.5f), SP_WHITE);
    }
    int16_t xy[14];
    for (int i = 0; i < 7; i++) {
        xy[i * 2] = (int16_t)RX(hull[i][0], hull[i][1]);
        xy[i * 2 + 1] = (int16_t)RY(hull[i][0], hull[i][1]);
    }
    px_t dark = RGB(5, 12, 26);
    sp_tri(xy[0], xy[1], xy[2], xy[3], xy[12], xy[13], dark);
    sp_line(RX(12, 0), RY(12, 0), RX(-7, 0), RY(-7, 0), sp_th.accent);
    sp_line(xy[2], xy[3], RX(-13, -13), RY(-13, -13), sp_th.accent);
    sp_line(xy[12], xy[13], RX(-13, 13), RY(-13, 13), sp_th.accent);
    sp_glow_poly(xy, 7, SP_WHITE);
#undef RX
#undef RY
}

static void draw_minimap(void)
{
    game_t *g = G;
    enum { MC = 3, MW = COLS * MC, MH = ROWS * MC, MX = SP_W - SP_SAFE_X - MW - 1, MY = SP_H - SP_SAFE_Y - MH - 1 };
    const float ms = (float)MC / CELL;
    sp_dim_rect(MX - 1, MY - 1, MW + 2, MH + 2, 70);
    sp_frame(MX - 2, MY - 2, MW + 4, MH + 4, sp_th.dim);
    px_t rock = sp_scale(sp_th.accent, 56);
    for (int r = 0; r < ROWS; r++) {
        const char *row = maps[g->sector][r];
        for (int c = 0; c < COLS; c++) {
            if (row[c] != '#') continue;
            int c2 = c;
            while (c2 + 1 < COLS && row[c2 + 1] == '#') c2++;
            sp_fill_add(MX + c * MC, MY + r * MC, (c2 - c + 1) * MC, MC, rock);
            c = c2;
        }
    }
    for (int i = 0; i < g->n_core; i++)
        if (!g->core[i].got)
            sp_fill(MX + (int)(g->core[i].x * ms) - 1, MY + (int)(g->core[i].y * ms) - 1, 2, 2, C_CORE);
    for (int i = 0; i < g->n_pad; i++) {
        const pad_t *p = &g->pad[i];
        int x = MX + (int)(p->x * ms), y = MY + (int)(p->y * ms);
        if (p->kind == 'F') {
            float ping = g->global_t * 1.15f;
            ping -= floorf(ping);
            sp_circle_add(x, y - 1, 2 + (int)(ping * 6.0f), sp_scale(C_EXIT, (int)((1.0f - ping) * 230.0f)));
            sp_fill(x - 2, y - 1, 5, 2, C_EXIT);
            sp_px(x, y - 1, SP_WHITE);
        } else {
            sp_fill(x - 1, y, 3, 1, p->kind == 'P' ? C_PAD : sp_th.bright);
        }
    }
    if (g->state != DYING && ((int)(g->global_t * 6.0f) & 3)) {
        int x = MX + (int)(g->x * ms), y = MY + (int)(g->y * ms);
        sp_fill(x - 1, y - 1, 3, 3, SP_WHITE);
    }
}

static void draw(void)
{
    game_t *g = G;
    if (!g) {
        sp_backdrop(0);
        sp_banner(SP_W / 2, 130, "NO MEMORY", SP_RED);
        return;
    }
    ox = (float)(VCX + g->sh_x) - g->cam_x * SC;
    oy = (float)(VCY + g->sh_y) - g->cam_y * SC;

    background();
    draw_world();
    if (g->state != DYING)
        draw_ship();

    for (int i = 0; i < N_SPARK; i++) {
        const spark_t *p = &g->spark[i];
        if (p->life <= 0) continue;
        int a = (int)(256.0f * p->life / p->max);
        if (a > 256) a = 256;
        sp_line_add(WX(p->x), WY(p->y), WX(p->x - p->vx * 0.03f), WY(p->y - p->vy * 0.03f), sp_scale(p->col, a));
    }
    for (int i = 0; i < N_POP; i++) {
        const pop_t *p = &g->pop[i];
        if (p->life <= 0) continue;
        int a = (int)(p->life * 1.4f * 256.0f);
        if (a > 256) a = 256;
        sp_text_c(SP_F_S, sp_clampi(WX(p->x), 50, SP_W - 50), WY(p->y) - 8, p->text, sp_scale(p->col, a));
    }
    if (g->flash > 0)
        sp_fill_add(0, 0, SP_W, SP_H, sp_scale(SP_RED, (int)(g->flash * 256.0f)));

    draw_minimap();

    /* the top: score, time, sector; fuel and shield under it */
    sp_dim_rect(0, 0, SP_W, 54, 150);
    char sc[16], tm[16], se[16];
    int32_t pts = g->bank + (int32_t)floorf(g->score);
    int tenths = (int)(g->run_time * 10.0f);
    snprintf(sc, sizeof sc, "%ld", (long)pts);
    snprintf(tm, sizeof tm, "%d.%ds", tenths / 10, tenths % 10);
    snprintf(se, sizeof se, "%d/3", g->sector + 1);
    sp_hud_row("SCORE", sc, "TIME", tm, "SECTOR", se);
    sp_text(SP_F_S, 16, 41, "FUEL", SP_MUTED);
    sp_bar(42, 44, 70, 4, g->fuel / 100.0f, g->fuel < 20.0f && ((int)(g->global_t * 6.0f) & 1) ? SP_RED : C_CORE);
    sp_text(SP_F_S, 122, 41, "SHLD", SP_MUTED);
    sp_bar(150, 44, 70, 4, g->shield / g->cfg->max_shield, C_PAD);

    if (g->state == CLEARED) {
        int x = 34, y = 84;
        sp_panel(x, y, 172, 104, C_EXIT);
        sp_text_c(SP_F_M, SP_W / 2, y + 5, g->sector >= 2 ? "ALL SECTORS CLEAR" : "EXTRACTED!", C_EXIT);
        const char *lab[4] = { "CLEAR", "TIME", "FUEL", "CORES" };
        char val[4][16];
        tenths = (int)(g->run_time * 10.0f);
        snprintf(val[0], 16, "+1500");
        snprintf(val[1], 16, "+%d", g->bonus_time);
        snprintf(val[2], 16, "+%d", g->bonus_fuel);
        snprintf(val[3], 16, "%d/%d", g->cores_got, g->n_core);
        for (int i = 0; i < 4; i++) {
            sp_text(SP_F_S, x + 24 - i, y + 25 + i * 12, lab[i], SP_MUTED);
            sp_text_r(SP_F_S, x + 150 - i, y + 25 + i * 12, val[i], SP_TEXT);
        }
        char tot[24];
        snprintf(tot, sizeof tot, "SECTOR %ld", (long)g->bonus_total);
        sp_text_c(SP_F_M, SP_W / 2 - 2, y + 78, tot, SP_GOLD);
    } else if (g->banner_t > 0 && g->banner) {
        sp_banner(SP_W / 2, 60, g->banner, g->banner_col);
        if (g->banner2)
            sp_banner(SP_W / 2 - 2, 84, g->banner2, g->banner_col);
    }
}

static int32_t score(void)
{
    if (!G)
        return final_score;
    return G->bank + (int32_t)floorf(G->score);
}

static const char *verdict(void) { return final_why ? final_why : "HULL DESTROYED"; }

/* a piece of cave: the ship hovering over a pad, a core, a gate */
static void icon(int cx, int cy, float t)
{
    px_t a = sp_th.accent;
    static const int16_t wall[][4] = {
        { -98, -40, -40, -40 }, { -40, -40, -30, -30 }, { -30, -30, -30, -8 }, { -30, -8, -20, 2 }, { -20, 2, 8, 2 },
        { 8, 2, 18, -8 }, { 18, -8, 18, -40 }, { 18, -40, 98, -40 },
        { -98, 40, 40, 40 }, { 40, 40, 50, 30 }, { 50, 30, 98, 30 },
    };
    for (unsigned i = 0; i < sizeof wall / sizeof wall[0]; i++)
        sp_glow_line(cx + wall[i][0], cy + wall[i][1], cx + wall[i][2], cy + wall[i][3], a);
    /* gate */
    float cyc = t / 2.4f;
    cyc -= floorf(cyc);
    if (cyc < 0.48f) {
        sp_glow_line(cx + 72, cy - 38, cx + 72, cy + 28, SP_RED);
        sp_line(cx + 72, cy - 38, cx + 72, cy + 28, SP_WHITE);
    }
    sp_disc(cx + 72, cy - 39, 2, cyc < 0.48f ? SP_RED : C_CORE);
    sp_disc(cx + 72, cy + 29, 2, cyc < 0.48f ? SP_RED : C_CORE);
    /* pad and core */
    sp_fill(cx - 78, cy + 35, 30, 2, C_PAD);
    int ca = (int)(sp_cos(t * 2.8f) * 6.0f), sa = (int)(sp_sin(t * 2.8f) * 6.0f);
    int kx = cx + 40, ky = cy - 12;
    int16_t di[8] = { (int16_t)(kx + ca), (int16_t)(ky + sa), (int16_t)(kx - sa), (int16_t)(ky + ca),
                      (int16_t)(kx - ca), (int16_t)(ky - sa), (int16_t)(kx + sa), (int16_t)(ky - ca) };
    sp_glow_poly(di, 4, C_CORE);
    sp_px(kx, ky, SP_WHITE);
    /* ship, nose up, bobbing on its flame */
    float bob = sp_sin(t * 2.2f);
    int sx = cx - 62 + (int)(sp_sin(t * 0.9f) * 6.0f), sy = cy + 8 + (int)(bob * 7.0f);
    if (sp_cos(t * 2.2f) < 0.3f) {
        int fl = 7 + sp_rnd(6);
        sp_tri(sx - 3, sy + 7, sx, sy + 7 + fl, sx + 3, sy + 7, C_CORE);
        sp_line(sx, sy + 7, sx, sy + 7 + fl / 2, SP_WHITE);
    }
    int16_t sh[14] = { (int16_t)sx, (int16_t)(sy - 10), (int16_t)(sx - 7), (int16_t)(sy + 6), (int16_t)(sx - 3), (int16_t)(sy + 4),
                       (int16_t)(sx - 3), (int16_t)(sy + 6), (int16_t)(sx + 3), (int16_t)(sy + 6), (int16_t)(sx + 3), (int16_t)(sy + 4),
                       (int16_t)(sx + 7), (int16_t)(sy + 6) };
    sp_glow_poly(sh, 7, SP_WHITE);
}

#ifdef SP_HOST
/* for the test's own player */
void cavex_test_get(float *s);
const char *const *cavex_test_map(void);
int cavex_test_laser(int i, float *l);
int cavex_test_core(int i, float *c);
int cavex_test_pad(int i, float *p);
void cavex_test_get(float *s)
{
    game_t *g = G;
    s[0] = g->x; s[1] = g->y; s[2] = g->vx; s[3] = g->vy; s[4] = g->angle; s[5] = g->fuel; s[6] = g->shield;
    s[7] = g->landed ? (float)g->landed->kind : 0; s[8] = (float)g->state; s[9] = (float)g->sector;
    s[10] = g->global_t; s[11] = g->cfg->gravity; s[12] = g->cfg->thrust; s[13] = g->cfg->rot;
    s[14] = g->cfg->laser_period; s[15] = g->cfg->max_shield; s[16] = g->cfg->safe_land; s[17] = g->run_time;
}
const char *const *cavex_test_map(void) { return maps[G->sector]; }
int cavex_test_laser(int i, float *l)
{
    if (i >= G->n_laser) return 0;
    const laser_t *z = &G->laser[i];
    l[0] = z->x1; l[1] = z->y1; l[2] = z->x2; l[3] = z->y2; l[4] = z->phase;
    return 1;
}
int cavex_test_core(int i, float *c)
{
    if (i >= G->n_core) return 0;
    c[0] = G->core[i].x; c[1] = G->core[i].y; c[2] = G->core[i].got;
    return 1;
}
int cavex_test_pad(int i, float *p)
{
    if (i >= G->n_pad) return 0;
    p[0] = (float)G->pad[i].kind; p[1] = G->pad[i].x; p[2] = G->pad[i].y; p[3] = G->pad[i].visited;
    return 1;
}
#endif

const sp_game_t game_cavex = {
    .name = "CAVEX", .sub = "CAVERN THRUST LABYRINTH",
    .help = { "LEFT/RIGHT: TURN THE SHIP", "B OR UP: THRUST", "LAND SOFTLY ON PADS, FIND EXIT" },
    .unit = "", .decimals = 0,
    .start = start, .update = update, .draw = draw, .score = score,
    .verdict = verdict, .icon = icon,
};
