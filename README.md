# ORION

Bench-top satellite avionics demonstrator on the FireBeetle ESP32 (CS4447
embedded project). FreeRTOS firmware in C on ESP-IDF v5, plus a Python
mission-control CLI.

* `firmware/`: ESP-IDF project (`main/`: board, sensors, control, comms, protocol)
* `mission_control/orion.py`: host app
* `tests/test_protocol.py`: host-side protocol checks against a firmware-made frame
* `docs/`: [design](docs/design.md) (tasks, queues, ISR, light loop, timing
  evidence), [protocol](docs/protocol.md), [hardware](docs/hardware.md) (pin map)

## Build and flash

ESP-IDF v5.2 or newer (tested with v5.4.1):

```
cd firmware
idf.py set-target esp32
idf.py build flash        # add -p /dev/ttyUSB0 or -p COM5 if needed
idf.py size               # flash / RAM for the resource slide
```

## Run mission control

Close `idf.py monitor` first: only one program can own the port.

```
pip install pyserial
python mission_control/orion.py /dev/ttyUSB0      # Windows: COM5
python mission_control/orion.py COM5 --csv run.csv   # also log every status packet
```

Type `help` for commands. A demo run:

```
launch            # after the 2 s self-test; 5 s countdown to ORBIT
science
target 70
fault overtemp    # safe mode; 'recover' is refused until 'fault clear'
fault clear
recover
fault overload    # burn CPU in the comms task; 'misses' stays 0
stats             # CPU load per task and free stack
```

Quit the app at any time: the board keeps flying on its own, and events that
happen while no host is listening are replayed when you start it again.
