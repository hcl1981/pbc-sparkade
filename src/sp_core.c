/* sp_core.c -- the frame around the games: start picture, launcher, the
 * choice of mode, game over, best scores. */
#include <stdio.h>
#include <string.h>
#include "sp.h"

void sp_seed(uint32_t s);

enum { S_BOOT, S_LAUNCHER, S_PLAY, S_OVER };
static int state;
static float t_state;                       /* seconds in this state */
static float t_all;

static int game, mode;                      /* chosen in the launcher */
static const sp_game_t *g;
static sp_in_t in;
static uint32_t before;
static float rep_t;
static float leave_t;                       /* A and B held, in a game */

static int32_t last_score;
static bool new_best;

/* ---- best scores ------------------------------------------------------------ */
#define MAX_GAMES 24
static struct {
    uint32_t magic;
    int32_t best[MAX_GAMES][3];
    uint8_t game, mode, pad[2];
} save;
#define SAVE_MAGIC 0x314B5053u              /* "SPK1" */

static void save_load(void)
{
    if (!plat_load(&save, sizeof save) || save.magic != SAVE_MAGIC) {
        memset(&save, 0, sizeof save);
        save.magic = SAVE_MAGIC;
    }
    if (save.game >= sp_game_count) save.game = 0;
    if (save.mode > 2) save.mode = 0;
}

/* ---- memory for the game ---------------------------------------------------- */
static uint8_t arena[96 * 1024] __attribute__((aligned(8)));
static size_t arena_used;

void *sp_alloc(size_t bytes)
{
    bytes = (bytes + 7u) & ~(size_t)7u;
    if (bytes > sizeof arena - arena_used)
        return NULL;
    void *p = arena + arena_used;
    arena_used += bytes;
    memset(p, 0, bytes);
    return p;
}

/* ---- modes ------------------------------------------------------------------ */
static const char *const mode_name[3] = { "NORMAL", "FAST", "EXTREME" };

static void set_theme(int m)
{
    static const uint8_t col[3][4][3] = {
        /* accent            bright             bg                 bg2 */
        { { 34, 184, 255 },  { 166, 236, 255 }, { 3, 6, 14 },      { 8, 22, 46 } },
        { { 255, 42, 70 },   { 255, 176, 188 }, { 8, 2, 5 },       { 36, 8, 18 } },
        { { 182, 61, 255 },  { 236, 194, 255 }, { 6, 2, 11 },      { 26, 8, 46 } },
    };
    const uint8_t (*c)[3] = col[m];
    sp_th.accent = RGB(c[0][0], c[0][1], c[0][2]);
    sp_th.bright = RGB(c[1][0], c[1][1], c[1][2]);
    sp_th.bg     = RGB(c[2][0], c[2][1], c[2][2]);
    sp_th.bg2    = RGB(c[3][0], c[3][1], c[3][2]);
    sp_th.dim    = sp_scale(sp_th.accent, 86);
    sp_th.faint  = sp_scale(sp_th.accent, 22);
}

/* 1250 -> "1,250"; with decimals 2: 1234 -> "12.34" */
static const char *number(int32_t v, int decimals)
{
    static char out[24];
    char digits[16];
    int32_t whole = v, frac = 0, div = 1;
    for (int i = 0; i < decimals; i++) div *= 10;
    if (decimals) { whole = v / div; frac = v % div; if (frac < 0) frac = -frac; }
    int n = snprintf(digits, sizeof digits, "%ld", (long)(whole < 0 ? -whole : whole));
    int o = 0;
    if (v < 0) out[o++] = '-';
    for (int i = 0; i < n; i++) {
        out[o++] = digits[i];
        if ((n - 1 - i) % 3 == 0 && i != n - 1)
            out[o++] = ',';
    }
    if (decimals)
        o += snprintf(out + o, sizeof out - (size_t)o, ".%0*ld", decimals, (long)frac);
    out[o] = 0;
    return out;
}

/* ---- going from one state to the next --------------------------------------- */
static void go(int s)
{
    state = s;
    t_state = 0;
}

static void start_game(void)
{
    g = sp_games[game];
    set_theme(mode);
    arena_used = 0;
    sp_snd_flush();
    sp_seed(plat_ms() * 2654435761u + (uint32_t)game);
    leave_t = 0;
    g->start(mode);
    go(S_PLAY);
}

static void game_over(void)
{
    last_score = g->score ? g->score() : 0;
    new_best = last_score > save.best[game][mode];
    if (new_best)
        save.best[game][mode] = last_score;
    if (new_best || save.game != game || save.mode != mode) {
        save.game = (uint8_t)game;
        save.mode = (uint8_t)mode;
        plat_save(&save, sizeof save);
    }
    go(S_OVER);
}

/* ---- once per frame --------------------------------------------------------- */
void sp_init(void)
{
    save_load();
    game = save.game;
    mode = save.mode;
    set_theme(mode);
    go(S_BOOT);
}

static void read_buttons(uint32_t b, float dt)
{
    in.held = b;
    in.pressed = b & ~before;
    in.released = ~b & before;
    before = b;
    in.dx = (b & SP_RIGHT ? 1 : 0) - (b & SP_LEFT ? 1 : 0);
    in.dy = (b & SP_DOWN ? 1 : 0) - (b & SP_UP ? 1 : 0);
    const uint32_t dirs = SP_UP | SP_DOWN | SP_LEFT | SP_RIGHT;
    in.repeat = in.pressed & dirs;
    if (in.pressed & dirs)
        rep_t = 0.25f;
    else if (b & dirs) {
        rep_t -= dt;
        if (rep_t <= 0) {
            rep_t = 0.11f;
            in.repeat = b & dirs;
        }
    }
}

void sp_tick(uint32_t buttons, float dt)
{
    if (dt < 0.012f) dt = 0.012f;
    if (dt > 0.05f) dt = 0.05f;
    read_buttons(buttons, dt);
    t_state += dt;
    t_all += dt;

    switch (state) {
    case S_BOOT:
        if (t_state > 0.4f && (in.pressed & (SP_B | SP_A | SP_C))) {
            sp_sfx_pick();
            go(S_LAUNCHER);
        }
        break;

    case S_LAUNCHER:
        if (in.repeat & SP_RIGHT) { game = (game + 1) % sp_game_count; sp_sfx_ui(); t_state = 0; }
        if (in.repeat & SP_LEFT)  { game = (game + sp_game_count - 1) % sp_game_count; sp_sfx_ui(); t_state = 0; }
        if (in.repeat & SP_DOWN)  { mode = (mode + 1) % 3; set_theme(mode); sp_sfx_ui(); }
        if (in.repeat & SP_UP)    { mode = (mode + 2) % 3; set_theme(mode); sp_sfx_ui(); }
        if (in.pressed & SP_A)    { mode = (mode + 1) % 3; set_theme(mode); sp_sfx_ui(); }
        if (in.pressed & (SP_B | SP_C)) {
            sp_sfx_pick();
            start_game();
        }
        break;

    case S_PLAY:
        /* A and B together for a second: back to the launcher */
        if ((in.held & (SP_A | SP_B)) == (SP_A | SP_B)) {
            leave_t += dt;
            if (leave_t > 1.0f) {
                sp_snd_flush();
                sp_sfx_ui();
                go(S_LAUNCHER);
                break;
            }
        } else
            leave_t = 0;
        if (!g->update(&in, dt))
            game_over();
        break;

    case S_OVER:
        if (t_state > 0.7f) {
            if (in.pressed & (SP_B | SP_C))
                start_game();
            else if (in.pressed & SP_A) {
                sp_sfx_ui();
                go(S_LAUNCHER);
            }
        }
        break;
    }
}

/* ---- pictures --------------------------------------------------------------- */
static void logo(int cx, int y)
{
    const char *s = "SPARKADE";
    int w = sp_text_w(SP_F_L, s);
    sp_text(SP_F_L, cx - w / 2 + 1, y + 1, s, sp_th.dim);
    sp_text(SP_F_L, cx - w / 2, y, s, sp_th.bright);
}

static void draw_boot(void)
{
    sp_backdrop((int)(t_all * 18));
    uint32_t seed = (uint32_t)(t_all * 14);
    /* bolts running into the name from the sides */
    for (int i = 0; i < 4; i++) {
        uint32_t h = sp_hash(seed / 3 + (uint32_t)i * 977u);
        if ((h & 3) == 0)
            continue;
        int side = i & 1;
        int y0 = 40 + (int)(h >> 8) % 200;
        sp_bolt(side ? SP_W - 1 : 0, y0, SP_W / 2 + (side ? 70 : -70), 118 + (int)(h >> 20) % 14,
                10, seed + (uint32_t)i, sp_th.accent);
    }
    sp_box(34, 96, 168, 52, sp_th.accent);
    logo(SP_W / 2 + 2, 108);
    sp_text_c(SP_F_S, SP_W / 2, 162, "HIGH-VOLTAGE ARCADE COLLECTION", SP_MUTED);
    sp_text_c(SP_F_S, SP_W / 2, 178, sp_fmt("%d GAMES", sp_game_count), sp_th.accent);
    if ((int)(t_all * 2.2f) & 1)
        sp_banner(SP_W / 2, 214, "PRESS B", sp_th.bright);
}

static void draw_launcher(void)
{
    const sp_game_t *c = sp_games[game];
    sp_backdrop(0);

    /* the top line */
    sp_text(SP_F_S, 34, 15, "SPARKADE", sp_th.accent);
    sp_text_r(SP_F_S, SP_W - 34, 15, sp_fmt("%d / %d", game + 1, sp_game_count), SP_MUTED);

    /* the game's moving picture in its window */
    const int wx = 20, wy = 32, ww = 200, wh = 100;
    sp_fill(wx, wy, ww, wh, sp_scale(sp_th.bg, 150));
    if (c->icon)
        c->icon(wx + ww / 2, wy + wh / 2, t_all);
    /* what an icon painted beyond its window */
    sp_fill(0, wy - 3, wx - 2, wh + 6, sp_th.bg);
    sp_fill(wx + ww + 2, wy - 3, SP_W - wx - ww - 2, wh + 6, sp_th.bg);
    sp_fill(wx - 2, wy + wh + 2, ww + 4, 6, sp_th.bg);
    sp_glow_frame(wx, wy, ww, wh, sp_th.accent);
    /* arrows: there are more games left and right */
    int ay = wy + wh / 2, k = (int)(t_all * 3) & 1;
    sp_tri(8 - k, ay, 14 - k, ay - 6, 14 - k, ay + 6, sp_th.bright);
    sp_tri(SP_W - 9 + k, ay, SP_W - 15 + k, ay - 6, SP_W - 15 + k, ay + 6, sp_th.bright);

    /* name and what it is */
    int w = sp_text_w(SP_F_L, c->name);
    sp_text(SP_F_L, SP_W / 2 - w / 2 + 1, 138, c->name, sp_th.dim);
    sp_text(SP_F_L, SP_W / 2 - w / 2, 137, c->name, sp_th.bright);
    sp_text_c(SP_F_S, SP_W / 2, 164, c->sub, SP_MUTED);

    /* the three modes */
    static const int tw[3] = { 62, 46, 68 };
    int x = (SP_W - (tw[0] + tw[1] + tw[2] + 12)) / 2;
    for (int m = 0; m < 3; m++) {
        if (m == mode) {
            sp_box_full(x, 182, tw[m], 19, sp_th.accent);
            sp_text_ink(SP_F_S, x + (tw[m] - sp_text_w(SP_F_S, mode_name[m])) / 2 + 2, 185, mode_name[m], sp_th.bg);
        } else {
            sp_box(x, 182, tw[m], 19, sp_th.dim);
            sp_text(SP_F_S, x + (tw[m] - sp_text_w(SP_F_S, mode_name[m])) / 2 + 2, 185, mode_name[m], SP_MUTED);
        }
        x += tw[m] + 6;
    }
    int32_t best = save.best[game][mode];
    if (best > 0)
        sp_text_c(SP_F_M, SP_W / 2, 206, sp_fmt("BEST  %s%s", number(best, c->decimals), c->unit ? c->unit : ""),
                  SP_GOLD);
    else
        sp_text_c(SP_F_M, SP_W / 2, 206, "NO SCORE YET", SP_MUTED);

    /* what the buttons do */
    for (int i = 0; i < 3; i++)
        if (c->help[i])
            sp_text_c(SP_F_S, SP_W / 2, 227 + i * 12, c->help[i], sp_scale(SP_TEXT, 190));
}

static void draw_over(void)
{
    g->draw();
    int fade = (int)(t_state * 500);
    sp_dim(fade > 150 ? 106 : 256 - fade);
    if (t_state < 0.25f)
        return;
    const int x = 8, y = 62, w = 190, h = 164;  /* leans 34 px: top edge ends at 232 */
    sp_panel(x, y, w, h, sp_th.accent);
    const char *v = g->verdict ? g->verdict() : NULL;
    if (!v) v = "GAME OVER";
    int vw = sp_text_w(SP_F_L, v);
    int font = vw > w - 16 ? SP_F_M : SP_F_L;
    sp_text_c(font, SP_W / 2 + 8, y + (font == SP_F_L ? 8 : 14), v, sp_th.bright);

    const char *num = number(last_score, g->decimals);
    const char *unit = g->unit ? g->unit : "";
    int nw = sp_text_w(SP_F_N, num), uw = sp_text_w(SP_F_M, unit);
    int nf = SP_F_N;
    if (nw + uw > w - 20) { nf = SP_F_L; nw = sp_text_w(nf, num); }
    int nx = SP_W / 2 + 4 - (nw + uw) / 2;
    sp_text(nf, nx, y + (nf == SP_F_N ? 40 : 46), num, SP_WHITE);
    sp_text(SP_F_M, nx + nw + 1, y + 56, unit, SP_TEXT);

    if (new_best) {
        if ((int)(t_state * 3) & 1)
            sp_text_c(SP_F_M, SP_W / 2 + 2, y + 84, "NEW RECORD", SP_GOLD);
    } else
        sp_text_c(SP_F_M, SP_W / 2 + 2, y + 84,
                  sp_fmt("BEST  %s%s", number(save.best[game][mode], g->decimals), unit), SP_MUTED);
    sp_text_c(SP_F_S, SP_W / 2 + 1, y + 104, sp_fmt("%s  -  %s", g->name, mode_name[mode]), SP_MUTED);

    sp_box_full(x + 12, y + 126, 84, 24, sp_th.accent);
    sp_text_ink(SP_F_M, x + 21, y + 129, "B  RETRY", sp_th.bg);
    sp_box(x + 106, y + 126, 70, 24, sp_th.dim);
    sp_text(SP_F_M, x + 114, y + 129, "A  MENU", SP_TEXT);
}

void sp_draw(void)
{
    switch (state) {
    case S_BOOT:     draw_boot(); break;
    case S_LAUNCHER: draw_launcher(); break;
    case S_PLAY:
        g->draw();
        if (leave_t > 0.25f) {              /* leaving: say so, with a bar */
            sp_banner(SP_W / 2, 126, "HOLD TO LEAVE", SP_TEXT);
            sp_bar(70, 152, 100, 4, leave_t, sp_th.accent);
        }
        break;
    case S_OVER:     draw_over(); break;
    }
}

#ifdef SP_HOST
void sp_debug_start(int gm, int md)
{
    game = gm % sp_game_count;
    mode = md % 3;
    start_game();
}
int sp_debug_state(void) { return state; }
int32_t sp_debug_score(void);
int32_t sp_debug_score(void) { return state == S_OVER ? last_score : g && g->score ? g->score() : 0; }
#endif
