/* sp_snd.c -- sound: a queue of square waves and noise.
 *
 * The games queue short pieces (a tone, a sweep, a hiss); sp_snd_render()
 * plays them one after the other while the game goes on. One voice: a new
 * effect waits for the one before it, so keep effects short (under 150 ms)
 * or call sp_snd_flush() first when the new one matters more.
 * (From the sound of TINY on the PicoBoy, without its robot voice.)
 */
#include "sp.h"

enum { K_QUIET, K_TONE, K_BUZZ, K_HISS };
typedef struct { uint8_t kind; uint16_t a, b, ms; } seg_t;

#define QN 512                              /* a power of two */
static seg_t q[QN];
static volatile uint32_t q_rd, q_wr;

static seg_t cur;
static int left, sub;                       /* samples left in the piece, in its 1 or 2 ms slice */
static bool playing, second;
static uint32_t phase, inc, lfsr = 0x1d872b41u;
static int level;                           /* smoothed, so pieces do not click */

#define AMP 44

static uint32_t hz_inc(unsigned hz) { return (uint32_t)(((uint64_t)hz << 32) / SP_SND_RATE); }

static void push(int kind, unsigned a, unsigned b, unsigned ms)
{
    if (!ms || ((q_wr - q_rd) & (QN - 1)) == QN - 1)
        return;
    seg_t *s = &q[q_wr & (QN - 1)];
    s->kind = (uint8_t)kind;
    s->a = (uint16_t)a;
    s->b = (uint16_t)b;
    s->ms = (uint16_t)ms;
    q_wr++;
}

void sp_tone(unsigned hz, unsigned ms) { push(hz ? K_TONE : K_QUIET, hz, 0, ms); }
void sp_quiet(unsigned ms) { push(K_QUIET, 0, 0, ms); }
void sp_noise(unsigned ms) { push(K_HISS, 0, 0, ms); }

void sp_sweep(unsigned from, unsigned to, unsigned ms)
{
    for (unsigned t = 0; t < ms; t += 4)
        sp_tone((unsigned)((long)from + ((long)to - (long)from) * (long)t / (long)ms), 4);
}

void sp_snd_flush(void)
{
    q_rd = q_wr;
    playing = false;
}

void sp_sfx_zap(void)  { sp_sweep(1900, 900, 24); }
void sp_sfx_pick(void) { sp_tone(1320, 30); sp_tone(1980, 45); }
void sp_sfx_hit(void)  { sp_noise(18); sp_sweep(700, 220, 50); }
void sp_sfx_bad(void)  { sp_snd_flush(); sp_sweep(420, 110, 160); }
void sp_sfx_die(void)  { sp_snd_flush(); sp_noise(60); sp_sweep(520, 70, 380); }
void sp_sfx_win(void)  { sp_tone(880, 60); sp_tone(1175, 60); sp_tone(1760, 130); }
void sp_sfx_ui(void)   { sp_sweep(1500, 700, 20); }

void sp_snd_render(uint8_t *out, int n)
{
    for (int i = 0; i < n; i++) {
        int want = 0;
        if (!playing && q_rd != q_wr) {
            cur = q[q_rd & (QN - 1)];
            q_rd++;
            left = cur.ms * SP_SND_RATE / 1000;
            sub = 0;
            second = true;
            playing = true;
            if (cur.kind == K_TONE)
                inc = hz_inc(cur.a);
        }
        if (playing) {
            if (cur.kind == K_BUZZ && sub <= 0) {           /* 2 ms of one pitch, 2 ms of the other */
                second = !second;
                inc = hz_inc(second ? cur.b : cur.a);
                sub = SP_SND_RATE * 2 / 1000;
            } else if (cur.kind == K_HISS && sub <= 0) {    /* a new pitch every millisecond */
                lfsr ^= lfsr << 13;
                lfsr ^= lfsr >> 17;
                lfsr ^= lfsr << 5;
                inc = hz_inc(2500u + (lfsr >> 8) % 4500u);
                sub = SP_SND_RATE / 1000;
            }
            sub--;
            if (cur.kind != K_QUIET) {
                phase += inc;
                want = phase & 0x80000000u ? AMP : -AMP;
            }
            if (--left <= 0)
                playing = false;
        }
        int step = want - level;               /* halve the distance, but always arrive */
        level += (step > 1 || step < -1) ? step / 2 : step;
        out[i] = (uint8_t)(128 + level);
    }
}

