# ORION hardware bring-up notes

Board: DFRobot FireBeetle ESP32 (DFR0478, ESP-WROOM-32). Pin map source:
*ORION Final Circuit and Wiring Guide*, section 10. The firmware copy is
`firmware/main/pins.h`; change pins there only.

## Pin map

| Function | Board label | GPIO | Direction | Notes |
|---|---|---|---|---|
| LM35 temperature | A0 | 36 | ADC1 ch0 | 0 dB attenuation (about 100 to 950 mV), 10 mV/°C |
| GL5528 sun / eclipse | A1 | 39 | ADC1 ch3 | 12 dB, divider tops out near 2.2 V |
| Potentiometer | A2 | 34 | ADC1 ch6 | 12 dB, 4.7k series limits wiper to about 2.2 V |
| Payload LED | D2 | 25 | LEDC PWM, 1 kHz, 10 bit | **Active-low** (3.3 V → INA219 → 220R → LED → GPIO25). Inverted in LEDC so duty = brightness |
| Power LED (green) | D3 | 26 | out | active-high |
| Orbit LED (yellow) | D4 | 27 | out | active-high |
| Warning LED (red) | D7 | 13 | out | active-high |
| Comms LED | D9 (onboard) | 2 | out | strapping pin, see below |
| Timing trace | MOSI | 23 | out | free pin for scope / logic analyser |
| Emergency button | BCLK | 14 | in, falling-edge ISR | 10k external pull-up, button to GND |
| Tilt switch | DI | 16 | in, any-edge ISR | 10k external pull-up, switch to GND |
| I2C SDA / SCL | SDA / SCL | 21 / 22 | I2C | MPU6050 0x68, INA219 0x40 (check DIP switches) |
| Buzzer (not fitted) | D8 | 5 | out | strapping pin, disabled (`BOARD_HAS_BUZZER 0`) |

Board label to GPIO mapping cross-checked against the DFR0478 schematic
(D2=IO25, D3=IO26, D4=IO27, D7=IO13, D8=IO5, D9=IO2, BCLK=IO14, DI=IO16,
MCLK=IO12, A4=IO15).

### Changes from the earlier `pins.h`

The first committed `pins.h` predates the final wiring guide and did not
match the breadboard:

| Signal | Old pins.h | Now (wiring guide) |
|---|---|---|
| LM35 | ch6 / GPIO34 | ch0 / GPIO36 |
| Light sensor | LDR ch0 / GPIO36 + separate sun sensor ch3 / GPIO39 | one GL5528 on ch3 / GPIO39 |
| Potentiometer | ch7 / GPIO35 | ch6 / GPIO34 |
| Emergency button | GPIO18 (SCK) | GPIO14 (BCLK) |
| Recover button | GPIO19 (MISO) | not fitted; tilt switch on GPIO16 instead |
| Buzzer | GPIO5 | not fitted, kept as a disabled option |
| Payload LED polarity | not stated | active-low |

## Strapping pins and boot safety

The ESP32 samples GPIO0, 2, 5, 12 and 15 at reset. Verdict for this wiring:
**boot-safe**, with the conditions below.

* **GPIO2 (D9, comms LED).** Must be low or floating at reset for the
  download (flashing) mode to work. The FireBeetle's onboard LED and its
  resistor go to GND, which acts as a pull-down, so this is fine. Do not add
  an external pull-up or an LED wired from 3.3 V to GPIO2. Nothing external
  connects to D9 in the wiring guide. Firmware drives it low in `board_init()`.
* **GPIO5 (D8, buzzer).** Latched at reset for SDIO slave timing only, which
  ORION does not use, so either level boots. It can toggle during boot, so a
  buzzer wired straight to it may chirp at reset. If the buzzer is added,
  drive it through the kit's NPN transistor (1k base resistor, 10k base to
  GND pull-down) rather than from the pin directly, then set
  `BOARD_HAS_BUZZER 1`. Not fitted in the final guide.
* **GPIO12 (MCLK).** The dangerous one: high at reset selects 1.8 V flash and
  the board will not boot. Unused. Keep it that way.
* **GPIO0 (IO0) and GPIO15 (A4).** Unused. Leave unconnected.
* **GPIO14 (Emergency).** Not a strapping pin, but it is reported to output a
  signal briefly during boot. Holding the Emergency button through a reset
  momentarily ties it to GND; harmless in practice, but do not hold it while
  resetting. A 1k series resistor between D25 and BCLK would remove the risk.
* **GPIO16 (tilt).** Free on the ESP-WROOM-32. If your FireBeetle turns out
  to be a WROVER (PSRAM) variant, GPIO16 is taken and the tilt switch must
  move.
* **GPIO25 (payload).** High-impedance at reset, so the active-low LED stays
  off through boot. Firmware drives it HIGH before LEDC takes over.

## Electrical checks for first power-up

* The LM35 is on the 5 V rail but its output is at most 1.5 V (150 °C), so it
  is safe on GPIO36. A reversed LM35 is not: check its orientation first.
* The GL5528 and pot dividers are fed from 3.3 V through 4.7k, so their
  outputs cannot exceed 3.3 V.
* GPIO34 to 39 are input-only with no internal pull-ups. Fine for the ADC.
* Keep the 3.3 V and 5 V rails separate; share GND only.

## Bring-up test mode

Enabled by default (`idf.py menuconfig` → *ORION configuration* →
*Run the hardware bring-up test at boot*). After flashing:

```
cd firmware
idf.py set-target esp32
idf.py build flash monitor
```

What you should see:

1. Green, yellow, red and the onboard blue LED light in turn every 250 ms.
2. The payload LED fades up and down over about 2 s.
3. A line twice a second:
   `SENS t=1234ms lm35=310/245mV(24.5C) sun=1800/1400mV(63%) pot=...(..%) btn=0 tilt=0`
   Cover the GL5528 and the sun value should drop; turn the pot and its value
   should sweep.
4. Hold Emergency: everything goes dark except red, and the log prints
   `EMERGENCY pressed (ISR->task N us)`.
5. Tilt the board: `tilt switch CLOSED` / `open`.
6. GPIO23 pulses once every 50 ms (blink task period) for a scope check.

Verified so far: builds warning-free on ESP-IDF v5.3.2, and in the ESP32
QEMU emulator `board_init()` completes and the test tasks start. QEMU does
not emulate the SAR ADC, so sensor values are untested until it runs on
the real board.
