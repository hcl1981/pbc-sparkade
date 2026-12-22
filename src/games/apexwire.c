/* apexwire.c -- APEXWIRE: an anti-gravity glider on a wireframe ribbon in the sky.
 *
 * After original/apexwire.html. The page lets one pick a track and race it
 * for a medal; its leaderboard score is the "cup": the points of the three
 * tracks of a mode added up. Here the three tracks of the mode are raced one
 * after the other and the score is that sum. Physics, tracks, camera and the
 * points are the page's; no ghost, no personal bests per track.
 *
 * Added: a track not finished after 99.999 s is given up without points, so
 * that a cup always comes to an end.
 *
 *   B or stick up   gas
 *   A               airbrake; with steering above 134 km/h: drift
 *   stick pressed   back to the last checkpoint
 */
#include <math.h>
#include <string.h>
#include "../sp.h"

#define SEG_LEN      6.0f
#define SPEED_TO_KMH 3.2f
#define BRAKE_DECEL  82.0f
#define COAST_DECEL  16.0f
#define GRAVITY      72.0f
#define CAR_HALF_W   2.0f
#define Z_NEAR       1.4f
#define CX           (SP_W / 2)
#define CY           148                    /* the eye's height on the screen */
#define DRAW_AHEAD   92
#define DRAW_BEHIND  5

/* ---- the tracks (made from the page's tables by a script) -------------------- */
/* section flags; the upper three are set on single nodes only */
enum { GAP = 1, WALL = 2, BOOST = 4, CP = 8, FIN = 16, N_START = 32, N_ARCH = 64, N_FINISH = 128 };
typedef struct {
    uint8_t n;                  /* nodes */
    int16_t turn;               /* curvature * 10000 */
    int8_t slope, bank;         /* * 100 */
    uint8_t w, flags;           /* half width * 10 */
} sec_t;
typedef struct {
    const char *tag, *name;
    uint8_t first, count;
    uint16_t medal[4];          /* bronze, silver, gold, arc: milliseconds */
} trackdef_t;

static const sec_t SECS[] = {
    /* ARC CIRCUIT */
    { 22, 0, 0, 0, 135, WALL },
    { 10, 0, 4, 0, 135, WALL|BOOST },
    { 26, -52, 4, -18, 135, WALL },
    { 12, 0, 0, 0, 135, WALL|CP },
    { 14, 0, 24, 0, 135, WALL|BOOST },
    { 7, 0, -8, 0, 140, GAP },
    { 18, 0, -16, 0, 145, WALL },
    { 24, 68, -2, 22, 135, WALL },
    { 24, -68, 2, -22, 135, WALL },
    { 10, 0, 0, 0, 140, WALL|CP },
    { 32, 108, 2, 26, 160, WALL },
    { 14, 0, -14, 0, 135, WALL|BOOST },
    { 12, 0, 26, 0, 135, WALL|BOOST },
    { 9, 0, -12, 0, 145, GAP },
    { 18, 0, -14, 0, 145, WALL },
    { 10, 0, 0, 0, 135, WALL|CP },
    { 28, -56, 3, -20, 140, WALL },
    { 14, 0, 0, 0, 140, WALL|BOOST },
    { 18, 0, 0, 0, 140, WALL|FIN },
    /* SOLAR LOOP */
    { 18, 0, 2, 0, 135, WALL|BOOST },
    { 30, 64, 6, 24, 140, WALL },
    { 10, 0, 2, 0, 135, WALL|CP },
    { 22, -32, 0, -8, 114, 0 },
    { 12, 0, 22, 0, 130, WALL|BOOST },
    { 7, 0, -8, 0, 140, GAP },
    { 16, 0, -14, 0, 140, WALL },
    { 10, 0, 0, 0, 135, WALL|CP },
    { 34, -86, 4, -26, 145, WALL },
    { 14, 0, -12, 0, 135, WALL|BOOST },
    { 24, 72, -2, 22, 135, WALL },
    { 10, 0, 0, 0, 135, WALL|CP },
    { 13, 0, 24, 0, 135, WALL|BOOST },
    { 8, 0, -10, 0, 140, GAP },
    { 18, 0, -12, 0, 140, WALL },
    { 24, 48, 2, 16, 140, WALL },
    { 12, 0, 0, 0, 140, WALL|BOOST },
    { 18, 0, 0, 0, 140, WALL|FIN },
    /* PULSE RIDGE */
    { 16, 0, 12, 0, 130, WALL },
    { 14, 0, -16, 0, 130, WALL|BOOST },
    { 24, -74, 4, -22, 135, WALL },
    { 10, 0, 0, 0, 130, WALL|CP },
    { 22, 78, 4, 24, 130, WALL },
    { 22, -78, -4, -24, 130, WALL },
    { 12, 0, 25, 0, 125, WALL|BOOST },
    { 8, 0, -10, 0, 135, GAP },
    { 16, 0, -14, 0, 135, WALL },
    { 10, 0, 0, 0, 130, WALL|CP },
    { 26, 56, 2, 18, 112, 0 },
    { 32, -112, 2, -26, 150, WALL },
    { 10, 0, 0, 0, 135, WALL|CP },
    { 14, 0, -18, 0, 135, WALL|BOOST },
    { 13, 0, 25, 0, 130, WALL|BOOST },
    { 9, 0, -12, 0, 140, GAP },
    { 20, 0, -10, 0, 140, WALL|FIN },
    /* VOLT CANYON */
    { 16, 0, -14, 0, 115, WALL },
    { 12, 0, -6, 0, 110, WALL|BOOST },
    { 13, 0, 28, 0, 105, BOOST },
    { 11, 0, -12, 0, 110, GAP },
    { 16, 0, -14, 0, 108, 0 },
    { 10, 0, 0, 0, 110, WALL|CP },
    { 26, 88, 6, 24, 98, 0 },
    { 28, -92, -4, -24, 98, 0 },
    { 10, 0, 2, 0, 105, WALL|CP },
    { 24, 56, 4, 12, 82, 0 },
    { 20, -56, -4, -12, 82, 0 },
    { 14, 0, -20, 0, 105, WALL|BOOST },
    { 12, 0, 26, 0, 98, BOOST },
    { 11, 0, -14, 0, 105, GAP },
    { 18, 0, -12, 0, 102, 0 },
    { 10, 0, 0, 0, 110, WALL|CP },
    { 34, -126, 2, -24, 115, 0 },
    { 13, 0, 4, 0, 105, WALL|BOOST },
    { 12, 0, 26, 0, 96, BOOST },
    { 10, 0, -10, 0, 105, GAP },
    { 20, 0, -8, 0, 105, FIN },
    /* CRIMSON DROP */
    { 16, 0, -18, 0, 110, WALL|BOOST },
    { 24, -64, -4, -18, 88, 0 },
    { 10, 0, 2, 0, 105, WALL|CP },
    { 13, 0, 28, 0, 98, BOOST },
    { 11, 0, -12, 0, 102, GAP },
    { 18, 0, -14, 0, 100, BOOST },
    { 12, 0, 26, 0, 96, BOOST },
    { 11, 0, -12, 0, 104, GAP },
    { 18, 0, -10, 0, 105, 0 },
    { 10, 0, 0, 0, 108, WALL|CP },
    { 32, 124, 4, 24, 114, 0 },
    { 26, -86, 4, -22, 94, 0 },
    { 26, 86, -6, 22, 94, 0 },
    { 10, 0, 0, 0, 105, WALL|CP },
    { 18, 0, -10, 0, 86, BOOST },
    { 12, 0, 26, 0, 92, BOOST },
    { 10, 0, -10, 0, 102, GAP },
    { 20, 0, -8, 0, 102, FIN },
    /* RAZOR SPINE */
    { 16, 0, 2, 0, 108, WALL|BOOST },
    { 22, 84, 4, 22, 92, 0 },
    { 22, -88, -2, -22, 92, 0 },
    { 22, 84, 2, 22, 92, 0 },
    { 10, 0, 0, 0, 102, WALL|CP },
    { 13, 0, 28, 0, 94, BOOST },
    { 11, 0, -12, 0, 98, GAP },
    { 18, 0, -14, 0, 94, 0 },
    { 34, -128, 2, -24, 112, 0 },
    { 10, 0, 0, 0, 102, WALL|CP },
    { 22, 62, 4, 14, 80, 0 },
    { 22, -62, -4, -14, 80, 0 },
    { 10, 0, 0, 0, 100, WALL|CP },
    { 16, 0, -22, 0, 96, BOOST },
    { 13, 0, 28, 0, 94, BOOST },
    { 11, 0, -12, 0, 102, GAP },
    { 20, 0, -8, 0, 102, FIN },
    /* HYPER VORTEX */
    { 16, 0, 2, 0, 105, WALL|BOOST },
    { 34, 96, 10, 28, 96, 0 },
    { 10, 0, 4, 0, 100, WALL|CP },
    { 13, 0, 29, 0, 88, BOOST },
    { 12, 0, -14, 0, 96, GAP },
    { 18, 0, -18, 0, 96, 0 },
    { 30, -128, -2, -24, 108, 0 },
    { 12, 0, 0, 0, 102, WALL|CP },
    { 30, 132, 4, 24, 106, 0 },
    { 26, -82, 6, -22, 88, 0 },
    { 26, 82, -4, 22, 88, 0 },
    { 16, 0, -18, 0, 98, BOOST },
    { 12, 0, -4, 0, 98, WALL|CP },
    { 24, -68, 4, -16, 74, 0 },
    { 24, 68, -2, 16, 74, 0 },
    { 10, 0, 0, 0, 95, WALL|CP },
    { 28, -88, 8, -24, 92, BOOST },
    { 13, 0, 29, 0, 86, BOOST },
    { 12, 0, -12, 0, 96, GAP },
    { 20, 0, -10, 0, 96, FIN },
    /* ABYSS HELIX */
    { 14, 0, 4, 0, 100, WALL|BOOST },
    { 38, -108, 10, -28, 92, 0 },
    { 10, 0, 4, 0, 95, WALL|CP },
    { 13, 0, 29, 0, 86, BOOST },
    { 13, 0, -14, 0, 92, GAP },
    { 18, 0, -16, 0, 90, BOOST },
    { 13, 0, 29, 0, 86, BOOST },
    { 13, 0, -14, 0, 92, GAP },
    { 18, 0, -12, 0, 92, 0 },
    { 10, 0, 0, 0, 95, WALL|CP },
    { 38, 114, -8, 28, 92, 0 },
    { 10, 0, 0, 0, 94, WALL|CP },
    { 24, -70, 4, -16, 72, 0 },
    { 24, 70, -2, 16, 72, 0 },
    { 10, 0, 0, 0, 92, WALL|CP },
    { 30, -132, 2, -24, 104, 0 },
    { 14, 0, 4, 0, 88, BOOST },
    { 13, 0, 29, 0, 84, BOOST },
    { 12, 0, -12, 0, 92, GAP },
    { 20, 0, -10, 0, 92, FIN },
    /* SINGULARITY */
    { 14, 0, -10, 0, 96, WALL|BOOST },
    { 32, 132, 2, 24, 102, 0 },
    { 10, 0, 0, 0, 94, WALL|CP },
    { 14, 0, 24, 0, 84, BOOST },
    { 12, 0, -22, 0, 84, 0 },
    { 13, 0, 29, 0, 84, BOOST },
    { 13, 0, -14, 0, 90, GAP },
    { 18, 0, -16, 0, 90, 0 },
    { 10, 0, 0, 0, 94, WALL|CP },
    { 22, -76, 4, -18, 70, 0 },
    { 24, 78, -4, 18, 70, 0 },
    { 22, -76, 2, -18, 70, 0 },
    { 10, 0, 0, 0, 92, WALL|CP },
    { 30, 135, 4, 24, 102, 0 },
    { 30, -135, -2, -24, 102, 0 },
    { 10, 0, 0, 0, 94, WALL|CP },
    { 16, 0, -22, 0, 88, BOOST },
    { 13, 0, 30, 0, 84, BOOST },
    { 13, 0, -14, 0, 90, GAP },
    { 22, 0, -10, 0, 92, FIN },
};
static const trackdef_t TRACKS[9] = {
    { "N1 ARC", "ARC CIRCUIT", 0, 19, { 18800, 16200, 14900, 14350 } },
    { "N2 SOLAR", "SOLAR LOOP", 19, 18, { 17000, 14500, 13200, 12600 } },
    { "N3 PULSE", "PULSE RIDGE", 37, 17, { 17500, 15000, 13650, 13000 } },
    { "F1 CANYON", "VOLT CANYON", 54, 21, { 18800, 16200, 14750, 14100 } },
    { "F2 DROP", "CRIMSON DROP", 75, 18, { 16500, 13900, 12500, 11850 } },
    { "F3 RAZOR", "RAZOR SPINE", 93, 17, { 17000, 14300, 12900, 12250 } },
    { "E1 VORTEX", "HYPER VORTEX", 110, 20, { 20000, 17100, 15500, 14750 } },
    { "E2 HELIX", "ABYSS HELIX", 130, 20, { 19000, 16100, 14500, 13750 } },
    { "E3 SINGUL", "SINGULARITY", 150, 20, { 18500, 15600, 13950, 13200 } },
};
/* max nodes 410, sections 170 */

#define MAX_NODES 412
#define MAX_CP    10

typedef struct {
    float max_speed, boost_max, accel, cent, scrub;
    px_t rail, boost;
} diff_t;
static const diff_t DIFF[3] = {
    { 104, 146, 64, 1.00f, 0.90f, RGB(0x4c, 0xe0, 0xff), RGB(0x00, 0xff, 0xd5) },
    { 114, 160, 70, 1.15f, 0.86f, RGB(0xff, 0x5c, 0x72), RGB(0xff, 0xe1, 0x4d) },
    { 124, 172, 76, 1.26f, 0.82f, RGB(0xd2, 0x7b, 0xff), RGB(0x00, 0xf5, 0xd4) },
};
#define C_OPEN   RGB(0xff, 0xe1, 0x4d)      /* the edge where no rail is */
#define C_START  RGB(0x4f, 0xff, 0xe2)
#define C_DECK0  RGB(5, 11, 24)
#define C_DECK1  RGB(8, 16, 34)
#define C_DECKB  RGB(0, 56, 62)

typedef struct {
    float x, y, z, pitch, bank, kappa, hw, slope;
    float f[3], r[3], u[3];
    uint8_t fl;
    int8_t cp;
} node_t;

/* a place between two nodes */
typedef struct {
    float x, y, z, pitch, bank, kappa, hw, slope;
    float f[3], r[3], u[3];
    bool boost, gap, wall;
} pt_t;

typedef struct { float x, y, z, vx, vy, vz, life, max; px_t col; } spark_t;
typedef struct { float l[3], r[3], life; px_t col; } trail_t;
#define N_SPARK 48
#define N_TRAIL 36
#define TRAIL_LIFE 0.46f

enum { ST_COUNT, ST_RACE, ST_FINISH };

typedef struct {
    node_t node[MAX_NODES];
    int n_node, start_idx;
    struct { float s; int16_t node; bool fin; } cps[MAX_CP];
    int n_cp;
    float min_x, min_z, map_scale, map_ox, map_oz;

    int mode, trk, state;
    const diff_t *d;
    const trackdef_t *def;
    float race_t, count_t, go_t, global_t, split_t, boost_cd, wall_cd, fin_t;
    int last_count;
    char split[24];
    int32_t cup, last_pts;
    int last_ms, medal;         /* 0 bronze .. 3 arc, 4 none, 5 not finished */
    int n_fin;                  /* tracks finished */
    bool over, brake;

    struct {
        float s, lat, y, vy, speed, v_lat, yaw_off, roll, pitch;
        bool airborne, drifting, falling;
        float boosting, fall_t;
        int cp_index;
        float cp_s;
    } car;
    struct { float x, y, z, tx, ty, tz, bank, fov, shake; } cam;
    struct { float p[3], f[3], r[3], u[3], focal; } cb;

    spark_t spark[N_SPARK];
    int n_spark;
    trail_t trail[N_TRAIL];
    int n_trail;
    float cp3[49][3];           /* the glider's corners, in the world */
} game_t;
static game_t *G;

/* ---- building a track --------------------------------------------------------- */
static void build_track(const trackdef_t *def)
{
    node_t *nd = G->node;
    int n = 0;
    float x = 0, y = 32, z = 0, yaw = 0;
    float turn = 0, slope = 0, bank = 0, w = 13.5f;
    int cp_num = 0;
    G->n_cp = 0;

    for (int i = -8; i < 0; i++) {          /* lead-in behind the start line */
        node_t *p = &nd[n++];
        memset(p, 0, sizeof *p);
        p->y = 32; p->z = (float)i * SEG_LEN; p->hw = 13.5f;
        p->fl = WALL; p->cp = -1;
    }
    G->start_idx = n;

    for (int si = 0; si < def->count; si++) {
        const sec_t *sec = &SECS[def->first + si];
        float t_turn = (float)sec->turn * 0.0001f, t_slope = (float)sec->slope * 0.01f;
        float t_bank = (float)sec->bank * 0.01f, t_w = (float)sec->w * 0.1f;
        bool gap = sec->flags & GAP;
        for (int k = 0; k < sec->n && n < MAX_NODES - 16; k++) {
            float smooth = gap ? 0.35f : 0.22f;
            turn += (t_turn - turn) * smooth;
            slope += (t_slope - slope) * smooth;
            bank += (t_bank - bank) * smooth;
            w += (t_w - w) * 0.18f;

            node_t *p = &nd[n];
            memset(p, 0, sizeof *p);
            p->cp = -1;
            if (n == G->start_idx) p->fl |= N_START;
            if ((sec->flags & CP) && k == sec->n / 2) { p->cp = (int8_t)++cp_num; p->fl |= N_ARCH; }
            if ((sec->flags & FIN) && k == sec->n - 8) { p->cp = (int8_t)++cp_num; p->fl |= N_ARCH | N_FINISH; }
            float pitch = atanf(slope);
            p->x = x; p->y = y; p->z = z;
            p->pitch = pitch; p->bank = bank; p->kappa = turn; p->hw = w;
            if ((sec->flags & BOOST) && !gap) p->fl |= BOOST;
            if (gap) p->fl |= GAP;
            if ((sec->flags & WALL) && !gap) p->fl |= WALL;
            if (p->cp > 0 && G->n_cp < MAX_CP) {
                G->cps[G->n_cp].s = (float)(n - G->start_idx) * SEG_LEN;
                G->cps[G->n_cp].node = (int16_t)n;
                G->cps[G->n_cp].fin = p->fl & N_FINISH;
                G->n_cp++;
            }
            n++;

            yaw += turn * SEG_LEN;
            float cp = cosf(pitch);
            x += sinf(yaw) * cp * SEG_LEN;
            z += cosf(yaw) * cp * SEG_LEN;
            y += sinf(pitch) * SEG_LEN;
            if (y < 6) y = 6;
        }
    }
    for (int k = 0; k < 16; k++) {          /* run-out past the finish */
        turn *= 0.8f; slope *= 0.8f; bank *= 0.8f;
        node_t *p = &nd[n++];
        memset(p, 0, sizeof *p);
        p->x = x; p->y = y; p->z = z;
        p->pitch = atanf(slope); p->bank = bank; p->kappa = turn; p->hw = w;
        p->fl = WALL; p->cp = -1;
        yaw += turn * SEG_LEN;
        x += sinf(yaw) * SEG_LEN;
        z += cosf(yaw) * SEG_LEN;
    }
    G->n_node = n;

    /* forward, right, up of every node */
    float min_x = 1e9f, max_x = -1e9f, min_z = 1e9f, max_z = -1e9f;
    for (int i = 0; i < n; i++) {
        node_t *a = &nd[i];
        if (i == n - 1) {                   /* the last has no next: as the one before */
            memcpy(a->f, a[-1].f, sizeof a->f);
            memcpy(a->r, a[-1].r, sizeof a->r);
            memcpy(a->u, a[-1].u, sizeof a->u);
            a->slope = a[-1].slope;
            break;
        }
        const node_t *b = &nd[i + 1];
        float fx = b->x - a->x, fy = b->y - a->y, fz = b->z - a->z;
        float fl = sqrtf(fx * fx + fy * fy + fz * fz);
        if (fl < 1e-6f) fl = 1;
        fx /= fl; fy /= fl; fz /= fl;
        float rx = fz, rz = -fx;
        float rl = sqrtf(rx * rx + rz * rz);
        if (rl < 1e-6f) rl = 1;
        rx /= rl; rz /= rl;
        float ux = fy * rz, uy = fz * rx - fx * rz, uz = -fy * rx;
        float ul = sqrtf(ux * ux + uy * uy + uz * uz);
        if (ul < 1e-6f) ul = 1;
        ux /= ul; uy /= ul; uz /= ul;
        float cb = cosf(a->bank), sb = sinf(a->bank);
        a->f[0] = fx; a->f[1] = fy; a->f[2] = fz;
        a->r[0] = rx * cb + ux * sb; a->r[1] = uy * sb; a->r[2] = rz * cb + uz * sb;
        a->u[0] = ux * cb - rx * sb; a->u[1] = uy * cb; a->u[2] = uz * cb - rz * sb;
        float h = sqrtf(fx * fx + fz * fz);
        a->slope = fy / (h < 0.2f ? 0.2f : h);
        if (i >= G->start_idx) {
            if (a->x < min_x) min_x = a->x;
            if (a->x > max_x) max_x = a->x;
            if (a->z < min_z) min_z = a->z;
            if (a->z > max_z) max_z = a->z;
        }
    }
    /* the little map: 48 x 48 pixels */
    float span_x = max_x - min_x, span_z = max_z - min_z;
    if (span_x < 40) span_x = 40;
    if (span_z < 40) span_z = 40;
    float sc = 48.0f / (span_x > span_z ? span_x : span_z);
    G->map_scale = sc;
    G->map_ox = (48.0f - span_x * sc) * 0.5f - min_x * sc;
    G->map_oz = (48.0f - span_z * sc) * 0.5f - min_z * sc;
}

static void sample(float s, pt_t *o)
{
    float fi = (float)G->start_idx + s / SEG_LEN;
    fi = sp_clampf(fi, 0, (float)(G->n_node - 2));
    int i0 = (int)fi;
    if (i0 > G->n_node - 2) i0 = G->n_node - 2;
    float t = fi - (float)i0;
    const node_t *a = &G->node[i0], *b = a + 1;
#define L(m) o->m = a->m + (b->m - a->m) * t
    L(x); L(y); L(z); L(pitch); L(bank); L(kappa); L(hw); L(slope);
    for (int k = 0; k < 3; k++) { L(f[k]); L(r[k]); L(u[k]); }
#undef L
    o->boost = (a->fl | b->fl) & BOOST;
    o->gap = a->fl & b->fl & GAP;
    o->wall = (a->fl | b->fl) & WALL;
}

/* ---- a race ------------------------------------------------------------------- */
static void emit(float x, float y, float z, float vx, float vy, float vz, px_t col, float life)
{
    if (G->n_spark >= N_SPARK)
        return;
    spark_t *p = &G->spark[G->n_spark++];
    p->x = x; p->y = y; p->z = z; p->vx = vx; p->vy = vy; p->vz = vz;
    p->life = p->max = life; p->col = col;
}

static void show_split(const char *s)
{
    strncpy(G->split, s, sizeof G->split - 1);
    G->split[sizeof G->split - 1] = 0;
    G->split_t = 1.9f;
}

static void reset_car(void)
{
    pt_t p0;
    sample(0, &p0);
    memset(&G->car, 0, sizeof G->car);
    G->car.y = p0.y;
    G->car.pitch = p0.pitch;
    G->n_spark = G->n_trail = 0;
    G->cam.x = p0.x - p0.f[0] * 19 + p0.u[0] * 7.2f;
    G->cam.y = p0.y - p0.f[1] * 19 + p0.u[1] * 7.2f;
    G->cam.z = p0.z - p0.f[2] * 19 + p0.u[2] * 7.2f;
    G->cam.tx = p0.x + p0.f[0] * 28;
    G->cam.ty = p0.y + p0.f[1] * 28 + 2.5f;
    G->cam.tz = p0.z + p0.f[2] * 28;
    G->cam.bank = p0.bank;
    G->cam.fov = 68;
    G->cam.shake = 0;
    G->split_t = 0;
}

static void start_race(int trk)
{
    G->trk = trk;
    G->def = &TRACKS[G->mode * 3 + trk];
    build_track(G->def);
    reset_car();
    G->race_t = 0;
    G->state = ST_COUNT;
    G->count_t = 1.75f;
    G->last_count = -1;
    G->go_t = 0;
    G->brake = false;
}

static void respawn(void)
{
    pt_t sp;
    sample(G->car.cp_s, &sp);
    G->car.s = G->car.cp_s;
    G->car.lat = 0;
    G->car.y = sp.y + 0.4f;
    G->car.vy = 0;
    if (G->car.speed > 18) G->car.speed = 18;
    G->car.v_lat = 0;
    G->car.yaw_off = 0;
    G->car.airborne = G->car.falling = false;
    G->car.fall_t = 0;
    G->car.boosting = 0;
    G->cam.shake = 0.25f;
    show_split(sp_fmt("RESPAWN CP %d", G->car.cp_index));
    sp_tone(310, 110);
}

static int32_t track_points(const trackdef_t *def, int ms)
{
    /* round(10000 - (t - arc) * 1600), at least 500 */
    int32_t raw = 10000 - ((ms - (int32_t)def->medal[3]) * 16 + (ms >= def->medal[3] ? 5 : -5)) / 10;
    return raw < 500 ? 500 : raw;
}

static void finish_race(void)
{
    G->state = ST_FINISH;
    G->fin_t = 0;
    G->car.boosting = 0;
    sp_snd_flush();
    sp_tone(523, 70); sp_tone(659, 70); sp_tone(784, 70); sp_tone(1047, 150);
    int ms = (int)(G->race_t * 1000.0f + 0.5f);
    G->last_ms = ms;
    G->last_pts = track_points(G->def, ms);
    G->cup += G->last_pts;
    G->n_fin++;
    G->medal = 4;
    for (int m = 0; m < 4; m++)
        if (ms <= G->def->medal[m])
            G->medal = m;
}

/* Not on the page, where a race may last for ever: when the clock is full
 * (99.999 s) the track is given up without points, so that a cup always ends. */
#define TIME_UP_MS 99999
static void time_up(void)
{
    G->state = ST_FINISH;
    G->fin_t = 0;
    G->last_ms = TIME_UP_MS;
    G->last_pts = 0;
    G->medal = 5;
    sp_sfx_bad();
}

static void update_camera(float dt)
{
    pt_t pt, ah;
    sample(G->car.s, &pt);
    float lat = G->car.lat;
    float wx = pt.x + pt.r[0] * lat, wy = G->car.y, wz = pt.z + pt.r[2] * lat;
    sample(G->car.s + 32, &ah);
    float ax = ah.x + ah.r[0] * (lat * 0.45f);
    float ay = ah.y + (G->car.airborne ? 0.5f : 2.2f);
    float az = ah.z + ah.r[2] * (lat * 0.45f);

    float sr = G->car.speed / G->d->max_speed;
    float target_fov = 66 + sr * 14 + (G->car.boosting > 0 ? 12.0f : 0.0f);
    G->cam.fov += (target_fov - G->cam.fov) * fminf(1, dt * 6);
    float back = 18.5f + sr * 3.5f;
    float up = 6.6f + (G->car.airborne ? 2.0f : 0.0f);
    float dx = wx - pt.f[0] * back + pt.u[0] * up;
    float dy = wy - pt.f[1] * back + pt.u[1] * up + (G->car.airborne ? 1.0f : 0.0f);
    float dz = wz - pt.f[2] * back + pt.u[2] * up;
    float lag = fminf(1, dt * 11);
    G->cam.x += (dx - G->cam.x) * lag;
    G->cam.y += (dy - G->cam.y) * fminf(1, dt * 8);
    G->cam.z += (dz - G->cam.z) * lag;
    G->cam.tx += (ax - G->cam.tx) * fminf(1, dt * 12);
    G->cam.ty += (ay - G->cam.ty) * fminf(1, dt * 10);
    G->cam.tz += (az - G->cam.tz) * fminf(1, dt * 12);
    G->cam.bank += (pt.bank * 0.55f - G->cam.bank) * fminf(1, dt * 7);
    if (G->cam.shake > 0) G->cam.shake = fmaxf(0, G->cam.shake - dt * 1.4f);
}

static float rnd_pm(float span) { return (sp_rndf() - 0.5f) * span; }

/* one step of the race */
static void race(const sp_in_t *in, float dt)
{
    const diff_t *d = G->d;
    G->race_t += dt;
    if (G->race_t * 1000.0f >= (float)TIME_UP_MS) {
        time_up();
        return;
    }

    float steer = (float)in->dx;
    bool gas = in->held & (SP_B | SP_UP);
    bool brake = in->held & SP_A;
    G->brake = brake;
    if (in->pressed & SP_C) {
        respawn();
        update_camera(dt);
        return;
    }

    if (G->car.falling) {                   /* into the abyss: back to the checkpoint */
        G->car.fall_t += dt;
        G->car.vy -= GRAVITY * dt;
        G->car.y += G->car.vy * dt;
        G->car.s += G->car.speed * 0.45f * dt;
        G->car.lat += G->car.v_lat * dt;
        if (G->car.fall_t >= 0.65f)
            respawn();
        update_camera(dt);
        return;
    }

    pt_t pt, np;
    sample(G->car.s, &pt);
    bool over_deck = !pt.gap && fabsf(G->car.lat) <= pt.hw + 0.8f;

    if (!G->car.airborne && over_deck && pt.boost) {
        if (G->car.boosting < 0.42f) G->car.boosting = 0.42f;
        if (G->boost_cd <= 0) {
            sp_sweep(190, 760, 110);
            G->boost_cd = 0.38f;
        }
    }
    if (G->car.boosting > 0) G->car.boosting = fmaxf(0, G->car.boosting - dt);

    bool drift = !G->car.airborne && brake && steer != 0 && G->car.speed > 42;
    G->car.drifting = drift;

    float max_spd = d->max_speed;
    float cur_max = G->car.boosting > 0 ? d->boost_max : max_spd;
    if (!G->car.airborne) {
        G->car.speed -= pt.slope * 26 * dt;
        if (G->car.boosting > 0)
            G->car.speed += 132 * dt;
        else if (gas && !drift)
            G->car.speed += d->accel * (1 - 0.42f * fminf(1, G->car.speed / max_spd)) * dt;
        else if (drift)
            G->car.speed += (gas ? -12.0f : -28.0f) * dt;
        else if (brake)
            G->car.speed -= BRAKE_DECEL * dt;
        else
            G->car.speed -= COAST_DECEL * dt;
        if (G->car.speed > cur_max)
            G->car.speed += (cur_max - G->car.speed) * fminf(1, dt * 2.4f);
        if (G->car.speed < 0) G->car.speed = 0;
    } else
        G->car.speed = fmaxf(0, G->car.speed - 4 * dt);

    /* steering against the pull of the curve; the bank holds the glider in */
    float speed_n = fminf(1, G->car.speed / 70);
    float authority = G->car.airborne ? 10.0f : drift ? 64.0f : 45.0f;
    float grip = G->car.airborne ? 0.5f : drift ? 3.2f : 6.4f;
    float centrifugal = G->car.airborne ? 0
        : G->car.speed * G->car.speed * pt.kappa * d->cent - sp_sin(pt.bank) * 40;
    float target_v = steer * authority * (0.28f + 0.72f * speed_n);
    G->car.v_lat += (target_v - G->car.v_lat) * fminf(1, grip * dt);
    G->car.v_lat -= centrifugal * dt;
    G->car.v_lat = sp_clampf(G->car.v_lat, -52, 52);

    float target_yaw = steer * (drift ? 0.32f : 0.13f) * speed_n + G->car.v_lat * 0.0045f;
    G->car.yaw_off += (target_yaw - G->car.yaw_off) * fminf(1, dt * 10);
    float target_roll = -steer * (drift ? 0.56f : 0.36f) * (0.35f + 0.65f * speed_n);
    G->car.roll += (target_roll - G->car.roll) * fminf(1, dt * 9);

    float prev_s = G->car.s;
    G->car.s += G->car.speed * dt;
    G->car.lat += G->car.v_lat * dt;

    sample(G->car.s, &np);
    bool has_deck = !np.gap && fabsf(G->car.lat) <= np.hw + 0.9f;
    float deck_y = np.y + sp_sin(np.bank) * G->car.lat;

    /* rail or open edge */
    if ((!G->car.airborne || fabsf(G->car.y - deck_y) < 4.5f) && np.wall && !np.gap) {
        float max_lat = np.hw - CAR_HALF_W;
        if (fabsf(G->car.lat) > max_lat) {
            float sign = G->car.lat > 0 ? 1.0f : -1.0f;
            G->car.lat = sign * max_lat;
            G->car.v_lat = -sign * fabsf(G->car.v_lat) * 0.35f;
            G->car.speed *= d->scrub;
            if (G->cam.shake < 0.25f) G->cam.shake = 0.25f;
            if (G->wall_cd <= 0) {
                sp_sweep(640, 300, 40);
                G->wall_cd = 0.18f;
            }
            float wx = np.x + np.r[0] * G->car.lat, wz = np.z + np.r[2] * G->car.lat;
            for (int k = 0; k < 5; k++)
                emit(wx, deck_y + 1.0f, wz, rnd_pm(18), 6 + sp_rndf() * 14, rnd_pm(18), sp_th.bright, 0.28f);
        }
    }

    /* up and down: ramps, crests, landing */
    if (!G->car.airborne) {
        if (!has_deck) {
            G->car.airborne = true;
            G->car.vy = G->car.speed * sinf(pt.pitch);
            if (fabsf(G->car.lat) > np.hw + 0.9f && !np.gap) {
                G->car.falling = true;
                G->car.fall_t = 0;
            }
        } else {
            float expected_vy = G->car.speed * sinf(pt.pitch);
            float predicted = G->car.y + expected_vy * dt - 0.5f * GRAVITY * dt * dt;
            if (predicted > deck_y + 0.38f && G->car.speed > 55) {
                G->car.airborne = true;
                G->car.vy = expected_vy;
                G->car.y = predicted;
            } else {
                G->car.y = deck_y;
                G->car.vy = G->car.speed * sinf(np.pitch);
                G->car.pitch += (np.pitch - G->car.pitch) * fminf(1, dt * 14);
            }
        }
    } else {
        G->car.vy -= GRAVITY * dt;
        G->car.y += G->car.vy * dt;
        float air_pitch = atan2f(G->car.vy, fmaxf(25, G->car.speed)) * 0.85f;
        G->car.pitch += (air_pitch - G->car.pitch) * fminf(1, dt * 6);
        if (has_deck && G->car.y <= deck_y && G->car.vy <= 8 && G->car.y >= deck_y - 6.5f) {
            float impact = fabsf(G->car.vy);
            G->car.y = deck_y;
            G->car.vy = 0;
            G->car.airborne = false;
            if (impact > 12) {
                sp_sweep(240, 90, 60);
                G->cam.shake = fminf(0.35f, impact * 0.008f);
                float wx = np.x + np.r[0] * G->car.lat, wz = np.z + np.r[2] * G->car.lat;
                for (int k = 0; k < 10; k++)
                    emit(wx, deck_y + 0.5f, wz, rnd_pm(24), 5 + sp_rndf() * 14, rnd_pm(24), sp_th.accent, 0.36f);
            }
        } else if (G->car.y < np.y - 24 || G->car.y < 1) {
            G->car.falling = true;
            G->car.fall_t = 0.35f;
        }
    }

    /* sparks and the two trails of the wing tips */
    if ((G->car.drifting || G->car.boosting > 0) && G->car.speed > 35) {
        float wx = np.x + np.r[0] * G->car.lat, wz = np.z + np.r[2] * G->car.lat;
        px_t col = G->car.boosting > 0 ? d->boost : sp_th.bright;
        if (!G->car.airborne && sp_rndf() < 0.72f)
            emit(wx + rnd_pm(2.4f), G->car.y + 0.55f, wz + rnd_pm(2.4f),
                 -np.f[0] * 14 + rnd_pm(14), 3 + sp_rndf() * 9, -np.f[2] * 14 + rnd_pm(14), col, 0.25f);
        float hover = 0.85f + sp_sin(G->global_t * 6.5f) * 0.12f;
        float rs = sp_sin(G->car.roll), rc = sp_cos(G->car.roll);
        const float span = 2.65f;
        if (G->n_trail == N_TRAIL) {
            memmove(G->trail, G->trail + 1, sizeof(trail_t) * (N_TRAIL - 1));
            G->n_trail--;
        }
        trail_t *t = &G->trail[G->n_trail++];
        t->l[0] = wx - np.r[0] * (span * rc) - np.f[0] * 2.3f;
        t->l[1] = G->car.y + hover - span * rs + 0.45f;
        t->l[2] = wz - np.r[2] * (span * rc) - np.f[2] * 2.3f;
        t->r[0] = wx + np.r[0] * (span * rc) - np.f[0] * 2.3f;
        t->r[1] = G->car.y + hover + span * rs + 0.45f;
        t->r[2] = wz + np.r[2] * (span * rc) - np.f[2] * 2.3f;
        t->col = col;
        t->life = TRAIL_LIFE;
    }

    /* checkpoints and the finish */
    if (G->car.cp_index < G->n_cp) {
        float cs = G->cps[G->car.cp_index].s;
        if (prev_s < cs && G->car.s >= cs) {
            bool fin = G->cps[G->car.cp_index].fin;
            G->car.cp_index++;
            G->car.cp_s = cs;
            if (fin) {
                finish_race();
                return;
            }
            int cs100 = (int)(G->race_t * 100.0f);
            show_split(sp_fmt("CP %d  %d.%02ds", G->car.cp_index, cs100 / 100, cs100 % 100));
            sp_tone(440, 55); sp_tone(659, 90);
        }
    }
    update_camera(dt);
}

static void start(int mode)
{
    G = sp_alloc(sizeof *G);
    if (!G)
        return;
    G->mode = mode;
    G->d = &DIFF[mode];
    start_race(0);
}

static bool update(const sp_in_t *in, float dt)
{
    if (!G)
        return !(in->pressed & SP_B);
    G->global_t += dt;
    if (G->boost_cd > 0) G->boost_cd -= dt;
    if (G->wall_cd > 0) G->wall_cd -= dt;
    if (G->split_t > 0) G->split_t -= dt;
    if (G->go_t > 0) G->go_t -= dt;

    for (int i = G->n_spark - 1; i >= 0; i--) {
        spark_t *p = &G->spark[i];
        p->life -= dt;
        if (p->life <= 0) { *p = G->spark[--G->n_spark]; continue; }
        p->x += p->vx * dt; p->y += p->vy * dt; p->z += p->vz * dt;
        p->vy -= 42 * dt;
    }
    int keep = 0;
    for (int i = 0; i < G->n_trail; i++) {
        G->trail[i].life -= dt;
        if (G->trail[i].life > 0)
            G->trail[keep++] = G->trail[i];
    }
    G->n_trail = keep;

    switch (G->state) {
    case ST_COUNT: {
        G->count_t -= dt;
        int num = (int)ceilf(G->count_t * 1.7f);
        if (num != G->last_count && num >= 1) {
            G->last_count = num;
            sp_tone(440, 90);
        }
        if (G->count_t <= 0) {
            G->state = ST_RACE;
            G->go_t = 0.42f;
            sp_tone(880, 160);
        }
        break;
    }
    case ST_RACE:
        race(in, dt);
        break;
    case ST_FINISH: {
        /* the page's slow circle around the glider, under its result */
        pt_t p0;
        sample(G->car.s, &p0);
        float a = G->global_t * 0.28f;
        G->cam.x = p0.x + sp_sin(a) * 26;
        G->cam.y = p0.y + 11 + sp_sin(G->global_t * 0.7f) * 1.6f;
        G->cam.z = p0.z - sp_cos(a) * 26;
        G->cam.tx = p0.x; G->cam.ty = p0.y + 2; G->cam.tz = p0.z;
        G->cam.bank = 0;
        G->cam.fov = 66;
        G->car.speed *= 1 - fminf(1, dt * 3);
        G->fin_t += dt;
        if (G->fin_t > 3.2f || (G->fin_t > 0.8f && (in->pressed & SP_B))) {
            if (G->trk == 2) {
                G->over = true;
                return false;
            }
            start_race(G->trk + 1);
        }
        break;
    }
    }
    return true;
}

/* ---- the camera and its lines -------------------------------------------------- */
static void cam_basis(void)
{
    float shx = 0, shy = 0;
    if (G->cam.shake > 0 && !G->over) {
        shx = rnd_pm(G->cam.shake * 1.6f);
        shy = rnd_pm(G->cam.shake * 1.6f);
    }
    G->cb.p[0] = G->cam.x + shx; G->cb.p[1] = G->cam.y + shy; G->cb.p[2] = G->cam.z;
    float fx = G->cam.tx - G->cb.p[0], fy = G->cam.ty - G->cb.p[1], fz = G->cam.tz - G->cb.p[2];
    float fl = sqrtf(fx * fx + fy * fy + fz * fz);
    if (fl < 1e-6f) fl = 1;
    fx /= fl; fy /= fl; fz /= fl;
    float rx = fz, rz = -fx;
    float rl = sqrtf(rx * rx + rz * rz);
    if (rl < 1e-6f) rl = 1;
    rx /= rl; rz /= rl;
    float ux = fy * rz, uy = fz * rx - fx * rz, uz = -fy * rx;
    float ul = sqrtf(ux * ux + uy * uy + uz * uz);
    if (ul < 1e-6f) ul = 1;
    ux /= ul; uy /= ul; uz /= ul;
    float cb = sp_cos(G->cam.bank), sb = sp_sin(G->cam.bank);
    G->cb.f[0] = fx; G->cb.f[1] = fy; G->cb.f[2] = fz;
    G->cb.r[0] = rx * cb + ux * sb; G->cb.r[1] = uy * sb; G->cb.r[2] = rz * cb + uz * sb;
    G->cb.u[0] = ux * cb - rx * sb; G->cb.u[1] = uy * cb; G->cb.u[2] = uz * cb - rz * sb;
    G->cb.focal = (float)CX / tanf(G->cam.fov * (SP_PI / 360.0f));
}

static inline void to_cam(const float *w, float *c)
{
    float dx = w[0] - G->cb.p[0], dy = w[1] - G->cb.p[1], dz = w[2] - G->cb.p[2];
    c[0] = dx * G->cb.r[0] + dy * G->cb.r[1] + dz * G->cb.r[2];
    c[1] = dx * G->cb.u[0] + dy * G->cb.u[1] + dz * G->cb.u[2];
    c[2] = dx * G->cb.f[0] + dy * G->cb.f[1] + dz * G->cb.f[2];
}

static inline void to_screen(const float *c, int *x, int *y)
{
    float inv = G->cb.focal / c[2];
    *x = (int)sp_clampf((float)CX + c[0] * inv, -6000, 6000);
    *y = (int)sp_clampf((float)CY - c[1] * inv, -6000, 6000);
}

enum { L_PLAIN, L_ADD, L_GLOW };

/* a line between two points of the world, cut at the near plane */
static void line3(const float *wa, const float *wb, px_t c, int how)
{
    float a[3], b[3];
    to_cam(wa, a);
    to_cam(wb, b);
    if (a[2] < Z_NEAR && b[2] < Z_NEAR)
        return;
    if (a[2] < Z_NEAR) {
        float t = (Z_NEAR - a[2]) / (b[2] - a[2]);
        a[0] += (b[0] - a[0]) * t; a[1] += (b[1] - a[1]) * t; a[2] = Z_NEAR;
    } else if (b[2] < Z_NEAR) {
        float t = (Z_NEAR - b[2]) / (a[2] - b[2]);
        b[0] += (a[0] - b[0]) * t; b[1] += (a[1] - b[1]) * t; b[2] = Z_NEAR;
    }
    int x0, y0, x1, y1;
    to_screen(a, &x0, &y0);
    to_screen(b, &x1, &y1);
    if ((x0 < 0 && x1 < 0) || (x0 >= SP_W && x1 >= SP_W) || (y0 < 0 && y1 < 0) || (y0 >= SP_H && y1 >= SP_H))
        return;
    if (how == L_PLAIN) sp_line(x0, y0, x1, y1, c);
    else if (how == L_ADD) sp_line_add(x0, y0, x1, y1, c);
    else sp_glow_line(x0, y0, x1, y1, c);
}

/* a filled polygon of the world (convex, up to 5 corners), cut at the near
 * plane; `edge` draws its outline too */
static void poly3(const float (*w)[3], int n, px_t fill, bool has_edge, px_t edge)
{
    float c[5][3], cl[8][3];
    int m = 0;
    bool any = false;
    for (int i = 0; i < n; i++) {
        to_cam(w[i], c[i]);
        if (c[i][2] >= Z_NEAR) any = true;
    }
    if (!any)
        return;
    for (int i = 0; i < n; i++) {
        const float *cur = c[i], *nxt = c[(i + 1) % n];
        bool cin = cur[2] >= Z_NEAR, nin = nxt[2] >= Z_NEAR;
        if (cin) { cl[m][0] = cur[0]; cl[m][1] = cur[1]; cl[m][2] = cur[2]; m++; }
        if (cin != nin) {
            float t = (Z_NEAR - cur[2]) / (nxt[2] - cur[2]);
            cl[m][0] = cur[0] + (nxt[0] - cur[0]) * t;
            cl[m][1] = cur[1] + (nxt[1] - cur[1]) * t;
            cl[m][2] = Z_NEAR;
            m++;
        }
    }
    if (m < 3)
        return;
    int16_t xy[16];
    int lo_x = 32767, hi_x = -32768, lo_y = 32767, hi_y = -32768;
    for (int i = 0; i < m; i++) {
        int x, y;
        to_screen(cl[i], &x, &y);
        xy[2 * i] = (int16_t)x; xy[2 * i + 1] = (int16_t)y;
        if (x < lo_x) lo_x = x;
        if (x > hi_x) hi_x = x;
        if (y < lo_y) lo_y = y;
        if (y > hi_y) hi_y = y;
    }
    if (hi_x < 0 || lo_x >= SP_W || hi_y < 0 || lo_y >= SP_H)
        return;
    sp_poly_fill(xy, m, fill);
    if (has_edge)
        for (int i = 0; i < m; i++) {
            int j = (i + 1) % m;
            sp_line(xy[2 * i], xy[2 * i + 1], xy[2 * j], xy[2 * j + 1], edge);
        }
}

static inline px_t fogc(px_t c, float fog)
{
    return fog >= 1 ? c : sp_mix(sp_th.bg2, c, (int)(fog * 256.0f));
}

/* a point on a node: `lat` to the right, `up` above the deck */
static inline void at(float *o, const node_t *n, float lat, float up)
{
    o[0] = n->x + n->r[0] * lat + n->u[0] * up;
    o[1] = n->y + n->r[1] * lat + n->u[1] * up;
    o[2] = n->z + n->r[2] * lat + n->u[2] * up;
}

/* ---- the track ------------------------------------------------------------------ */
static void draw_arch(int i, float fog, bool near)
{
    const node_t *a = &G->node[i];
    bool fin = a->fl & N_FINISH, st = a->fl & N_START;
    float h = fin ? 14.5f : 12.0f;
    px_t col = fogc(fin ? C_OPEN : st ? C_START : sp_th.bright, fog);
    float aL[3], aR[3], tL[3], tR[3], tL2[3], tR2[3];
    at(aL, a, -a->hw, 0); at(aR, a, a->hw, 0);
    at(tL, a, -a->hw, h); at(tR, a, a->hw, h);
    for (int k = 0; k < 3; k++) {
        tL2[k] = tL[k] + a->f[k] * 2.2f;
        tR2[k] = tR[k] + a->f[k] * 2.2f;
    }
    int how = near ? L_GLOW : L_PLAIN;
    line3(aL, tL, col, how);
    line3(aR, tR, col, how);
    line3(tL, tR, fogc(SP_WHITE, fog), how);
    px_t c2 = sp_scale(col, 218);
    line3(tL2, tR2, c2, L_PLAIN);
    line3(tL, tL2, c2, L_PLAIN);
    line3(tR, tR2, c2, L_PLAIN);
    /* the lightning across it */
    float p0[3] = { tL[0], tL[1] - 1.4f, tL[2] }, p1[3];
    for (int k = 1; k <= 6; k++) {
        float fr = (float)k / 6.0f;
        float j = k < 6 ? sp_sin(G->global_t * 28 + (float)k * 7.3f + (float)i) * 1.1f : 0;
        p1[0] = tL[0] + (tR[0] - tL[0]) * fr + a->u[0] * j;
        p1[1] = tL[1] + (tR[1] - tL[1]) * fr - 1.4f + a->u[1] * j;
        p1[2] = tL[2] + (tR[2] - tL[2]) * fr + a->u[2] * j;
        line3(p0, p1, c2, L_ADD);
        p0[0] = p1[0]; p0[1] = p1[1]; p0[2] = p1[2];
    }
    if (fin || st)
        line3(aL, aR, col, how);
}

/* what stands at single nodes, under the deck: pillars, the arrows over a gap */
static void draw_under(int i, float fog)
{
    const node_t *a = &G->node[i];
    if (a->fl & GAP) {
        if (i % 3 == 0) {
            float gL[3] = { a->x - a->r[0] * 3.5f, a->y - 1.5f, a->z - a->r[2] * 3.5f };
            float gR[3] = { a->x + a->r[0] * 3.5f, a->y - 1.5f, a->z + a->r[2] * 3.5f };
            float gT[3] = { a->x + a->f[0] * 3.2f, a->y - 1.5f, a->z + a->f[2] * 3.2f };
            px_t c = sp_scale(G->d->boost, (int)(90.0f * fog));
            line3(gL, gT, c, L_ADD);
            line3(gR, gT, c, L_ADD);
        }
    } else if (i % 10 == 0) {
        float pL[3], pR[3];
        at(pL, a, -a->hw * 0.85f, 0);
        at(pR, a, a->hw * 0.85f, 0);
        float fL[3] = { pL[0], 0, pL[2] }, fR[3] = { pR[0], 0, pR[2] }, mL[3] = { pL[0], pL[1] * 0.5f, pL[2] };
        px_t c = sp_scale(sp_th.accent, (int)(66.0f * fog));
        line3(pL, fL, c, L_ADD);
        line3(pR, fR, c, L_ADD);
        line3(mL, pR, sp_scale(sp_th.accent, (int)(41.0f * fog)), L_ADD);
    }
}

/* the deck from node k to node e, with its rails */
static void draw_deck(int k, int e, int dist, int step, float fog)
{
    const node_t *a = &G->node[k], *b = &G->node[e];
    const diff_t *d = G->d;
    float q[4][3];
    at(q[0], a, -a->hw, 0); at(q[1], a, a->hw, 0);
    at(q[2], b, b->hw, 0);  at(q[3], b, -b->hw, 0);
    bool boost = a->fl & BOOST, alt = (k / step) & 1, near = dist < 12;
    poly3(q, 4, fogc(boost ? C_DECKB : alt ? C_DECK1 : C_DECK0, fog), false, 0);
    /* the rib at the far edge: the near one lies under the next piece's fill */
    px_t rib = fogc(boost ? d->boost : sp_th.accent, fog);
    line3(q[3], q[2], rib, L_PLAIN);
    if (dist <= -DRAW_BEHIND + 1)
        line3(q[0], q[1], rib, L_PLAIN);

    bool wall = a->fl & WALL;
    px_t rail = fogc(wall ? d->rail : C_OPEN, fog);
    line3(q[0], q[3], rail, near ? L_GLOW : L_PLAIN);
    line3(q[1], q[2], rail, near ? L_GLOW : L_PLAIN);

    if (wall && (b->fl & WALL)) {           /* the raised rail */
        float aLT[3], aRT[3], bLT[3], bRT[3];
        at(aLT, a, -a->hw, 2.05f); at(aRT, a, a->hw, 2.05f);
        at(bLT, b, -b->hw, 2.05f); at(bRT, b, b->hw, 2.05f);
        px_t top = fogc(sp_scale(sp_th.bright, 200), fog);
        line3(aLT, bLT, top, L_PLAIN);
        line3(aRT, bRT, top, L_PLAIN);
        if (!alt) {
            px_t post = sp_scale(sp_th.accent, (int)(140.0f * fog));
            line3(q[0], aLT, post, L_ADD);
            line3(q[1], aRT, post, L_ADD);
        }
    }
    if (!alt && !boost) {                   /* the dashes down the middle */
        float ca[3] = { a->x, a->y + 0.08f, a->z }, cb[3] = { b->x, b->y + 0.08f, b->z };
        line3(ca, cb, sp_scale(sp_th.bright, (int)(115.0f * fog)), L_ADD);
    }
    if (boost) {                            /* the arrows of a boost pad, running */
        float pulse = 0.55f + 0.45f * sp_sin(G->global_t * 14 - (float)k * 0.9f);
        float wc = a->hw * 0.52f;
        float cL[3], cR[3], tip[3] = { b->x, b->y + 0.14f, b->z };
        at(cL, a, -wc, 0); cL[1] += 0.14f;
        at(cR, a, wc, 0);  cR[1] += 0.14f;
        px_t c = sp_scale(d->boost, (int)(256.0f * pulse * fog));
        line3(cL, tip, c, near ? L_GLOW : L_PLAIN);
        line3(cR, tip, c, near ? L_GLOW : L_PLAIN);
    }
}

static void draw_track(void)
{
    const node_t *nd = G->node;
    int cur = sp_clampi((int)floorf((float)G->start_idx + G->car.s / SEG_LEN), 0, G->n_node - 1);
    int i_start = cur - DRAW_BEHIND, i_end = cur + DRAW_AHEAD;
    if (i_start < 0) i_start = 0;
    if (i_end > G->n_node - 2) i_end = G->n_node - 2;

    /* from the far end towards the eye; far away, several nodes make one piece */
    for (int i = i_end; i >= i_start;) {
        int dist = i - cur;
        int step = dist >= 44 ? 4 : dist >= 20 ? 2 : 1;
        int a = i - i % step;
        if (a < i_start) a = i_start;
        float fog = dist > 48 ? fmaxf(0.08f, 1 - (float)(dist - 48) / (float)(DRAW_AHEAD - 48)) : 1.0f;
        for (int k = a; k <= i; k++)
            draw_under(k, fog);
        for (int k = a; k <= i;) {
            if (nd[k].fl & GAP) { k++; continue; }
            int e = k + 1;
            while (e <= i && !(nd[e].fl & GAP))
                e++;
            draw_deck(k, e, dist, step, fog);
            k = e;
        }
        for (int k = a; k <= i; k++)
            if (!(nd[k].fl & GAP) && (nd[k].fl & (N_START | N_ARCH)))
                draw_arch(k, fog, dist < 24);
        i = a - 1;
    }
}

/* ---- the glider ------------------------------------------------------------------ */
static const float CAR_P[25][3] = {
    { -0.84f, 0.28f, 4.25f }, { 0.84f, 0.28f, 4.25f },      /*  0 the two prongs of the bow */
    { 0, 0.36f, 2.05f },                                    /*  2 the notch between them */
    { -0.46f, 0.34f, 2.35f }, { 0.46f, 0.34f, 2.35f },      /*  3 */
    { -1.38f, 0.44f, 1.25f }, { 1.38f, 0.44f, 1.25f },      /*  5 shoulders */
    { -0.78f, -0.02f, 1.65f }, { 0.78f, -0.02f, 1.65f },    /*  7 keels */
    { 0, 0.78f, 1.55f }, { 0, 1.24f, -0.18f },              /*  9 canopy front, top */
    { -0.68f, 0.82f, -0.22f }, { 0.68f, 0.82f, -0.22f },    /* 11 canopy sides */
    { 0, 0.96f, -2.52f },                                   /* 13 end of the spine */
    { -1.12f, 0.74f, -2.58f }, { 1.12f, 0.74f, -2.58f },    /* 14 engine */
    { -0.96f, 0.10f, -2.48f }, { 0.96f, 0.10f, -2.48f },    /* 16 belly */
    { -2.32f, 0.38f, -0.78f }, { 2.32f, 0.38f, -0.78f },    /* 18 wings */
    { -2.82f, 0.46f, -2.35f }, { 2.82f, 0.46f, -2.35f },    /* 20 wing tips */
    { -3.04f, 1.28f, -2.74f }, { 3.04f, 1.28f, -2.74f },    /* 22 fins */
    { 0, 1.42f, -2.42f },                                   /* 24 the fin on the spine */
};

static void car_poly(int n, int a, int b, int c, int d, px_t fill, px_t edge)
{
    float w[4][3];
    const int idx[4] = { a, b, c, d };
    for (int i = 0; i < n; i++)
        memcpy(w[i], G->cp3[idx[i]], sizeof w[i]);
    poly3(w, n, fill, edge != 0, edge);
}

static void car_line(int a, int b, px_t c)
{
    line3(G->cp3[a], G->cp3[b], c, L_GLOW);
}

static void draw_glider(void)
{
    const diff_t *d = G->d;
    pt_t nd;
    sample(G->car.s, &nd);
    float wx = nd.x + nd.r[0] * G->car.lat, wy = G->car.y, wz = nd.z + nd.r[2] * G->car.lat;
    bool boosting = G->car.boosting > 0;
    bool braking = G->car.drifting || G->brake;

    /* yaw about the track's up, pitch about the right, roll about forward */
    float cy = sp_cos(G->car.yaw_off), sy = sp_sin(G->car.yaw_off);
    float dp = G->car.pitch - nd.pitch;
    float cp = sp_cos(dp), sp = sp_sin(dp);
    float cr = sp_cos(G->car.roll), sr = sp_sin(G->car.roll);
    float f[3], r0[3], u0[3], r[3], u[3];
    for (int k = 0; k < 3; k++) {
        float f0 = nd.f[k] * cy + nd.r[k] * sy;
        r0[k] = nd.r[k] * cy - nd.f[k] * sy;
        f[k] = f0 * cp + nd.u[k] * sp;
        u0[k] = nd.u[k] * cp - f0 * sp;
        r[k] = r0[k] * cr + u0[k] * sr;
        u[k] = u0[k] * cr - r0[k] * sr;
    }
    const float w[3] = { wx, wy, wz };

    /* the halo of the repulsor on the deck */
    if (!G->car.airborne) {
        static const float RING[9][2] = {
            { 0, 3.2f }, { 1.85f, -0.5f }, { 1.4f, -2.5f }, { -1.4f, -2.5f }, { -1.85f, -0.5f },
            { 0, 1.5f }, { 0.95f, -0.4f }, { 0, -1.9f }, { -0.95f, -0.4f },
        };
        float pulse = 0.72f + 0.28f * sp_sin(G->global_t * 14);
        float g[9][3];
        for (int i = 0; i < 9; i++)
            for (int k = 0; k < 3; k++)
                g[i][k] = w[k] + r0[k] * RING[i][0] + u0[k] * 0.1f + f[k] * RING[i][1];
        px_t c1 = sp_scale(sp_th.accent, (int)(120.0f * pulse)), c2 = sp_scale(sp_th.bright, (int)(115.0f * pulse));
        for (int i = 0; i < 5; i++)
            line3(g[i], g[(i + 1) % 5], c1, L_ADD);
        for (int i = 0; i < 4; i++)
            line3(g[5 + i], g[5 + (i + 1) % 4], c2, L_ADD);
    }

    float hover = 0.85f + sp_sin(G->global_t * 6.5f) * 0.13f;
    float ab = braking ? 0.55f : 0.08f;
    float thrust = boosting ? 1.55f : fmaxf(0.18f, G->car.speed / d->max_speed);
    float flame = (1.1f + thrust * 2.9f) * (0.86f + sp_rndf() * 0.28f);
#define P(i, lx, ly, lz) do { for (int k_ = 0; k_ < 3; k_++) \
        G->cp3[i][k_] = w[k_] + r[k_] * (lx) + u[k_] * ((ly) + hover) + f[k_] * (lz); } while (0)
    for (int i = 0; i < 25; i++)
        P(i, CAR_P[i][0], CAR_P[i][1], CAR_P[i][2]);
    for (int s = 0; s < 2; s++) {
        float m = s ? 1.0f : -1.0f;
        int o = 25 + s * 4;                 /* airbrake flap */
        P(o, m * 1.18f, 0.72f, -2.25f);
        P(o + 1, m * 2.22f, 0.56f, -2.35f);
        P(o + 2, m * 2.28f, 0.56f + ab, -2.72f);
        P(o + 3, m * 1.20f, 0.72f + ab, -2.65f);
        float sx = m * 0.56f;
        o = 33 + s * 8;                     /* nozzle and flame */
        P(o, sx, 0.64f, -2.62f);
        P(o + 1, sx, 0.22f, -2.62f);
        P(o + 2, sx - 0.34f, 0.43f, -2.62f);
        P(o + 3, sx + 0.34f, 0.43f, -2.62f);
        P(o + 4, sx, 0.43f, -2.62f - flame);
        P(o + 5, sx, 0.43f, -2.62f - flame * 0.62f);
        P(o + 6, sx - 0.16f, 0.43f, -2.64f);
        P(o + 7, sx + 0.16f, 0.43f, -2.64f);
    }
#undef P

    const px_t hull = RGB(5, 11, 24), white = SP_WHITE, acc = sp_th.accent, bri = sp_th.bright;
    const px_t glass = sp_scale(sp_th.accent, 90);
    car_poly(4, 0, 3, 5, 7, hull, acc);
    car_poly(4, 1, 4, 6, 8, hull, acc);
    car_poly(4, 0, 5, 11, 3, hull, white);
    car_poly(4, 1, 6, 12, 4, hull, white);
    car_poly(4, 3, 2, 4, 9, hull, bri);
    car_poly(4, 5, 18, 20, 14, hull, acc);
    car_poly(4, 6, 19, 21, 15, hull, acc);
    car_poly(3, 18, 20, 22, 0, hull, white);
    car_poly(3, 19, 21, 23, 0, hull, white);
    car_line(5, 18, bri);
    car_line(6, 19, bri);
    car_line(20, 22, acc);
    car_line(21, 23, acc);
    car_poly(3, 9, 11, 10, 0, glass, white);
    car_poly(3, 9, 12, 10, 0, glass, white);
    car_poly(4, 10, 11, 14, 13, hull, acc);
    car_poly(4, 10, 12, 15, 13, hull, acc);
    car_poly(3, 10, 24, 13, 0, hull, bri);
    car_poly(4, 14, 15, 17, 16, hull, white);
    px_t abf = braking ? RGB(140, 23, 38) : hull, abc = braking ? SP_RED : acc;
    car_poly(4, 25, 26, 27, 28, abf, abc);
    car_poly(4, 29, 30, 31, 32, abf, abc);
    if (braking) {
        car_line(27, 28, SP_RED);
        car_line(31, 32, SP_RED);
    }
    px_t jet = boosting ? d->boost : acc;
    for (int s = 0; s < 2; s++) {
        int o = 33 + s * 8;
        car_poly(4, o, o + 3, o + 1, o + 2, sp_scale(jet, 235), white);
        car_poly(3, o + 2, o + 3, o + 4, 0, sp_scale(jet, 150), bri);
        car_poly(3, o, o + 1, o + 4, 0, sp_scale(jet, 150), 0);
        car_poly(3, o + 6, o + 7, o + 5, 0, white, 0);
    }
}

/* ---- the frame ------------------------------------------------------------------- */
static void draw_sky(void)
{
    /* the page's gradient: dark above, the mode's deep colour at 55 %, black below */
    const px_t bottom = RGB(2, 4, 10);
    const int mid = SP_H * 55 / 100;
    for (int y = 0; y < SP_H; y += 4) {
        px_t c = y < mid ? sp_mix(sp_th.bg, sp_th.bg2, y * 256 / mid)
                         : sp_mix(sp_th.bg2, bottom, (y - mid) * 256 / (SP_H - mid));
        sp_fill(0, y, SP_W, 4, c);
    }
    float yaw = atan2f(G->cb.f[0], G->cb.f[2]);
    int hy = CY + (int)(G->cb.f[1] * G->cb.focal * 0.78f);
    for (int k = -6; k < 6; k++) {          /* the glow on the horizon */
        int a = 6 - (k < 0 ? -k - 1 : k);
        sp_fill_add(0, hy + k * 6, SP_W, 6, sp_scale(sp_th.accent, a * 5));
    }
    int px = 0, py = 0;
    px_t mc = sp_scale(sp_th.accent, 87);
    for (int i = 0; i <= 26; i++) {         /* peaks far away, turning with the eye */
        float ang = yaw + ((float)i / 26.0f - 0.5f) * 1.8f;
        float h = fabsf(sp_sin(ang * 4.3f)) * 25 + fabsf(sp_sin(ang * 9.7f + 1.4f)) * 15;
        int x = i * SP_W / 26, y = hy - (int)h;
        if (i)
            sp_line_add(px, py, x, y, mc);
        px = x; py = y;
    }
    /* the grid far below, at y = 0 */
    const float span = 260, stp = 32;
    float gx0 = floorf(G->cb.p[0] / stp) * stp, gz0 = floorf(G->cb.p[2] / stp) * stp;
    px_t gc = sp_scale(sp_th.accent, 26);
    for (float g = -span; g <= span; g += stp) {
        float a[3] = { gx0 + g, 0, gz0 - span }, b[3] = { gx0 + g, 0, gz0 + span };
        line3(a, b, gc, L_ADD);
        float c[3] = { gx0 - span, 0, gz0 + g }, e[3] = { gx0 + span, 0, gz0 + g };
        line3(c, e, gc, L_ADD);
    }
}

static void draw_fx(void)
{
    for (int i = 1; i < G->n_trail; i++) {
        const trail_t *t0 = &G->trail[i - 1], *t1 = &G->trail[i];
        float dx = t1->l[0] - t0->l[0], dz = t1->l[2] - t0->l[2];
        if (dx * dx + dz * dz > 144)
            continue;
        px_t c = sp_scale(t1->col, (int)(t1->life / TRAIL_LIFE * 184.0f));
        line3(t0->l, t1->l, c, L_ADD);
        line3(t0->r, t1->r, c, L_ADD);
    }
}

static void draw_sparks(void)
{
    for (int i = 0; i < G->n_spark; i++) {
        const spark_t *s = &G->spark[i];
        float a[3] = { s->x, s->y, s->z };
        float b[3] = { s->x - s->vx * 0.04f, s->y - s->vy * 0.04f, s->z - s->vz * 0.04f };
        line3(a, b, sp_scale(s->col, (int)(s->life / s->max * 256.0f)), L_ADD);
    }
    /* lines rushing past at the edge of sight, at full speed and on a boost */
    float sr = G->car.speed / G->d->max_speed;
    if (G->state == ST_RACE && (G->car.boosting > 0 || sr > 0.94f)) {
        bool boost = G->car.boosting > 0;
        float inten = boost ? 0.55f : (sr - 0.94f) / 0.06f * 0.25f;
        if (inten > 0.55f) inten = 0.55f;
        px_t col = boost ? G->d->boost : sp_th.bright;
        for (int k = 0; k < 14; k++) {
            float ang = (float)k / 14.0f * SP_TAU + sp_sin(G->global_t * 2 + (float)k) * 0.08f;
            float r0 = 240.0f * (0.34f + fmodf(G->global_t * 2.4f + (float)k * 0.37f, 0.26f));
            float r1 = r0 + 37 + (boost ? 33.0f : 0.0f);
            float ca = sp_cos(ang), sa = sp_sin(ang);
            float al = inten * (0.4f + 0.6f * (float)((k * 37) % 10) / 10.0f);
            sp_line_add(CX + (int)(ca * r0), 140 + (int)(sa * r0), CX + (int)(ca * r1), 140 + (int)(sa * r1),
                        sp_scale(col, (int)(al * 256.0f)));
        }
    }
}

#define MAP_X 175
#define MAP_Y 211
static void draw_map(void)
{
    sp_dim_rect(MAP_X - 3, MAP_Y - 3, 54, 54, 120);
    sp_frame(MAP_X - 4, MAP_Y - 4, 56, 56, sp_th.dim);
    float sc = G->map_scale;
#define MX(wx) (MAP_X + (int)((wx) * sc + G->map_ox))
#define MY(wz) (MAP_Y + 48 - (int)((wz) * sc + G->map_oz))
    for (int i = G->start_idx; i < G->n_node - 10; i++) {
        const node_t *n = &G->node[i];
        if (!(n->fl & GAP))
            sp_px(MX(n->x), MY(n->z), sp_th.accent);
    }
    for (int i = 0; i < G->n_cp; i++) {
        const node_t *n = &G->node[G->cps[i].node];
        if (G->cps[i].fin)
            sp_fill(MX(n->x) - 1, MY(n->z) - 1, 3, 3, C_OPEN);
        else
            sp_fill(MX(n->x) - 1, MY(n->z) - 1, 2, 2, i < G->car.cp_index ? sp_th.dim : sp_th.bright);
    }
    pt_t p;
    sample(G->car.s, &p);
    int x = MX(p.x), y = MY(p.z);
    sp_frame(x - 2, y - 2, 5, 5, sp_th.accent);
    sp_fill(x - 1, y - 1, 3, 3, SP_WHITE);
#undef MX
#undef MY
}

static const char *const MEDAL[6] = { "BRONZE MEDAL", "SILVER MEDAL", "GOLD MEDAL", "ARC MEDAL", "FINISHED", "NOT FINISHED" };

static const char *commas(int32_t v)
{
    return v >= 1000 ? sp_fmt("%d,%03d", (int)(v / 1000), (int)(v % 1000)) : sp_fmt("%d", (int)v);
}

static void draw(void)
{
    if (!G) {
        sp_clear(sp_th.bg);
        sp_text_c(SP_F_M, SP_W / 2, 130, "NO MEMORY", SP_RED);
        return;
    }
    const diff_t *d = G->d;
    cam_basis();
    draw_sky();
    draw_track();
    draw_fx();
    draw_glider();
    draw_sparks();

    /* the head-up display */
    int ms = G->state == ST_FINISH ? G->last_ms : (int)(G->race_t * 1000.0f);
    sp_hud_row("TIME", sp_fmt("%02d.%03d", ms / 1000, ms % 1000),
               "CP", sp_fmt("%d / %d", G->car.cp_index, G->n_cp),
               "CUP", commas(G->cup));
    if (G->over)
        return;
    draw_map();

    sp_dim_rect(14, 224, 96, 42, 120);
    int kmh = (int)(G->car.speed * SPEED_TO_KMH + 0.5f);
    int x = sp_text(SP_F_L, 19, 224, sp_fmt("%d", kmh), SP_WHITE);
    sp_text(SP_F_S, x + 4, 233, "KM/H", SP_MUTED);
    bool boosting = G->car.boosting > 0;
    sp_bar(19, 247, 84, 3, G->car.speed / d->boost_max, boosting ? d->boost : sp_th.accent);
    const char *st = G->state == ST_COUNT ? "READY" : G->state == ST_FINISH ? "FINISHED"
                   : boosting ? "TURBO OVERDRIVE" : G->car.airborne ? "SKY GLIDE"
                   : G->car.drifting ? "AIRBRAKE DRIFT" : "AG CRUISE";
    sp_text(SP_F_S, 19, 254, st, boosting ? d->boost : sp_th.bright);

    if (G->state == ST_COUNT) {
        sp_banner(CX, 50, sp_fmt("%d/3  %s", G->trk + 1, G->def->name), sp_th.bright);
        int g10 = G->def->medal[2] / 10;
        sp_text_c(SP_F_S, CX, 75, sp_fmt("GOLD  %d.%02ds", g10 / 100, g10 % 100), SP_GOLD);
        int num = sp_clampi((int)ceilf(G->count_t * 1.7f), 1, 3);
        sp_text_c(SP_F_N, CX, 92, sp_fmt("%d", num), SP_WHITE);
    } else if (G->go_t > 0)
        sp_text_c(SP_F_L, CX, 94, "GO!", SP_WHITE);
    else if (G->state == ST_RACE && G->split_t > 0)
        sp_banner(CX, 50, G->split, sp_th.bright);

    if (G->state == ST_FINISH && G->fin_t > 0.15f) {
        static const px_t mcol[6] = { RGB(205, 127, 50), RGB(200, 210, 225), SP_GOLD, RGB(0x4f, 0xff, 0xe2), SP_MUTED, SP_RED };
        sp_panel(22, 44, 184, 88, sp_th.accent);
        sp_text_c(SP_F_L, CX + 6, 47, G->medal == 5 ? "TIME UP" : "FINISH!", sp_th.bright);
        sp_text_c(SP_F_N, CX + 4, 66, sp_fmt("%d.%03ds", G->last_ms / 1000, G->last_ms % 1000), SP_WHITE);
        sp_text_c(SP_F_M, CX + 2, 97, MEDAL[G->medal], mcol[G->medal]);
        sp_text_c(SP_F_S, CX, 116, sp_fmt("%s   +%s PTS", G->def->name, commas(G->last_pts)), SP_TEXT);
    }
}

static int32_t score(void) { return G ? G->cup : 0; }
static const char *verdict(void) { return G && G->n_fin < 3 ? "CUP OVER" : "CUP FINISH!"; }

/* the card in the launcher: the ribbon running towards the eye, the glider on it */
static void icon(int cx, int cy, float t)
{
    int hy = cy - 16, by = cy + 46;
    int vx = cx + (int)(sp_sin(t * 0.7f) * 34);
    px_t mc = sp_scale(sp_th.accent, 80);
    for (int i = 0; i < 10; i++) {
        float a0 = (float)i * 0.71f, a1 = (float)(i + 1) * 0.71f;
        sp_line_add(cx - 100 + i * 20, hy - (int)(fabsf(sp_sin(a0 * 2.3f)) * 16 + fabsf(sp_sin(a0 * 5.1f)) * 7),
                    cx - 80 + i * 20, hy - (int)(fabsf(sp_sin(a1 * 2.3f)) * 16 + fabsf(sp_sin(a1 * 5.1f)) * 7), mc);
    }
    sp_fill_add(cx - 100, hy, 200, 1, sp_th.dim);
    int16_t road[8] = { (int16_t)(vx - 3), (int16_t)hy, (int16_t)(vx + 3), (int16_t)hy,
                        (int16_t)(cx + 78), (int16_t)by, (int16_t)(cx - 78), (int16_t)by };
    sp_poly_fill(road, 4, C_DECK1);
    for (int k = 0; k < 7; k++) {
        float p = fmodf((float)k / 7.0f + t * 0.9f, 1.0f);
        p *= p;
        int y = hy + (int)((float)(by - hy) * p);
        int xm = vx + (int)((float)(cx - vx) * p), hw = 3 + (int)(75.0f * p);
        sp_line_add(xm - hw, y, xm + hw, y, sp_scale(sp_th.accent, 60 + (int)(190.0f * p)));
    }
    sp_glow_line(vx - 3, hy, cx - 78, by, sp_th.accent);
    sp_glow_line(vx + 3, hy, cx + 78, by, sp_th.accent);
    /* the glider from behind */
    int gx = cx + (int)(sp_sin(t * 1.3f) * 10), gy = cy + 28 + (int)(sp_sin(t * 6.5f) * 1.5f);
    int16_t g[14] = { (int16_t)gx, (int16_t)(gy - 9), (int16_t)(gx + 7), (int16_t)(gy - 1),
                      (int16_t)(gx + 22), (int16_t)(gy + 3), (int16_t)(gx + 25), (int16_t)(gy - 5),
                      (int16_t)(gx + 22), (int16_t)(gy + 3), (int16_t)(gx - 22), (int16_t)(gy + 3),
                      (int16_t)(gx - 7), (int16_t)(gy - 1) };
    sp_tri(gx, gy - 9, gx + 22, gy + 3, gx - 22, gy + 3, RGB(5, 11, 24));
    sp_glow_poly(g, 7, sp_th.bright);
    sp_line(gx - 22, gy + 3, gx - 25, gy - 5, sp_th.bright);
    sp_fill_add(gx - 8, gy + 4, 5, 2 + (int)(sp_rndf() * 4), sp_th.accent);
    sp_fill_add(gx + 4, gy + 4, 5, 2 + (int)(sp_rndf() * 4), sp_th.accent);
}

#ifdef SP_HOST
/* for the test that plays by itself */
void apexwire_probe(float *v);
void apexwire_probe(float *v)
{
    memset(v, 0, 16 * sizeof *v);
    if (!G)
        return;
    pt_t p, q;
    sample(G->car.s, &p);
    v[0] = G->car.lat; v[1] = G->car.v_lat; v[2] = G->car.speed; v[3] = p.hw; v[4] = p.kappa;
    v[5] = (float)G->state; v[6] = G->car.airborne; v[7] = p.wall; v[8] = (float)G->trk;
    v[9] = (float)G->last_ms; v[10] = p.bank;
    float worst = 0;                        /* the tightest curve in the next second */
    for (float a = -6; a < G->car.speed * 1.0f + 20; a += 12) {
        sample(G->car.s + a, &q);
        float k = fabsf(q.kappa) * (q.wall ? 0.6f : 1.0f);
        if (k > worst) { worst = k; v[13] = q.kappa; }
    }
    v[11] = worst;
    v[12] = G->car.s;
}
#endif

const sp_game_t game_apexwire = {
    .name = "APEXWIRE", .sub = "3D AG RACER",
    .help = { "B OR UP: GAS   A: AIRBRAKE", "A + STEER AT SPEED: DRIFT", "PRESS STICK: BACK TO CP" },
    .unit = "", .decimals = 0,
    .start = start, .update = update, .draw = draw, .score = score,
    .verdict = verdict, .icon = icon,
};
