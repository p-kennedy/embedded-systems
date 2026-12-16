# ORION flight software design

## Tasks

All three tasks are pinned to core 1, so they compete for one CPU and the
priorities really decide who runs. Core 0 keeps the system tasks and the UART
and GPIO interrupts.

| Task    | Prio | Period / trigger                                                                | Stack | Job                                                                                        |
| ------- | ---- | ------------------------------------------------------------------------------- | ----- | ------------------------------------------------------------------------------------------ |
| control | 12   | 20 ms (`xTaskNotifyWait` until the next tick release), woken early by Emergency | 4096  | Mission state, every output, fault latching, payload PWM, power/thermal model, timing stats |
| sensors | 10   | 100 ms (`vTaskDelayUntil`)                                                      | 4096  | ADC (8x oversample + EMA filter), publishes one sample                    |
| comms   | 5    | UART byte arrives, plus every 500 ms                                            | 4096  | Host protocol, event ring buffer and replay                                                |

Why this order: control has a hard 20 ms deadline and the 50 ms safe-state
requirement, so it has the highest application priority. Sensors feed control, and a late sample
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

GPIO14 (Emergency, falling edge) and GPIO17 (tilt, both edges) share one ISR
in `board.c`. For an emergency edge, the ISR records a timestamp; for both
inputs it sets task-notification bits using `xTaskNotifyFromISR`. Control
handles an emergency immediately after verifying the button is still low.
The periodic fallback checks two consecutive emergency samples; tilt is
validated over three consecutive 20 ms samples, not on the interrupt fast
path. SAFE disables payload PWM and turns on red before recording the fault.

## Mission states

`PRELAUNCH` (2 s timed LED self-test: payload at 100 %, unless thermal protection is active) → `LAUNCH` (5 s countdown) → `ORBIT` (payload capped at 20 %) →
`SCIENCE` (payload held at the commanded target). Battery below 30 % →
`LOW_POWER` (payload capped at 20 %, off below 10 %, resume prior ORBIT/SCIENCE above 50 %). Any
fault → `SAFE` (latched, payload off, red LED). `RECOVER` is accepted only
when every fault cause has gone, then `RECOVERY` (3 s) → `ORBIT` if launched, otherwise `PRELAUNCH`.

Faults: Emergency button, tilt switch, stale sensor data (no sample for
300 ms), over-temperature (≥ 38 °C) and host `SAFE_MODE`. A thermal warning
(≥ 30 °C) sheds the payload load without entering safe mode.

## Open-loop payload PWM

The green payload LED is an actuator, driven by GPIO25 using LEDC at 1 kHz
and 10-bit resolution. `SET_LIGHT_TARGET` requests a duty percentage, not
measured optical brightness. Control recomputes the permitted duty every
20 ms; the board layer inverts the waveform for the active-low wiring.

- SCIENCE: apply the commanded duty from 0 to 100 %.
- ORBIT and LOW_POWER: cap duty at 20 % (or the lower requested target).
- LOW_POWER below 10 % battery, thermal warning, SAFE, LAUNCH and RECOVERY:
  duty is zero. PRELAUNCH has a timed LED self-test, not a sensor calibration.
- There is no physical current or brightness feedback. The LDR represents
  solar input, independently of the payload LED.

The host reports requested target and applied duty, never measured brightness.

## Power and thermal model

Simulated battery, accelerated for the demo, in 0.1 % units per second:
charge = 30 × sunlight fraction, drain = 3 + 15 × duty fraction + 20 × load fraction. Cover the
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
  taken when a new sample triggers the fault. Other fault paths may time
  from detection, so only the physical emergency fast path establishes
  ISR-to-safe-output latency.
- `fault overload` makes the comms task burn 15 ms of CPU every loop. Higher-priority control and sensors can preempt this work; verify
  deadline behaviour experimentally. The
  `OVERLOAD` flag shows in telemetry; `fault clear` stops it.
- `stats` prints `vTaskGetRunTimeStats()` and each task's free stack, and
  `idf.py size` gives flash and RAM for the resource slide.

Timing maxima are cumulative since boot, not proven worst-case bounds. The
execution timer excludes the final status queue publication and emergency
work performed between periodic releases. CPU and free-stack statistics are
cumulative. Regenerate evidence after changing firmware.
