/* sp_gfx.c -- drawing into the frame; everything clips to the screen. */
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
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

/* The sum of two spread colours as a pixel: light on light, stopping at
 * white. A colour that overflows shows in the bit above it; that is rare,
 * so the usual way through is short. Gives what sp_add() gives. */
static inline __attribute__((always_inline)) px_t lit(uint32_t v)
{
    uint32_t over = v & 0x08010020u;
    if (__builtin_expect(over != 0, 0)) {
        uint32_t g = over & 0x08000000u, rb = over & 0x00010020u;
        v |= (g - (g >> 6)) | (rb - (rb >> 5));
    }
    return gather(v);
}

/* n pixels of one colour, two at a time */
typedef uint32_t __attribute__((may_alias)) pair_t;
static void fill16(px_t *p, int n, px_t c)
{
    if (n <= 0)
        return;
    if ((uintptr_t)p & 2) { *p++ = c; n--; }
    const uint32_t cc = (uint32_t)c << 16 | c;
    pair_t *q = (pair_t *)(void *)p;
    for (; n >= 8; n -= 8, q += 4) { q[0] = cc; q[1] = cc; q[2] = cc; q[3] = cc; }
    for (; n >= 2; n -= 2) *q++ = cc;
    if (n)
        *(px_t *)(void *)q = c;
}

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
    fill16(sp_fb, SP_W * SP_H, c);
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
    for (int j = 0; j < h; j++)
        fill16(sp_fb + (y + j) * SP_W + x, w, c);
}

void sp_fill_add(int x, int y, int w, int h, px_t c)
{
    if (!clip_rect(&x, &y, &w, &h))
        return;
    const uint32_t sc = spread(c);
    for (int j = 0; j < h; j++) {
        px_t *p = sp_fb + (y + j) * SP_W + x;
        for (int i = 0; i < w; i++)
            p[i] = lit(spread(p[i]) + sc);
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
        *p = lit(spread(*p) + spread(c));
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

/* ---- soft edges ------------------------------------------------------------ */
/* Lines, circles and discs are drawn with soft edges: a pixel that is only
 * partly covered gets part of the colour. A line is walked once along its
 * longer axis; in every column its exact height decides how the colour is
 * shared between the pixel it passes through and the next, in sixteenths
 * of a pixel. A glowing line is the same walk with six pixels per column:
 * the core and its halo. A line along an axis comes out as it always did. */
#define ALWAYS static inline __attribute__((always_inline))
enum { M_PLAIN, M_ADD, M_GLOW };
#define SPM 0x07E0F81Fu

/* a colour at 0 .. 32 thirty-seconds, spread, kept for the colours last used */
static struct { px_t c; bool used; uint32_t t[33]; } ramps[8];
static unsigned ramp_last, ramp_next;

static const uint32_t *ramp(px_t c)
{
    if (ramps[ramp_last].used && ramps[ramp_last].c == c)
        return ramps[ramp_last].t;
    for (unsigned i = 0; i < 8; i++)
        if (ramps[i].used && ramps[i].c == c) {
            ramp_last = i;
            return ramps[i].t;
        }
    unsigned n = ramp_next++ & 7;
    ramps[n].c = c;
    ramps[n].used = true;
    uint32_t v = spread(c);
    for (uint32_t i = 0; i <= 32; i++)
        ramps[n].t[i] = (v * i >> 5) & SPM;
    ramp_last = n;
    return ramps[n].t;
}

/* By the line's height within its pixel (sixteenths): how much colour the
 * pixels at -2 .. +3 get (thirty-seconds), and how much of what was there
 * stays under the two that share the core. The halo is 11/32 one pixel
 * away and 4/32 two away, as sp_scale(c, 92) and sp_scale(c, 34). Coverage
 * is lifted a little (to the power 0.8), or a slanted line looks thinner
 * than a straight one. Not const: in RAM, they are read all the time. */
static uint8_t glow_a[16][8] = {
    {  4, 11, 32, 11,  4,  0,  0, 32 },
    {  4, 11, 31, 13,  4,  0,  2, 29 },
    {  4, 10, 30, 15,  5,  0,  3, 26 },
    {  3, 10, 29, 17,  5,  1,  5, 24 },
    {  3,  9, 28, 18,  6,  1,  7, 21 },
    {  3,  9, 27, 19,  6,  1,  8, 19 },
    {  2,  8, 25, 21,  7,  2, 10, 17 },
    {  2,  8, 24, 22,  7,  2, 12, 15 },
    {  2,  8, 23, 23,  8,  2, 14, 14 },
    {  2,  7, 22, 24,  8,  2, 15, 12 },
    {  2,  7, 21, 25,  8,  2, 17, 10 },
    {  1,  6, 19, 27,  9,  3, 19,  8 },
    {  1,  6, 18, 28,  9,  3, 21,  7 },
    {  1,  5, 17, 29, 10,  3, 24,  5 },
    {  0,  5, 15, 30, 10,  4, 26,  3 },
    {  0,  4, 13, 31, 11,  4, 29,  2 }
};
static uint8_t line_a[16][2] = {
    { 32,  0 },
    { 30,  3 },
    { 29,  6 },
    { 27,  8 },
    { 25, 11 },
    { 24, 13 },
    { 22, 15 },
    { 20, 17 },
    { 18, 18 },
    { 17, 20 },
    { 15, 22 },
    { 13, 24 },
    { 11, 25 },
    {  8, 27 },
    {  6, 29 },
    {  3, 30 }
};
static uint8_t cov_a[33] = { 0, 2, 3, 5, 6, 7, 8, 9, 11, 12, 13, 14, 15, 16, 17, 17, 18, 19, 20, 21, 22, 23, 24, 25, 25, 26, 27, 28, 29, 30, 30, 31, 32 };

/* light of the ramp on a pixel; with `keep` < 32 the pixel is dimmed first */
ALWAYS px_t blend(px_t p, uint32_t add, uint32_t keep)
{
    return lit(((spread(p) * keep >> 5) & SPM) + add);
}

/* one column of a line: p is the pixel the line passes through, m the step
 * to the next pixel across the line */
ALWAYS void column(px_t *p, int m, int f, px_t c, const uint32_t *rs, int mode)
{
    if (mode == M_GLOW) {
        if (!f) {
            p[-2 * m] = lit(spread(p[-2 * m]) + rs[4]);
            p[-m] = lit(spread(p[-m]) + rs[11]);
            p[0] = c;
            p[m] = lit(spread(p[m]) + rs[11]);
            p[2 * m] = lit(spread(p[2 * m]) + rs[4]);
            return;
        }
        const uint8_t *a = glow_a[f];
        p[-2 * m] = lit(spread(p[-2 * m]) + rs[a[0]]);
        p[-m] = lit(spread(p[-m]) + rs[a[1]]);
        p[0] = blend(p[0], rs[a[2]], a[6]);
        p[m] = blend(p[m], rs[a[3]], a[7]);
        p[2 * m] = lit(spread(p[2 * m]) + rs[a[4]]);
        p[3 * m] = lit(spread(p[3 * m]) + rs[a[5]]);
    } else if (mode == M_ADD) {
        if (!f) { p[0] = lit(spread(p[0]) + rs[32]); return; }
        p[0] = lit(spread(p[0]) + rs[line_a[f][0]]);
        p[m] = lit(spread(p[m]) + rs[line_a[f][1]]);
    } else {
        if (!f) { p[0] = c; return; }
        uint32_t a0 = line_a[f][0], a1 = line_a[f][1];
        p[0] = blend(p[0], rs[a0], 32 - a0);
        p[m] = blend(p[m], rs[a1], 32 - a1);
    }
}

/* how much colour and how much of the old pixel, for pixel k = -2 .. 3 */
ALWAYS void share(int mode, int f, int k, int *a, int *keep)
{
    if (mode == M_GLOW) {
        *a = glow_a[f][k + 2];
        *keep = k == 0 ? glow_a[f][6] : k == 1 ? glow_a[f][7] : 32;
    } else {
        *a = k == 0 ? line_a[f][0] : k == 1 ? line_a[f][1] : 0;
        *keep = mode == M_ADD ? 32 : 32 - *a;
    }
}

ALWAYS void put(int x, int y, int a, int keep, const uint32_t *rs, bool check)
{
    if (check && ((unsigned)x >= SP_W || (unsigned)y >= SP_H))
        return;
    px_t *p = sp_fb + y * SP_W + x;
    *p = keep == 32 ? lit(spread(*p) + rs[a]) : blend(*p, rs[a], (uint32_t)keep);
}

/* the same column at the edge of the screen: every pixel is asked */
static void column_edge(int u, int v, bool wide, int f, const uint32_t *rs, int mode)
{
    for (int k = mode == M_GLOW ? -2 : 0; k <= (mode == M_GLOW ? 3 : 1); k++) {
        int a, keep;
        share(mode, f, k, &a, &keep);
        if (a)
            put(wide ? u : v + k, wide ? v + k : u, a, keep, rs, true);
    }
}

/* along an axis: runs of pixels, nothing to share */
static void straight(int u0, int u1, int v, bool wide, px_t c, int mode)
{
    int n = u1 - u0 + 1;
#define RUN(dv, col, add) do { \
        if (wide) { if (add) sp_fill_add(u0, v + (dv), n, 1, col); else sp_fill(u0, v + (dv), n, 1, col); } \
        else      { if (add) sp_fill_add(v + (dv), u0, 1, n, col); else sp_fill(v + (dv), u0, 1, n, col); } \
    } while (0)
    if (mode == M_GLOW) {
        px_t h1 = sp_scale(c, 92), h2 = sp_scale(c, 34);
        RUN(-2, h2, true); RUN(2, h2, true); RUN(-1, h1, true); RUN(1, h1, true);
    }
    RUN(0, c, mode == M_ADD);
#undef RUN
}

ALWAYS void soft_line(int x0, int y0, int x1, int y1, px_t c, int mode)
{
    int cx0 = x0, cy0 = y0, cx1 = x1, cy1 = y1;
    if (!clip_line(&cx0, &cy0, &cx1, &cy1))
        return;
    int adx = x1 > x0 ? x1 - x0 : x0 - x1, ady = y1 > y0 ? y1 - y0 : y0 - y1;
    bool wide = adx >= ady;
    /* u runs along the line, v across */
    int u0 = wide ? x0 : y0, v0 = wide ? y0 : x0, u1 = wide ? x1 : y1, v1 = wide ? y1 : x1;
    int ca = wide ? cx0 : cy0, cb = wide ? cx1 : cy1;
    if (u0 > u1) { int t = u0; u0 = u1; u1 = t; t = v0; v0 = v1; v1 = t; }
    if (ca > cb) { int t = ca; ca = cb; cb = t; }
    const int ulim = wide ? SP_W : SP_H, vlim = wide ? SP_H : SP_W;
    int a = u0, b = u1;
    if (a < ca - 1) a = ca - 1;
    if (a < 0) a = 0;
    if (b > cb + 1) b = cb + 1;
    if (b > ulim - 1) b = ulim - 1;
    if (a > b)
        return;
    if (v0 == v1) {
        straight(a, b, v0, wide, c, mode);
        return;
    }
    int32_t slope = (int32_t)((float)(v1 - v0) * 65536.0f / (float)(u1 - u0));
    int32_t v = (int32_t)((int64_t)v0 * 65536 + (int64_t)slope * (a - u0)) + 0x800;
    const int ustep = wide ? 1 : SP_W, vstep = wide ? SP_W : 1;
    const uint32_t *rs = ramp(c);
    const int lo = mode == M_GLOW ? 2 : 0, hi = mode == M_GLOW ? vlim - 4 : vlim - 2;
    px_t *row = sp_fb + a * ustep;
    for (int u = a; u <= b; u++, v += slope, row += ustep) {
        int vi = v >> 16, f = (v >> 12) & 15;
        if (vi >= lo && vi <= hi)
            column(row + vi * vstep, vstep, f, c, rs, mode);
        else if (vi >= -4 && vi <= vlim + 2)
            column_edge(u, vi, wide, f, rs, mode);
    }
}

void sp_line(int x0, int y0, int x1, int y1, px_t c)      { soft_line(x0, y0, x1, y1, c, M_PLAIN); }
void sp_line_add(int x0, int y0, int x1, int y1, px_t c)  { soft_line(x0, y0, x1, y1, c, M_ADD); }
void sp_glow_line(int x0, int y0, int x1, int y1, px_t c) { soft_line(x0, y0, x1, y1, c, M_GLOW); }

/* the smallest circles: by whole pixels */
static void circle_tiny(int cx, int cy, int r, px_t c, bool add)
{
    int x = r, y = 0, e = 1 - r;
    void (*dot)(int, int, px_t) = add ? sp_px_add : sp_px;
    while (x >= y) {
        dot(cx + x, cy + y, c); dot(cx - x, cy + y, c);
        if (y) { dot(cx + x, cy - y, c); dot(cx - x, cy - y, c); }
        if (x != y) {
            dot(cx + y, cy + x, c); dot(cx + y, cy - x, c);
            if (y) { dot(cx - y, cy + x, c); dot(cx - y, cy - x, c); }
        }
        y++;
        if (e < 0) e += 2 * y + 1;
        else { x--; e += 2 * (y - x) + 1; }
    }
}

/* A ring: in every row its exact width from the middle, shared between the
 * pixels as for a line. One eighth is walked and mirrored; each pixel
 * belongs to the eighth it lies in, so none is drawn twice. */
ALWAYS void soft_circle(int cx, int cy, int r, px_t c, int mode)
{
    if (r < 0 || cx + r + 3 < 0 || cx - r - 3 >= SP_W || cy + r + 3 < 0 || cy - r - 3 >= SP_H)
        return;
    if (r < 3) {
        if (mode == M_GLOW) {
            circle_tiny(cx, cy, r + 2, sp_scale(c, 34), true);
            circle_tiny(cx, cy, r + 1, sp_scale(c, 92), true);
        }
        circle_tiny(cx, cy, r, c, mode == M_ADD);
        return;
    }
    const uint32_t *rs = ramp(c);
    const bool check = cx - r - 3 < 0 || cx + r + 3 >= SP_W || cy - r - 3 < 0 || cy + r + 3 >= SP_H;
    const int kmin = mode == M_GLOW ? -2 : 0, kmax = mode == M_GLOW ? 3 : 1;
    const float r2 = (float)r * (float)r;
    for (int i = 0; i <= r; i++) {
        int rho = (int)(sqrtf(r2 - (float)i * (float)i) * 16.0f + 0.5f);
        int ri = rho >> 4, f = rho & 15;
        if (ri + kmax < i)
            break;
        for (int k = kmin; k <= kmax; k++) {
            int dx = ri + k, a, keep;
            if (dx < i)
                continue;
            share(mode, f, k, &a, &keep);
            if (!a)
                continue;
            put(cx + dx, cy + i, a, keep, rs, check);
            put(cx - dx, cy + i, a, keep, rs, check);
            if (i) {
                put(cx + dx, cy - i, a, keep, rs, check);
                put(cx - dx, cy - i, a, keep, rs, check);
            }
            if (dx > i) {
                put(cx + i, cy + dx, a, keep, rs, check);
                put(cx + i, cy - dx, a, keep, rs, check);
                if (i) {
                    put(cx - i, cy + dx, a, keep, rs, check);
                    put(cx - i, cy - dx, a, keep, rs, check);
                }
            }
        }
    }
}

void sp_circle(int cx, int cy, int r, px_t c)      { soft_circle(cx, cy, r, c, M_PLAIN); }
void sp_circle_add(int cx, int cy, int r, px_t c)  { soft_circle(cx, cy, r, c, M_ADD); }
void sp_glow_circle(int cx, int cy, int r, px_t c) { soft_circle(cx, cy, r, c, M_GLOW); }

/* A disc: every row is full up to where the rim crosses it and fades out
 * over the pixels the rim passes through (one where it is steep, several
 * at the flat top and bottom). */
static void disc_raw(int cx, int cy, int r, px_t c, bool add)
{
    if (r < 0 || cx + r + 1 < 0 || cx - r - 1 >= SP_W || cy + r < 0 || cy - r >= SP_H)
        return;
    if (r == 0) {
        if (add) sp_px_add(cx, cy, c); else sp_px(cx, cy, c);
        return;
    }
    const uint32_t *rs = ramp(c);
    const float rr = (float)r + 0.5f, rr2 = rr * rr;
    float xo = rr;                              /* the rim at the row's edge nearer the middle */
    for (int dy = 0; dy <= r; dy++) {
        float e = (float)dy + 0.5f, q = rr2 - e * e;
        float xi = q > 0 ? sqrtf(q) : 0;        /* and at its far edge */
        float xm = (xo + xi) * 0.5f, wd = xo - xi;
        if (wd < 1) wd = 1;
        float full = xm - wd * 0.5f;
        int nf = full >= 0 ? (int)full : -1;
        for (int side = 0; side < (dy ? 2 : 1); side++) {
            int y = side ? cy - dy : cy + dy;
            if ((unsigned)y >= SP_H)
                continue;
            if (nf >= 0) {
                if (add) sp_fill_add(cx - nf, y, 2 * nf + 1, 1, c);
                else     sp_fill(cx - nf, y, 2 * nf + 1, 1, c);
            }
            for (int dx = nf + 1; ; dx++) {
                float cov = (xm - (float)dx) / wd + 0.5f;
                if (cov <= 0)
                    break;
                int a = cov_a[cov >= 1 ? 32 : (int)(cov * 32.0f + 0.5f)];
                if (!a)
                    continue;
                int keep = add ? 32 : 32 - a;
                put(cx + dx, y, a, keep, rs, true);
                if (dx)
                    put(cx - dx, y, a, keep, rs, true);
            }
        }
        xo = xi;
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
/* sp_glow_line and sp_glow_circle: see "soft edges" above */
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
        fill16(sp_fb + y * SP_W, SP_W, c);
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
