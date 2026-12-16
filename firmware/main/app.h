/**
 * @file app.h
 * @brief Types and queues shared by the three ORION tasks.
 *
 *   Sensors --sample_q (len 1, overwrite)--> Control
 *   Comms   --cmd_q (len 8)-----------------> Control      commands in
 *   Control --out_q (len 16)----------------> Comms        ACK/NACK + events out
 *   Control --status_q (len 1, overwrite)---> Comms        latest status out
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

/* ---- Task design: priority, period, stack ------------------------------ */
#define CONTROL_PRIO 12
#define SENSORS_PRIO 10
#define COMMS_PRIO 5
#define CONTROL_PERIOD_MS 20
#define SENSORS_PERIOD_MS 100
#define STATUS_PERIOD_MS 500
#define CONTROL_STACK 4096
#define SENSORS_STACK 4096
#define COMMS_STACK 4096
#define APP_CORE 1 /* all three tasks share one core, so priority decides */

/** One filtered sensor sample, published by Sensors every 100 ms. */
typedef struct
{
    int64_t t_us;       /* esp_timer time the sample was taken */
    int16_t temp_dc;    /* LM35, 0.1 degC */
    uint8_t sun_pct;    /* GL5528, 0..100 */
    uint8_t knob_pct;   /* potentiometer, 0..100 */
} sample_t;

/** Mission states. */
typedef enum
{
    ST_PRELAUNCH,
    ST_LAUNCH,
    ST_ORBIT,
    ST_SCIENCE,
    ST_LOW_POWER,
    ST_SAFE,
    ST_RECOVERY,
} mission_state_t;

/** Latched fault bits. */
enum
{
    FAULT_EMERGENCY = 1 << 0,
    FAULT_TILT = 1 << 1,
    FAULT_STALE = 1 << 2,
    FAULT_OVERTEMP = 1 << 3,
    FAULT_INJECTED = 1 << 4, /* host requested SAFE_MODE */
};

/** Status flags. */
enum
{
    /* Bits 0 and 1 are reserved to preserve protocol v1 numbering. */
    FLAG_LOW_POWER = 1 << 2,
    FLAG_THERMAL = 1 << 3, /* thermal warning, payload shed */
    FLAG_ECLIPSE = 1 << 4,
    FLAG_LINK = 1 << 5,     /* set by Comms */
    FLAG_OVERLOAD = 1 << 6, /* set by Comms: CPU-burn test running */
};

/** Fault-injection codes (INJECT_FAULT payload). */
enum
{
    INJ_CLEAR = 0,
    INJ_OVERTEMP = 1,
    INJ_STALE = 2,
    INJ_OVERLOAD = 3
};

/** Event codes, buffered by Comms and replayed after a host disconnect. */
enum
{
    EV_BOOT = 1,
    EV_STATE,
    EV_FAULT,
    EV_FAULT_CLEAR,
    EV_LOW_POWER,
    EV_THERMAL,
    /* Event ID 7 is reserved; retain the existing link/deadline IDs. */
    EV_LINK_LOST = 8,
    EV_LINK_BACK,
    EV_DEADLINE_MISS,
};

/** Command from Comms to Control. */
typedef struct
{
    uint16_t seq;
    uint8_t type;
    uint8_t arg;
} cmd_t;

/** Message from Control to Comms: a command reply or an event. */
typedef struct
{
    enum
    {
        OUT_ACK,
        OUT_NACK,
        OUT_EVENT
    } kind;
    uint16_t seq; /* reply: sequence being answered */
    uint8_t code; /* reply: command type; event: event code */
    int16_t arg;  /* NACK reason or event argument */
    uint32_t t_ms;
} out_msg_t;

/** Status snapshot from Control, sent to the host every 500 ms as-is
 *  (packed, little-endian; layout mirrored in mission_control/orion.py). */
typedef struct __attribute__((packed))
{
    uint32_t uptime_ms;
    uint8_t state, faults, flags;
    uint8_t target_pct, actual_pct; /* requested and applied duty, not measured light */
    uint16_t pwm_pm; /* payload duty, 0.1 % */
    int16_t temp_dc;
    uint8_t sun_pct, knob_pct;
    uint16_t battery_pm; /* simulated battery, 0.1 % */
    int32_t reserved; /* v1 compatibility slot: -1, ignored by current host */
    uint32_t cycles, deadline_misses;
    uint16_t max_exec_us, max_jitter_us;
    uint32_t safe_latency_us; /* last fault-to-safe-outputs time */
    uint16_t events_dropped;  /* filled in by Comms */
} status_t;

/* Reject accidental changes to the binary packet layout at build time. */
_Static_assert(sizeof(status_t) == 39, "Protocol v1 STATUS must be 39 bytes");

extern QueueHandle_t sample_q, cmd_q, out_q, status_q;
extern TaskHandle_t control_task_handle;

void control_task(void *arg);
void sensors_task(void *arg);
void comms_task(void *arg);

/** Test hooks used by fault injection. */
void sensors_set_stale_test(bool on);
void comms_set_overload(bool on);
/** True while the host has sent a valid packet in the last few seconds. */
bool comms_link_up(void);
