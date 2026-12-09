/* conquerx.c -- CONQUERX: HEX TERRITORY.
 *
 * A turn game on a hexagon of 58 nodes against the computer. Pick a node of
 * your own, then a target: one step away clones, two steps away jumps; every
 * enemy node next to the target changes sides. The modes are the strength of
 * the AI (casual, smart, master). A run is a series of matches: every win
 * counts, the first match that is not won ends it.
 */
#include "../sp.h"
#include <math.h>
#include <limits.h>
#include <string.h>
#include <stdlib.h>

#define RADIUS 4
#define NC     58                       /* 61 hexes minus 3 holes */
#define HEXR   12.5f
#define BCX    120
#define BCY    144
#define MAXMV  420                      /* 58 clones + 29 * 12 jumps at most */
#define MAXSP  64
#define MAXBOLT 8
#define NMOTE  26

#define C_AI     RGB(255, 136, 34)
#define C_AI_BR  RGB(255, 224, 179)
#define C_CLONE  RGB(56, 255, 140)
#define C_JUMP   RGB(255, 225, 77)

enum { ST_PLAYER, ST_AI, ST_WON, ST_END };

typedef struct {
    int8_t q, r;
    uint8_t owner;                      /* 0 empty, 1 player, 2 AI */
    uint8_t n1n, n2n;
    uint8_t n1[6], n2[12];
    int16_t x, y;
    float flash, scale;
} cell_t;

typedef struct { uint8_t from, to, jump; int16_t s; } move_t;
typedef struct { float x, y, vx, vy, life; px_t col; uint8_t size; } spark_t;
typedef struct { int16_t x1, y1, x2, y2; float life, max; px_t col; uint8_t jag; } bolt_t;
typedef struct { float x, y, vx, vy, ph; uint8_t r; } mote_t;

static cell_t *cells;
static move_t *mv;
static spark_t *sparks;
static mote_t *motes;
static bolt_t bolts[MAXBOLT];
static int8_t cmap[2 * RADIUS + 1][2 * RADIUS + 1];

static int state, level, wins, matchno, result;     /* result: 0 lost, 1 draw */
static int cur, sel;
static int cnt_p, cnt_a;
static float gtime, timer, intro, shake, flash_a;
static px_t flash_col;
static int jagmul, boltrate;
/* the AI's thinking, spread over frames */
static int ai_phase, ai_n, ai_i, ai_alpha, ai_best;

/* ---- board ------------------------------------------------------------------ */
static int cell_at(int q, int r)
{
    if (q < -RADIUS || q > RADIUS || r < -RADIUS || r > RADIUS)
        return -1;
    return cmap[q + RADIUS][r + RADIUS];
}

static int hex_dist(const cell_t *a, const cell_t *b)
{
    int dq = a->q - b->q, dr = a->r - b->r;
    return (abs(dq) + abs(dq + dr) + abs(dr)) / 2;
}

static void set_owner(int q, int r, int o)
{
    int i = cell_at(q, r);
    if (i >= 0)
        cells[i].owner = (uint8_t)o;
}

static void build_board(void)
{
    int n = 0;
    memset(cmap, -1, sizeof cmap);
    for (int q = -RADIUS; q <= RADIUS; q++) {
        int r1 = -RADIUS > -q - RADIUS ? -RADIUS : -q - RADIUS;
        int r2 = RADIUS < -q + RADIUS ? RADIUS : -q + RADIUS;
        for (int r = r1; r <= r2; r++) {
            if ((q == 0 && r == -1) || (q == -1 && r == 1) || (q == 1 && r == 0))
                continue;               /* three dead holes near the centre */
            cell_t *c = &cells[n];
            memset(c, 0, sizeof *c);
            c->q = (int8_t)q;
            c->r = (int8_t)r;
            c->scale = 1;
            c->x = (int16_t)lroundf((float)BCX + HEXR * 1.5f * (float)q);
            c->y = (int16_t)lroundf((float)BCY + HEXR * 1.7320508f * ((float)r + (float)q * 0.5f));
            cmap[q + RADIUS][r + RADIUS] = (int8_t)n;
            n++;
        }
    }
    for (int i = 0; i < NC; i++) {
        cell_t *c = &cells[i];
        for (int j = 0; j < NC; j++) {
            if (j == i)
                continue;
            int d = hex_dist(c, &cells[j]);
            if (d == 1 && c->n1n < 6) c->n1[c->n1n++] = (uint8_t)j;
            else if (d == 2 && c->n2n < 12) c->n2[c->n2n++] = (uint8_t)j;
        }
    }
    set_owner(0, RADIUS, 1); set_owner(-RADIUS, 0, 1); set_owner(RADIUS, -RADIUS, 1);
    set_owner(0, -RADIUS, 2); set_owner(RADIUS, 0, 2); set_owner(-RADIUS, RADIUS, 2);
    sel = -1;
    cur = cell_at(0, RADIUS);
    cnt_p = cnt_a = 3;
}

static void count_pieces(int *p, int *a, int *e)
{
    *p = *a = *e = 0;
    for (int i = 0; i < NC; i++) {
        if (cells[i].owner == 1) (*p)++;
        else if (cells[i].owner == 2) (*a)++;
        else (*e)++;
    }
    cnt_p = *p;
    cnt_a = *a;
}

/* The cursor's step on the hex grid. Up and down stay in the column (and
 * hop over a hole); left and right zigzag between two half rows, so a way
 * there and back ends where it began. */
static int nav(int idx, uint32_t dir)
{
    int q = cells[idx].q, r = cells[idx].r, i;
    if (dir == SP_UP || dir == SP_DOWN) {
        int d = dir == SP_UP ? -1 : 1;
        for (int k = 1; k <= 2; k++)
            if ((i = cell_at(q, r + d * k)) >= 0)
                return i;
        return idx;
    }
    int dq = dir == SP_LEFT ? -1 : 1;
    int row2 = 2 * r + q;               /* twice the screen row */
    int pref = (q & 1) ? row2 + 1 : row2 - 1;
    int alt = 2 * row2 - pref;
    int nq = q + dq;
    if ((i = cell_at(nq, (pref - nq) / 2)) >= 0) return i;
    if ((i = cell_at(nq, (alt - nq) / 2)) >= 0) return i;
    nq = q + 2 * dq;
    if ((i = cell_at(nq, (row2 - nq) / 2)) >= 0) return i;
    return idx;
}

/* ---- moves and the AI (as in the original) ---------------------------------- */
static bool has_moves(int player)
{
    for (int i = 0; i < NC; i++) {
        const cell_t *c = &cells[i];
        if (c->owner != player)
            continue;
        for (int k = 0; k < c->n1n; k++)
            if (cells[c->n1[k]].owner == 0) return true;
        for (int k = 0; k < c->n2n; k++)
            if (cells[c->n2[k]].owner == 0) return true;
    }
    return false;
}

static int conv_count(const uint8_t *b, int to, int opp)
{
    const cell_t *c = &cells[to];
    int n = 0;
    for (int k = 0; k < c->n1n; k++)
        if (b[c->n1[k]] == opp) n++;
    return n;
}

/* all moves of the AI with the board's value after each (10 per node, AI minus player) */
static int gen_ai_moves(const uint8_t *b)
{
    uint8_t seen[NC];
    int n = 0, base = 0;
    memset(seen, 0, sizeof seen);
    for (int i = 0; i < NC; i++)
        base += b[i] == 2 ? 10 : b[i] == 1 ? -10 : 0;
    for (int i = 0; i < NC; i++) {
        if (b[i] != 2)
            continue;
        const cell_t *c = &cells[i];
        for (int k = 0; k < c->n1n; k++) {
            int t = c->n1[k];
            if (b[t] == 0 && !seen[t] && n < MAXMV) {
                seen[t] = 1;
                mv[n++] = (move_t){ (uint8_t)i, (uint8_t)t, 0, (int16_t)(base + 10 + 20 * conv_count(b, t, 1)) };
            }
        }
        for (int k = 0; k < c->n2n; k++) {
            int t = c->n2[k];
            if (b[t] == 0 && n < MAXMV)
                mv[n++] = (move_t){ (uint8_t)i, (uint8_t)t, 1, (int16_t)(base + 20 * conv_count(b, t, 1)) };
        }
    }
    return n;
}

static void sort_moves(int n)           /* stable, best first */
{
    for (int i = 1; i < n; i++) {
        move_t m = mv[i];
        int j = i;
        while (j > 0 && mv[j - 1].s < m.s) {
            mv[j] = mv[j - 1];
            j--;
        }
        mv[j] = m;
    }
}

/* the player's best answer to candidate m: the lowest value he can reach */
static int worst_reply(const move_t *m, int alpha)
{
    uint8_t b[NC];
    for (int i = 0; i < NC; i++)
        b[i] = cells[i].owner;
    if (m->jump) b[m->from] = 0;
    b[m->to] = 2;
    const cell_t *tc = &cells[m->to];
    for (int k = 0; k < tc->n1n; k++)
        if (b[tc->n1[k]] == 1) b[tc->n1[k]] = 2;

    int worst = INT_MAX;
    bool any = false;
    for (int i = 0; i < NC; i++) {
        if (b[i] != 1)
            continue;
        const cell_t *c = &cells[i];
        for (int k = 0; k < c->n1n + c->n2n; k++) {
            bool jump = k >= c->n1n;
            int t = jump ? c->n2[k - c->n1n] : c->n1[k];
            if (b[t] != 0)
                continue;
            any = true;
            int val = m->s - (jump ? 0 : 10) - 20 * conv_count(b, t, 2);
            if (val < worst) worst = val;
            if (worst <= alpha)
                return worst;           /* alpha-beta cutoff */
        }
    }
    return any ? worst : m->s + 200;
}

/* One frame of thinking; true when ai_best is the move (-1: none). */
static bool ai_think(void)
{
    if (ai_phase == 0) {
        uint8_t b[NC];
        for (int i = 0; i < NC; i++)
            b[i] = cells[i].owner;
        ai_n = gen_ai_moves(b);
        ai_best = -1;
        if (ai_n == 0) {
            ai_phase = 2;
        } else if (level == 1) {        /* casual: one of the four greediest */
            sort_moves(ai_n);
            ai_best = sp_rnd(ai_n < 4 ? ai_n : 4);
            ai_phase = 2;
        } else if (level == 2) {        /* smart greedy: prefers clones */
            float bestv = -1e9f;
            for (int i = 0; i < ai_n; i++) {
                float v = (float)mv[i].s + (mv[i].jump ? -2.0f : 2.0f) + sp_rndf() * 1.5f;
                if (v > bestv) { bestv = v; ai_best = i; }
            }
            ai_phase = 2;
        } else {                        /* master: two plies, the best 26 */
            sort_moves(ai_n);
            if (ai_n > 26) ai_n = 26;
            ai_best = 0;
            ai_alpha = INT_MIN;
            ai_i = 0;
            ai_phase = 1;
        }
        return false;
    }
    if (ai_phase == 1) {
        for (int k = 0; k < 4 && ai_i < ai_n; k++, ai_i++) {
            int w = worst_reply(&mv[ai_i], ai_alpha);
            if (w > ai_alpha) { ai_alpha = w; ai_best = ai_i; }
        }
        if (ai_i >= ai_n)
            ai_phase = 2;
        return false;
    }
    return true;
}

/* ---- effects ---------------------------------------------------------------- */
static void spawn_sparks(int x, int y, px_t col, int count, float speed)
{
    for (int i = 0; i < MAXSP && count > 0; i++) {
        spark_t *s = &sparks[i];
        if (s->life > 0)
            continue;
        float a = sp_rndf() * SP_TAU, v = speed * (0.3f + sp_rndf() * 0.85f);
        s->x = (float)x; s->y = (float)y;
        s->vx = sp_cos(a) * v; s->vy = sp_sin(a) * v;
        s->life = 0.24f + sp_rndf() * 0.34f;
        s->col = col;
        s->size = (uint8_t)(1 + sp_rnd(2));
        count--;
    }
}

static void add_bolt(const cell_t *a, const cell_t *b, px_t col, float life, int jag)
{
    int best = 0;
    for (int i = 0; i < MAXBOLT; i++) {
        if (bolts[i].life <= 0) { best = i; break; }
        if (bolts[i].life < bolts[best].life) best = i;
    }
    bolts[best] = (bolt_t){ a->x, a->y, b->x, b->y, life, life, col, (uint8_t)jag };
}

static void finish_match(void)
{
    int p, a, e;
    count_pieces(&p, &a, &e);
    sel = -1;
    if (p > a) {
        wins++;
        state = ST_WON;
        timer = 2.8f;
        static const uint16_t f[4] = { 440, 554, 659, 880 };
        for (int i = 0; i < 4; i++)
            sp_sweep(f[i], f[i] + f[i] / 25, 80);
    } else {
        result = p == a;
        state = ST_END;
        timer = 1.8f;
        sp_sweep(240, 52, 550);
    }
}

static void check_end_or_advance(int just)
{
    int next = just == 1 ? 2 : 1;
    bool nm = has_moves(next), cm = has_moves(just);
    int p, a, e;
    count_pieces(&p, &a, &e);
    if (e == 0 || p == 0 || a == 0 || (!nm && !cm)) {
        finish_match();
        return;
    }
    if (!nm) {                          /* the other side is stuck: the rest falls to the mover */
        for (int i = 0; i < NC; i++)
            if (cells[i].owner == 0) {
                cells[i].owner = (uint8_t)just;
                cells[i].flash = 0.8f;
            }
        finish_match();
        return;
    }
    if (next == 2) {
        state = ST_AI;
        timer = 0.52f;
        ai_phase = 0;
    } else {
        state = ST_PLAYER;
    }
}

static void execute_move(int from, int to, bool jump, int player)
{
    int opp = player == 1 ? 2 : 1;
    cell_t *fc = &cells[from], *tc = &cells[to];
    px_t col = player == 1 ? sp_th.accent : C_AI;

    if (jump) fc->owner = 0;
    tc->owner = (uint8_t)player;
    tc->flash = 1.0f;
    tc->scale = 0.25f;
    add_bolt(fc, tc, col, 0.32f, 5 * jagmul / 2);
    spawn_sparks(tc->x, tc->y, col, 8, 84);

    int conv = 0;
    for (int k = 0; k < tc->n1n; k++) {
        cell_t *nb = &cells[tc->n1[k]];
        if (nb->owner != opp)
            continue;
        nb->owner = (uint8_t)player;
        nb->flash = 1.0f;
        nb->scale = 0.4f;
        add_bolt(tc, nb, col, 0.38f, 3 * jagmul);
        spawn_sparks(nb->x, nb->y, col, 6, 73);
        conv++;
    }
    if (conv >= 2) {
        float s = (4.0f + (float)conv * 1.8f) * 0.55f;
        if (s > shake) shake = s;
        if (flash_a < 0.14f) flash_a = 0.14f;
        flash_col = col;
    }
    if (jump) sp_sweep(320, 760, 110);
    else sp_sweep(440, 640, 110);
    for (int i = 0; i < conv && i < 4; i++)
        sp_sweep((unsigned)(560 + i * 110), (unsigned)(260 + i * 60), 45);
    check_end_or_advance(player);
}

/* ---- the frame's calls ------------------------------------------------------ */
static void start(int mode)
{
    level = mode + 1;
    jagmul = mode == SP_NORMAL ? 2 : mode == SP_FAST ? 3 : 4;
    boltrate = mode == SP_NORMAL ? 13 : mode == SP_FAST ? 18 : 24;
    cells = sp_alloc(NC * sizeof(cell_t));
    mv = sp_alloc(MAXMV * sizeof(move_t));
    sparks = sp_alloc(MAXSP * sizeof(spark_t));
    motes = sp_alloc(NMOTE * sizeof(mote_t));
    memset(bolts, 0, sizeof bolts);
    wins = 0;
    matchno = 1;
    result = 0;
    gtime = 0;
    shake = flash_a = 0;
    state = ST_PLAYER;
    intro = 1.6f;
    if (!cells || !mv || !sparks || !motes)
        return;
    for (int i = 0; i < NMOTE; i++) {
        mote_t *m = &motes[i];
        m->x = sp_rndf(); m->y = sp_rndf();
        m->vx = (sp_rndf() - 0.5f) * 0.018f;
        m->vy = -0.006f - sp_rndf() * 0.016f;
        m->r = (uint8_t)(1 + sp_rnd(2));
        m->ph = sp_rndf() * SP_TAU;
    }
    build_board();
    sp_sweep(480, 620, 60);
}

static bool update(const sp_in_t *in, float dt)
{
    if (!cells || !mv || !sparks || !motes)
        return false;
    gtime += dt;
    if (intro > 0) intro -= dt;
    if (shake > 0) { shake -= dt * 28 * 0.55f; if (shake < 0) shake = 0; }
    if (flash_a > 0) { flash_a -= dt * 1.9f; if (flash_a < 0) flash_a = 0; }

    for (int i = 0; i < NMOTE; i++) {
        mote_t *m = &motes[i];
        m->x += m->vx * dt; m->y += m->vy * dt;
        if (m->y < -0.02f) { m->y = 1.02f; m->x = sp_rndf(); }
        if (m->x < -0.02f) m->x = 1.02f; else if (m->x > 1.02f) m->x = -0.02f;
    }
    for (int i = 0; i < NC; i++) {
        cell_t *c = &cells[i];
        if (c->flash > 0) { c->flash -= dt * 2.2f; if (c->flash < 0) c->flash = 0; }
        if (c->scale < 1) { c->scale += dt * 4.5f; if (c->scale > 1) c->scale = 1; }
    }
    for (int i = 0; i < MAXBOLT; i++)
        if (bolts[i].life > 0) bolts[i].life -= dt;
    float fr = 1.0f - 0.07f * dt * 60.0f;       /* 0.93 per 1/60 s */
    if (fr < 0) fr = 0;
    for (int i = 0; i < MAXSP; i++) {
        spark_t *s = &sparks[i];
        if (s->life <= 0)
            continue;
        s->x += s->vx * dt; s->y += s->vy * dt;
        s->vx *= fr; s->vy *= fr;
        s->life -= dt;
    }

    switch (state) {
    case ST_PLAYER: {
        static const uint32_t dirs[4] = { SP_UP, SP_DOWN, SP_LEFT, SP_RIGHT };
        for (int k = 0; k < 4; k++)
            if (in->repeat & dirs[k]) {
                int n = nav(cur, dirs[k]);
                if (n != cur) { cur = n; sp_sfx_ui(); }
                intro = 0;
            }
        if (in->pressed & SP_A) {
            if (sel >= 0) sp_sweep(620, 480, 40);
            sel = -1;
            intro = 0;
        }
        if (in->pressed & (SP_B | SP_C)) {
            cell_t *c = &cells[cur];
            intro = 0;
            if (c->owner == 1) {
                sel = sel == cur ? -1 : cur;
                sp_sweep(480, 620, 60);
            } else if (sel >= 0 && c->owner == 0) {
                int d = hex_dist(&cells[sel], c);
                if (d == 1 || d == 2) {
                    int from = sel;
                    sel = -1;
                    execute_move(from, cur, d == 2, 1);
                } else {
                    sp_tone(150, 50);
                }
            } else {
                sp_tone(150, 50);
            }
        }
        break;
    }
    case ST_AI:
        timer -= dt;
        if (ai_think() && timer <= 0) {
            if (ai_best >= 0)
                execute_move(mv[ai_best].from, mv[ai_best].to, mv[ai_best].jump, 2);
            else
                check_end_or_advance(2);
        }
        break;
    case ST_WON:
        timer -= dt;
        if (timer <= 0) {
            matchno++;
            build_board();
            memset(bolts, 0, sizeof bolts);
            state = ST_PLAYER;
            intro = 1.6f;
            sp_sweep(480, 620, 60);
        }
        break;
    default:
        timer -= dt;
        if (timer <= 0)
            return false;
        break;
    }
    return true;
}

static const float HX[6] = { 1.0f, 0.5f, -0.5f, -1.0f, -0.5f, 0.5f };
static const float HY[6] = { 0.0f, 0.8660254f, 0.8660254f, 0.0f, -0.8660254f, -0.8660254f };

static void hex_pts(int16_t *xy, int x, int y, float r)
{
    for (int i = 0; i < 6; i++) {
        xy[2 * i] = (int16_t)(x + (int)lroundf(HX[i] * r));
        xy[2 * i + 1] = (int16_t)(y + (int)lroundf(HY[i] * r));
    }
}

static void pill(int y, const char *s, px_t c)
{
    int w = sp_text_w(SP_F_S, s) + 24;
    sp_box(SP_W / 2 - w / 2 - 2, y, w, 17, c);
    sp_text_c(SP_F_S, SP_W / 2 + 1, y + 4, s, SP_TEXT);
}

static void draw(void)
{
    int16_t xy[12];
    sp_backdrop(0);
    if (!cells || !mv || !sparks || !motes) {
        sp_text_c(SP_F_M, SP_W / 2, 130, "OUT OF MEMORY", SP_RED);
        return;
    }
    for (int i = 0; i < NMOTE; i++) {
        const mote_t *m = &motes[i];
        float tw = 0.3f + 0.7f * fabsf(sp_sin(gtime * 2 + m->ph));
        px_t c = sp_scale(sp_th.bright, (int)(tw * 77));
        int x = (int)(m->x * SP_W), y = (int)(m->y * SP_H);
        if (m->r > 1) sp_fill_add(x, y, 2, 2, c);
        else sp_px_add(x, y, c);
    }

    int sx = 0, sy = 0;
    if (shake > 0.2f) {
        sx = (int)lroundf((sp_rndf() - 0.5f) * shake);
        sy = (int)lroundf((sp_rndf() - 0.5f) * shake);
    }
    const cell_t *sc = sel >= 0 ? &cells[sel] : NULL;
    px_t tile0 = sp_mix(sp_th.bg, RGB(5, 10, 22), 200);
    px_t tile1 = sp_scale(sp_th.accent, 58), tile2 = RGB(42, 20, 10);
    px_t edge0 = RGB(46, 64, 90);

    /* tiles */
    for (int i = 0; i < NC; i++) {
        const cell_t *c = &cells[i];
        int x = c->x + sx, y = c->y + sy;
        int d = sc && c->owner == 0 ? hex_dist(sc, c) : 0;
        bool hover = i == cur && state == ST_PLAYER;
        px_t fill, edge;
        if (d == 1) { fill = sp_scale(C_CLONE, hover ? 92 : 41); edge = C_CLONE; }
        else if (d == 2) { fill = sp_scale(C_JUMP, hover ? 87 : 36); edge = C_JUMP; }
        else if (c->owner == 1) { fill = tile1; edge = sp_th.accent; }
        else if (c->owner == 2) { fill = tile2; edge = C_AI; }
        else { fill = tile0; edge = edge0; }
        if (c->flash > 0.02f)
            fill = sp_mix(fill, c->owner == 1 ? sp_th.bright : RGB(255, 208, 160), (int)(c->flash * 123));
        hex_pts(xy, x, y, HEXR * 0.93f);
        sp_poly_fill(xy, 6, fill);
        if (i == sel) {
            sp_glow_poly(xy, 6, SP_WHITE);
        } else if (d == 1 || d == 2) {
            sp_poly(xy, 6, edge);
            hex_pts(xy, x, y, HEXR * 0.93f - 1.0f);
            sp_poly_add(xy, 6, sp_scale(edge, 110));
        } else {
            sp_poly(xy, 6, edge);
        }
    }
    /* pieces */
    for (int i = 0; i < NC; i++) {
        const cell_t *c = &cells[i];
        if (c->owner == 0)
            continue;
        int x = c->x + sx, y = c->y + sy;
        bool isp = c->owner == 1, issel = i == sel;
        px_t pc = isp ? sp_th.accent : C_AI, pb = isp ? sp_th.bright : C_AI_BR;
        float pr = HEXR * 0.56f * c->scale * (issel ? 1.06f + sp_sin(gtime * 10) * 0.06f : 1.0f);
        sp_disc_add(x, y, (int)(pr * 1.45f + 0.5f), sp_scale(pc, issel ? 108 : 61));
        hex_pts(xy, x, y, pr);
        sp_poly_fill(xy, 6, pc);
        sp_poly(xy, 6, issel ? SP_WHITE : pb);
        int cr = (int)(pr * 0.38f + 0.5f);
        if (cr > 0) sp_disc(x, y, cr, SP_WHITE);
        else sp_px(x, y, SP_WHITE);
    }
    /* cursor: the corners of a slightly larger hexagon */
    if (state == ST_PLAYER) {
        const cell_t *c = &cells[cur];
        float pr = HEXR * 1.06f + sp_sin(gtime * 7) * 0.9f;
        hex_pts(xy, c->x + sx, c->y + sy, pr);
        for (int k = 0; k < 6; k++) {
            int x0 = xy[2 * k], y0 = xy[2 * k + 1];
            int x1 = xy[2 * ((k + 1) % 6)], y1 = xy[2 * ((k + 1) % 6) + 1];
            int ax = x0 + (x1 - x0) * 3 / 10, ay = y0 + (y1 - y0) * 3 / 10;
            int bx = x1 + (x0 - x1) * 3 / 10, by = y1 + (y0 - y1) * 3 / 10;
            sp_glow_line(x0, y0, ax, ay, SP_WHITE);
            sp_glow_line(x1, y1, bx, by, SP_WHITE);
        }
    }
    /* lightning */
    uint32_t tick = (uint32_t)(gtime * (float)boltrate);
    for (int i = 0; i < MAXBOLT; i++) {
        const bolt_t *b = &bolts[i];
        if (b->life <= 0)
            continue;
        int a = (int)(b->life / b->max * 256);
        px_t c = sp_scale(sp_mix(b->col, SP_WHITE, 110), a);
        sp_bolt(b->x1 + sx, b->y1 + sy, b->x2 + sx, b->y2 + sy, b->jag,
                tick + (uint32_t)(b->life * 40) + (uint32_t)i * 31u, c);
    }
    for (int i = 0; i < MAXSP; i++) {
        const spark_t *s = &sparks[i];
        if (s->life <= 0)
            continue;
        int a = (int)(s->life / 0.58f * 256);
        px_t c = sp_scale(s->col, a > 256 ? 256 : a);
        if (s->size > 1) sp_fill_add((int)s->x + sx, (int)s->y + sy, 2, 2, c);
        else sp_px_add((int)s->x + sx, (int)s->y + sy, c);
    }
    if (flash_a > 0.01f)
        sp_fill_add(0, 0, SP_W, SP_H, sp_scale(flash_col, (int)(flash_a * 256)));

    /* HUD */
    char v1[8], v2[8];              /* sp_fmt has a single buffer */
    strcpy(v1, sp_fmt("%d", cnt_p));
    strcpy(v2, sp_fmt("%d", cnt_a));
    sp_hud_row("YOU", v1, "AI", v2, "WINS", sp_fmt("%d", wins));

    if (state == ST_PLAYER)
        pill(248, sel >= 0 ? "GREEN = CLONE - GOLD = JUMP" : "YOUR TURN - SELECT NODE", sp_th.accent);
    else if (state == ST_AI)
        pill(248, "AI THINKING...", C_AI);
    /* who holds how much */
    {
        int w = 140, x = (SP_W - w) / 2, tot = cnt_p + cnt_a;
        int f = tot > 0 ? (w * cnt_p + tot / 2) / tot : w / 2;
        sp_fill(x, 270, f, 3, sp_th.accent);
        sp_fill(x + f, 270, w - f, 3, C_AI);
        sp_fill_add(x, 269, w, 1, sp_scale(sp_th.accent, 50));
        sp_fill(x + f, 268, 1, 7, SP_WHITE);
    }

    if (state == ST_WON) {
        sp_banner(SP_W / 2, 122, "GRID CAPTURED!", SP_GREEN);
        sp_banner(SP_W / 2, 147, sp_fmt("VICTORY %d : %d", cnt_p, cnt_a), SP_TEXT);
    } else if (state == ST_END) {
        sp_banner(SP_W / 2, 122, result ? "STALEMATE" : "GRID LOST", result ? SP_GOLD : SP_RED);
        sp_banner(SP_W / 2, 147, sp_fmt("%d : %d", cnt_p, cnt_a), SP_TEXT);
    } else if (intro > 0) {
        sp_banner(SP_W / 2, 122, sp_fmt("MATCH %d", matchno), sp_th.bright);
        sp_banner(SP_W / 2, 147, level == 1 ? "CASUAL AI" : level == 2 ? "SMART AI" : "MASTER AI", C_AI);
    }
}

static int32_t score(void) { return wins; }

static const char *verdict(void) { return result ? "STALEMATE" : "GRID LOST"; }

/* a small board of 19 nodes that changes hands */
static void icon(int cx, int cy, float t)
{
    int16_t xy[12];
    int bx = 0, by = 0, ax = 0, ay = 0;
    bool hb = false, ha = false;
    for (int q = -2; q <= 2; q++) {
        int r1 = -2 > -q - 2 ? -2 : -q - 2, r2 = 2 < -q + 2 ? 2 : -q + 2;
        for (int r = r1; r <= r2; r++) {
            int x = cx + (int)lroundf(13.5f * (float)q);
            int y = cy + (int)lroundf(15.6f * ((float)r + (float)q * 0.5f));
            float v = sp_sin(t * 0.9f + (float)q * 1.1f + (float)r * 0.6f);
            hex_pts(xy, x, y, 8.0f);
            if (v > 0.35f) {
                sp_poly(xy, 6, sp_th.accent);
                sp_glow_dot(x, y, 3, sp_th.accent);
                sp_px(x, y, SP_WHITE);
                if (!hb || v < 0.5f) { bx = x; by = y; hb = true; }
            } else if (v < -0.35f) {
                sp_poly(xy, 6, C_AI);
                sp_glow_dot(x, y, 3, C_AI);
                sp_px(x, y, SP_WHITE);
                if (!ha || v > -0.5f) { ax = x; ay = y; ha = true; }
            } else {
                sp_poly(xy, 6, sp_th.dim);
            }
        }
    }
    if (hb && ha && sp_sin(t * 5.0f) > 0.2f)
        sp_bolt(bx, by, ax, ay, 4, (uint32_t)(t * 14), sp_th.bright);
}

const sp_game_t game_conquerx = {
    .name = "CONQUERX", .sub = "HEX TERRITORY",
    .help = { "STICK: CURSOR  A: CANCEL", "B: PICK NODE, THEN TARGET", "1 HEX CLONES, 2 HEXES JUMP" },
    .unit = " WINS", .decimals = 0,
    .start = start, .update = update, .draw = draw, .score = score,
    .verdict = verdict, .icon = icon,
};

#ifdef SP_HOST
/* for the test that plays by itself */
int conquerx_dbg(int what, int a, int b);
int conquerx_dbg(int what, int a, int b)
{
    switch (what) {
    case 0: return state;
    case 1: return cur;
    case 2: return sel;
    case 3: return cells[a].owner;
    case 4: return hex_dist(&cells[a], &cells[b]);
    case 5: return nav(a, (uint32_t)b);
    case 6: return wins;
    default: return 0;
    }
}
#endif
