# ORION — satellite avionics demonstrator

CS4447 Embedded Systems | Hugh Murtagh and Peter Kennedy

ORION runs FreeRTOS firmware in C on a FireBeetle ESP32 and provides a
Python USB-serial mission-control CLI and local web dashboard. The simulated
mission includes launch, science, power management and autonomous fault
handling. Payload control is open-loop PWM; no current sensor is required.

## Repository structure

- `firmware/`: ESP-IDF project; board drivers, sensors, control, comms and protocol.
- `mission_control/`: serial CLI, local dashboard and web assets.
- `tests/`: protocol and dashboard integration tests.
- `docs/`: [design](docs/design.md), [hardware](docs/hardware.md),
  [protocol](docs/protocol.md) and [final verification](docs/verification.md).

## Build and flash

Use the ESP-IDF environment configured for your ESP32 project. The uploaded
pre-cleanup build report was generated with ESP-IDF v6.1. The cleanup has not
been built on a physical board in this environment.

From the repository root, in an ESP-IDF terminal (Windows example):

```powershell
cd firmware
idf.py build
idf.py -p COM14 flash
idf.py size
cd ..
```

Use your actual COM port. If configuring a new build, first run
`idf.py set-target esp32`. Close the serial monitor/dashboard before flashing.

## Start the local dashboard

From the repository root:

```powershell
python -m pip install -r mission_control/requirements.txt
python mission_control/dashboard.py COM14
```

Open http://127.0.0.1:8000. Wait for LIVE TELEMETRY. Only one application
can own the serial port. See [dashboard instructions](mission_control/DASHBOARD.md).

## Alternative CLI

```powershell
python mission_control/orion.py COM14 --csv run.csv
```

After the 2 s self-test: `launch`, wait 5 s, `science`, `target 70`.
`fault overtemp` demonstrates SAFE; `fault clear` then `recover` clears the
injected cause and requests recovery. `fault overload` stresses comms;
`fault clear` stops it. `stats` requests cumulative CPU and stack metrics.

## Tests and evidence

```powershell
python tests/test_protocol.py
python tests/test_dashboard.py
# Optional: requires GCC or Clang on PATH
python tests/test_control_native.py
```

Host tests do not verify electrical behaviour or real-time scheduling.
Export telemetry and request CPU statistics after both normal operation
and communications overload. Repeat emergency latency tests. Run `idf.py size`
on the final build and save its output to `firmware/memory_usage.txt`.
The previous memory report is retained in `docs/baseline_memory_usage.txt`
for comparison only; it is not evidence for the cleaned firmware.

The firmware continues controlling the mission when the host is stopped.
To test this, stop the Python process while retaining USB power, trigger a
fault, then reconnect and check the event replay. This is a bench demonstrator,
not flight-certified software.
