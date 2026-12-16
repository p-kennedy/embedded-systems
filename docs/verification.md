# Final build verification and evidence

## Cleanup scope

The final hardware uses three ADC sensors, two switches and four external
LEDs. Removed the unused current-sensor driver, I2C device probing, feedback
control, calibration state and associated dashboard elements. The payload is
now explicitly open-loop PWM; the requested and applied duty are not
measured optical brightness. Retained the original GPIO assignments,
active-low polarity, task priorities, queue sizes, periods, mission
transitions and protocol v1 wire layout. Thermal shedding also takes
precedence during the timed startup LED test.

The 39-byte status packet retains one reserved four-byte slot and reserved
flag/event IDs for compatibility. No physical current sensor is accessed.
The dashboard now plots bus load instead of current and compares target
with applied PWM. The resource monitor and timing counters remain intact.

## Automated verification in the cleanup environment

- `python tests/test_protocol.py`: PASS (4 checks, including reference C
  frame, corruption rejection and 39-byte status compatibility).
- `python tests/test_dashboard.py`: PASS (2 integration tests, simulated
  serial transport and real localhost HTTP, ACK/NACK, CPU stats, disconnect,
  validation, malformed frame and reboot handling).
- `python tests/test_control_native.py`: PASS (native GCC with test doubles;
  real control.c logic, including startup, target values, power/thermal
  limits, stale/tilt/emergency faults and recovery, overload hook and SAFE).
- `node --check mission_control/web/app.js`: PASS (JavaScript syntax only).

The native control test is optional on Windows if GCC/Clang is not installed;
its stubs are isolated from the ESP-IDF build. Tests use synthetic inputs;
none of these results demonstrate physical PWM, actual interrupt latency,
FreeRTOS scheduling, real serial hardware or browser rendering.
The ESP-IDF toolchain was not available in the cleanup environment, so the
final firmware build and flash must be performed on the team's machine.

## Before submission: physical-board acceptance

1. Preserve the existing working repository/branch and telemetry CSVs.
2. Build the cleaned source, flash it and run `idf.py size`. Save the new
   report as `firmware/memory_usage.txt`. The archived baseline is not final.
3. Start the dashboard; verify live telemetry, startup, launch and science.
4. Check GPIO25 LED during self-test and at 0/20/50/100% SCIENCE duty with
   healthy battery and cool sensor. Physical brightness remains unverified
   until this test passes. See hardware.md for active-low wiring.
5. Check sensor changes, low-power and recovery, emergency and tilt, injected
   over-temperature and stale-data faults, and NACK while a fault is active.
6. Stop the host process while leaving the board powered. Wait >3 seconds,
   trigger a fault, restart dashboard, verify current state and event replay.
7. Collect final normal and overload timing screenshots/CSV, CPU stats,
   and multiple physical emergency response measurements. Record exact
   start/end cycle counts; maxima and runtime percentages are cumulative.
8. Confirm all documentation/slides agree with the final code and wiring.
   Commit, push, verify lecturer access, create separate firmware/host ZIPs.

## Earlier hardware baseline (before cleanup; reported by the team)

| Measurement | Normal | Overload |
| --- | ---: | ---: |
| Starting cycles | 5193 | 11048 |
| Ending cycles | 8431 | 13736 |
| Additional deadline misses | 0 | 0 |
| Cumulative max execution (µs) | 373 | 373 |
| Cumulative max late-release jitter (µs) | 359 | 1303 |
| CPU control | <1% | <1% |
| CPU sensors | 1% | 1% |
| CPU comms | <1% | 12% |

Four reported emergency latency readings: 57, 26, 35, 31 µs. Final baseline
counter: 19,605 cycles, zero deadline misses and zero reported event drops.
These are useful regression reference values, not measurements of this
cleaned build. Re-measure rather than silently reusing them.
