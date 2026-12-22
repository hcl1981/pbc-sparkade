/* main.c -- SPARKADE on the PicoBoy Color Plus.
 *
 * Two frames: while one goes to the panel by DMA (17 ms at 62.5 MHz) the
 * next is drawn into the other. The games get the real time between
 * frames, so they run as fast on a slow frame as on a quick one.
 */
#include <string.h>
#include "pico/stdlib.h"
#include "pico/stdio_usb.h"
#include "hardware/clocks.h"
#include "hardware/flash.h"
#include "hardware/sync.h"
#include "board.h"
#include "pbc.h"
#include "../sp.h"

static uint16_t fb[2][PBC_LCD_W * PBC_LCD_H];

static void led(unsigned pin, bool on)
{
    gpio_init(pin);
    gpio_set_dir(pin, GPIO_OUT);
    gpio_put(pin, on);
}

static void __attribute__((noreturn)) fatal(const char *what, uint32_t addr)
{
    static const char hex[] = "0123456789ABCDEF";
    char a[9];
    for (int i = 0; i < 8; i++)
        a[i] = hex[(addr >> (28 - 4 * i)) & 15];
    a[8] = 0;
    uint16_t bg = RGB(64, 0, 8), fg = RGB(255, 255, 255);
    pbc_display_wait();
    pbc_display_backlight(200);
    pbc_display_fill(0, 0, PBC_LCD_W, PBC_LCD_H, bg);
    pbc_display_text(24, 50, "SPARKADE STOPPED", RGB(255, 160, 32), bg);
    pbc_display_text(24, 80, what, fg, bg);
    pbc_display_text(24, 100, "AT", fg, bg);
    pbc_display_text(48, 100, a, fg, bg);
    for (;;) {
        led(PBC_PIN_LED_RED, true);
        busy_wait_ms(120);
        led(PBC_PIN_LED_RED, false);
        busy_wait_ms(120);
    }
}

void __wrap_panic(const char *fmt, ...);
void __wrap_panic(const char *fmt, ...)
{
    fatal(fmt ? fmt : "PANIC", (uint32_t)(uintptr_t)__builtin_return_address(0));
}

void __wrap_hard_assertion_failure(void);
void __wrap_hard_assertion_failure(void)
{
    fatal("ASSERTION", (uint32_t)(uintptr_t)__builtin_return_address(0));
}

void pbc_hardfault_report(uint32_t *sp);
void pbc_hardfault_report(uint32_t *sp)
{
    fatal("HARD FAULT", sp[6]);
}

void __attribute__((naked)) isr_hardfault(void);
void __attribute__((naked)) isr_hardfault(void)
{
    __asm volatile (
        "tst   lr, #4          \n"
        "ite   eq              \n"
        "mrseq r0, msp         \n"
        "mrsne r0, psp         \n"
        "ldr   r1, =pbc_hardfault_report \n"
        "bx    r1              \n"
    );
}

uint32_t plat_ms(void) { return to_ms_since_boot(get_absolute_time()); }

/* ---- best scores: one sector of the flash ----------------------------------
 * At 2 MB less 4 KB: behind this firmware, in front of everything PBCemu
 * and MicroPython keep (their drives start at 7 MB and 14.6 MB), so
 * changing firmware and back loses nothing of theirs. */
#define SAVE_OFFSET (0x200000u - FLASH_SECTOR_SIZE)

bool plat_load(void *data, size_t size)
{
    if (size > 512)
        return false;
    memcpy(data, (const void *)(XIP_BASE + SAVE_OFFSET), size);
    return true;
}

void plat_save(const void *data, size_t size)
{
    static uint8_t page[512];
    if (size > sizeof page)
        return;
    memset(page, 0xff, sizeof page);
    memcpy(page, data, size);
    if (!memcmp(page, (const void *)(XIP_BASE + SAVE_OFFSET), sizeof page))
        return;
    /* nothing may run from flash meanwhile: no interrupt, and the sound
     * and the picture go on by DMA from RAM */
    pbc_display_wait();
    uint32_t irq = save_and_disable_interrupts();
    flash_range_erase(SAVE_OFFSET, FLASH_SECTOR_SIZE);
    flash_range_program(SAVE_OFFSET, page, sizeof page);
    restore_interrupts(irq);
}

int main(void)
{
    set_sys_clock_khz(150000, true);
    /* set_sys_clock_khz left clk_peri on the USB PLL (48 MHz): back to the
     * system clock, or the panel gets a third of its speed */
    uint32_t hz = clock_get_hz(clk_sys);
    clock_configure(clk_peri, 0, CLOCKS_CLK_PERI_CTRL_AUXSRC_VALUE_CLK_SYS, hz, hz);

    led(PBC_PIN_LED_GREEN, false);
    led(PBC_PIN_LED_YELLOW, false);
    led(PBC_PIN_LED_RED, false);
    pbc_input_init();
    pbc_display_init();

    int back = 0;
    sp_fb = fb[back];
    sp_init();

    /* the first picture, then the light: nothing old flashes up */
    sp_tick(0, 0.02f);
    sp_draw();
    pbc_display_frame(fb[back]);
    pbc_display_wait();
    for (int i = 1; i <= 16; i++) {
        /* up to the full 255: the light's PWM runs at 2.3 kHz, and anything less
         * than fully on is heard as a whine in the speaker */
        pbc_display_backlight((uint8_t)(i * 16 - 1));
        sleep_ms(12);
    }
    pbc_audio_init();
    /* a serial port on USB, only so that a new firmware gets in without the BOOT
     * button: opening it at 1200 baud restarts the board as the BOOTSEL drive */
    stdio_usb_init();

    uint64_t last = time_us_64();
    for (;;) {
        uint64_t now = time_us_64();
        float dt = (float)(now - last) * 1e-6f;
        last = now;

        back ^= 1;
        sp_fb = fb[back];
        sp_tick(pbc_input(), dt);
        pbc_audio_fill();
        sp_draw();
        pbc_audio_fill();
        pbc_display_wait();                 /* the frame before this one is out */
        pbc_display_frame(fb[back]);
        pbc_audio_fill();
        /* never faster than 60 frames a second: the buttons are read once
         * per frame and take two readings to count */
        uint64_t t = time_us_64() - now;
        if (t < 16000)
            sleep_us(16000 - t);
    }
}
