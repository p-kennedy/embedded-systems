# ORION hardware bring-up notes

Board: DFRobot FireBeetle ESP32 (DFR0478, ESP-WROOM-32). Pin map source:
_ORION Final Circuit and Wiring Guide_, section 10. The firmware copy is
`firmware/main/pins.h`; change pins there only.

## Pin map

| Function             | Board label  | GPIO    | Direction               | Notes                                                                                        |
| -------------------- | ------------ | ------- | ----------------------- | -------------------------------------------------------------------------------------------- |
| LM35 temperature     | A0           | 36      | ADC1 ch0                | 0 dB attenuation (about 100 to 950 mV), 10 mV/°C                                             |
| GL5528 sun / eclipse | A1           | 39      | ADC1 ch3                | 12 dB, divider tops out near 2.2 V                                                           |
| Potentiometer        | A2           | 34      | ADC1 ch6                | 12 dB, 4.7k series limits wiper to about 2.2 V                                               |
| Payload LED          | D2           | 25      | LEDC PWM, 1 kHz, 10 bit | **Active-low** (3.3 V → INA219 → 220R → LED → GPIO25). Inverted in LEDC so duty = brightness |
| Power LED (green)    | D3           | 26      | out                     | active-high                                                                                  |
| Orbit LED (yellow)   | D4           | 27      | out                     | active-high                                                                                  |
| Warning LED (red)    | D7           | 13      | out                     | active-high                                                                                  |
| Link LED             | D9 (onboard) | 2       | out                     | on while the host app is connected. Strapping pin, see below                                 |
| Timing trace         | MOSI         | 23      | out                     | free pin for scope / logic analyser                                                          |
| Emergency button     | BCLK         | 14      | in, falling-edge ISR    | 10k external pull-up, button to GND                                                          |
| Tilt switch          | DI           | 16      | in, any-edge ISR        | 10k external pull-up, switch to GND. Fault level set by `TILT_FAULT_LEVEL`                   |
| I2C SDA / SCL        | SDA / SCL    | 21 / 22 | I2C                     | INA219 0x40 (check DIP switches), shunt value in `INA219_SHUNT_MOHM`. MPU6050 not used       |

Board label to GPIO mapping cross-checked against the DFR0478 schematic
(D2=IO25, D3=IO26, D4=IO27, D7=IO13, D8=IO5, D9=IO2, BCLK=IO14, DI=IO16,
MCLK=IO12, A4=IO15).

### Changes from the earlier `pins.h`

The first committed `pins.h` predates the final wiring guide and did not
match the breadboard:

| Signal               | Old pins.h                                          | Now (wiring guide)                        |
| -------------------- | --------------------------------------------------- | ----------------------------------------- |
| LM35                 | ch6 / GPIO34                                        | ch0 / GPIO36                              |
| Light sensor         | LDR ch0 / GPIO36 + separate sun sensor ch3 / GPIO39 | one GL5528 on ch3 / GPIO39                |
| Potentiometer        | ch7 / GPIO35                                        | ch6 / GPIO34                              |
| Emergency button     | GPIO18 (SCK)                                        | GPIO14 (BCLK)                             |
| Recover button       | GPIO19 (MISO)                                       | not fitted; tilt switch on GPIO16 instead |
| Buzzer               | GPIO5                                               | not fitted, kept as a disabled option     |
| Payload LED polarity | not stated                                          | active-low                                |

## Strapping pins and boot safety

The ESP32 samples GPIO0, 2, 5, 12 and 15 at reset. Verdict for this wiring:
**boot-safe**, with the conditions below.

- **GPIO2 (D9, comms LED).** Must be low or floating at reset for the
  download (flashing) mode to work. The FireBeetle's onboard LED and its
  resistor go to GND, which acts as a pull-down, so this is fine. Do not add
  an external pull-up or an LED wired from 3.3 V to GPIO2. Nothing external
  connects to D9 in the wiring guide. `board_init()` drives it low until the host connects.
- **GPIO5 (D8).** Unused (no buzzer in the final guide).
- **GPIO12 (MCLK).** The dangerous one: high at reset selects 1.8 V flash and
  the board will not boot. Unused. Keep it that way.
- **GPIO0 (IO0) and GPIO15 (A4).** Unused. Leave unconnected.
- **GPIO14 (Emergency).** Not a strapping pin, but it is reported to output a
  signal briefly during boot. Holding the Emergency button through a reset
  momentarily ties it to GND; harmless in practice, but do not hold it while
  resetting. A 1k series resistor between D25 and BCLK would remove the risk.
- **GPIO16 (tilt).** Free on the ESP-WROOM-32. If your FireBeetle turns out
  to be a WROVER (PSRAM) variant, GPIO16 is taken and the tilt switch must
  move.
- **GPIO25 (payload).** High-impedance at reset, so the active-low LED stays
  off through boot. Firmware drives it HIGH before LEDC takes over.

## Electrical checks for first power-up

- The LM35 is on the 5 V rail but its output is at most 1.5 V (150 °C), so it
  is safe on GPIO36. A reversed LM35 is not: check its orientation first.
- The GL5528 and pot dividers are fed from 3.3 V through 4.7k, so their
  outputs cannot exceed 3.3 V.
- GPIO34 to 39 are input-only with no internal pull-ups. Fine for the ADC.
- Keep the 3.3 V and 5 V rails separate; share GND only.

## First power-up

Flash the flight firmware and run the host app (see the README). Without
pressing anything you should see, in order: the payload LED full on for 2 s
(pre-launch self-test), then the green LED on and telemetry lines in the host
app. Cover the GL5528 and `sun` drops; turn the pot and `knob` sweeps; press
Emergency and the red LED lights with `faults EMERGENCY`. If the INA219 is
wired, `I=` shows the payload current and `LOOP_OPEN` disappears after the
self-test.

Untested so far: everything on real hardware. The firmware was run in the
ESP32 QEMU emulator with stubbed ADC values, which checks the tasks, protocol,
state machine and host app but not the sensors, PWM, I2C or buttons.
