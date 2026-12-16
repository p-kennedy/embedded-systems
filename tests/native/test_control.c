/* Exercise the actual control implementation with a fake clock and board.
 * These tests verify decisions, not electrical outputs or RTOS scheduling.
 * Including the implementation keeps its internal functions private in the
 * production firmware while allowing deterministic unit tests here. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../../firmware/main/control.c"

static int64_t now_us, edge_us;
static bool emergency, tilted, red, stale_injected, overloaded;
static uint16_t applied;
static out_msg_t last_reply;
static status_t snapshot;

int64_t esp_timer_get_time(void) { return now_us; }
int64_t board_emergency_edge_us(void) { return edge_us; }
bool board_emergency_pressed(void) { return emergency; }
bool board_tilted(void) { return tilted; }
void board_payload(uint16_t duty) { applied = duty; }
void board_led(board_led_t led, bool on) { if (led == LED_RED) red = on; }
void board_trace(bool high) { (void)high; }
bool comms_link_up(void) { return false; }
void sensors_set_stale_test(bool on) { stale_injected = on; }
void comms_set_overload(bool on) { overloaded = on; }
BaseType_t xQueueSend(QueueHandle_t q, const void *item, TickType_t wait)
{
    (void)q; assert(wait == 0);
    const out_msg_t *m = item;
    if (m->kind != OUT_EVENT) last_reply = *m;
    return pdTRUE;
}
BaseType_t xQueueOverwrite(QueueHandle_t q, const void *item)
{ (void)q; snapshot = *(const status_t *)item; return pdTRUE; }
BaseType_t xQueueReceive(QueueHandle_t q, void *item, TickType_t wait)
{ (void)q; (void)item; (void)wait; return pdFALSE; }
TickType_t xTaskGetTickCount(void) { return 0; }
BaseType_t xTaskNotifyWait(uint32_t a, uint32_t b, uint32_t *bits, TickType_t wait)
{ (void)a; (void)b; (void)bits; (void)wait; return pdFALSE; }

static void command(uint8_t type, uint8_t arg, int expected_nack)
{
    const cmd_t cmd = {.seq = 42, .type = type, .arg = arg};
    handle_command(&cmd);
    assert(last_reply.seq == 42 && last_reply.code == type);
    assert(last_reply.kind == (expected_nack ? OUT_NACK : OUT_ACK));
    assert(last_reply.arg == expected_nack);
}
static void advance(int64_t delta)
{
    now_us += delta;
    c.sample.t_us = now_us;
    update_mission();
    update_warnings();
    update_payload();
}
int main(void)
{
    memset(&c, 0, sizeof c);
    c.state = ST_PRELAUNCH; c.battery_pm = 800; c.target_pct = 60;
    c.sample.temp_dc = 240; c.sample.sun_pct = 80;
    advance(0); assert(applied == 1000);
    command(CMD_LAUNCH, 0, NACK_BAD_STATE);
    advance(2000000); assert(c.diag_ok && applied == 0);
    command(CMD_LAUNCH, 0, 0); advance(5000000);
    assert(c.state == ST_ORBIT && applied == 200);
    command(CMD_START_SCIENCE, 0, 0);
    const uint8_t targets[] = {0, 20, 50, 80, 100};
    for (unsigned i = 0; i < sizeof targets; ++i) {
        command(CMD_SET_LIGHT_TARGET, targets[i], 0); update_payload();
        assert(applied == targets[i] * 10);
        publish_status(); assert(snapshot.pwm_pm == applied);
        assert(snapshot.actual_pct == targets[i] && snapshot.reserved == -1);
    }
    command(CMD_SET_LIGHT_TARGET, 101, NACK_BAD_ARG);
    c.battery_pm = 299; advance(20000);
    assert(c.state == ST_LOW_POWER && applied == 200);
    c.battery_pm = 99; advance(20000); assert(applied == 0);
    c.battery_pm = 500; advance(20000); assert(c.state == ST_LOW_POWER);
    c.battery_pm = 501; advance(20000); assert(c.state == ST_SCIENCE && applied == 1000);
    c.sample.temp_dc = 300; advance(20000); assert(applied == 0 && (c.flags & FLAG_THERMAL));
    c.sample.temp_dc = 290; advance(20000); assert(applied == 0);
    c.sample.temp_dc = 280; advance(20000); assert(applied == 1000 && !(c.flags & FLAG_THERMAL));
    c.sample.sun_pct = 14; update_warnings(); assert(c.flags & FLAG_ECLIPSE);
    c.sample.sun_pct = 15; update_warnings(); assert(!(c.flags & FLAG_ECLIPSE));
    emergency = true; edge_us = now_us - 57;
    handle_inputs(BOARD_EVT_EMERGENCY);
    assert(c.state == ST_SAFE && applied == 0 && red && c.st.safe_latency_us == 57);
    command(CMD_RECOVER, 0, NACK_FAULT_ACTIVE);
    emergency = false; command(CMD_RECOVER, 0, 0); advance(3000000);
    assert(c.state == ST_ORBIT && applied == 200);
    tilted = true;
    check_faults(now_us); check_faults(now_us); assert(c.state == ST_ORBIT);
    check_faults(now_us); assert(c.state == ST_SAFE && (c.faults & FAULT_TILT));
    tilted = false; check_faults(now_us); command(CMD_RECOVER, 0, 0); advance(3000000);
    command(CMD_INJECT_FAULT, INJ_OVERTEMP, 0); check_faults(now_us);
    assert(c.state == ST_SAFE && (c.faults & FAULT_OVERTEMP));
    command(CMD_RECOVER, 0, NACK_FAULT_ACTIVE);
    command(CMD_INJECT_FAULT, INJ_CLEAR, 0); command(CMD_RECOVER, 0, 0); advance(3000000);
    command(CMD_INJECT_FAULT, INJ_STALE, 0); assert(stale_injected);
    now_us += 300001; check_faults(now_us);
    assert(c.state == ST_SAFE && (c.faults & FAULT_STALE));
    command(CMD_INJECT_FAULT, INJ_CLEAR, 0); assert(!stale_injected);
    c.sample.t_us = now_us; command(CMD_RECOVER, 0, 0); advance(3000000);
    command(CMD_INJECT_FAULT, INJ_OVERLOAD, 0); assert(overloaded);
    command(CMD_INJECT_FAULT, INJ_CLEAR, 0); assert(!overloaded);
    command(CMD_SAFE_MODE, 0, 0); assert(c.state == ST_SAFE && applied == 0);
    puts("native control tests passed (PWM, states, power, thermal, faults, recovery)");
    return 0;
}
