/* sp_gfx.c -- drawing into the frame; everything clips to the screen. */
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "sp.h"
#include "sp_font_data.h"

px_t *sp_fb;
sp_theme_t sp_th;

/* ---- colours ---------------------------------------------------------------- */
/* The three colours side by side with room between them, so that one
 * multiplication scales all three: red at bit 0, blue at 11, green at 21.
 * There are five bits of room, hence 32 steps of brightness. */
static inline uint32_t spread(px_t c) { return ((uint32_t)c | (uint32_t)c << 16) & 0x07E0F81Fu; }
static inline px_t gather(uint32_t v) { v &= 0x07E0F81Fu; return (px_t)(v | v >> 16); }

px_t sp_scale(px_t c, int t)
{
    return gather(spread(c) * (uint32_t)(t >> 3) >> 5);
}

px_t sp_mix(px_t a, px_t b, int t)
{
    uint32_t k = (uint32_t)(t >> 3);
    return gather((spread(a) * (32u - k) + spread(b) * k) >> 5);
}

bool sp_corner(int x, int y)
{
    const int r = 42;
    int cx, cy;
    if (x < r) cx = r; else if (x > SP_W - 1 - r) cx = SP_W - 1 - r; else return false;
    if (y < r) cy = r; else if (y > SP_H - 1 - r) cy = SP_H - 1 - r; else return false;
    return (x - cx) * (x - cx) + (y - cy) * (y - cy) > r * r;
}

/* ---- plain ------------------------------------------------------------------ */
void sp_clear(px_t c)
{
    for (int i = 0; i < SP_W * SP_H; i++)
        sp_fb[i] = c;
}

static inline bool clip_rect(int *x, int *y, int *w, int *h)
{
    if (*x < 0) { *w += *x; *x = 0; }
    if (*y < 0) { *h += *y; *y = 0; }
    if (*x + *w > SP_W) *w = SP_W - *x;
    if (*y + *h > SP_H) *h = SP_H - *y;
    return *w > 0 && *h > 0;
}

void sp_fill(int x, int y, int w, int h, px_t c)
{
    if (!clip_rect(&x, &y, &w, &h))
        return;
    for (int j = 0; j < h; j++) {
        px_t *p = sp_fb + (y + j) * SP_W + x;
        for (int i = 0; i < w; i++)
            p[i] = c;
    }
}

void sp_fill_add(int x, int y, int w, int h, px_t c)
{
    if (!clip_rect(&x, &y, &w, &h))
        return;
    for (int j = 0; j < h; j++) {
        px_t *p = sp_fb + (y + j) * SP_W + x;
        for (int i = 0; i < w; i++)
            p[i] = sp_add(p[i], c);
    }
}

void sp_frame(int x, int y, int w, int h, px_t c)
{
    sp_fill(x, y, w, 1, c);
    sp_fill(x, y + h - 1, w, 1, c);
    sp_fill(x, y, 1, h, c);
    sp_fill(x + w - 1, y, 1, h, c);
}

void sp_px(int x, int y, px_t c)
{
    if ((unsigned)x < SP_W && (unsigned)y < SP_H)
        sp_fb[y * SP_W + x] = c;
}

void sp_px_add(int x, int y, px_t c)
{
    if ((unsigned)x < SP_W && (unsigned)y < SP_H) {
        px_t *p = sp_fb + y * SP_W + x;
        *p = sp_add(*p, c);
    }
}

/* Lines far outside are cut before they are walked: a 3D game hands in
 * points a long way off the screen. */
static bool clip_line(int *x0, int *y0, int *x1, int *y1)
{
    float ax = (float)*x0, ay = (float)*y0, bx = (float)*x1, by = (float)*y1;
    const float L = -2, T = -2, R = SP_W + 1, B = SP_H + 1;
    for (int k = 0; k < 4; k++) {
        int ca = (ax < L) | (ax > R) << 1 | (ay < T) << 2 | (ay > B) << 3;
        int cb = (bx < L) | (bx > R) << 1 | (by < T) << 2 | (by > B) << 3;
        if (!(ca | cb))
            break;
        if (ca & cb)
            return false;
        int c = ca ? ca : cb;
        float x, y;
        if (c & 1)      { y = ay + (by - ay) * (L - ax) / (bx - ax); x = L; }
        else if (c & 2) { y = ay + (by - ay) * (R - ax) / (bx - ax); x = R; }
        else if (c & 4) { x = ax + (bx - ax) * (T - ay) / (by - ay); y = T; }
        else            { x = ax + (bx - ax) * (B - ay) / (by - ay); y = B; }
        if (c == ca) { ax = x; ay = y; } else { bx = x; by = y; }
    }
    *x0 = (int)ax; *y0 = (int)ay; *x1 = (int)bx; *y1 = (int)by;
    return true;
}

static void line_raw(int x0, int y0, int x1, int y1, px_t c, bool add)
{
    if (!clip_line(&x0, &y0, &x1, &y1))
        return;
    int dx = x1 > x0 ? x1 - x0 : x0 - x1, sx = x0 < x1 ? 1 : -1;
    int dy = y1 > y0 ? y0 - y1 : y1 - y0, sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    for (;;) {
        if ((unsigned)x0 < SP_W && (unsigned)y0 < SP_H) {
            px_t *p = sp_fb + y0 * SP_W + x0;
            *p = add ? sp_add(*p, c) : c;
        }
        if (x0 == x1 && y0 == y1)
            break;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

void sp_line(int x0, int y0, int x1, int y1, px_t c)     { line_raw(x0, y0, x1, y1, c, false); }
void sp_line_add(int x0, int y0, int x1, int y1, px_t c) { line_raw(x0, y0, x1, y1, c, true); }

static void circle_raw(int cx, int cy, int r, px_t c, bool add)
{
    if (r < 0 || cx + r < 0 || cx - r >= SP_W || cy + r < 0 || cy - r >= SP_H)
        return;
    int x = r, y = 0, e = 1 - r;
    void (*put)(int, int, px_t) = add ? sp_px_add : sp_px;
    while (x >= y) {
        put(cx + x, cy + y, c); put(cx - x, cy + y, c);
        if (y) { put(cx + x, cy - y, c); put(cx - x, cy - y, c); }
        if (x != y) {
            put(cx + y, cy + x, c); put(cx + y, cy - x, c);
            if (y) { put(cx - y, cy + x, c); put(cx - y, cy - x, c); }
        }
        y++;
        if (e < 0) e += 2 * y + 1;
        else { x--; e += 2 * (y - x) + 1; }
    }
}

void sp_circle(int cx, int cy, int r, px_t c)     { circle_raw(cx, cy, r, c, false); }
void sp_circle_add(int cx, int cy, int r, px_t c) { circle_raw(cx, cy, r, c, true); }

static void disc_raw(int cx, int cy, int r, px_t c, bool add)
{
    if (r < 0)
        return;
    for (int dy = -r; dy <= r; dy++) {
        int w = (int)sqrtf((float)(r * r - dy * dy) + 0.5f);
        if (add) sp_fill_add(cx - w, cy + dy, 2 * w + 1, 1, c);
        else     sp_fill(cx - w, cy + dy, 2 * w + 1, 1, c);
    }
}

void sp_disc(int cx, int cy, int r, px_t c)     { disc_raw(cx, cy, r, c, false); }
void sp_disc_add(int cx, int cy, int r, px_t c) { disc_raw(cx, cy, r, c, true); }

void sp_poly(const int16_t *xy, int n, px_t c)
{
    for (int i = 0; i < n; i++) {
        int j = (i + 1) % n;
        sp_line(xy[2 * i], xy[2 * i + 1], xy[2 * j], xy[2 * j + 1], c);
    }
}

void sp_poly_add(const int16_t *xy, int n, px_t c)
{
    for (int i = 0; i < n; i++) {
        int j = (i + 1) % n;
        sp_line_add(xy[2 * i], xy[2 * i + 1], xy[2 * j], xy[2 * j + 1], c);
    }
}

/* convex: the leftmost and rightmost x of every row */
void sp_poly_fill(const int16_t *xy, int n, px_t c)
{
    static int16_t lo[SP_H], hi[SP_H];
    int ymin = SP_H, ymax = -1;
    for (int i = 0; i < n; i++) {
        int y = xy[2 * i + 1];
        if (y < ymin) ymin = y;
        if (y > ymax) ymax = y;
    }
    if (ymin < 0) ymin = 0;
    if (ymax > SP_H - 1) ymax = SP_H - 1;
    if (ymin > ymax)
        return;
    for (int y = ymin; y <= ymax; y++) { lo[y] = 32767; hi[y] = -32768; }
    for (int i = 0; i < n; i++) {
        int j = (i + 1) % n;
        int x0 = xy[2 * i], y0 = xy[2 * i + 1], x1 = xy[2 * j], y1 = xy[2 * j + 1];
        if (y0 > y1) { int t = x0; x0 = x1; x1 = t; t = y0; y0 = y1; y1 = t; }
        if (y0 == y1) {
            if (y0 >= ymin && y0 <= ymax) {
                int a = x0 < x1 ? x0 : x1, b = x0 < x1 ? x1 : x0;
                if (a < lo[y0]) lo[y0] = (int16_t)a;
                if (b > hi[y0]) hi[y0] = (int16_t)b;
            }
            continue;
        }
        int32_t step = (int32_t)(x1 - x0) * 65536 / (y1 - y0);
        int32_t x = (int32_t)x0 * 65536 + 0x8000;
        for (int y = y0; y <= y1; y++, x += step) {
            if (y < ymin || y > ymax)
                continue;
            int xi = (int)(x >> 16);
            if (xi < lo[y]) lo[y] = (int16_t)xi;
            if (xi > hi[y]) hi[y] = (int16_t)xi;
        }
    }
    for (int y = ymin; y <= ymax; y++)
        if (hi[y] >= lo[y])
            sp_fill(lo[y], y, hi[y] - lo[y] + 1, 1, c);
}

void sp_tri(int x0, int y0, int x1, int y1, int x2, int y2, px_t c)
{
    int16_t p[6] = { (int16_t)x0, (int16_t)y0, (int16_t)x1, (int16_t)y1, (int16_t)x2, (int16_t)y2 };
    sp_poly_fill(p, 3, c);
}

/* ---- glow ------------------------------------------------------------------- */
void sp_glow_line(int x0, int y0, int x1, int y1, px_t c)
{
    int dx = x1 > x0 ? x1 - x0 : x0 - x1, dy = y1 > y0 ? y1 - y0 : y0 - y1;
    px_t h1 = sp_scale(c, 92), h2 = sp_scale(c, 34);
    if (dx >= dy) {
        sp_line_add(x0, y0 - 2, x1, y1 - 2, h2);
        sp_line_add(x0, y0 + 2, x1, y1 + 2, h2);
        sp_line_add(x0, y0 - 1, x1, y1 - 1, h1);
        sp_line_add(x0, y0 + 1, x1, y1 + 1, h1);
    } else {
        sp_line_add(x0 - 2, y0, x1 - 2, y1, h2);
        sp_line_add(x0 + 2, y0, x1 + 2, y1, h2);
        sp_line_add(x0 - 1, y0, x1 - 1, y1, h1);
        sp_line_add(x0 + 1, y0, x1 + 1, y1, h1);
    }
    sp_line(x0, y0, x1, y1, c);
}

void sp_glow_circle(int cx, int cy, int r, px_t c)
{
    px_t h1 = sp_scale(c, 92), h2 = sp_scale(c, 34);
    sp_circle_add(cx, cy, r + 2, h2);
    if (r > 2) sp_circle_add(cx, cy, r - 2, h2);
    sp_circle_add(cx, cy, r + 1, h1);
    if (r > 1) sp_circle_add(cx, cy, r - 1, h1);
    sp_circle(cx, cy, r, c);
}

void sp_glow_poly(const int16_t *xy, int n, px_t c)
{
    for (int i = 0; i < n; i++) {
        int j = (i + 1) % n;
        sp_glow_line(xy[2 * i], xy[2 * i + 1], xy[2 * j], xy[2 * j + 1], c);
    }
}

void sp_glow_frame(int x, int y, int w, int h, px_t c)
{
    sp_glow_line(x, y, x + w - 1, y, c);
    sp_glow_line(x, y + h - 1, x + w - 1, y + h - 1, c);
    sp_glow_line(x, y, x, y + h - 1, c);
    sp_glow_line(x + w - 1, y, x + w - 1, y + h - 1, c);
}

void sp_glow_dot(int cx, int cy, int r, px_t c)
{
    sp_disc_add(cx, cy, r + 3, sp_scale(c, 30));
    sp_disc_add(cx, cy, r + 1, sp_scale(c, 80));
    sp_disc(cx, cy, r, c);
}

void sp_bolt(int x0, int y0, int x1, int y1, int jag, uint32_t seed, px_t c)
{
    enum { N = 8 };
    float px[N + 1], py[N + 1];
    float dx = (float)(x1 - x0), dy = (float)(y1 - y0);
    float len = sqrtf(dx * dx + dy * dy);
    if (len < 1)
        return;
    float nx = -dy / len, ny = dx / len;
    for (int i = 0; i <= N; i++) {
        float t = (float)i / N;
        float off = 0;
        if (i && i < N) {
            uint32_t h = sp_hash(seed + (uint32_t)i * 7919u);
            off = ((float)(h & 1023) / 511.5f - 1.0f) * (float)jag;
        }
        px[i] = (float)x0 + dx * t + nx * off;
        py[i] = (float)y0 + dy * t + ny * off;
    }
    for (int i = 0; i < N; i++)
        sp_glow_line((int)px[i], (int)py[i], (int)px[i + 1], (int)py[i + 1], c);
}

void sp_dim_rect(int x, int y, int w, int h, int t)
{
    if (!clip_rect(&x, &y, &w, &h))
        return;
    for (int j = 0; j < h; j++) {
        px_t *p = sp_fb + (y + j) * SP_W + x;
        uint32_t t5 = (uint32_t)t >> 3;
        for (int i = 0; i < w; i++)
            p[i] = gather(spread(p[i]) * t5 >> 5);
    }
}

void sp_dim(int t) { sp_dim_rect(0, 0, SP_W, SP_H, t); }

void sp_backdrop(int scroll)
{
    /* lighter towards the middle row, as the page's radial gradient */
    for (int y = 0; y < SP_H; y++) {
        int d = y - SP_H / 2;
        if (d < 0) d = -d;
        int t = 256 - d * 256 / (SP_H / 2);
        px_t c = sp_mix(sp_th.bg, sp_th.bg2, t * t >> 8);
        px_t *p = sp_fb + y * SP_W;
        for (int x = 0; x < SP_W; x++)
            p[x] = c;
    }
    int s = ((scroll % 24) + 24) % 24;
    for (int x = 12; x < SP_W; x += 24)
        sp_fill_add(x, 0, 1, SP_H, sp_th.faint);
    for (int y = s; y < SP_H; y += 24)
        sp_fill_add(0, y, SP_W, 1, sp_th.faint);
}

/* ---- text ------------------------------------------------------------------- */
static const sp_glyph_t *glyph(const sp_font_t *f, int ch)
{
    if (!f->chars[0]) {
        if (ch < 32 || ch > 126)
            ch = '?';
        return &f->g[ch - 32];
    }
    for (int i = 0; i < f->n; i++)
        if (f->chars[i] == ch)
            return &f->g[i];
    return &f->g[0];
}

int sp_text_h(int font) { return sp_fonts[font & 3]->height; }

int sp_text_w(int font, const char *s)
{
    const sp_font_t *f = sp_fonts[font & 3];
    int w = 0;
    for (; *s; s++)
        w += glyph(f, (unsigned char)*s)->adv;
    return w;
}

static int text_raw(int font, int x, int y, const char *s, px_t c, bool ink)
{
    const sp_font_t *f = sp_fonts[font & 3];
    px_t lev[16];
    for (int i = 0; i < 16; i++)
        lev[i] = sp_scale(c, i * 256 / 15);
    for (; *s; s++) {
        const sp_glyph_t *g = glyph(f, (unsigned char)*s);
        const uint8_t *d = f->data + g->off;
        int stride = (g->w + 1) / 2;
        for (int r = 0; r < g->h; r++) {
            int py = y + g->oy + r;
            if ((unsigned)py >= SP_H)
                continue;
            const uint8_t *row = d + r * stride;
            px_t *p = sp_fb + py * SP_W;
            for (int k = 0; k < g->w; k++) {
                int a = k & 1 ? row[k >> 1] & 15 : row[k >> 1] >> 4;
                int px = x + g->ox + k;
                if (!a || (unsigned)px >= SP_W)
                    continue;
                if (ink)
                    p[px] = a == 15 ? c : sp_mix(p[px], c, a * 256 / 15);
                else
                    p[px] = sp_add(p[px], lev[a]);
            }
        }
        x += g->adv;
    }
    return x;
}

int sp_text(int font, int x, int y, const char *s, px_t c)     { return text_raw(font, x, y, s, c, false); }
int sp_text_ink(int font, int x, int y, const char *s, px_t c) { return text_raw(font, x, y, s, c, true); }

void sp_text_c(int font, int cx, int y, const char *s, px_t c)
{
    sp_text(font, cx - sp_text_w(font, s) / 2, y, s, c);
}

void sp_text_r(int font, int xr, int y, const char *s, px_t c)
{
    sp_text(font, xr - sp_text_w(font, s), y, s, c);
}

const char *sp_fmt(const char *fmt, ...)
{
    static char buf[4][48];
    static int k;
    char *b = buf[k = (k + 1) & 3];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof buf[0], fmt, ap);
    va_end(ap);
    return b;
}

/* ---- the slanted boxes ------------------------------------------------------ */
/* leaning 12 degrees: a row y of h is shifted right by (h - 1 - y) * 0.21 */
static inline int lean(int h, int row) { return (h - 1 - row) * 54 >> 8; }

static void box_fill(int x, int y, int w, int h, px_t c, bool solid)
{
    for (int r = 0; r < h; r++) {
        int o = lean(h, r);
        if (solid)
            sp_fill(x + o, y + r, w, 1, c);
        else {
            sp_dim_rect(x + o, y + r, w, 1, 70);
            sp_fill_add(x + o, y + r, w, 1, c);
        }
    }
}

void sp_box(int x, int y, int w, int h, px_t edge)
{
    int o = lean(h, 0);
    box_fill(x, y, w, h, sp_scale(sp_th.bg2, 150), false);
    sp_glow_line(x + o, y, x + o + w - 1, y, edge);
    sp_glow_line(x, y + h - 1, x + w - 1, y + h - 1, edge);
    sp_glow_line(x + o, y, x, y + h - 1, edge);
    sp_glow_line(x + o + w - 1, y, x + w - 1, y + h - 1, edge);
}

void sp_panel(int x, int y, int w, int h, px_t edge)
{
    for (int r = 0; r < h; r++)
        sp_dim_rect(x + lean(h, r), y + r, w, 1, 40);
    sp_box(x, y, w, h, edge);
}

void sp_box_full(int x, int y, int w, int h, px_t c)
{
    int o = lean(h, 0);
    box_fill(x, y, w, h, c, true);
    px_t g = sp_scale(c, 80);
    sp_line_add(x + o - 1, y - 1, x + o + w, y - 1, g);
    sp_line_add(x - 1, y + h, x + w, y + h, g);
    sp_line_add(x + o - 1, y, x - 1, y + h - 1, g);
    sp_line_add(x + o + w, y, x + w, y + h - 1, g);
}

void sp_hud(int x, int y, int w, const char *label, const char *value)
{
    const int h = 24;
    sp_box(x, y, w, h, sp_th.accent);
    sp_text(SP_F_S, x + 9, y + 1, label, SP_MUTED);
    /* the value: as much as fits */
    char buf[24];
    int n = 0;
    for (; value[n] && n < (int)sizeof buf - 1; n++)
        buf[n] = value[n];
    buf[n] = 0;
    while (n > 1 && sp_text_w(SP_F_M, buf) > w - 12)
        buf[--n] = 0;
    sp_text(SP_F_M, x + 6, y + 9, buf, SP_WHITE);
}

int sp_hud_row(const char *l1, const char *v1, const char *l2, const char *v2,
               const char *l3, const char *v3)
{
    const char *l[3] = { l1, l2, l3 }, *v[3] = { v1, v2, v3 };
    /* The row starts where the round corner has let go: at y = 14 the
     * panel shows from x = 17 on, and a box leans 5 pixels further right
     * at its top. */
    int x = 18;
    for (int i = 0; i < 3; i++) {
        if (!l[i])
            continue;
        sp_hud(x, 14, 64, l[i], v[i] ? v[i] : "");
        x += 70;
    }
    return 44;
}

void sp_bar(int x, int y, int w, int h, float frac, px_t c)
{
    frac = sp_clampf(frac, 0, 1);
    sp_fill(x, y, w, h, sp_scale(c, 40));
    int f = (int)((float)w * frac + 0.5f);
    sp_fill(x, y, f, h, c);
    sp_fill_add(x, y - 1, f, 1, sp_scale(c, 70));
    sp_fill_add(x, y + h, f, 1, sp_scale(c, 70));
}

void sp_banner(int cx, int y, const char *s, px_t c)
{
    int w = sp_text_w(SP_F_M, s) + 22;
    sp_box(cx - w / 2 - 2, y, w, 21, sp_scale(c, 150));
    sp_text_c(SP_F_M, cx + 1, y + 1, s, c);
}

/* ---- numbers ---------------------------------------------------------------- */
#define SIN_N 4096
static float sin_tab[SIN_N];
static bool sin_ready;

static void sin_init(void)
{
    for (int i = 0; i < SIN_N; i++)
        sin_tab[i] = sinf((float)i * (SP_TAU / SIN_N));
    sin_ready = true;
}

float sp_sin(float rad)
{
    if (!sin_ready)
        sin_init();
    int i = (int)(rad * (SIN_N / SP_TAU) + (rad < 0 ? -0.5f : 0.5f));
    return sin_tab[i & (SIN_N - 1)];
}

float sp_cos(float rad) { return sp_sin(rad + SP_PI / 2); }

static uint32_t rng = 0x9E3779B9u;

uint32_t sp_rand(void)
{
    rng ^= rng << 13;
    rng ^= rng >> 17;
    rng ^= rng << 5;
    return rng;
}

void sp_seed(uint32_t s);
void sp_seed(uint32_t s) { rng = s ? s : 0x9E3779B9u; }

int   sp_rnd(int n) { return n > 0 ? (int)(sp_rand() % (uint32_t)n) : 0; }
float sp_rndf(void) { return (float)(sp_rand() >> 8) * (1.0f / 16777216.0f); }
float sp_rnd_range(float a, float b) { return a + (b - a) * sp_rndf(); }

uint32_t sp_hash(uint32_t x)
{
    x ^= x >> 16; x *= 0x7feb352du;
    x ^= x >> 15; x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}
