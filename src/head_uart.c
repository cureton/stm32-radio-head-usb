#if defined(HEAD_LINK) && !defined(HEAD_LINK_LOOPBACK)

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include <libopencm3/cm3/nvic.h>
#include <libopencm3/stm32/gpio.h>
#include <libopencm3/stm32/rcc.h>
#include <libopencm3/stm32/usart.h>

#include "head_uart.h"
#include "head_link.h"
#include "ptt.h"        /* ptt_millis(): SysTick ms */

#define HEAD_USART          USART2
#define HEAD_BAUD           19200

volatile struct head_uart_stats head_uart_stats;

/*
 * Display double buffer. frame_cur is what the USART interrupt sends and is
 * only changed between frames, from the main loop, while the USART is idle.
 * frame_next is written by the main loop (USB) at any time. So neither
 * buffer is ever touched by both sides at once.
 */
static uint8_t frame_cur[HEAD_DISPLAY_FRAME_LEN];
static uint8_t frame_next[HEAD_DISPLAY_FRAME_LEN];
static bool next_ready;         /* frame_next holds a frame not yet shown */
static bool have_frame;         /* frame_cur is valid: refresh it */
static uint32_t last_start_ms;

static volatile bool tx_busy;
static volatile uint8_t tx_pos;

/* Bytes from the head: USART interrupt writes, main loop reads. */
#define RX_BUF_LEN 256          /* power of two */
static uint8_t rx_buf[RX_BUF_LEN];
static volatile uint16_t rx_head, rx_tail;  /* free-running */

void head_uart_init(void)
{
    rcc_periph_clock_enable(RCC_GPIOA);
    rcc_periph_clock_enable(RCC_USART2);

    /* PA2 = TX (no pull-up: as on the adapter), PA3 = RX with pull-up so an
     * unconnected head reads as idle line rather than noise. */
    gpio_mode_setup(GPIOA, GPIO_MODE_AF, GPIO_PUPD_NONE, GPIO2);
    gpio_mode_setup(GPIOA, GPIO_MODE_AF, GPIO_PUPD_PULLUP, GPIO3);
    gpio_set_af(GPIOA, GPIO_AF7, GPIO2 | GPIO3);

    usart_set_baudrate(HEAD_USART, HEAD_BAUD);
    usart_set_databits(HEAD_USART, 8);
    usart_set_stopbits(HEAD_USART, USART_STOPBITS_1);
    usart_set_parity(HEAD_USART, USART_PARITY_NONE);
    usart_set_flow_control(HEAD_USART, USART_FLOWCONTROL_NONE);
    usart_set_mode(HEAD_USART, USART_MODE_TX_RX);
    usart_enable_rx_interrupt(HEAD_USART);
    usart_enable(HEAD_USART);

    nvic_enable_irq(NVIC_USART2_IRQ);
}

void usart2_isr(void)
{
    const uint32_t sr = USART_SR(HEAD_USART);

    /* Reading SR then DR clears RXNE and the error flags (ORE, FE, NE). */
    if (sr & (USART_SR_RXNE | USART_SR_ORE | USART_SR_FE | USART_SR_NE)) {
        const uint8_t b = (uint8_t)USART_DR(HEAD_USART);

        if (sr & USART_SR_ORE) {
            head_uart_stats.rx_overruns++;
        }
        if (sr & USART_SR_RXNE) {
            if ((uint16_t)(rx_head - rx_tail) < RX_BUF_LEN) {
                rx_buf[rx_head & (RX_BUF_LEN - 1)] = b;
                rx_head++;
            } else {
                head_uart_stats.rx_dropped++;
            }
            head_uart_stats.rx_bytes++;
        }
    }

    if ((USART_CR1(HEAD_USART) & USART_CR1_TXEIE) && (sr & USART_SR_TXE)) {
        if (tx_pos < HEAD_DISPLAY_FRAME_LEN) {
            usart_send(HEAD_USART, frame_cur[tx_pos++]);
        } else {
            usart_disable_tx_interrupt(HEAD_USART);
            tx_busy = false;
        }
    }
}

bool head_uart_set_frame(const uint8_t *frame, uint16_t len)
{
    /* Bit 7 marks the first byte of a frame, so it must be set there and
     * nowhere else, or the head would lose sync. */
    bool ok = len == HEAD_DISPLAY_FRAME_LEN &&
              (frame[0] & HEAD_DISPLAY_SYNC);

    for (uint16_t i = 1; ok && i < len; i++) {
        ok = !(frame[i] & HEAD_DISPLAY_SYNC);
    }
    if (!ok) {
        head_uart_stats.frames_bad++;
        return false;
    }
    /* Replaces any frame still waiting: only the latest one matters. */
    memcpy(frame_next, frame, HEAD_DISPLAY_FRAME_LEN);
    next_ready = true;
    head_uart_stats.frames_new++;
    return true;
}

void head_uart_poll(void)
{
    const uint32_t now = ptt_millis();

    /* Head → host. */
    while (rx_tail != rx_head) {
        uint16_t tail = rx_tail;
        uint16_t n = (uint16_t)(rx_head - tail);
        uint16_t off = tail & (RX_BUF_LEN - 1);

        if (n > RX_BUF_LEN - off) {
            n = RX_BUF_LEN - off;       /* up to the wrap; rest next time */
        }
        n = head_link_send(&rx_buf[off], n);
        if (n == 0) {
            break;                      /* host side full: try later */
        }
        rx_tail = tail + n;
    }

    /* Host → head: refresh at a steady rate, swapping in a new frame only
     * between frames. */
    if (tx_busy || (!have_frame && !next_ready) ||
        (have_frame && (uint32_t)(now - last_start_ms) < HEAD_DISPLAY_PERIOD_MS)) {
        return;
    }
    if (next_ready) {
        memcpy(frame_cur, frame_next, HEAD_DISPLAY_FRAME_LEN);
        next_ready = false;
        have_frame = true;
    }
    last_start_ms = now;
    head_uart_stats.frames_sent++;
    tx_pos = 0;
    tx_busy = true;
    usart_enable_tx_interrupt(HEAD_USART);  /* TXE is set: ISR sends byte 0 */
}

#endif /* HEAD_LINK && !HEAD_LINK_LOOPBACK */
