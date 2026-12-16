# ORION mission control — local dashboard

This is an alternative host-side application for the existing ORION firmware.
It imports the original `orion.py` protocol codec and uses the same UART at
115200 baud. No firmware changes, Flask, Node.js, internet access or external
chart libraries are required at runtime. Python 3.10+ and pyserial are needed.

## Start on Windows (PowerShell, repository root)

1. Plug in the flashed FireBeetle. Find the COM port in Device Manager under
   Ports (COM & LPT). Close the ESP-IDF serial monitor and the ORION CLI.
2. Install the dependency and start the dashboard:

```powershell
python -m pip install -r mission_control/requirements.txt
python mission_control/dashboard.py COM5
```

Replace COM5 with your actual port. The browser opens at
http://127.0.0.1:8000. If it does not, enter this address manually. Use
`--port 8080` if port 8000 is occupied. `--no-browser` disables auto-opening.
On Linux use `/dev/ttyUSB0` (or your device's actual serial path).

The dashboard opens the serial port, keeps it alive with one PING per second,
receives STATUS every 500 ms, and serves the most recent data to the browser
on a 500 ms polling interval. The browser never accesses the COM port directly.
Wait for LIVE TELEMETRY before sending commands. A sent command is not a
successful command until the firmware replies with ACK. NACK, timeout and link
loss are shown in the reply log. Commands are never replayed automatically.

## Demonstration

- Wait for the board to complete its prelaunch self-test; press Launch.
- Wait for ORBIT, then Start science; set a payload target.
- Cover the LDR and vary the potentiometer. Show the real readings and the
  simulated battery model. INA219 current is shown as unavailable if negative;
  LOOP_OPEN indicates that current regulation is not available. The temperature
  value may include an injected offset while fault testing.
- Try Comms overload and monitor deadline misses and max execution/jitter.
  Get CPU stats to obtain firmware runtime statistics and minimum free stacks.
- Clear test fault to stop overload; demonstrate the physical emergency switch
  and recovery after the fault is removed. Use the actual board as evidence.
- Export telemetry CSV before restarting the board or backend. History is kept
  in memory (last 7,200 samples, approximately one hour at the nominal rate).
  Graphs show up to 240 recent samples within the last 120 seconds of received
  telemetry. The graph history ends at the newest sample; the connection badge
  and age show whether those samples are stale.

## Disconnecting the host

Closing the browser does **not** disconnect the host: the Python process keeps
pinging the board. To test host independence, press Ctrl+C in the terminal
while leaving the board powered. Restart the dashboard to reconnect. If USB is
the only power supply, unplugging it will also turn off the board.

## Files

- `orion.py`: existing CLI and protocol functions (unchanged).
- `dashboard.py`: serial bridge, validated commands, event/reply logs, HTTP API.
- `web/index.html`, `web/style.css`, `web/app.js`: browser dashboard.
- `requirements.txt`: pyserial dependency for CLI and dashboard.

Local binding is restricted to 127.0.0.1; it is not intended for public hosting.
The real-time control, safety decisions and fault latching remain in the
firmware. This is a bench demonstrator, not flight-certified avionics.

## Troubleshooting

- Serial disconnected: check the COM number, close any other serial program,
  and check the cable/driver. The dashboard retries the connection.
- Waiting for telemetry: ensure ORION firmware is flashed and running at the
  selected baud rate; check the original CLI separately if necessary.
- No CPU stats: click Get CPU stats, then wait for the next serial delimiter.
  The firmware outputs unframed text; inspect Firmware debug output for the
  original stats if a formatting variation is not parsed into the table.
- Empty graphs/values: the dashboard never substitutes simulated telemetry.
  It waits for real, valid STATUS packets from the board.

## Tests

From the repository root, run `python tests/test_protocol.py` and
`python tests/test_dashboard.py`. Dashboard tests use a fake serial transport
and real localhost HTTP requests, without an ESP32. Hardware operation and
timing must still be verified on your board.
