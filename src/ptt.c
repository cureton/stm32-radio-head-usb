#include <libopencm3/cm3/nvic.h>
#include <libopencm3/cm3/systick.h>
#include <libopencm3/stm32/gpio.h>
#include <libopencm3/stm32/rcc.h>

#include "ptt.h"
#include "usb_descriptors.h"
#include "trace.h"

#if PTT_FROM_HEAD
#include "head_uart.h"
#endif

volatile struct ptt_stats ptt_stats;

static volatile uint32_t systick_ms;
static uint32_t last_ms;
static bool stable_pressed;
static uint8_t same_count;

void sys_tick_handler(void)
{
    systick_ms++;
}

#if PTT_FROM_HEAD

/*
 * The head samples the hand mic's PTT line and reports it as a 7-bit level
 * in keypad byte 2, about every 10 ms. It is a voltage, not a bit, so
 * threshold it with hysteresis: between the two levels the state does not
 * change, so noise near one threshold cannot make it chatter.
 *
 * Measured with a Yaesu HM-48 hand mic on the FT-9700 head (2026-12-06,
 * ~2000 frames): released 0x7f, held 0x0c-0x0d, nothing in between; the
 * mic's keypad (SW1/SW2, bytes 4/5) never moved it. The thresholds sit well
 * inside that gap. Other mic models may give other levels: check
 * ptt_stats.head_level (SWD) idle and held, and adjust these if needed.
 */
#define PTT_HEAD_PRESS_BELOW    0x40    /* level < this: pressed */
#define PTT_HEAD_RELEASE_ABOVE  0x60    /* level > this: released */
/* No keypad frame for this long (head unplugged, cable fault): released, so
 * a fault never leaves the mic live. Frames normally come every ~10 ms. */
#define PTT_HEAD_STALE_MS       100
/* A press must hold for two to three frames before it is accepted. */
#define PTT_DEBOUNCE_MS         20

static bool raw_pressed_state;

static bool read_raw_pressed(void)
{
    uint8_t level;
    uint32_t age_ms;

    if (!head_uart_ptt_level(&level, &age_ms) || age_ms > PTT_HEAD_STALE_MS) {
        if (raw_pressed_state) {
            ptt_stats.head_lost++;
        }
        raw_pressed_state = false;
        return false;
    }
    ptt_stats.head_level = level;
    if (level < PTT_HEAD_PRESS_BELOW) {
        raw_pressed_state = true;
    } else if (level > PTT_HEAD_RELEASE_ABOVE) {
        raw_pressed_state = false;
    }
    return raw_pressed_state;
}

static void ptt_input_init(void)
{
    /* Nothing to set up: head_uart_init() starts the keypad stream. */
}

#else /* PA0 button */

#define PTT_PORT        GPIOA
#define PTT_PIN         GPIO0
#define PTT_DEBOUNCE_MS 10

static bool read_raw_pressed(void)
{
    return gpio_get(PTT_PORT, PTT_PIN) == 0;
}

static void ptt_input_init(void)
{
    rcc_periph_clock_enable(RCC_GPIOA);
    /* KEY shorts PA0 to GND; no external pull-up on the Black Pill. */
    gpio_mode_setup(PTT_PORT, GPIO_MODE_INPUT, GPIO_PUPD_PULLUP, PTT_PIN);
}

#endif /* PTT_FROM_HEAD */

void ptt_init(void)
{
    ptt_input_init();

    systick_set_clocksource(STK_CSR_CLKSOURCE_AHB);
    systick_set_reload(rcc_ahb_frequency / 1000 - 1);
    systick_clear();
    systick_interrupt_enable();
    systick_counter_enable();

    stable_pressed = false;
    TRACE(TR_BOOT, 0, 0);
    audio_device_set_mute(true);
}


void ptt_poll(void)
{
    uint32_t now = systick_ms;

    if (now == last_ms) {
        return;
    }
    last_ms = now;

    bool raw_pressed = read_raw_pressed();

    if (raw_pressed == stable_pressed) {
        same_count = 0;
        return;
    }
    /* A press is accepted only after it has held for the debounce time. A
     * release is accepted at once: muting early is safe, and the sooner it
     * mutes, the less of the PTT release click gets through (the audio
     * mute lookahead, audio_adc.c, covers the rest). */
    if (raw_pressed && ++same_count < PTT_DEBOUNCE_MS) {
        return;
    }
    same_count = 0;
    stable_pressed = raw_pressed;

    if (stable_pressed) {
        ptt_stats.presses++;
    } else {
        ptt_stats.releases++;
    }
    TRACE(TR_PTT, stable_pressed, 0);
    /* Edges only: between presses the mute may be changed from the call
     * app (HID telephony), and the next press or release resyncs it. */
    audio_device_set_mute(!stable_pressed);
}

uint32_t ptt_millis(void)
{
    return systick_ms;
}

bool ptt_pressed(void)
{
    return stable_pressed;
}
