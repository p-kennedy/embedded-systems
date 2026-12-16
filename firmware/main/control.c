/**
 * @file control.c
 * @brief Control task (priority 12, every 20 ms). Owns the mission state and
 *        every output: fault latching and safe mode, the payload light loop,
 *        the simulated power and thermal model, the status LEDs and the
 *        timing statistics. It never blocks on anything except its own
 *        period and the Emergency/tilt task notification.
 */
#include "app.h"
#include "board.h"
#include "protocol.h"
#include "pins.h"
#include "esp_timer.h"

/* ---- Tunables ----------------------------------------------------------- */
#define PERIOD_US (CONTROL_PERIOD_MS * 1000)
#define STALE_US 300000  /* 3 missed sensor periods */
#define DIAG_MS 2000     /* pre-launch self-test: payload at 100 % */
#define LAUNCH_MS 5000   /* launch countdown */
#define RECOVERY_MS 3000 /* faults must stay clear this long */
#define TEMP_WARN_DC 300 /* 30.0 degC: shed payload, warn */
#define TEMP_WARN_CLEAR_DC 280
#define TEMP_CRIT_DC 380 /* 38.0 degC: safe mode */
#define INJ_TEMP_DC 300  /* INJECT_FAULT over-temp adds +30 degC */
#define BATT_START_PM 800
#define BATT_LOW_PM 300  /* dim payload, warn */
#define BATT_CRIT_PM 100 /* payload off */
#define BATT_OK_PM 500   /* leave low power */
#define ECLIPSE_SUN_PCT 15
#define ORBIT_TARGET_PCT 20 /* payload level outside science mode */
#define LOW_POWER_CAP_PCT 20
#define DEFAULT_TARGET_PCT 60
/* Simulated power, in 0.1 % of battery per second (accelerated for the demo). */
#define SOLAR_GAIN_PM_S 30.0f /* full sun charges 3 %/s */
#define BASE_DRAIN_PM_S 3.0f
#define PAYLOAD_DRAIN_PM_S 15.0f /* payload at 100 % */
#define KNOB_DRAIN_PM_S 20.0f    /* knob at 100 %: extra bus load */
/* Light loop: bounded incremental proportional control with a deadband. */
#define LOOP_KP_NUM 1 /* duty step = error / 2 */
#define LOOP_KP_DEN 2
#define LOOP_MAX_STEP_PM 50
#define LOOP_DEADBAND_PM 30
#define UNREACHABLE_COUNT 10 /* saturated for 1 s */
#define MIN_FULL_SCALE_UA 500
#define INA_LSB_UA (10 * 1000 / INA219_SHUNT_MOHM) /* 10 uV / shunt */

QueueHandle_t sample_q, cmd_q, out_q, status_q;
TaskHandle_t control_task_handle;

static struct
{
    mission_state_t state, resume;
    bool launched, diag_ok;
    int64_t state_since_us;
    uint8_t faults, flags, target_pct;
    float battery_pm;
    uint16_t duty_pm;
    int32_t full_scale_ua;
    int unreachable_count;
    int emerg_count, tilt_count;
    int16_t temp_offset_dc;
    sample_t sample;
    bool new_sample;
    int32_t actual_pm;
    status_t st;
} c;

static void post(int kind, uint16_t seq, uint8_t code, int16_t arg)
{
    const out_msg_t m = {.kind = kind, .seq = seq, .code = code, .arg = arg, .t_ms = (uint32_t)(esp_timer_get_time() / 1000)};
    xQueueSend(out_q, &m, 0); /* never block; Comms counts what it gets */
}

static void event(uint8_t code, int16_t arg)
{
    post(OUT_EVENT, 0, code, arg);
}

static void set_state(mission_state_t s)
{
    if (s != c.state)
    {
        c.state = s;
        c.state_since_us = esp_timer_get_time();
        event(EV_STATE, s);
    }
}

static uint32_t ms_in_state(void)
{
    return (uint32_t)((esp_timer_get_time() - c.state_since_us) / 1000);
}

/* Safe outputs first, bookkeeping after: this is the latency-critical path. */
static void enter_safe(uint8_t new_faults, int64_t origin_us)
{
    /* Do not flood the event queue on repeated edges for an already-latched
     * fault. The first occurrence still disables the outputs immediately. */
    if (c.state == ST_SAFE && (new_faults & ~c.faults) == 0)
        return;

    board_payload(0);
    board_led(LED_RED, true);
    c.duty_pm = 0;
    c.st.safe_latency_us = (uint32_t)(esp_timer_get_time() - origin_us);
    c.faults |= new_faults;
    event(EV_FAULT, c.faults);
    set_state(ST_SAFE);
}

/* ISR notification: confirm the pin level (rejects bounce/glitches). */
static void handle_inputs(uint32_t bits)
{
    if ((bits & BOARD_EVT_EMERGENCY) && board_emergency_pressed())
    {
        enter_safe(FAULT_EMERGENCY, board_emergency_edge_us());
    }
    /* Tilt is debounced over three periods in check_faults(). */
}

/* Faults whose cause is present right now. Buttons need 2-3 periods in a
 * row (40-60 ms) to count, which is the software debounce. */
static uint8_t active_faults(int64_t now)
{
    uint8_t f = 0;
    if (c.emerg_count >= 2)
        f |= FAULT_EMERGENCY;
    if (c.tilt_count >= 3)
        f |= FAULT_TILT;
    if (now - c.sample.t_us > STALE_US)
        f |= FAULT_STALE;
    if (c.sample.temp_dc + c.temp_offset_dc >= TEMP_CRIT_DC)
        f |= FAULT_OVERTEMP;
    return f;
}

static void check_faults(int64_t now)
{
    c.emerg_count = board_emergency_pressed() ? c.emerg_count + 1 : 0;
    c.tilt_count = board_tilted() ? c.tilt_count + 1 : 0;
    const uint8_t f = active_faults(now);
    if (f & ~c.faults)
    {
        /* Latency is measured from when the critical sample was taken. */
        const int64_t origin = ((f & FAULT_OVERTEMP) && c.new_sample) ? c.sample.t_us : now;
        enter_safe(f, origin);
    }
}

static void handle_command(const cmd_t *cmd)
{
    int nack = 0;
    switch (cmd->type)
    {
    case CMD_LAUNCH:
        if (c.state != ST_PRELAUNCH || !c.diag_ok)
            nack = NACK_BAD_STATE;
        else
            set_state(ST_LAUNCH);
        break;
    case CMD_START_SCIENCE:
        if (c.state == ST_ORBIT)
            set_state(ST_SCIENCE);
        else if (c.state != ST_SCIENCE)
            nack = NACK_BAD_STATE;
        break;
    case CMD_SET_LIGHT_TARGET:
        if (cmd->arg > 100)
            nack = NACK_BAD_ARG;
        else
            c.target_pct = cmd->arg;
        break;
    case CMD_SAFE_MODE:
        enter_safe(FAULT_INJECTED, esp_timer_get_time());
        break;
    case CMD_RECOVER:
        if (c.state != ST_SAFE)
            nack = NACK_BAD_STATE;
        /* Also check the raw inputs: the periodic debounce counters may
         * not yet reflect a new physical fault when a command arrives. */
        else if (board_emergency_pressed() || board_tilted() ||
                 active_faults(esp_timer_get_time()))
            nack = NACK_FAULT_ACTIVE;
        else
        {
            c.faults = 0;
            event(EV_FAULT_CLEAR, 0);
            set_state(ST_RECOVERY);
        }
        break;
    case CMD_INJECT_FAULT:
        switch (cmd->arg)
        {
        case INJ_CLEAR:
            c.temp_offset_dc = 0;
            sensors_set_stale_test(false);
            comms_set_overload(false);
            break;
        case INJ_OVERTEMP:
            c.temp_offset_dc = INJ_TEMP_DC;
            break;
        case INJ_STALE:
            sensors_set_stale_test(true);
            break;
        case INJ_OVERLOAD:
            comms_set_overload(true);
            break;
        default:
            nack = NACK_BAD_ARG;
            break;
        }
        break;
    default:
        nack = NACK_UNKNOWN_CMD;
        break;
    }
    post(nack ? OUT_NACK : OUT_ACK, cmd->seq, cmd->type, (int16_t)nack);
}

static void update_mission(void)
{
    const uint32_t t = ms_in_state();
    switch (c.state)
    {
    case ST_PRELAUNCH:
        /* Diagnostics: payload full on for DIAG_MS to calibrate its current. */
        if (!c.diag_ok && t >= DIAG_MS)
        {
            c.full_scale_ua = c.sample.payload_ua;
            c.diag_ok = true;
            event(EV_STATE, ST_PRELAUNCH); /* diagnostics done */
        }
        break;
    case ST_LAUNCH:
        if (t >= LAUNCH_MS)
        {
            c.launched = true;
            set_state(ST_ORBIT);
        }
        break;
    case ST_ORBIT:
    case ST_SCIENCE:
        if (c.battery_pm < BATT_LOW_PM)
        {
            c.resume = c.state;
            event(EV_LOW_POWER, (int16_t)c.battery_pm);
            set_state(ST_LOW_POWER);
        }
        break;
    case ST_LOW_POWER:
        if (c.battery_pm > BATT_OK_PM)
            set_state(c.resume);
        break;
    case ST_RECOVERY:
        if (t >= RECOVERY_MS)
            set_state(c.launched ? ST_ORBIT : ST_PRELAUNCH);
        break;
    case ST_SAFE:
        break;
    }
}

/* Simulated battery: sunlight charges it, payload and knob load drain it. */
static void update_power(void)
{
    const float dt = CONTROL_PERIOD_MS / 1000.0f;
    const float charge = SOLAR_GAIN_PM_S * c.sample.sun_pct / 100.0f;
    const float drain = BASE_DRAIN_PM_S + PAYLOAD_DRAIN_PM_S * c.duty_pm / 1000.0f + KNOB_DRAIN_PM_S * c.sample.knob_pct / 100.0f;
    c.battery_pm += (charge - drain) * dt;
    c.battery_pm = c.battery_pm < 0 ? 0 : c.battery_pm > 1000 ? 1000
                                                              : c.battery_pm;
}

static uint8_t payload_target(void)
{
    uint8_t t;
    switch (c.state)
    {
    case ST_ORBIT:
        t = ORBIT_TARGET_PCT;
        break;
    case ST_SCIENCE:
        t = c.target_pct;
        break;
    case ST_LOW_POWER:
        t = c.battery_pm < BATT_CRIT_PM ? 0 : LOW_POWER_CAP_PCT;
        break;
    default:
        t = 0;
        break;
    }
    if (c.target_pct < t)
        t = c.target_pct;
    if (c.flags & FLAG_THERMAL)
        t = 0; /* load shedding */
    return t;
}

/* Light loop: runs once per new sensor sample (100 ms). The measured value is
 * the payload current from the INA219 as a fraction of the full-scale current
 * found during diagnostics. Without the INA219 it runs open loop. */
static void update_light(void)
{
    const int32_t target_pm = payload_target() * 10;
    const bool closed = c.sample.payload_ua >= 0 && c.full_scale_ua >= MIN_FULL_SCALE_UA;

    if (c.state == ST_PRELAUNCH && !c.diag_ok)
    {
        c.duty_pm = 1000; /* self-test */
    }
    else if (!closed || target_pm == 0)
    {
        c.duty_pm = (uint16_t)target_pm;
        c.unreachable_count = 0;
    }
    else if (c.new_sample)
    {
        if (c.duty_pm == 0)
            c.duty_pm = (uint16_t)target_pm; /* feed-forward start */
        c.actual_pm = c.sample.payload_ua * 1000 / c.full_scale_ua;
        const int32_t err = target_pm - c.actual_pm;
        int32_t band = INA_LSB_UA * 1000 / c.full_scale_ua; /* one sensor LSB */
        if (band < LOOP_DEADBAND_PM)
            band = LOOP_DEADBAND_PM;
        if (err > band || err < -band)
        {
            int32_t step = err * LOOP_KP_NUM / LOOP_KP_DEN;
            step = step > LOOP_MAX_STEP_PM ? LOOP_MAX_STEP_PM : step < -LOOP_MAX_STEP_PM ? -LOOP_MAX_STEP_PM
                                                                                         : step;
            int32_t d = c.duty_pm + step;
            c.duty_pm = (uint16_t)(d < 0 ? 0 : d > 1000 ? 1000
                                                        : d);
            const bool saturated = (c.duty_pm == 1000 && err > 0) || (c.duty_pm == 0 && err < 0);
            c.unreachable_count = saturated ? c.unreachable_count + 1 : 0;
        }
        else
        {
            c.unreachable_count = 0;
        }
    }
    if (!closed)
        c.actual_pm = c.duty_pm;

    const bool unreachable = c.unreachable_count >= UNREACHABLE_COUNT;
    if (unreachable && !(c.flags & FLAG_UNREACHABLE))
        event(EV_UNREACHABLE, payload_target());
    c.flags = (c.flags & ~(FLAG_UNREACHABLE | FLAG_LOOP_OPEN)) | (unreachable ? FLAG_UNREACHABLE : 0) | (closed ? 0 : FLAG_LOOP_OPEN);
    board_payload(c.duty_pm);
}

static void update_warnings(void)
{
    const int16_t temp = c.sample.temp_dc + c.temp_offset_dc;
    uint8_t f = c.flags & ~(FLAG_LOW_POWER | FLAG_ECLIPSE | FLAG_THERMAL);
    if (temp >= TEMP_WARN_DC || ((c.flags & FLAG_THERMAL) && temp > TEMP_WARN_CLEAR_DC))
        f |= FLAG_THERMAL;
    if (c.battery_pm < BATT_LOW_PM)
        f |= FLAG_LOW_POWER;
    if (c.sample.sun_pct < ECLIPSE_SUN_PCT)
        f |= FLAG_ECLIPSE;
    if ((f & FLAG_THERMAL) && !(c.flags & FLAG_THERMAL))
        event(EV_THERMAL, temp);
    c.flags = f;
}

/* Green: power (blinks when low). Yellow: mission phase. Red: fault/warning.
 * Blue: host link. */
static void update_leds(uint32_t cycle)
{
    const bool slow = (cycle / 25) & 1; /* 1 Hz */
    const bool fast = (cycle / 5) & 1;  /* 5 Hz */
    bool yellow = false;
    switch (c.state)
    {
    case ST_PRELAUNCH:
        yellow = !c.diag_ok && fast;
        break;
    case ST_LAUNCH:
        yellow = fast;
        break;
    case ST_ORBIT:
        yellow = true;
        break;
    case ST_SCIENCE:
        yellow = slow;
        break;
    case ST_RECOVERY:
        yellow = fast;
        break;
    default:
        break;
    }
    const bool warn = c.flags & (FLAG_LOW_POWER | FLAG_THERMAL | FLAG_UNREACHABLE);
    board_led(LED_GREEN, c.battery_pm >= BATT_LOW_PM || slow);
    board_led(LED_YELLOW, yellow);
    board_led(LED_RED, c.state == ST_SAFE || (warn && fast));
    board_led(LED_LINK, comms_link_up());
}

static void publish_status(void)
{
    status_t *s = &c.st;
    s->uptime_ms = (uint32_t)(esp_timer_get_time() / 1000);
    s->state = c.state;
    s->faults = c.faults;
    s->flags = c.flags;
    s->target_pct = c.target_pct;
    s->actual_pct = (uint8_t)(c.actual_pm / 10);
    s->pwm_pm = c.duty_pm;
    s->temp_dc = c.sample.temp_dc + c.temp_offset_dc;
    s->sun_pct = c.sample.sun_pct;
    s->knob_pct = c.sample.knob_pct;
    s->battery_pm = (uint16_t)c.battery_pm;
    s->payload_ua = c.sample.payload_ua;
    xQueueOverwrite(status_q, s);
}

void control_task(void *arg)
{
    (void)arg;
    c.state = ST_PRELAUNCH;
    c.state_since_us = c.sample.t_us = esp_timer_get_time();
    c.battery_pm = BATT_START_PM;
    c.target_pct = DEFAULT_TARGET_PCT;
    event(EV_BOOT, 0);

    TickType_t next = xTaskGetTickCount();
    int64_t release_us = esp_timer_get_time();
    for (uint32_t cycle = 0;; cycle++)
    {
        /* Sleep until the next release, but wake at once for Emergency. */
        next += pdMS_TO_TICKS(CONTROL_PERIOD_MS);
        release_us += PERIOD_US;
        for (;;)
        {
            const TickType_t wait = next - xTaskGetTickCount();
            uint32_t bits;
            if ((int32_t)wait <= 0 || xTaskNotifyWait(0, UINT32_MAX, &bits, wait) == pdFALSE)
            {
                break;
            }
            handle_inputs(bits);
        }

        board_trace(true);
        const int64_t start = esp_timer_get_time();

        c.new_sample = xQueueReceive(sample_q, &c.sample, 0) == pdTRUE;
        cmd_t cmd;
        for (int i = 0; i < 4 && xQueueReceive(cmd_q, &cmd, 0) == pdTRUE; i++)
        {
            handle_command(&cmd);
        }
        check_faults(start);
        update_mission();
        update_power();
        update_warnings();
        update_light();
        update_leds(cycle);

        /* Timing evidence: jitter = late start, deadline = next release. */
        const int64_t end = esp_timer_get_time();
        const int64_t jitter = start - release_us;
        if (jitter > c.st.max_jitter_us)
            c.st.max_jitter_us = (uint16_t)(jitter > 65535 ? 65535 : jitter);
        if (end - start > c.st.max_exec_us)
            c.st.max_exec_us = (uint16_t)(end - start);
        c.st.cycles = cycle + 1;
        if (end > release_us + PERIOD_US)
        {
            c.st.deadline_misses++;
            event(EV_DEADLINE_MISS, (int16_t)((end - release_us) / 100));
        }
        publish_status();
        board_trace(false);
    }
}
