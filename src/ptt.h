#pragma once

#include <stdbool.h>
#include <stdint.h>

/*
 * Push-to-talk. The source depends on the build:
 *  - with the head UART (HEAD_LINK=1, no loopback): the hand mic's PTT line,
 *    sampled by the FT-9700 head as a voltage and sent in keypad byte 2;
 *    thresholded with hysteresis in ptt.c. PA0 is not used.
 *  - otherwise: the Black Pill's KEY button (PA0, pressed = low).
 *
 * PTT drives the USB Feature Unit mute: held = unmuted, released = muted.
 * Each change is reported to the host through the AudioControl status
 * interrupt, so the OS mixer (and anything watching it) follows PTT.
 */

#if defined(HEAD_LINK) && !defined(HEAD_LINK_LOOPBACK)
#define PTT_FROM_HEAD 1
#else
#define PTT_FROM_HEAD 0
#endif

struct ptt_stats {
    uint32_t presses;
    uint32_t releases;
    uint32_t head_level;    /* last PTT level from the head (0-127) */
    uint32_t head_lost;     /* released because keypad frames stopped */
};
extern volatile struct ptt_stats ptt_stats;

/* Configures the PTT input and a 1 kHz SysTick for debouncing. Starts
 * muted. */
void ptt_init(void);

/* Call from the main loop; acts once per millisecond tick. */
void ptt_poll(void);

bool ptt_pressed(void);

/* Milliseconds since ptt_init() (SysTick). */
uint32_t ptt_millis(void);
