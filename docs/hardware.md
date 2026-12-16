# ORION hardware bring-up notes

Board: DFRobot FireBeetle ESP32 (DFR0478, ESP-WROOM-32). Firmware pin
assignments are defined in `firmware/main/pins.h`. Verify board labels and
physical wiring before applying power; GPIO numbers are authoritative.

## Final pin map

| Function | Board label (where established) | GPIO | Interface / connection |
| --- | --- | ---: | --- |
| LM35 temperature | A0 | 36 | ADC1 ch0, 0 dB; 10 mV/°C |
| GL5528 sunlight | A1 | 39 | ADC1 ch3, 12 dB; voltage divider |
| Potentiometer / simulated load | A2 | 34 | ADC1 ch6, 12 dB; wiper |
| Green payload LED | D2 | 25 | Active-low LEDC PWM, 1 kHz, 10 bit |
| Green power LED | D3 | 26 | Active-high digital output |
| Yellow mission LED | D4 | 27 | Active-high digital output |
| Red warning LED | D7 | 13 | Active-high digital output |
| Onboard link output | D9 | 2 | Active-high; no external LED needed |
| Timing trace | MOSI | 23 | Optional oscilloscope / logic analyser |
| Emergency switch | BCLK | 14 | Falling edge; pull-up, switch to ground |
| Tilt switch | Verify physical label | 17 | Any edge; pull-up, switch to ground |

GPIO17 is the tilt assignment in the supplied firmware. Older wiring notes
listed GPIO16; do not use that assignment unless changing the firmware too.
`TILT_FAULT_LEVEL=1` expects the upright switch to conduct to ground and
open when tilted. The emergency input is active-low.

## Electrical connections

Disconnect USB power before moving wires. All circuits share ground.

- LM35: 5 V supply, ground and output to GPIO36. Check the sensor pinout
  and orientation. Its normal output is 10 mV per °C.
- LDR and potentiometer: 3.3 V divider supplies, outputs to GPIO39 and
  GPIO34 respectively. The firmware scales the original 4.7k-limited
  dividers using 2.2 V and 2.25 V full-scale values. Never apply 5 V to ADCs.
- Three status LEDs: GPIO → series resistor (e.g. 220 Ω) → LED anode;
  LED cathode → GND.
- Payload LED: **3.3 V → 220 Ω series resistor → anode (long leg),
  cathode (short leg) → GPIO25 / D2**. Do not connect this LED to ground
  when `PAYLOAD_ACTIVE_LOW=1`. The board sinks current; inverted LEDC makes
  larger software duty mean more on-time. There is no current-sensing
  component in series. If using active-high wiring instead, change the
  polarity setting and rebuild; do not mix the two arrangements.
- Switches: GPIO14 and GPIO17 each with a pull-up to 3.3 V (internal
  enabled; external 10k if fitted), switch to ground.
- Keep GPIO0, GPIO5, GPIO12 and GPIO15 free of new connections; GPIO2
  is a boot-strapping pin and should not receive an external pull-up.

## Bring-up and acceptance

1. Power on upright, emergency released; PRELAUNCH performs a 2 s LED
   self-test unless a fault or thermal warning disables output.
2. Start the dashboard and check live telemetry. Cover the LDR, turn the
   potentiometer and gently warm the LM35 to verify sensor response.
3. Launch, wait 5 s for ORBIT, start SCIENCE. With battery above 50%,
   temperature at or below 28°C, no active faults and sufficient light,
   command 0, 20, 50 and 100% duty. Confirm both dashboard PWM and physical
   LED brightness. If the PWM value changes but the LED does not, inspect
   the GPIO25 wiring, resistor, rail continuity and polarity.
4. Exercise emergency and tilt faults, recovery and host disconnect while
   keeping USB power attached.

The team reported working sensors, state changes and flags before cleanup;
physical payload brightness was not yet confirmed. Repeat acceptance on
this build before claiming successful hardware operation.
