#pragma once

#include <stdbool.h>
#include <stdint.h>

/*
 * Serial link to the FT-9700 head unit (HEAD_LINK=1, no loopback):
 * USART2, PA2 = TX to the head, PA3 = RX from the head, 19200 8N1, the same
 * wiring as the stm32-head-unit-interface adapter.
 *
 * Display: the host sends a whole 42-byte display frame only when the
 * display changes. The firmware keeps it double buffered and resends the
 * current frame to the head every HEAD_DISPLAY_PERIOD_MS by itself, so the
 * refresh timing does not depend on the host. A new frame takes over at the
 * next frame boundary; a frame is never sent half old, half new.
 *
 * Host timeout: HID has no "port closed" signal, so the host must resend its
 * frame at least every HEAD_HOST_TIMEOUT_MS (every ~500 ms is plenty) even
 * when nothing changed. If it stops (app crashed or hung, USB reset or
 * suspend), the head shows dashes in the frequency digits with the backlight
 * off, instead of a stale display that looks valid. A display report with
 * length 0 releases the display at once (clean app exit). The dashes are
 * also shown from power-up until the first frame.
 *
 * Keypad: bytes from the head (13-byte frames starting 0x80) go to the host
 * unchanged through head_link_send(). The interrupt also picks out byte 2,
 * the hand mic's PTT line as sampled by the head, for ptt.c: PTT has to
 * work whether or not anything on the host reads the keypad.
 */

#define HEAD_DISPLAY_FRAME_LEN  42
#define HEAD_DISPLAY_SYNC       0x80    /* bit 7: first byte of a frame only */
#define HEAD_KEY_FRAME_LEN      13      /* keypad frames, sync 0x80 too */
#define HEAD_KEY_PTT_OFFSET     2       /* mic PTT voltage, 0-127 */
/* Start of one frame to the start of the next. A frame takes 21.9 ms on the
 * wire at 19200 8N1; 26 ms is what radio-display's display-test uses. */
#define HEAD_DISPLAY_PERIOD_MS  26
/* No valid frame from the host for this long: show dashes. */
#define HEAD_HOST_TIMEOUT_MS    1500

struct head_uart_stats {
    uint32_t frames_sent;       /* display frames sent to the head */
    uint32_t frames_new;        /* new frames accepted from the host */
    uint32_t frames_bad;        /* rejected: wrong length or sync bits */
    uint32_t rx_bytes;          /* bytes from the head */
    uint32_t rx_overruns;       /* USART overrun errors */
    uint32_t rx_dropped;        /* bytes lost: buffer to the host full */
    uint32_t key_frames;        /* keypad frames seen (PTT byte reached) */
    uint32_t host_timeouts;     /* dashes shown: no frame for the timeout */
    uint32_t host_releases;     /* dashes shown: length-0 report or USB
                                   reset / suspend */
};
extern volatile struct head_uart_stats head_uart_stats;

void head_uart_init(void);

/* A display frame from the host. Returns false if it is not a valid frame.
 * len 0 releases the display (dashes). */
bool head_uart_set_frame(const uint8_t *frame, uint16_t len);

/* The host is gone (USB reset or suspend): show dashes now. */
void head_uart_host_lost(void);

/* Latest mic PTT level from the head (keypad byte 2) and its age in ms.
 * Returns false if no keypad frame has been seen yet. */
bool head_uart_ptt_level(uint8_t *level, uint32_t *age_ms);

/* Main loop: starts display refreshes, forwards head bytes to the host. */
void head_uart_poll(void);
