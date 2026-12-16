/**
 * @file comms.c
 * @brief Comms task (priority 5, woken by UART data, status every 500 ms).
 *
 * Decodes host packets, answers PING / GET_STATUS / GET_STATS itself and
 * forwards mission commands to Control through cmd_q. Control's replies and
 * events come back through out_q. Events go into a ring buffer that is only
 * drained while the host link is up, so nothing is lost during a disconnect
 * and the backlog is replayed at a limited rate on reconnect. Nothing here
 * can block Control: every queue operation uses a zero timeout.
 */
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "app.h"
#include "board.h"
#include "protocol.h"
#include "driver/uart.h"
#include "esp_log.h"
#include "esp_timer.h"

#define UART_PORT UART_NUM_0
#define LINK_TIMEOUT_US 3000000 /* host pings every second */
#define RX_WAIT_MS 20
#define EVENT_RING_LEN 64
#define REPLAY_PER_LOOP 2      /* replay rate limit: 100 events/s */
#define OVERLOAD_BURN_US 15000 /* CPU burnt per loop by INJECT_FAULT 3 */

static volatile bool s_link_up, s_overload;
static int64_t s_last_rx_us = -LINK_TIMEOUT_US;
static uint16_t s_tx_seq;

static out_msg_t s_ring[EVENT_RING_LEN];
static int s_ring_head, s_ring_count;
static uint16_t s_dropped;

bool comms_link_up(void) { return s_link_up; }
void comms_set_overload(bool on) { s_overload = on; }

static void send_packet(uint8_t type, uint16_t seq, const void *payload, uint8_t len)
{
    uint8_t wire[PROTO_MAX_WIRE];
    const size_t n = proto_encode(type, seq, payload, len, wire);
    uart_write_bytes(UART_PORT, wire, n); /* one call, so logs cannot interleave */
}

static void send_reply(bool ack, uint16_t seq, uint8_t cmd, uint8_t reason)
{
    const uint8_t p[2] = {cmd, reason};
    send_packet(ack ? MSG_ACK : MSG_NACK, seq, p, ack ? 1 : 2);
}

static void send_status(void)
{
    status_t st;
    if (xQueuePeek(status_q, &st, 0) == pdTRUE)
    {
        st.flags |= (s_link_up ? FLAG_LINK : 0) | (s_overload ? FLAG_OVERLOAD : 0);
        st.events_dropped = s_dropped;
        send_packet(MSG_STATUS, s_tx_seq++, &st, sizeof st);
    }
}

static void ring_push(const out_msg_t *m)
{
    if (s_ring_count == EVENT_RING_LEN)
    { /* full: overwrite the oldest */
        s_ring_head = (s_ring_head + 1) % EVENT_RING_LEN;
        s_ring_count--;
        s_dropped++;
    }
    s_ring[(s_ring_head + s_ring_count++) % EVENT_RING_LEN] = *m;
}

static void local_event(uint8_t code)
{
    const out_msg_t m = {.kind = OUT_EVENT, .code = code, .t_ms = (uint32_t)(esp_timer_get_time() / 1000)};
    ring_push(&m);
}

/* Debug text goes out unframed between packets; the host prints it as-is. */
static int log_vprintf(const char *fmt, va_list ap)
{
    char buf[200];
    const int n = vsnprintf(buf, sizeof buf, fmt, ap);
    uart_write_bytes(UART_PORT, buf, n < (int)sizeof buf ? n : (int)sizeof buf - 1);
    return n;
}

static void print_stats(void)
{
    static char buf[1024];
    vTaskGetRunTimeStats(buf);
    static const char header[] = "\nTask            Abs time   CPU\n";
    uart_write_bytes(UART_PORT, header, sizeof header - 1);
    uart_write_bytes(UART_PORT, buf, strlen(buf));
    const char *names[] = {"control", "sensors", "comms"};
    for (int i = 0; i < 3; i++)
    {
        TaskHandle_t t = xTaskGetHandle(names[i]);
        if (t != NULL)
        {
            const int n = snprintf(buf, sizeof buf, "%s stack free: %u bytes\n",
                                   names[i], (unsigned)uxTaskGetStackHighWaterMark(t));
            uart_write_bytes(UART_PORT, buf, n);
        }
    }
    /* Read current physical inputs, not the latched fault history. */
    const int n = snprintf(buf, sizeof buf, "inputs: emergency=%s tilt=%s\n",
                           board_emergency_pressed() ? "ACTIVE" : "clear",
                           board_tilted() ? "ACTIVE" : "clear");
    uart_write_bytes(UART_PORT, buf, n);
}

static void handle_packet(const packet_t *p)
{
    switch (p->type)
    {
    case CMD_PING:
        send_reply(true, p->seq, p->type, 0);
        break;
    case CMD_GET_STATUS:
        send_reply(true, p->seq, p->type, 0);
        send_status();
        break;
    case CMD_GET_STATS:
        send_reply(true, p->seq, p->type, 0);
        print_stats();
        break;
    case CMD_LAUNCH:
    case CMD_START_SCIENCE:
    case CMD_SAFE_MODE:
    case CMD_RECOVER:
    case CMD_SET_LIGHT_TARGET:
    case CMD_INJECT_FAULT:
    {
        const bool needs_arg = p->type == CMD_SET_LIGHT_TARGET || p->type == CMD_INJECT_FAULT;
        if (needs_arg && p->len < 1)
        {
            send_reply(false, p->seq, p->type, NACK_BAD_ARG);
            break;
        }
        const cmd_t c = {.seq = p->seq, .type = p->type, .arg = needs_arg ? p->payload[0] : 0};
        if (xQueueSend(cmd_q, &c, 0) != pdTRUE)
        {
            send_reply(false, p->seq, p->type, NACK_BUSY);
        }
        break; /* Control sends the ACK/NACK once it has acted */
    }
    default:
        send_reply(false, p->seq, p->type, NACK_UNKNOWN_CMD);
        break;
    }
}

/* Byte-wise frame assembly: 0x00 ends a frame. */
static void feed(const uint8_t *b, int n)
{
    static uint8_t frame[PROTO_MAX_WIRE];
    static size_t len;
    static bool overflow;
    for (int i = 0; i < n; i++)
    {
        if (b[i] != 0)
        {
            if (len < sizeof frame)
                frame[len++] = b[i];
            else
                overflow = true;
            continue;
        }
        if (len > 0)
        {
            packet_t p;
            if (!overflow && proto_decode(frame, len, &p) == 0)
            {
                s_last_rx_us = esp_timer_get_time();
                handle_packet(&p);
            }
            else
            {
                send_reply(false, 0, 0, NACK_BAD_FRAME);
            }
        }
        len = 0;
        overflow = false;
    }
}

void comms_task(void *arg)
{
    (void)arg;
    ESP_ERROR_CHECK(uart_driver_install(UART_PORT, 512, 0, 0, NULL, 0));
    esp_log_set_vprintf(log_vprintf);
    int64_t next_status_us = 0;

    for (;;)
    {
        /* Event-driven: block until the first byte arrives (or 20 ms). */
        uint8_t rx[128];
        int n = uart_read_bytes(UART_PORT, rx, 1, pdMS_TO_TICKS(RX_WAIT_MS));
        if (n > 0)
        {
            n += uart_read_bytes(UART_PORT, rx + 1, sizeof rx - 1, 0);
            feed(rx, n);
        }

        out_msg_t m;
        while (xQueueReceive(out_q, &m, 0) == pdTRUE)
        {
            if (m.kind == OUT_EVENT)
                ring_push(&m);
            else
                send_reply(m.kind == OUT_ACK, m.seq, m.code, (uint8_t)m.arg);
        }

        const int64_t now = esp_timer_get_time();
        const bool up = now - s_last_rx_us < LINK_TIMEOUT_US;
        if (up != s_link_up)
        {
            s_link_up = up;
            local_event(up ? EV_LINK_BACK : EV_LINK_LOST);
        }
        /* Replay buffered events only while someone is listening. */
        for (int i = 0; s_link_up && i < REPLAY_PER_LOOP && s_ring_count > 0; i++)
        {
            const out_msg_t *e = &s_ring[s_ring_head];
            uint8_t p[7] = {e->t_ms, e->t_ms >> 8, e->t_ms >> 16, e->t_ms >> 24,
                            e->code, (uint8_t)e->arg, (uint8_t)(e->arg >> 8)};
            send_packet(MSG_EVENT, s_tx_seq++, p, sizeof p);
            s_ring_head = (s_ring_head + 1) % EVENT_RING_LEN;
            s_ring_count--;
        }
        if (now >= next_status_us)
        {
            next_status_us = now + STATUS_PERIOD_MS * 1000;
            if (s_link_up)
                send_status();
        }

        /* Deliberate overload of this low-priority task, for timing evidence. */
        if (s_overload)
        {
            const int64_t until = esp_timer_get_time() + OVERLOAD_BURN_US;
            while (esp_timer_get_time() < until)
            {
            }
        }
    }
}
