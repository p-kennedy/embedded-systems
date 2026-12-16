#!/usr/bin/env python3
"""ORION mission control: a serial CLI for the ORION flight firmware.

Shows live telemetry, events and debug logs, and sends commands. Keeps
pinging the board so it knows a host is listening, and reconnects by itself
if the USB cable is pulled.

    pip install pyserial
    python orion.py /dev/ttyUSB0            (Windows: COM5)
    python orion.py /dev/ttyUSB0 --csv run.csv
"""
import argparse
import struct
import sys
import threading
import time

import serial

VERSION = 1
CMDS = {"ping": 0x01, "status": 0x02, "launch": 0x03, "science": 0x04, "target": 0x05,
        "safe": 0x06, "recover": 0x07, "fault": 0x08, "stats": 0x09}
CMD_NAMES = {v: k for k, v in CMDS.items()}
ACK, NACK, STATUS, EVENT = 0x80, 0x81, 0x82, 0x83
FAULT_ARGS = {"clear": 0, "overtemp": 1, "stale": 2, "overload": 3}
NACK_REASONS = {1: "bad frame", 2: "unknown command", 3: "bad argument", 4: "not allowed in this state",
                5: "fault still active", 6: "busy"}
STATES = ["PRELAUNCH", "LAUNCH", "ORBIT", "SCIENCE", "LOW_POWER", "SAFE", "RECOVERY"]
FAULTS = ["EMERGENCY", "TILT", "STALE", "OVERTEMP", "HOST_SAFE"]
FLAGS = ["LOOP_OPEN", "UNREACHABLE", "LOW_POWER", "THERMAL", "ECLIPSE", "LINK", "OVERLOAD"]
EVENTS = {1: "boot", 2: "state", 3: "fault", 4: "faults cleared", 5: "low power", 6: "thermal warning",
          7: "light target unreachable", 8: "host link lost", 9: "host link back", 10: "deadline miss"}

# Mirrors status_t in firmware/main/app.h (packed, little-endian).
STATUS_FMT = struct.Struct("<IBBBBBHhBBHiIIHHIH")
STATUS_FIELDS = ("uptime_ms state faults flags target_pct actual_pct pwm_pm temp_dc sun_pct knob_pct "
                 "battery_pm payload_ua cycles deadline_misses max_exec_us max_jitter_us "
                 "safe_latency_us events_dropped").split()


# ---- Protocol: CRC-16/CCITT-FALSE + COBS ----------------------------------

def crc16(data: bytes) -> int:
    crc = 0xFFFF
    for b in data:
        crc ^= b << 8
        for _ in range(8):
            crc = ((crc << 1) ^ 0x1021) if crc & 0x8000 else crc << 1
            crc &= 0xFFFF
    return crc


def cobs_encode(data: bytes) -> bytes:
    out, block = bytearray(), bytearray()
    for b in data:
        if b:
            block.append(b)
        if not b or len(block) == 254:
            out += bytes([len(block) + 1]) + block
            block.clear()
    return bytes(out + bytes([len(block) + 1]) + block)


def cobs_decode(data: bytes) -> bytes:
    out, i = bytearray(), 0
    while i < len(data):
        code = data[i]
        if code == 0 or i + code > len(data):
            raise ValueError("bad COBS")
        out += data[i + 1:i + code]
        i += code
        if code != 0xFF and i < len(data):
            out.append(0)
    return bytes(out)


def encode(ptype: int, seq: int, payload: bytes = b"") -> bytes:
    body = struct.pack("<BBHB", VERSION, ptype, seq & 0xFFFF, len(payload)) + payload
    return b"\x00" + cobs_encode(body + struct.pack("<H", crc16(body))) + b"\x00"


def decode(frame: bytes):
    """Returns (type, seq, payload) or None if the frame is not a valid packet."""
    try:
        raw = cobs_decode(frame)
    except ValueError:
        return None
    if len(raw) < 7 or raw[0] != VERSION or raw[4] != len(raw) - 7:
        return None
    if struct.unpack("<H", raw[-2:])[0] != crc16(raw[:-2]):
        return None
    return raw[1], struct.unpack("<H", raw[2:4])[0], raw[5:-2]


def bits(value, names):
    return ",".join(n for i, n in enumerate(names) if value >> i & 1) or "-"


# ---- Link ---------------------------------------------------------------------

class Link:
    def __init__(self, port, baud, csv_path):
        self.port, self.baud = port, baud
        self.ser = None
        self.seq = 0
        self.lock = threading.Lock()
        self.status_every = 2.0
        self.last_print = 0.0
        self.csv = open(csv_path, "a") if csv_path else None
        if self.csv and self.csv.tell() == 0:
            self.csv.write("host_time," + ",".join(STATUS_FIELDS) + "\n")

    def send(self, name, arg=None, quiet=False):
        payload = bytes([arg]) if arg is not None else b""
        with self.lock:
            self.seq = (self.seq + 1) & 0xFFFF
            if self.ser is None:
                if not quiet:
                    print("not connected")
                return
            try:
                self.ser.write(encode(CMDS[name], self.seq, payload))
            except serial.SerialException:
                self.ser = None

    def run_reader(self):
        buf = bytearray()
        while True:
            if self.ser is None:
                try:
                    # Release DTR/RTS before opening: on the FireBeetle they drive the
                    # auto-reset circuit, and asserting them would reset the ESP32.
                    ser = serial.serial_for_url(self.port, self.baud, timeout=0.1, do_not_open=True)
                    ser.dtr = ser.rts = False
                    ser.open()
                    self.ser = ser
                    print(f"[connected to {self.port}]")
                except serial.SerialException:
                    time.sleep(1)
                    continue
            try:
                buf += self.ser.read(256)
            except (serial.SerialException, OSError):
                print("[serial link lost, retrying]")
                self.ser = None
                continue
            while b"\x00" in buf:
                chunk, _, buf = bytes(buf).partition(b"\x00")
                buf = bytearray(buf)
                if chunk:
                    self.handle(chunk)

    def run_pinger(self):
        while True:
            self.send("ping", quiet=True)
            time.sleep(1)

    def handle(self, chunk):
        pkt = decode(chunk)
        if pkt is None:  # unframed debug log text
            for line in chunk.decode("utf-8", "replace").splitlines():
                if line.strip():
                    print(f"  log| {line.rstrip()}")
            return
        ptype, seq, p = pkt
        if ptype == ACK and p[0] != CMDS["ping"]:
            print(f"ACK  {CMD_NAMES.get(p[0], p[0])} (seq {seq})")
        elif ptype == NACK:
            print(f"NACK {CMD_NAMES.get(p[0], p[0])} (seq {seq}): {NACK_REASONS.get(p[1], p[1])}")
        elif ptype == EVENT:
            t_ms, code, arg = struct.unpack("<IBh", p)
            detail = STATES[arg] if code == 2 and 0 <= arg < len(STATES) else \
                bits(arg, FAULTS) if code == 3 else arg
            print(f"EVT  t={t_ms / 1000:8.2f}s {EVENTS.get(code, code)}: {detail}")
        elif ptype == STATUS:
            self.show_status(dict(zip(STATUS_FIELDS, STATUS_FMT.unpack(p[:STATUS_FMT.size]))))

    def show_status(self, s):
        if self.csv:
            self.csv.write(f"{time.time():.3f}," + ",".join(str(s[f]) for f in STATUS_FIELDS) + "\n")
            self.csv.flush()
        now = time.time()
        due = self.last_print == 0 or 0 < self.status_every <= now - self.last_print
        if not due:
            return
        self.last_print = now
        ina = f"{s['payload_ua'] / 1000:.2f}mA" if s["payload_ua"] >= 0 else "n/a"
        print(f"STAT {STATES[s['state']]:<9} light {s['actual_pct']:3d}/{s['target_pct']:3d}% "
              f"pwm {s['pwm_pm'] / 10:5.1f}% I={ina} temp {s['temp_dc'] / 10:4.1f}C "
              f"sun {s['sun_pct']:3d}% knob {s['knob_pct']:3d}% batt {s['battery_pm'] / 10:5.1f}% | "
              f"faults {bits(s['faults'], FAULTS)} flags {bits(s['flags'], FLAGS)} | "
              f"cycles {s['cycles']} misses {s['deadline_misses']} exec {s['max_exec_us']}us "
              f"jitter {s['max_jitter_us']}us safe {s['safe_latency_us']}us drop {s['events_dropped']}")


HELP = """commands:
  launch | science | safe | recover    mission commands
  target <0-100>                       set the payload light target (%)
  fault <clear|overtemp|stale|overload>  inject a test fault
  status                               request and print status now
  stats                                print task CPU load and stack use
  every <seconds>                      status print interval (0 = quiet)
  quit"""


def main():
    ap = argparse.ArgumentParser(description="ORION mission control")
    ap.add_argument("port")
    ap.add_argument("--baud", type=int, default=115200)
    ap.add_argument("--csv", help="append every status packet to this CSV file")
    args = ap.parse_args()

    link = Link(args.port, args.baud, args.csv)
    threading.Thread(target=link.run_reader, daemon=True).start()
    threading.Thread(target=link.run_pinger, daemon=True).start()
    print(HELP)
    for line in sys.stdin:
        words = line.split()
        if not words:
            continue
        cmd = words[0].lower()
        try:
            if cmd in ("quit", "exit"):
                break
            elif cmd == "every":
                link.status_every = float(words[1])
            elif cmd == "target":
                link.send("target", int(words[1]))
            elif cmd == "fault":
                link.send("fault", FAULT_ARGS[words[1]])
            elif cmd == "status":
                link.last_print = 0
                link.send("status")
            elif cmd in CMDS:
                link.send(cmd)
            else:
                print(HELP)
        except (IndexError, KeyError, ValueError):
            print(HELP)


if __name__ == "__main__":
    main()
 