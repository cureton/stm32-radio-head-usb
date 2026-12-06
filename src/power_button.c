#include "power_button.h"

#if POWER_BUTTON

#include <libopencm3/stm32/gpio.h>
#include <libopencm3/stm32/rcc.h>

#include "ptt.h"        /* ptt_millis(): SysTick ms */

#define POWER_PORT          GPIOA
#define POWER_PIN           GPIO0
#define POWER_DEBOUNCE_MS   10

volatile struct power_button_stats power_button_stats;

static uint32_t last_ms;
static bool stable_pressed;
static uint8_t same_count;
static bool report_pending;

void power_button_init(void)
{
    rcc_periph_clock_enable(RCC_GPIOA);
    /* Button shorts PA0 to GND; no external pull-up on the Black Pill. */
    gpio_mode_setup(POWER_PORT, GPIO_MODE_INPUT, GPIO_PUPD_PULLUP, POWER_PIN);
}

void power_button_poll(void)
{
    const uint32_t now = ptt_millis();

    if (now == last_ms) {
        return;
    }
    last_ms = now;

    const bool raw_pressed = gpio_get(POWER_PORT, POWER_PIN) == 0;

    if (raw_pressed == stable_pressed) {
        same_count = 0;
        return;
    }
    if (++same_count < POWER_DEBOUNCE_MS) {
        return;
    }
    same_count = 0;
    stable_pressed = raw_pressed;
    if (stable_pressed) {
        power_button_stats.presses++;
    } else {
        power_button_stats.releases++;
    }
    /* Only the latest state matters: a press and release both waiting
     * collapse to the release, which the host still sees as a change only
     * if it read the press. Edges are far slower than EP 0x83, so this does
     * not happen in practice. */
    report_pending = true;
}

bool power_button_pressed(void)
{
    return stable_pressed;
}

bool power_button_report_pending(uint8_t *report)
{
    if (!report_pending) {
        return false;
    }
    report[0] = POWER_BUTTON_REPORT_ID;
    report[1] = stable_pressed ? 1 : 0;
    return true;
}

void power_button_report_sent(void)
{
    report_pending = false;
    power_button_stats.reports_sent++;
}

#endif /* POWER_BUTTON */
