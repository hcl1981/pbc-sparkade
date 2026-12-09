/* host.c -- SPARKADE without the hardware, for testing on a PC.
 *
 *   host SCRIPT
 *
 * The script is one string, read from left to right; a frame is 1/60 s:
 *   g3,1;      start game 3 (0 .. 15, in the launcher's order) in mode 1
 *              (0 normal, 1 fast, 2 extreme), as if chosen in the launcher
 *   w30        wait 30 frames
 *   u d l r a b c     tap that button (4 frames down, 2 up); c = joystick pressed
 *   +u ... -u  press and hold / let go (hold several at once: +l+b w20 -l-b)
 *   sNAME;     save the frame as NAME.ppm (tools/shot.py makes PNGs of them)
 *   p          print state and score:  "state 2 score 150"
 *   x          run the test's own player until the game is over or 20000 frames
 *              have passed (see sp_test_buttons below)
 *
 * State: 0 start picture, 1 launcher, 2 playing, 3 game over.
 *
 * A test that plays by itself: link a file that defines
 *     uint32_t sp_test_buttons(int frame);
 * It is asked once per frame for the buttons while the script waits (w, x).
 * It may read the game's variables if the game's file exposes them under
 * #ifdef SP_HOST.
 *
 * Best scores go to the file sparkade.sav in the current directory.
 * Built with the address and undefined-behaviour sanitizers: a wild pointer
 * or an overflow in a game stops the run with a report.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "sp.h"

__attribute__((weak)) uint32_t sp_test_buttons(int frame) { (void)frame; return 0; }

static uint32_t ms;
static int frames;
uint32_t plat_ms(void) { return ms; }

bool plat_load(void *data, size_t size)
{
    FILE *f = fopen("sparkade.sav", "rb");
    if (!f)
        return false;
    bool ok = fread(data, 1, size, f) == size;
    fclose(f);
    return ok;
}

void plat_save(const void *data, size_t size)
{
    FILE *f = fopen("sparkade.sav", "wb");
    if (f) {
        fwrite(data, 1, size, f);
        fclose(f);
    }
}

static px_t fb[SP_W * SP_H];
static long sounded;
static double draw_us_max, draw_us_sum;

#include <time.h>
static double now_us(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec * (double)1e6 + (double)t.tv_nsec * (double)1e-3;
}

static void save(const char *name)
{
    char path[256];
    snprintf(path, sizeof path, "%s.ppm", name);
    FILE *f = fopen(path, "wb");
    if (!f) { perror(path); exit(1); }
    fprintf(f, "P6\n%d %d\n255\n", SP_W, SP_H);
    for (int i = 0; i < SP_W * SP_H; i++) {
        unsigned p = fb[i];                 /* BGR 565 */
        unsigned char rgb[3] = { (unsigned char)((p & 31) << 3 | (p & 31) >> 2),
                                 (unsigned char)((p >> 5 & 63) << 2 | (p >> 5 & 63) >> 4),
                                 (unsigned char)((p >> 11) << 3 | (p >> 11) >> 2) };
        fwrite(rgb, 1, 3, f);
    }
    fclose(f);
}

static void frame(uint32_t btn)
{
    static uint8_t buf[SP_SND_RATE / 60];
    sp_tick(btn | sp_test_buttons(frames), 1.0f / 60);
    double t0 = now_us();
    sp_draw();
    double d = now_us() - t0;
    draw_us_sum += d;
    if (d > draw_us_max) draw_us_max = d;
    sp_snd_render(buf, sizeof buf);
    for (unsigned i = 0; i < sizeof buf; i++)
        if (buf[i] != 128)
            sounded++;
    ms += 17;
    frames++;
}

static uint32_t button(int c)
{
    switch (c) {
    case 'u': return SP_UP;
    case 'd': return SP_DOWN;
    case 'l': return SP_LEFT;
    case 'r': return SP_RIGHT;
    case 'a': return SP_A;
    case 'b': return SP_B;
    case 'c': return SP_C;
    }
    return 0;
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "host SCRIPT   (see the top of tools/host.c)\n");
        return 1;
    }
    sp_fb = fb;
    sp_init();
    uint32_t held = 0;
    for (const char *s = argv[1]; *s; s++) {
        char name[200];
        int n = 0;
        if (*s == 'w') {
            int k = (int)strtol(s + 1, (char **)&s, 10);
            s--;
            while (k-- > 0)
                frame(held);
        } else if (*s == 'x') {
            for (int k = 0; k < 20000 && sp_debug_state() == 2; k++)
                frame(held);
        } else if (*s == 'g') {
            int gm = (int)strtol(s + 1, (char **)&s, 10), md = 0;
            if (*s == ',')
                md = (int)strtol(s + 1, (char **)&s, 10);
            if (*s != ';') s--;
            sp_debug_start(gm, md);
            frame(held);
        } else if (*s == 's') {
            s++;
            while (*s && *s != ';' && n < 199)
                name[n++] = *s++;
            name[n] = 0;
            save(name);
        } else if (*s == 'p') {
            extern int32_t sp_debug_score(void);
            printf("state %d score %ld frame %d\n", sp_debug_state(), (long)sp_debug_score(), frames);
        } else if (*s == '+' && button(s[1])) {
            held |= button(*++s);
        } else if (*s == '-' && button(s[1])) {
            held &= ~button(*++s);
        } else if (button(*s)) {
            for (int k = 0; k < 4; k++) frame(held | button(*s));
            for (int k = 0; k < 2; k++) frame(held);
        }
    }
    fprintf(stderr, "frames %d, drawing %.0f us on average, %.0f us at most (on this PC), sound: %ld samples\n",
            frames, frames ? draw_us_sum / frames : 0, draw_us_max, sounded);
    return 0;
}
