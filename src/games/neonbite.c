/* neonbite.c -- NEONBITE: MAZE CHASER.
 *
 * A harvester drone clears a 19 x 21 circuit of energy dots while four
 * sentinels hunt it; the arc cores in the corners overcharge the drone, and
 * for a few seconds it hunts them. Three layouts, taken in turn.
 *
 * The walls (fill, glow, dots) are painted once per stage into a buffer of
 * one byte per pixel and copied through a palette every frame; an eaten dot
 * is erased from the buffer.
 */
#include "../sp.h"
#include <math.h>
#include <string.h>

#define COLS 19
#define ROWS 21
#define T    11                         /* pixels per tile */
#define BX   15                         /* screen pixel of wall line 0 */
#define BY   46
#define MG   2                          /* buffer margin: the halo of the outer frame */
#define BW   (COLS * T + 1 + 2 * MG)    /* 214 */
#define BH   (ROWS * T + 1 + 2 * MG)    /* 236 */
#define PXS  0.45f                      /* the original's pixel lengths (tile 24) in ours */
#define RAD  5.0f                       /* drone and sentinel radius (0.44 tiles) */

#define C_OC    RGB(89, 240, 255)       /* overcharge cyan */
#define C_RELIC RGB(255, 225, 77)
#define C_GREEN RGB(89, 255, 158)
#define C_GATE  RGB(255, 75, 232)
#define C_HULL  RGB(7, 18, 38)
#define C_SHELL RGB(9, 13, 28)

/* buffer levels (index into the palette ramp) */
enum { L_GRID = 7, L_FILL = 44, L_HALO = 58, L_DOTGLOW = 80, L_MID = 92, L_LINE = 205, L_CORE = 255 };

/* tiles */
enum { E_EMPTY, E_WALL, E_DOT, E_CORE, E_GATE, E_HOUSE, E_TUNNEL };

static const char *const MAZES[3][ROWS] = {
    {
        "###################",
        "#........#........#",
        "#o##.###.#.###.##o#",
        "#.................#",
        "#.##.#.#####.#.##.#",
        "#....#...#...#....#",
        "####.### # ###.####",
        "####.#       #.####",
        "####.# ##-## #.####",
        "T   .  #GGG#  .   T",
        "####.# ##### #.####",
        "####.#       #.####",
        "####.# ##### #.####",
        "#........#........#",
        "#.##.###.#.###.##.#",
        "#o.#.....P.....#.o#",
        "##.#.#.#####.#.#.##",
        "#....#...#...#....#",
        "#.######.#.######.#",
        "#.................#",
        "###################",
    },
    {
        "###################",
        "#...#.........#...#",
        "#o#.#.###.###.#.#o#",
        "#.#.............#.#",
        "#.#.##.#####.##.#.#",
        "#......#...#......#",
        "####.#.# # #.#.####",
        "####.#       #.####",
        "####.# ##-## #.####",
        "T   .  #GGG#  .   T",
        "####.# ##### #.####",
        "####.#       #.####",
        "#....# ##### #....#",
        "#.##.....#.....##.#",
        "#o.#.###.#.###.#.o#",
        "##.#.....P.....#.##",
        "#..#.###.#.###.#..#",
        "#.##.....#.....##.#",
        "#....###.#.###....#",
        "#.................#",
        "###################",
    },
    {
        "###################",
        "#........#........#",
        "#o######.#.######o#",
        "#....#.......#....#",
        "###..#.##.##.#..###",
        "#....#.......#....#",
        "#.####.# # #.####.#",
        "#......     ......#",
        "####.# ##-## #.####",
        "T   .  #GGG#  .   T",
        "####.# ##### #.####",
        "#......     ......#",
        "#.####.#####.####.#",
        "#....#...#...#....#",
        "#.##.#.#.#.#.#.##.#",
        "#o.#...#.P.#...#.o#",
        "##.###.#.#.#.###.##",
        "#........#........#",
        "#.###.#######.###.#",
        "#.................#",
        "###################",
    },
};

/* directions: 0 up, 1 right, 2 down, 3 left */
static const int8_t DX[4] = { 0, 1, 0, -1 };
static const int8_t DY[4] = { -1, 0, 1, 0 };
static const int8_t OPP[4] = { 2, 3, 0, 1 };

typedef struct {
    float player, ghost, fright, eaten, fright_time, jagged;
    uint8_t bolt_rate;
} diff_t;
static const diff_t DIFFS[3] = {
    { 5.5f,  4.55f, 2.9f,  10.2f, 7.5f, 1.0f,  11 },
    { 6.45f, 5.55f, 3.35f, 11.4f, 5.6f, 1.38f, 15 },
    { 7.35f, 6.55f, 3.8f,  12.6f, 4.2f, 1.75f, 20 },
};

typedef struct {
    px_t color, bright;
    int8_t scatter_x, scatter_y, home_x, home_y;
    float release;
} pdef_t;
static const pdef_t PDEFS[4] = {
    { RGB(255, 59, 82),  RGB(255, 194, 202), 17, 1,  9,  7, 0.0f },    /* striker */
    { RGB(0, 240, 255),  RGB(201, 252, 255), 1,  1,  8,  9, 2.2f },    /* interceptor */
    { RGB(255, 75, 232), RGB(255, 201, 248), 17, 19, 9,  9, 5.0f },    /* flanker */
    { RGB(255, 176, 32), RGB(255, 228, 173), 1,  19, 10, 9, 8.0f },    /* drifter */
};

enum { M_HOUSE, M_EXITING, M_ACTIVE, M_EATEN };
typedef struct {
    float x, y, wobble, release;
    int8_t dir, mode;
    int16_t last_key;
} phantom_t;

typedef struct { float x, y, vx, vy, life; px_t col; uint8_t big; } spark_t;
typedef struct { float x1, y1, x2, y2, life, max, jag; px_t col; } arc_t;
typedef struct { float x, y, life; px_t col; char text[10]; } popup_t;
typedef struct { uint8_t x, y, horiz; } seg_t;

#define N_SPARK 128
#define N_ARC   6
#define N_POP   6
#define N_TRAIL 14
#define N_SEG   1700

enum { S_READY, S_PLAY, S_DYING, S_CLEAR };

static const diff_t *df;
static uint8_t grid[ROWS][COLS];
static uint8_t *wallbuf;                /* BW x BH levels */
static px_t *pal, *pal_white;           /* 256 each */
static seg_t *segs;
static int n_segs;
static spark_t *sparks;
static arc_t arcs[N_ARC];
static popup_t pops[N_POP];
static phantom_t ph[4];

static struct {
    float x, y, mouth;
    int8_t dir, next, spawn_x, spawn_y;
    int16_t trail[N_TRAIL][2];
    int n_trail;
} pl;

static struct { bool active; float timer; int count, points; } relic;

static int state;
static float state_t, ready_len;
static int32_t pts;
static int stage, lives, total_dots, dots_left, eat_combo;
static bool extra_given, scatter, chomp;
static float fright, fright_len, wave_t;
static float gtime, shake, flash;
static px_t flash_col;
static uint32_t tick;
static int shx, shy;
#ifdef SP_HOST
#include <stdlib.h>
static bool test_god;
#endif

/* ---- small helpers ------------------------------------------------------------ */
static int fl(float v) { return (int)floorf(v); }
static int rnd0(float v) { return (int)floorf(v + 0.5f); }      /* JavaScript's Math.round */
static float hyp(float a, float b) { return sqrtf(a * a + b * b); }
static float noise1(uint32_t s) { return (float)(sp_hash(s) & 1023) / 511.5f - 1.0f; }

/* centre of a tile on the screen (continuous: pixel k covers k .. k+1) */
static float wx(float tx) { return (float)(BX + shx) + (tx + 0.5f) * T + 0.5f; }
static float wy(float ty) { return (float)(BY + shy) + (ty + 0.5f) * T + 0.5f; }

static int tile_at(int c, int r)
{
    if (r < 0 || r >= ROWS) return E_WALL;
    if (c < 0 || c >= COLS) return r == 9 ? E_TUNNEL : E_WALL;
    return grid[r][c];
}
static bool player_can(int c, int r)
{
    int t = tile_at(c, r);
    return t != E_WALL && t != E_GATE && t != E_HOUSE;
}
static bool phantom_can(int c, int r)
{
    int t = tile_at(c, r);
    return t != E_WALL && t != E_GATE && t != E_HOUSE;
}

/* ---- effects ------------------------------------------------------------------ */
static void spawn_sparks(float x, float y, px_t col, int count, float speed)
{
    if (!sparks) return;
    int k = 0;
    for (int i = 0; i < count; i++) {
        while (k < N_SPARK && sparks[k].life > 0) k++;
        if (k >= N_SPARK) return;
        float a = sp_rndf() * SP_TAU;
        float s = speed * PXS * (0.35f + sp_rndf() * 0.85f);
        spark_t *p = &sparks[k];
        p->x = x - (float)shx; p->y = y - (float)shy;
        p->vx = sp_cos(a) * s; p->vy = sp_sin(a) * s;
        p->life = 0.25f + sp_rndf() * 0.35f;
        p->col = col;
        p->big = sp_rndf() < 0.45f;
    }
}

static void spawn_arc(float x1, float y1, float x2, float y2, px_t col, float life, float jag)
{
    arc_t *best = &arcs[0];
    for (int i = 0; i < N_ARC; i++)
        if (arcs[i].life < best->life) best = &arcs[i];
    best->x1 = x1 - (float)shx; best->y1 = y1 - (float)shy;
    best->x2 = x2 - (float)shx; best->y2 = y2 - (float)shy;
    best->col = col; best->life = best->max = life; best->jag = jag * PXS;
}

static void spawn_popup(float x, float y, const char *text, px_t col)
{
    popup_t *best = &pops[0];
    for (int i = 0; i < N_POP; i++)
        if (pops[i].life < best->life) best = &pops[i];
    best->x = x - (float)shx; best->y = y - (float)shy;
    best->col = col; best->life = 0.95f;
    strncpy(best->text, text, sizeof best->text - 1);
    best->text[sizeof best->text - 1] = 0;
}

static void snd_power(void)
{
    sp_snd_flush();
    sp_sweep(440, 1760, 110);
    sp_sweep(880, 2560, 90);
}
static void snd_clear(void)
{
    sp_snd_flush();
    sp_tone(880, 85); sp_tone(1108, 85); sp_tone(1318, 85); sp_tone(1760, 150);
}

static void add_score(int n, float x, float y, bool pop, px_t col)
{
    pts += n;
    if (!extra_given && pts >= 10000) {
        extra_given = true;
        if (lives < 5) lives++;
        spawn_popup(wx(pl.x), wy(pl.y) - 12, "+1 CORE!", C_GREEN);
        snd_clear();
    }
    if (pop)
        spawn_popup(x, y, sp_fmt("+%d", n), col);
}

/* ---- the maze ------------------------------------------------------------------ */
static void buf_max(int x, int y, int v)
{
    if (x < 0 || y < 0 || x >= BW || y >= BH) return;
    uint8_t *p = &wallbuf[y * BW + x];
    if (*p < v) *p = (uint8_t)v;
}

static void add_seg(int x, int y, bool horiz)
{
    if (n_segs < N_SEG) {
        segs[n_segs].x = (uint8_t)x; segs[n_segs].y = (uint8_t)y; segs[n_segs].horiz = horiz;
        n_segs++;
    }
    /* a bright core of one pixel, the accent beside it, a halo around */
    int xa = x * T + MG, ya = y * T + MG;
    int xb = horiz ? xa + T : xa, yb = horiz ? ya : ya + T;
    for (int py = ya - 2; py <= yb + 2; py++)
        for (int px = xa - 2; px <= xb + 2; px++) {
            int dx = px < xa ? xa - px : px > xb ? px - xb : 0;
            int dy = py < ya ? ya - py : py > yb ? py - yb : 0;
            int d2 = dx * dx + dy * dy;
            if (d2 <= 2)
                buf_max(px, py, d2 == 0 ? L_LINE : d2 == 1 ? L_MID : L_HALO);
        }
}

static bool is_wall(int c, int r)
{
    if (r < 0 || r >= ROWS || c < 0 || c >= COLS) return true;
    return grid[r][c] == E_WALL;
}

static void load_maze(int stage_num)
{
    const char *const *raw = MAZES[(stage_num - 1) % 3];
    total_dots = 0;
    for (int r = 0; r < ROWS; r++)
        for (int c = 0; c < COLS; c++) {
            char ch = raw[r][c];
            uint8_t t = E_EMPTY;
            if (ch == '#') t = E_WALL;
            else if (ch == '.') { t = E_DOT; total_dots++; }
            else if (ch == 'o') { t = E_CORE; total_dots++; }
            else if (ch == '-') t = E_GATE;
            else if (ch == 'G') t = E_HOUSE;
            else if (ch == 'T') t = E_TUNNEL;
            else if (ch == 'P') { pl.spawn_x = (int8_t)c; pl.spawn_y = (int8_t)r; }
            grid[r][c] = t;
        }
    dots_left = total_dots;
    if (!wallbuf) return;

    /* the picture: board, faint grid, wall fills, dots */
    memset(wallbuf, 0, BW * BH);
    for (int c = 1; c < COLS; c++)
        for (int y = 0; y <= ROWS * T; y++)
            wallbuf[(y + MG) * BW + c * T + MG] = L_GRID;
    for (int r = 1; r < ROWS; r++)
        memset(&wallbuf[(r * T + MG) * BW + MG], L_GRID, COLS * T + 1);
    for (int r = 0; r < ROWS; r++)
        for (int c = 0; c < COLS; c++) {
            int x0 = c * T + MG, y0 = r * T + MG;
            if (grid[r][c] == E_WALL) {
                for (int y = 0; y <= T; y++)
                    memset(&wallbuf[(y0 + y) * BW + x0], L_FILL, T + 1);
            } else if (grid[r][c] == E_DOT) {
                for (int y = 4; y <= 7; y++)
                    for (int x = 4; x <= 7; x++) {
                        bool in = x >= 5 && x <= 6 && y >= 5 && y <= 6;
                        bool corner = (x == 4 || x == 7) && (y == 4 || y == 7);
                        if (!corner)
                            wallbuf[(y0 + y) * BW + x0 + x] = in ? L_CORE : L_DOTGLOW;
                    }
            }
        }

    /* the exposed edges of the walls, as in the original */
    n_segs = 0;
    for (int r = 0; r < ROWS; r++)
        for (int c = 0; c < COLS; c++) {
            if (grid[r][c] != E_WALL) continue;
            if (r > 0 && !is_wall(c, r - 1)) add_seg(c, r, true);
            if (r < ROWS - 1 && !is_wall(c, r + 1)) add_seg(c, r + 1, true);
            if (c > 0 && !is_wall(c - 1, r)) add_seg(c, r, false);
            if (c < COLS - 1 && !is_wall(c + 1, r)) add_seg(c + 1, r, false);
        }
    for (int c = 0; c < COLS; c++) {
        add_seg(c, 0, true);
        add_seg(c, ROWS, true);
    }
    for (int r = 0; r < ROWS; r++) {
        if (r == 9) continue;
        add_seg(0, r, false);
        add_seg(COLS, r, false);
    }
}

static void erase_dot(int c, int r)
{
    if (!wallbuf) return;
    for (int y = 4; y <= 7; y++)
        memset(&wallbuf[(r * T + MG + y) * BW + c * T + MG + 4], 0, 4);
}

static void make_palettes(void)
{
    px_t bg = sp_mix(sp_th.bg, sp_th.bg2, 60);
    for (int i = 0; i < 256; i++) {
        pal[i] = i <= 160 ? sp_mix(bg, sp_th.accent, i * 256 / 160)
                          : sp_mix(sp_th.accent, sp_th.bright, (i - 160) * 256 / 95);
        /* stage cleared: the outlines flash white, the fill stays */
        if (i <= L_FILL) pal_white[i] = pal[i];
        else if (i <= L_MID) pal_white[i] = sp_mix(pal[L_FILL], SP_WHITE, (i - L_FILL) * 256 / (L_MID - L_FILL));
        else pal_white[i] = sp_mix(SP_WHITE, sp_th.bright, (i - L_MID) * 256 / (255 - L_MID));
    }
}

static void reset_actors(void)
{
    pl.x = pl.spawn_x; pl.y = pl.spawn_y;
    pl.dir = pl.next = 3;
    pl.mouth = 0;
    pl.n_trail = 0;
    fright = 0; eat_combo = 0; wave_t = 0; scatter = true;

    float boost = (float)(stage - 1) * 0.05f;
    if (boost > 0.28f) boost = 0.28f;
    for (int i = 0; i < 4; i++) {
        phantom_t *p = &ph[i];
        p->x = PDEFS[i].home_x; p->y = PDEFS[i].home_y;
        p->dir = i == 0 ? 3 : 0;
        p->mode = i == 0 ? M_ACTIVE : M_HOUSE;
        p->release = PDEFS[i].release * (1 - boost);
        if (p->release < 0.4f) p->release = 0.4f;
        p->wobble = sp_rndf() * SP_TAU;
        p->last_key = -1;
    }
}

/* ---- the game ------------------------------------------------------------------ */
static void start(int mode)
{
    df = &DIFFS[sp_clampi(mode, 0, 2)];
#ifdef SP_HOST
    test_god = getenv("NB_GOD") != NULL;
#endif
    wallbuf = sp_alloc(BW * BH);
    pal = sp_alloc(2 * 256 * sizeof(px_t));
    segs = sp_alloc(N_SEG * sizeof(seg_t));
    sparks = sp_alloc(N_SPARK * sizeof(spark_t));
    if (!pal || !segs || !sparks) wallbuf = NULL;
    pal_white = pal ? pal + 256 : NULL;
    if (wallbuf) make_palettes();

    pts = 0; stage = 1; lives = 3;
    extra_given = false; chomp = false;
    relic.active = false; relic.count = 0;
    memset(arcs, 0, sizeof arcs);
    memset(pops, 0, sizeof pops);
    gtime = 0; shake = 0; flash = 0; shx = shy = 0; tick = 0;
    load_maze(stage);
    reset_actors();
    state = S_READY;
    state_t = ready_len = 1.35f;
    sp_sweep(440, 1320, 200);
}

static void next_stage(void)
{
    stage++;
    relic.active = false; relic.count = 0;
    load_maze(stage);
    reset_actors();
    state = S_READY;
    state_t = ready_len = 1.35f;
}

static void activate_overcharge(float px, float py)
{
    fright_len = df->fright_time - (float)(stage - 1) * 0.45f;
    if (fright_len < 2.6f) fright_len = 2.6f;
    fright = fright_len;
    eat_combo = 0;
    shake = 7;
    flash = 0.32f; flash_col = C_OC;
    spawn_sparks(px, py, C_OC, 24, 210);
    snd_power();
    for (int i = 0; i < 4; i++)
        if (ph[i].mode == M_ACTIVE) {
            ph[i].dir = OPP[ph[i].dir];
            ph[i].last_key = -1;
            spawn_arc(px, py, wx(ph[i].x), wy(ph[i].y), C_OC, 0.28f, 18);
        }
}

static void update_player(float dt)
{
    float m = (float)(stage - 1) * 0.045f;
    if (m > 0.24f) m = 0.24f;
    float speed = df->player * (1 + m) * (fright > 0 ? 1.07f : 1.0f);
    float step = speed * dt;
    if (step > 0.45f) step = 0.45f;

    /* turning back is always allowed */
    if (pl.next == OPP[pl.dir]) pl.dir = pl.next;

    int cx = rnd0(pl.x), cy = rnd0(pl.y);
    int ddx = DX[pl.dir], ddy = DY[pl.dir];

    /* the remembered turn, taken at the centre of a tile */
    if (pl.next != pl.dir) {
        float dc = fabsf(pl.x - (float)cx) + fabsf(pl.y - (float)cy);
        float tx = pl.x + (float)ddx * step, ty = pl.y + (float)ddy * step;
        bool crosses =
            (ddx > 0 && pl.x <= (float)cx && tx >= (float)cx) ||
            (ddx < 0 && pl.x >= (float)cx && tx <= (float)cx) ||
            (ddy > 0 && pl.y <= (float)cy && ty >= (float)cy) ||
            (ddy < 0 && pl.y >= (float)cy && ty <= (float)cy);
        if ((crosses || dc <= 0.28f) && player_can(cx + DX[pl.next], cy + DY[pl.next])) {
            float used = step < dc ? step : dc;
            pl.x = (float)cx; pl.y = (float)cy;
            pl.dir = pl.next;
            step -= used;
            if (step < 0) step = 0;
        }
    }

    cx = rnd0(pl.x); cy = rnd0(pl.y);
    ddx = DX[pl.dir]; ddy = DY[pl.dir];
    float nx = pl.x + (float)ddx * step, ny = pl.y + (float)ddy * step;
    bool blocked = false;
    if (ddx > 0) {
        if (nx > (float)cx && !player_can(cx + 1, cy)) { nx = (float)cx; blocked = true; }
        ny = (float)cy;
    } else if (ddx < 0) {
        if (nx < (float)cx && !player_can(cx - 1, cy)) { nx = (float)cx; blocked = true; }
        ny = (float)cy;
    } else if (ddy > 0) {
        if (ny > (float)cy && !player_can(cx, cy + 1)) { ny = (float)cy; blocked = true; }
        nx = (float)cx;
    } else {
        if (ny < (float)cy && !player_can(cx, cy - 1)) { ny = (float)cy; blocked = true; }
        nx = (float)cx;
    }
    float moved = hyp(nx - pl.x, ny - pl.y);
    pl.x = nx; pl.y = ny;
    if (moved > 0.001f) pl.mouth += dt * 15;

    if (blocked && pl.next != pl.dir && player_can(cx + DX[pl.next], cy + DY[pl.next]))
        pl.dir = pl.next;

    /* the warp tunnel */
    if (pl.x < -0.5f) {
        pl.x = COLS - 0.51f;
        pl.n_trail = 0;
        spawn_sparks(wx(COLS - 1), wy(9), sp_th.bright, 10, 110);
        sp_sweep(1220, 400, 50);
    } else if (pl.x > COLS - 0.5f) {
        pl.x = -0.49f;
        pl.n_trail = 0;
        spawn_sparks(wx(0), wy(9), sp_th.bright, 10, 110);
        sp_sweep(1220, 400, 50);
    }

    /* the comet tail (positions without the shake) */
    float px = wx(pl.x), py = wy(pl.y);
    memmove(pl.trail[1], pl.trail[0], sizeof pl.trail[0] * (N_TRAIL - 1));
    pl.trail[0][0] = (int16_t)(fl(px) - shx);
    pl.trail[0][1] = (int16_t)(fl(py) - shy);
    if (pl.n_trail < N_TRAIL) pl.n_trail++;

    int tx = rnd0(pl.x), ty = rnd0(pl.y);
    if (ty >= 0 && ty < ROWS && tx >= 0 && tx < COLS) {
        int cell = grid[ty][tx];
        if (cell == E_DOT) {
            grid[ty][tx] = E_EMPTY;
            erase_dot(tx, ty);
            dots_left--;
            add_score(10, 0, 0, false, 0);
            chomp = !chomp;
            sp_sweep(chomp ? 840 : 1080, chomp ? 546 : 702, 36);
            spawn_sparks(px, py, sp_th.accent, 4, 75);
        } else if (cell == E_CORE) {
            grid[ty][tx] = E_EMPTY;
            dots_left--;
            add_score(50, px, py - 8, true, C_OC);
            activate_overcharge(px, py);
        }
    }

    /* the relic appears when 35 % and 72 % of the dots are eaten */
    int eaten = total_dots - dots_left;
    if (!relic.active && ((relic.count == 0 && eaten >= total_dots * 35 / 100) ||
                          (relic.count == 1 && eaten >= total_dots * 72 / 100))) {
        relic.active = true;
        relic.count++;
        relic.timer = 10.0f;
        relic.points = 500 + (stage - 1) * 350 + (relic.count - 1) * 250;
        if (relic.points > 3000) relic.points = 3000;
        spawn_sparks(wx(9), wy(11), C_RELIC, 14, 130);
    }
    if (relic.active) {
        relic.timer -= dt;
        if (relic.timer <= 0) {
            relic.active = false;
        } else if (hyp(pl.x - 9, pl.y - 11) < 0.65f) {
            relic.active = false;
            add_score(relic.points, wx(9), wy(11) - 10, true, C_RELIC);
            spawn_sparks(wx(9), wy(11), C_RELIC, 22, 180);
            snd_power();
        }
    }

    if (dots_left <= 0) {
        state = S_CLEAR;
        state_t = 2.0f;
        flash = 0.55f; flash_col = sp_th.bright;
        shake = 10;
        snd_clear();
    }
}

static void phantom_target(const phantom_t *p, int id, float *tx, float *ty)
{
    if (p->mode == M_EATEN) { *tx = 9; *ty = 7; return; }
    if (fright > 0) {
        /* flee towards the corner farthest from the drone */
        static const int8_t corner[4][2] = { { 1, 1 }, { 17, 1 }, { 1, 19 }, { 17, 19 } };
        float best = -1;
        *tx = 1; *ty = 1;
        for (int i = 0; i < 4; i++) {
            float d = hyp((float)corner[i][0] - pl.x, (float)corner[i][1] - pl.y) + sp_rndf() * 2;
            if (d > best) { best = d; *tx = corner[i][0]; *ty = corner[i][1]; }
        }
        return;
    }
    if (scatter) { *tx = PDEFS[id].scatter_x; *ty = PDEFS[id].scatter_y; return; }
    if (id == 0) {
        *tx = pl.x; *ty = pl.y;
    } else if (id == 1) {
        *tx = pl.x + (float)(DX[pl.dir] * 4); *ty = pl.y + (float)(DY[pl.dir] * 4);
    } else if (id == 2) {
        float ax = pl.x + (float)(DX[pl.dir] * 2), ay = pl.y + (float)(DY[pl.dir] * 2);
        *tx = ax + (ax - ph[0].x); *ty = ay + (ay - ph[0].y);
    } else {
        if (hyp(p->x - pl.x, p->y - pl.y) > 6.5f) { *tx = pl.x; *ty = pl.y; }
        else { *tx = PDEFS[id].scatter_x; *ty = PDEFS[id].scatter_y; }
    }
}

static void update_phantoms(float dt)
{
    /* scatter for 6.5 s of every 27 */
    if (fright <= 0) {
        wave_t += dt;
        bool sc = fmodf(wave_t, 27.0f) < 6.5f;
        if (sc != scatter) {
            scatter = sc;
            for (int i = 0; i < 4; i++)
                if (ph[i].mode == M_ACTIVE) { ph[i].dir = OPP[ph[i].dir]; ph[i].last_key = -1; }
        }
    }
    float sm = (float)(stage - 1) * 0.055f;
    if (sm > 0.28f) sm = 0.28f;
    sm += 1;

    for (int id = 0; id < 4; id++) {
        phantom_t *p = &ph[id];
        p->wobble += dt * 7;
        if (p->wobble > 1000.0f) p->wobble -= 160 * SP_TAU;

        if (p->mode == M_HOUSE) {
            p->release -= dt;
            p->y = 9 + sp_sin(p->wobble) * 0.16f;
            if (p->release <= 0) p->mode = M_EXITING;
            continue;
        }
        if (p->mode == M_EXITING) {
            /* to the middle, then up through the gate */
            float es = 3.8f * dt;
            if (fabsf(p->x - 9) > 0.08f) {
                p->x += (9 - p->x > 0 ? 1.0f : -1.0f) * es;
            } else {
                p->x = 9;
                p->y -= es;
                if (p->y <= 7) {
                    p->y = 7;
                    p->mode = M_ACTIVE;
                    p->dir = sp_rndf() < 0.5f ? 3 : 1;
                    p->last_key = -1;
                }
            }
            continue;
        }

        float speed = df->ghost * sm;
        bool in_tunnel = rnd0(p->y) == 9 && (p->x < 3 || p->x > COLS - 4);
        if (p->mode == M_EATEN) speed = df->eaten;
        else if (fright > 0) speed = df->fright * sm;
        else if (in_tunnel) speed *= 0.65f;

        float step = speed * dt;
        if (step > 0.45f) step = 0.45f;
        int cx = rnd0(p->x), cy = rnd0(p->y);

        if (p->mode == M_EATEN && hyp(p->x - 9, p->y - 7) < 0.25f) {
            p->x = 9; p->y = 9;
            p->mode = M_EXITING;
            spawn_sparks(wx(9), wy(8), PDEFS[id].color, 10, 100);
            continue;
        }

        /* choose a way at the centre of each tile */
        int16_t key = (int16_t)((cx + 2) + cy * 32);
        int ddx = DX[p->dir], ddy = DY[p->dir];
        float tx = p->x + (float)ddx * step, ty = p->y + (float)ddy * step;
        bool crosses =
            (ddx > 0 && p->x <= (float)cx && tx >= (float)cx) ||
            (ddx < 0 && p->x >= (float)cx && tx <= (float)cx) ||
            (ddy > 0 && p->y <= (float)cy && ty >= (float)cy) ||
            (ddy < 0 && p->y >= (float)cy && ty <= (float)cy);
        if ((crosses || hyp(p->x - (float)cx, p->y - (float)cy) < 0.16f) && key != p->last_key) {
            p->last_key = key;
            float gx, gy;
            phantom_target(p, id, &gx, &gy);
            int best_dir = p->dir;
            float best = 1e30f;
            int cand[4], nc = 0;
            for (int d = 0; d < 4; d++)
                if (d != OPP[p->dir] && phantom_can(cx + DX[d], cy + DY[d])) cand[nc++] = d;
            if (!nc)
                for (int d = 0; d < 4; d++)
                    if (phantom_can(cx + DX[d], cy + DY[d])) cand[nc++] = d;
            for (int k = 0; k < nc; k++) {
                int d = cand[k];
                float ex = (float)(cx + DX[d]) - gx, ey = (float)(cy + DY[d]) - gy;
                float dist = ex * ex + ey * ey;
                if (fright > 0 && p->mode != M_EATEN) dist += sp_rndf() * 14;
                if (dist < best) { best = dist; best_dir = d; }
            }
            if (best_dir != p->dir) {
                p->x = (float)cx; p->y = (float)cy;
                p->dir = (int8_t)best_dir;
            }
        }

        cx = rnd0(p->x); cy = rnd0(p->y);
        ddx = DX[p->dir]; ddy = DY[p->dir];
        float nx = p->x + (float)ddx * step, ny = p->y + (float)ddy * step;
        bool blocked = false;
        if (ddx > 0) {
            if (nx > (float)cx && !phantom_can(cx + 1, cy)) { nx = (float)cx; blocked = true; }
            ny = (float)cy;
        } else if (ddx < 0) {
            if (nx < (float)cx && !phantom_can(cx - 1, cy)) { nx = (float)cx; blocked = true; }
            ny = (float)cy;
        } else if (ddy > 0) {
            if (ny > (float)cy && !phantom_can(cx, cy + 1)) { ny = (float)cy; blocked = true; }
            nx = (float)cx;
        } else {
            if (ny < (float)cy && !phantom_can(cx, cy - 1)) { ny = (float)cy; blocked = true; }
            nx = (float)cx;
        }
        p->x = nx; p->y = ny;
        if (blocked) p->last_key = -1;

        if (p->x < -0.5f) p->x = COLS - 0.51f;
        else if (p->x > COLS - 0.5f) p->x = -0.49f;

        if (p->mode == M_ACTIVE && hyp(p->x - pl.x, p->y - pl.y) < 0.62f) {
            float ax = wx(p->x), ay = wy(p->y), bx = wx(pl.x), by = wy(pl.y);
            if (fright > 0) {
                p->mode = M_EATEN;
                p->last_key = -1;
                eat_combo++;
                int n = 200 << (eat_combo > 4 ? 3 : eat_combo - 1);
                add_score(n, ax, ay - 10, true, C_OC);
                spawn_sparks(ax, ay, C_OC, 24, 210);
                spawn_arc(bx, by, ax, ay, SP_WHITE, 0.3f, 18);
                shake = 7;
                flash = 0.22f; flash_col = C_OC;
                sp_snd_flush();
                unsigned f = 560 + (unsigned)eat_combo * 120;
                sp_sweep(f, f * 4, 140);
            } else {
#ifdef SP_HOST
                if (test_god) continue;         /* long test runs: cannot die */
#endif
                state = S_DYING;
                state_t = 1.25f;
                shake = 14;
                flash = 0.52f; flash_col = SP_RED;
                spawn_sparks(bx, by, sp_th.bright, 32, 230);
                spawn_arc(ax, ay, bx, by, PDEFS[id].color, 0.45f, 22);
                sp_snd_flush();
                sp_sweep(920, 130, 520);
                return;
            }
        }
    }
}

static void queue_dir(int d)
{
    pl.next = (int8_t)d;
    if (state == S_READY && state_t < 0.7f) pl.dir = (int8_t)d;
}

static void read_stick(const sp_in_t *in)
{
    int d = -1;
    uint32_t p = in->pressed;
    if (p & SP_UP) d = 0;
    else if (p & SP_RIGHT) d = 1;
    else if (p & SP_DOWN) d = 2;
    else if (p & SP_LEFT) d = 3;
    if (d < 0) {
        /* held: the stick's direction; on a diagonal the turn off the present axis */
        if (in->dx && in->dy) {
            if (DX[pl.dir]) d = in->dy < 0 ? 0 : 2;
            else d = in->dx > 0 ? 1 : 3;
        } else if (in->dx) d = in->dx > 0 ? 1 : 3;
        else if (in->dy) d = in->dy < 0 ? 0 : 2;
    }
    if (d >= 0) queue_dir(d);
}

static bool update(const sp_in_t *in, float dt)
{
    if (!wallbuf)
        return !(in->pressed & SP_B);
    if (dt > 0.05f) dt = 0.05f;
    gtime += dt;
    tick = (uint32_t)(gtime * (float)df->bolt_rate);

    if (shake > 0) { shake -= dt * 28; if (shake < 0) shake = 0; }
    if (flash > 0) { flash -= dt * 1.8f; if (flash < 0) flash = 0; }
    if (shake > 0.2f) {
        shx = rnd0((sp_rndf() - 0.5f) * shake * PXS * 1.4f);
        shy = rnd0((sp_rndf() - 0.5f) * shake * PXS * 1.4f);
    } else {
        shx = shy = 0;
    }

    float damp = powf(0.94f, dt * 60);
    for (int i = 0; i < N_SPARK; i++) {
        spark_t *s = &sparks[i];
        if (s->life <= 0) continue;
        s->x += s->vx * dt; s->y += s->vy * dt;
        s->vx *= damp; s->vy *= damp;
        s->life -= dt;
    }
    for (int i = 0; i < N_ARC; i++)
        if (arcs[i].life > 0) arcs[i].life -= dt;
    for (int i = 0; i < N_POP; i++)
        if (pops[i].life > 0) { pops[i].y -= dt * 32 * PXS; pops[i].life -= dt; }

    read_stick(in);

    if (state == S_READY) {
        state_t -= dt;
        if (state_t <= 0) state = S_PLAY;
    } else if (state == S_PLAY) {
        if (fright > 0) {
            fright -= dt;
            if (fright <= 0) { fright = 0; eat_combo = 0; }
        }
        update_player(dt);
        if (state == S_PLAY) update_phantoms(dt);
    } else if (state == S_DYING) {
        if (state_t > 0) {
            state_t -= dt;
            if (state_t <= 0) {
                lives--;
                if (lives <= 0)
                    return false;
                reset_actors();
                state = S_READY;
                state_t = ready_len = 1.25f;
            }
        } else {
            return false;
        }
    } else {
        state_t -= dt;
        if (state_t <= 0) next_stage();
    }
    return true;
}

/* ---- drawing ------------------------------------------------------------------- */
/* A jagged line as the original's buildBoltPath: the offset swells in the
 * middle. With `glow`, a halo of `c` under a core of `core`. */
static void zig(float x1, float y1, float x2, float y2, float jag, int steps, uint32_t seed,
                px_t c, px_t core, bool glow)
{
    float dx = x2 - x1, dy = y2 - y1;
    float len = hyp(dx, dy);
    if (len < 0.5f) return;
    float nx = -dy / len, ny = dx / len;
    int ax = fl(x1), ay = fl(y1);
    for (int i = 1; i <= steps; i++) {
        float t = (float)i / (float)steps;
        float qx = x2, qy = y2;
        if (i < steps) {
            float off = noise1(seed * 131u + (uint32_t)i * 7919u) * jag * sp_sin(t * SP_PI);
            qx = x1 + dx * t + nx * off;
            qy = y1 + dy * t + ny * off;
        }
        int bx = fl(qx), by = fl(qy);
        if (glow) sp_glow_line(ax, ay, bx, by, c);
        sp_line(ax, ay, bx, by, core);
        ax = bx; ay = by;
    }
}

static void blit_walls(const px_t *p)
{
    int x0 = BX - MG + shx, y0 = BY - MG + shy;
    int xs = x0 < 0 ? -x0 : 0, xe = x0 + BW > SP_W ? SP_W - x0 : BW;
    for (int j = 0; j < BH; j++) {
        int y = y0 + j;
        if (y < 0 || y >= SP_H) continue;
        const uint8_t *src = wallbuf + j * BW;
        px_t *dst = sp_fb + y * SP_W + x0;
        for (int i = xs; i < xe; i++)
            dst[i] = p[src[i]];
    }
}

/* The harvester drone: a faceted hull, two mandibles that snap, a reactor.
 * (cx, cy) continuous, heading `dir`, radius pr. */
static void draw_drone(float cx, float cy, int dir, float pr, float bite, px_t orb,
                       bool arc, uint32_t seed)
{
    if (pr < 1.0f) return;
    float c = DX[dir], s = DY[dir];
#define RX(lx, ly) (cx + ((lx) * c - (ly) * s) * pr)
#define RY(lx, ly) (cy + ((lx) * s + (ly) * c) * pr)
#define PT(a, i, lx, ly) (a[2 * (i)] = (int16_t)fl(RX(lx, ly)), a[2 * (i) + 1] = (int16_t)fl(RY(lx, ly)))
    int16_t q[14];

    bool small = pr < 7.0f;
    sp_disc_add(fl(cx), fl(cy), (int)(pr * 1.7f), sp_scale(orb, small ? 30 : 52));

    /* twin thrusters */
    sp_px_add(fl(RX(-0.95f, -0.26f)), fl(RY(-0.95f, -0.26f)), RGB(166, 166, 166));
    sp_px_add(fl(RX(-0.95f, 0.26f)), fl(RY(-0.95f, 0.26f)), RGB(166, 166, 166));

    /* hull: filled without the notch, outlined with it */
    PT(q, 0, 0.35f, -0.58f); PT(q, 1, -0.42f, -0.82f); PT(q, 2, -0.92f, -0.34f);
    PT(q, 3, -0.92f, 0.34f); PT(q, 4, -0.42f, 0.82f);  PT(q, 5, 0.35f, 0.58f);
    sp_poly_fill(q, 6, C_HULL);
    PT(q, 6, 0.15f, 0);
    sp_poly(q, 7, orb);

    /* reactor */
    PT(q, 0, 0.12f, 0); PT(q, 1, -0.28f, -0.34f); PT(q, 2, -0.62f, 0); PT(q, 3, -0.28f, 0.34f);
    if (!small) sp_poly_fill(q, 4, orb);

    /* mandibles (brighter when tiny, so the bite can be seen) */
    px_t jaw = small ? sp_mix(orb, SP_WHITE, 90) : orb;
    float spread = 0.18f + bite * 0.68f, lift = 0.78f + bite * 0.2f;
    for (int k = -1; k <= 1; k += 2) {
        float f = (float)k;
        PT(q, 0, 0.15f, f * 0.48f); PT(q, 1, 0.72f, f * lift);
        PT(q, 2, 1.08f, f * spread); PT(q, 3, 0.35f, f * 0.18f);
        sp_tri(q[0], q[1], q[2], q[3], q[4], q[5], jaw);
        sp_tri(q[0], q[1], q[4], q[5], q[6], q[7], jaw);
        sp_line(q[2], q[3], q[4], q[5], sp_mix(orb, SP_WHITE, 170));
    }
    /* the reactor's white heart */
    if (!small) sp_disc(fl(RX(-0.22f, 0)), fl(RY(-0.22f, 0)), (int)(pr * 0.2f), SP_WHITE);
    else sp_fill(fl(RX(-0.25f, 0) - 0.5f), fl(RY(-0.25f, 0) - 0.5f), 2, 2, SP_WHITE);

    /* the arc between the tips */
    if (arc && bite > 0.22f)
        zig(RX(1.08f, -spread), RY(1.08f, -spread), RX(1.08f, spread), RY(1.08f, spread),
            3.0f * PXS, 3, seed, orb, SP_WHITE, false);
#undef RX
#undef RY
#undef PT
}

/* A sentinel: a pointed eight-sided shell, coloured plating, a dark visor
 * whose scanner looks where it goes. */
static void draw_sentinel(float cx, float cy, float r, int dir, px_t body, px_t core)
{
    static const float P[8][2] = {
        { 0, -1.05f }, { 0.62f, -0.45f }, { 1.02f, 0.12f }, { 0.56f, 0.52f },
        { 0, 0.96f }, { -0.56f, 0.52f }, { -1.02f, 0.12f }, { -0.62f, -0.45f },
    };
    static const float Q[4][2] = { { 0, -0.78f }, { 0.68f, 0.08f }, { 0, 0.68f }, { -0.68f, 0.08f } };
    int16_t xy[16];
    sp_disc_add(fl(cx), fl(cy), (int)(r * 1.6f), sp_scale(body, 32));
    for (int i = 0; i < 8; i++) {
        xy[2 * i] = (int16_t)fl(cx + P[i][0] * r);
        xy[2 * i + 1] = (int16_t)fl(cy + P[i][1] * r);
    }
    sp_poly_fill(xy, 8, C_SHELL);
    int16_t in[8];
    for (int i = 0; i < 4; i++) {
        in[2 * i] = (int16_t)fl(cx + Q[i][0] * r);
        in[2 * i + 1] = (int16_t)fl(cy + Q[i][1] * r);
    }
    sp_poly_fill(in, 4, sp_mix(C_SHELL, body, 118));
    sp_poly(xy, 8, body);

    float ox = (float)DX[dir] * r * 0.24f, oy = (float)DY[dir] * r * 0.14f;
    int vx0 = fl(cx - r * 0.52f), vx1 = fl(cx + r * 0.52f);
    int vy = fl(cy - r * 0.2f + oy * 0.5f);
    int vh = (int)(r * 0.34f + 0.5f);
    if (vh < 2) vh = 2;
    sp_fill(vx0, vy, vx1 - vx0 + 1, vh, RGB(3, 6, 14));
    if (r >= 7.0f) {
        sp_frame(vx0 - 1, vy - 1, vx1 - vx0 + 3, vh + 2, core);
        sp_disc(fl(cx + ox), fl(cy - r * 0.03f + oy * 0.5f), (int)(r * 0.15f + 0.5f), SP_WHITE);
    } else {
        sp_fill(fl(cx + ox - 1.0f), vy, 2, vh, SP_WHITE);
        sp_px(vx0 - 1, vy, core);
        sp_px(vx1 + 1, vy, core);
    }
}

/* overcharged: the shell is a turning wire hexagon with static across it */
static void draw_disrupted(float cx, float cy, float r, px_t body, px_t core, float rot, uint32_t seed)
{
    int16_t xy[12];
    sp_disc_add(fl(cx), fl(cy), (int)(r * 1.6f), sp_scale(body, 60));
    for (int i = 0; i < 6; i++) {
        float a = (float)i * (SP_TAU / 6) + rot;
        xy[2 * i] = (int16_t)fl(cx + sp_cos(a) * r * 0.96f);
        xy[2 * i + 1] = (int16_t)fl(cy + sp_sin(a) * r * 0.96f);
    }
    sp_poly_fill(xy, 6, RGB(8, 22, 54));
    sp_poly(xy, 6, body);
    zig(cx - r * 0.55f, cy, cx + r * 0.55f, cy, 3.5f * PXS, 4, seed, core, core, false);
}

static void draw_eaten(float cx, float cy, float r)
{
    sp_disc_add(fl(cx), fl(cy), (int)(r * 0.85f), sp_scale(C_OC, 82));
    sp_circle(fl(cx), fl(cy), (int)(r * 0.48f + 0.5f), C_OC);
    sp_px(fl(cx), fl(cy), SP_WHITE);
}

static void draw_lives(void)
{
    for (int i = 0; i < lives && i < 5; i++) {
        int x = 169 + i * 10, y = 30;
        sp_disc_add(x, y, 4, sp_scale(sp_th.accent, 110));
        sp_disc(x, y, 2, sp_th.bright);
        sp_px(x, y, SP_WHITE);
    }
}

static const char *score_text(int32_t v)
{
    if (v >= 1000 && v < 1000000) {
        const char *s = sp_fmt("%d,%03d", (int)(v / 1000), (int)(v % 1000));
        if (sp_text_w(SP_F_M, s) <= 52) return s;
    }
    return sp_fmt("%d", (int)v);
}

static void draw(void)
{
    sp_backdrop(0);
    if (!wallbuf) {
        sp_text_c(SP_F_M, SP_W / 2, 130, "NO MEMORY", SP_RED);
        return;
    }
    bool white = state == S_CLEAR && ((int)(gtime * 10) & 1) == 0;
    px_t wall_col = white ? SP_WHITE : sp_th.accent;
    blit_walls(white ? pal_white : pal);

    /* the warp portals at both ends of row 9 */
    {
        int k = (int)(115 + 90 * (0.5f + 0.5f * sp_sin(gtime * 6)));
        int py = fl(wy(9));
        for (int side = 0; side < 2; side++) {
            int px = BX + shx + (side ? COLS * T : 0);
            sp_disc_add(px, py, 14, sp_scale(sp_th.accent, k * 28 / 100));
            sp_disc_add(px, py, 8, sp_scale(sp_th.accent, k * 40 / 100));
            sp_disc_add(px, py, 3, sp_scale(sp_th.bright, k));
        }
    }

    /* arcs crackling along some of the wall edges */
    {
        int count = (int)(8 * df->jagged);
        if (count > 18) count = 18;
        int stride = n_segs / count;
        if (stride < 1) stride = 1;
        px_t c = sp_mix(wall_col, SP_WHITE, 170);
        float jag = T * 0.14f * df->jagged;
        for (int i = (int)(tick % (uint32_t)stride); i < n_segs; i += stride) {
            const seg_t *s = &segs[i];
            float x1 = (float)(BX + shx + s->x * T) + 0.5f, y1 = (float)(BY + shy + s->y * T) + 0.5f;
            zig(x1, y1, x1 + (s->horiz ? T : 0), y1 + (s->horiz ? 0 : T), jag, 4,
                tick + (uint32_t)i * 3u, c, c, false);
        }
    }

    /* the gate of the recharge bay */
    {
        float gy = (float)(BY + shy) + 8.5f * T + 0.5f;
        float gx = (float)(BX + shx + 9 * T);
        sp_fill_add((int)gx + 1, (int)gy - 1, T - 1, 3, sp_scale(C_GATE, 70));
        zig(gx + 1, gy, gx + T, gy, 3.2f * PXS * df->jagged, 5, tick + 99, C_GATE,
            sp_mix(C_GATE, SP_WHITE, 150), false);
    }

    /* the arc cores in the corners */
    {
        float pulse = 0.85f + 0.22f * sp_sin(gtime * 8);
        float rad = T * 0.29f * pulse;
        for (int r = 0; r < ROWS; r++)
            for (int c = 0; c < COLS; c++) {
                if (grid[r][c] != E_CORE) continue;
                float cx = wx(c), cy = wy(r);
                sp_disc_add(fl(cx), fl(cy), (int)(rad * 1.9f + 0.5f), sp_scale(C_OC, 84));
                sp_disc(fl(cx), fl(cy), (int)(rad + 0.3f), C_OC);
                sp_disc(fl(cx), fl(cy), (int)(rad * 0.52f), SP_WHITE);
                float a = gtime * 4 + (float)(c + r);
                zig(cx, cy, cx + sp_cos(a) * rad * 1.9f, cy + sp_sin(a) * rad * 1.9f, 3 * PXS, 3,
                    tick + (uint32_t)(c * 7 + r), C_OC, sp_mix(C_OC, SP_WHITE, 128), false);
            }
    }

    /* the relic */
    if (relic.active) {
        float cx = wx(9), cy = wy(11);
        float rs = T * 0.4f * (0.9f + 0.14f * sp_sin(gtime * 10));
        float a = gtime * 2.2f, ca = sp_cos(a), sa = sp_sin(a);
        int16_t q[8];
        static const float D[4][2] = { { 0, -1 }, { 0.82f, 0 }, { 0, 1 }, { -0.82f, 0 } };
        for (int i = 0; i < 4; i++) {
            q[2 * i] = (int16_t)fl(cx + (D[i][0] * ca - D[i][1] * sa) * rs);
            q[2 * i + 1] = (int16_t)fl(cy + (D[i][0] * sa + D[i][1] * ca) * rs);
        }
        sp_disc_add(fl(cx), fl(cy), (int)(rs * 1.75f), sp_scale(C_RELIC, 70));
        sp_poly_fill(q, 4, C_RELIC);
        sp_fill(fl(cx - 1.0f), fl(cy - 1.0f), 2, 2, SP_WHITE);
    }

    px_t orb = fright > 0 ? C_OC : sp_th.accent;

    /* the comet tail */
    if (pl.n_trail > 1 && state != S_DYING) {
        for (int i = 1; i < pl.n_trail; i++) {
            float t = 1 - (float)i / (float)pl.n_trail;
            int ddx = pl.trail[i][0] - pl.trail[i - 1][0], ddy = pl.trail[i][1] - pl.trail[i - 1][1];
            if (ddx * ddx + ddy * ddy > 4 * T * T) continue;
            int w = (int)(T * 0.44f * t + 0.5f);
            if (w < 1) continue;
            sp_fill_add(pl.trail[i][0] + shx - w / 2, pl.trail[i][1] + shy - w / 2, w, w,
                        sp_scale(orb, (int)(t * 44)));
        }
    }

    /* the drone */
    if (state != S_DYING || state_t > 0.25f) {
        float shrink = state == S_DYING ? state_t / 1.25f : 1;
        float bite = state == S_DYING ? (1 - shrink) * 1.1f
                                      : 0.18f + 0.42f * fabsf(sp_sin(pl.mouth));
        draw_drone(wx(pl.x), wy(pl.y), pl.dir, RAD * shrink, bite, orb, state != S_DYING, tick + 7);
    }

    /* the sentinels */
    bool blink = fright > 0 && fright < 2.0f && ((int)(gtime * 11) & 1) == 0;
    for (int i = 0; i < 4; i++) {
        const phantom_t *p = &ph[i];
        float cx = wx(p->x), cy = wy(p->y);
        if (p->mode == M_EATEN) {
            draw_eaten(cx, cy, RAD);
            continue;
        }
        cy += sp_sin(p->wobble * 1.4f) * 0.8f;
        if (fright > 0 && p->mode == M_ACTIVE)
            draw_disrupted(cx, cy, RAD, blink ? SP_WHITE : RGB(27, 107, 255),
                           blink ? SP_RED : RGB(142, 244, 255), gtime * 1.8f, tick + (uint32_t)i * 11u);
        else
            draw_sentinel(cx, cy, RAD, p->dir, PDEFS[i].color, PDEFS[i].bright);
    }

    /* arcs, sparks, score popups */
    for (int i = 0; i < N_ARC; i++) {
        const arc_t *b = &arcs[i];
        if (b->life <= 0) continue;
        int a = (int)(256 * b->life / b->max);
        zig(b->x1 + (float)shx, b->y1 + (float)shy, b->x2 + (float)shx, b->y2 + (float)shy, b->jag, 6,
            tick + (uint32_t)(b->life * 40), sp_scale(b->col, a), sp_scale(SP_WHITE, a), true);
    }
    for (int i = 0; i < N_SPARK; i++) {
        const spark_t *s = &sparks[i];
        if (s->life <= 0) continue;
        int a = (int)(s->life * (256 / 0.6f));
        px_t c = sp_scale(s->col, a > 256 ? 256 : a);
        int x = (int)s->x + shx, y = (int)s->y + shy;
        if (s->big) sp_fill_add(x, y, 2, 2, c);
        else sp_px_add(x, y, c);
    }
    for (int i = 0; i < N_POP; i++) {
        const popup_t *p = &pops[i];
        if (p->life <= 0) continue;
        int a = (int)(p->life / 0.95f * 1.4f * 256);
        int w = sp_text_w(SP_F_S, p->text);
        int x = sp_clampi((int)p->x + shx - w / 2, 14, SP_W - 14 - w);
        sp_text(SP_F_S, x, (int)p->y + shy - 4, p->text, sp_scale(p->col, a > 256 ? 256 : a));
    }

    if (state == S_READY || state == S_CLEAR) {
        const char *msg = state == S_CLEAR ? "CIRCUIT CLEARED!"
                        : stage == 1 ? "CHARGE READY!" : sp_fmt("STAGE %d", stage);
        sp_banner(SP_W / 2, BY + 11 * T - 4 + shy, msg, SP_WHITE);
    }

    /* the head-up display */
    char st[8];
    {
        const char *s = sp_fmt("%d", stage);
        strncpy(st, s, sizeof st - 1);
        st[sizeof st - 1] = 0;
    }
    sp_hud_row("SCORE", score_text(pts), "STAGE", st, "CORES", "");
    draw_lives();
    if (fright > 0)
        sp_bar(24, 40, 192, 2, fright / fright_len, C_OC);

    if (flash > 0.01f)
        sp_fill_add(0, 0, SP_W, SP_H, sp_scale(flash_col, (int)(flash * 200)));
}

static int32_t score(void) { return pts; }

static const char *verdict(void) { return "CIRCUIT OVERLOADED"; }

/* the card: the drone eats its way along a corridor, two sentinels behind it */
static void icon(int cx, int cy, float t)
{
    const int half = 88;
    sp_glow_line(cx - half, cy - 20, cx + half, cy - 20, sp_th.accent);
    sp_glow_line(cx - half, cy + 20, cx + half, cy + 20, sp_th.accent);
    float span = (float)(2 * half + 80);
    float x = (float)(cx - half - 10) + fmodf(t * 46, span);
    for (int i = -4; i <= 4; i++) {
        int dx = cx + i * 18;
        if ((float)dx < x + 4) continue;
        if (i == 4) {
            sp_disc_add(dx, cy, 7, sp_scale(C_OC, 62));
            sp_disc(dx, cy, 3, C_OC);
            sp_disc(dx, cy, 1, SP_WHITE);
        } else {
            sp_fill_add(dx - 2, cy - 2, 5, 5, sp_th.dim);
            sp_fill(dx - 1, cy - 1, 3, 3, sp_th.bright);
        }
    }
    for (int k = 0; k < 2; k++) {
        float sx = x - 30 - (float)k * 24;
        if (sx > (float)(cx - half + 10) && sx < (float)(cx + half - 10))
            draw_sentinel(sx, (float)cy + sp_sin(t * 9 + (float)k) * 1.5f, 9, 1,
                          PDEFS[k].color, PDEFS[k].bright);
    }
    if (x > (float)(cx - half + 10) && x < (float)(cx + half - 12))
        draw_drone(x, (float)cy, 1, 10, 0.18f + 0.42f * fabsf(sp_sin(t * 15)), sp_th.accent,
                   true, (uint32_t)(t * 11));
}

#ifdef SP_HOST
/* for the test that plays by itself */
typedef struct {
    const uint8_t *grid;
    float px, py, gx[4], gy[4], fright;
    int pdir, gmode[4], state, stage, lives, dots_left;
} neonbite_peek_t;
void neonbite_peek(neonbite_peek_t *o);
void neonbite_peek(neonbite_peek_t *o)
{
    o->grid = &grid[0][0];
    o->px = pl.x; o->py = pl.y; o->pdir = pl.dir;
    for (int i = 0; i < 4; i++) { o->gx[i] = ph[i].x; o->gy[i] = ph[i].y; o->gmode[i] = ph[i].mode; }
    o->fright = fright; o->state = state; o->stage = stage; o->lives = lives; o->dots_left = dots_left;
}
#endif

const sp_game_t game_neonbite = {
    .name = "NEONBITE", .sub = "MAZE CHASER",
    .help = { "STICK: STEER, TURNS ARE KEPT", "EAT ALL DOTS, DODGE PHANTOMS", "ARC CORE: HUNT THE PHANTOMS" },
    .unit = "", .decimals = 0,
    .start = start, .update = update, .draw = draw, .score = score,
    .verdict = verdict, .icon = icon,
};
