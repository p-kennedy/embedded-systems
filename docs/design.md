# ORION flight software design

## Tasks

All three tasks are pinned to core 1, so they compete for one CPU and the
priorities really decide who runs. Core 0 keeps the system tasks and the UART
and GPIO interrupts.

| Task    | Prio | Period / trigger                                                                | Stack | Job                                                                                        |
| ------- | ---- | ------------------------------------------------------------------------------- | ----- | ------------------------------------------------------------------------------------------ |
| control | 12   | 20 ms (`xTaskNotifyWait` until the next tick release), woken early by Emergency | 4096  | Mission state, every output, fault latching, light loop, power/thermal model, timing stats |
| sensors | 10   | 100 ms (`vTaskDelayUntil`)                                                      | 4096  | ADC (8x oversample + EMA filter), INA219 over I2C, publishes one sample                    |
| comms   | 5    | UART byte arrives, plus every 500 ms                                            | 4096  | Host protocol, event ring buffer and replay                                                |

Why this order: control has a hard 20 ms deadline and the 50 ms safe-state
requirement, so nothing may delay it. Sensors feed control, and a late sample
turns into a stale-data fault, so they come next. Comms talks to a human over
USB, where tens of milliseconds don't matter, so it is lowest. Comms never
blocks control: every queue call between them has a zero timeout.

## Inter-task communication

| Queue      | Direction         | Length | Notes                                                    |
| ---------- | ----------------- | ------ | -------------------------------------------------------- |
| `sample_q` | sensors → control | 1      | `xQueueOverwrite`: control always gets the newest sample |
| `cmd_q`    | comms → control   | 8      | commands in. Full queue → NACK BUSY                      |
| `out_q`    | control → comms   | 16     | ACK/NACK replies and events out                          |
| `status_q` | control → comms   | 1      | latest status snapshot, overwritten every cycle          |

`cmd_q` in and `out_q`/`status_q` out are the bi-directional command/status
exchange.

## Interrupts

GPIO14 (Emergency, falling edge) and GPIO16 (tilt, both edges) share one ISR
in `board.c`. It only timestamps the edge and calls `xTaskNotifyFromISR` on
the control task. Control checks the pin is still low (rejecting bounce),
switches the payload off and the red LED on at once, and then latches the
fault. Polled levels must also hold for 2 cycles (Emergency) or 3 cycles
(tilt) to count, which is the software debounce.

## Mission states

`PRELAUNCH` (2 s self-test: payload at 100 % to measure its full-scale
current) → `LAUNCH` (5 s countdown) → `ORBIT` (payload at 20 %) →
`SCIENCE` (payload held at the commanded target). Battery below 30 % →
`LOW_POWER` (payload capped at 20 %, off below 10 %, back above 50 %). Any
fault → `SAFE` (latched, payload off, red LED). `RECOVER` is accepted only
when every fault cause has gone, then `RECOVERY` (3 s) → `ORBIT`.

Faults: Emergency button, tilt switch, stale sensor data (no sample for
300 ms), over-temperature (≥ 38 °C) and host `SAFE_MODE`. A thermal warning
(≥ 30 °C) sheds the payload load without entering safe mode.

## Light loop: choice of sensor

The plan had one LDR looking at the payload LED and a second sensor for
sunlight. The final wiring has a single GL5528, used as the sun sensor, and
the INA219 in series with the payload LED. So the loop regulates **payload
current measured by the INA219**:

- target = `SET_LIGHT_TARGET` % of the full-scale current measured during
  the pre-launch self-test;
- bounded incremental P control (step = error / 2, at most 5 % per update),
  run on each new sample (100 ms), with a deadband of 3 % or one INA219 LSB,
  whichever is larger;
- if the duty is saturated and the error persists for 1 s, the
  `UNREACHABLE` flag is raised and an event is sent.

If the INA219 is missing or reads under 0.5 mA at full power (screw terminals
not wired yet), the payload runs open loop (duty = target) and the
`LOOP_OPEN` flag is set. The INA219 is re-probed every 3 s.

Limitation: the SEN0291 has a 10 mΩ shunt, so its resolution is 1 mA and
the LED draws only about 5 mA. The loop works but is coarse. A 100 mΩ INA219
board (set `INA219_SHUNT_MOHM 100`) gives 0.1 mA steps.

## Power and thermal model

Simulated battery, accelerated for the demo, in 0.1 % units per second:
charge = 30 × sun%, drain = 3 + 15 × payload duty + 20 × knob%. Cover the
GL5528 (eclipse, sun < 15 %) and the battery falls. The potentiometer (the
guide's `BATTERY` input) adds extra bus load, so it speeds up the drain.

## Timing evidence

- GPIO23 is high while each control cycle runs: scope it for the 20 ms
  period and the execution time.
- Control timestamps every cycle with `esp_timer_get_time()` and reports
  cycles, deadline misses, max execution time and max release jitter in
  every status packet. Each miss also sends an event.
- `safe` in the status line is the last fault-to-safe-outputs time: from the
  Emergency edge (ISR timestamp) or from when the over-temperature sample was
  taken.
- `fault overload` makes the comms task burn 15 ms of CPU every loop. Control
  and sensors keep their deadlines because they have higher priority. The
  `OVERLOAD` flag shows in telemetry; `fault clear` stops it.
- `stats` prints `vTaskGetRunTimeStats()` and each task's free stack, and
  `idf.py size` gives flash and RAM for the resource slide.
