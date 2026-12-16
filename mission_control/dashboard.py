#!/usr/bin/env python3
"""Local ORION dashboard. Serial bridge and local HTTP API using the protocol v1 wire codec."""
import argparse
import csv
import io
import json
import re
import struct
import threading
import time
import webbrowser
from collections import deque
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from urllib.parse import urlsplit

import serial
import orion

WEB = Path(__file__).resolve().parent / 'web'
ANSI = re.compile(r'\x1b\[[0-?]*[ -/]*[@-~]')
EVENT_FMT = struct.Struct('<IBh')


def named_bits(value, names):
    return [name for i, name in enumerate(names) if name is not None and value & (1 << i)]


class Mission:
    """One serial owner; HTTP threads only write while holding the same lock."""
    def __init__(self, port, baud=115200):
        self.port, self.baud = port, baud
        self.lock = threading.RLock()
        self.stop = threading.Event()
        self.ser = None
        self.seq = 0
        self.status = None
        self.last_status = None
        self.history = deque(maxlen=7200)  # about 1 hour at 2 Hz
        self.events = deque(maxlen=250)
        self.logs = deque(maxlen=250)
        self.replies = deque(maxlen=100)
        self.pending = {}
        self.error = 'Waiting for serial port'
        self.invalid_chunks = 0
        self.cpu = {}
        self.stack_free = {}
        self.stats_requested = False
        self.stats_at = None

    def _event(self, message, kind='host', device_ms=None):
        self.events.appendleft({'time': time.time(), 'device_ms': device_ms,
                                'message': message, 'kind': kind})

    def _disconnect(self, reason):
        with self.lock:
            if self.ser is not None:
                try:
                    self.ser.close()
                except (OSError, serial.SerialException):
                    pass
                self._event('Serial link lost: ' + str(reason), 'warning')
            self.ser = None
            self.error = str(reason)
            for seq, (name, _) in list(self.pending.items()):
                self._reply(seq, name, 'unknown', 'Link lost; execution not confirmed')
            self.pending.clear()
            self.stats_requested = False

    def _reply(self, seq, name, result, detail=''):
        self.replies.appendleft({'seq': seq, 'command': name, 'result': result,
                                 'detail': detail, 'time': time.time()})

    def send(self, name, arg=None, *, internal=False):
        """Validate commands and associate replies with their wire sequence."""
        if name not in orion.CMDS:
            raise ValueError('Unknown command')
        if name == 'target':
            if type(arg) is not int or not 0 <= arg <= 100:
                raise ValueError('Target must be an integer from 0 to 100')
        elif name == 'fault':
            if not isinstance(arg, str) or arg not in orion.FAULT_ARGS:
                raise ValueError('Invalid fault selection')
            arg = orion.FAULT_ARGS[arg]
        elif arg is not None:
            raise ValueError('This command takes no argument')
        with self.lock:
            if self.ser is None:
                raise ConnectionError('Serial port not connected')
            if not internal and len(self.pending) >= 16:
                raise ConnectionError('Too many outstanding commands')
            self.seq = (self.seq + 1) & 0xFFFF
            seq = self.seq
            packet = orion.encode(orion.CMDS[name], seq, b'' if arg is None else bytes([arg]))
            try:
                if self.ser.write(packet) != len(packet):
                    raise OSError('Incomplete serial write')
            except (OSError, serial.SerialException) as e:
                self._disconnect(e)
                raise ConnectionError('Serial write failed; execution not confirmed') from e
            if not internal:
                self.pending[seq] = (name, time.monotonic())
                if name == 'stats':
                    self.cpu.clear()
                    self.stack_free.clear()
                    self.stats_requested = True
                    self.stats_at = None
            return seq

    def handle(self, chunk):
        with self.lock:
            pkt = orion.decode(chunk)
            if pkt is None:
                # The firmware also sends unframed text (including task CPU stats).
                # Ignore binary garbage rather than presenting it as telemetry.
                text = ANSI.sub('', chunk.decode('utf-8', 'replace'))
                if '\ufffd' in text or any(ord(c) < 32 and c not in '\r\n\t' for c in text):
                    self.invalid_chunks += 1
                    return
                for line in text.splitlines():
                    if not line.strip():
                        continue
                    self.logs.appendleft({'time': time.time(), 'message': line.rstrip()})
                    if self.stats_requested:
                        cpu = re.fullmatch(r'\s*(\S+)\s+(\d+)\s+(<?\s*\d+)\s*%\s*', line)
                        stack = re.fullmatch(r'\s*(\w+) stack free: (\d+) bytes\s*', line)
                        if cpu:
                            self.cpu[cpu[1]] = {'runtime': int(cpu[2]), 'percent': cpu[3].replace(' ', '') + '%'}
                            self.stats_at = time.time()
                        elif stack:
                            self.stack_free[stack[1]] = int(stack[2])
                        elif line.startswith('inputs:'):
                            self.stats_requested = False
                return
            ptype, seq, payload = pkt
            if ptype == orion.STATUS and len(payload) == orion.STATUS_FMT.size:
                s = dict(zip(orion.STATUS_FIELDS, orion.STATUS_FMT.unpack(payload)))
                if self.status is not None and s['uptime_ms'] < self.status['uptime_ms']:
                    self._event('Device uptime reset; starting a new graph session', 'warning')
                    self.history.clear()
                    self.cpu.clear(); self.stack_free.clear(); self.stats_at = None
                self.status = s
                self.last_status = time.time()
                self.history.append({'host_time': self.last_status, **s})
            elif ptype == orion.EVENT and len(payload) == EVENT_FMT.size:
                t_ms, code, arg = EVENT_FMT.unpack(payload)
                detail = (orion.STATES[arg] if code == 2 and 0 <= arg < len(orion.STATES)
                          else ', '.join(named_bits(arg, orion.FAULTS)) if code == 3 else str(arg))
                self._event(f'{orion.EVENTS.get(code, "Event " + str(code))}: {detail}',
                            'fault' if code == 3 else 'device', t_ms)
            elif (ptype == orion.ACK and len(payload) == 1) or (ptype == orion.NACK and len(payload) == 2):
                name = orion.CMD_NAMES.get(payload[0], str(payload[0]))
                pending = self.pending.get(seq)
                if pending and pending[0] == name:
                    del self.pending[seq]
                    self._reply(seq, name, 'ACK' if ptype == orion.ACK else 'NACK',
                                '' if ptype == orion.ACK else orion.NACK_REASONS.get(payload[1], str(payload[1])))
                    if name == 'stats' and ptype == orion.NACK:
                        self.stats_requested = False
                elif ptype == orion.NACK or name != 'ping':
                    self._event(f'Unmatched reply: {name}, sequence {seq}', 'warning')
            else:
                self.invalid_chunks += 1

    def run(self):
        """Reconnect automatically, ping once a second, never replay commands."""
        buf = bytearray()
        overflow = False
        next_ping = 0.0
        while not self.stop.is_set():
            if self.ser is None:
                try:
                    candidate = serial.serial_for_url(self.port, self.baud, timeout=0.1,
                                                      write_timeout=0.3, do_not_open=True)
                    candidate.dtr = candidate.rts = False
                    candidate.open()
                    with self.lock:
                        self.ser = candidate
                        self.error = ''
                        self.last_status = None
                        self._event(f'Serial port opened: {self.port}')
                    buf.clear(); overflow = False; next_ping = 0.0
                except (OSError, serial.SerialException) as e:
                    with self.lock:
                        self.error = str(e)
                    self.stop.wait(1)
                    continue
            try:
                now = time.monotonic()
                if now >= next_ping:
                    self.send('ping', internal=True)
                    next_ping = now + 1
                with self.lock:
                    for seq, (name, sent) in list(self.pending.items()):
                        if now - sent > 4:
                            del self.pending[seq]
                            self._reply(seq, name, 'timeout', 'No reply; execution not confirmed')
                    current = self.ser
                if current is None:
                    continue
                received = current.read(512)
                with self.lock:
                    if self.ser is not current:
                        continue
                for b in received:
                    if b == 0:
                        if buf and not overflow:
                            self.handle(bytes(buf))
                        buf.clear(); overflow = False
                    elif not overflow:
                        if len(buf) < 65536:
                            buf.append(b)
                        else:
                            overflow = True; buf.clear()
            except (ConnectionError, OSError, serial.SerialException) as e:
                self._disconnect(e)
                self.stop.wait(0.5)
        self._disconnect('Dashboard stopped')

    def snapshot(self):
        with self.lock:
            age = None if self.last_status is None else max(0, time.time() - self.last_status)
            s = None if self.status is None else dict(self.status)
            if s:
                s['state_name'] = orion.STATES[s['state']] if s['state'] < len(orion.STATES) else 'UNKNOWN'
                s['fault_names'] = named_bits(s['faults'], orion.FAULTS)
                s['flag_names'] = named_bits(s['flags'], orion.FLAGS)
            return {'port': self.port, 'serial_open': self.ser is not None,
                    'live': self.ser is not None and age is not None and age < 3,
                    'age': age, 'error': self.error, 'status': s,
                    'history': list(self.history)[-240:], 'events': list(self.events),
                    'logs': list(self.logs), 'replies': list(self.replies),
                    'pending': [{'seq': seq, 'command': name} for seq, (name, _) in self.pending.items()],
                    'cpu': dict(self.cpu), 'stack_free': dict(self.stack_free),
                    'stats_at': self.stats_at, 'invalid_chunks': self.invalid_chunks}

    def csv_bytes(self):
        """Copy the bounded history under lock, then serialize outside it."""
        with self.lock:
            rows = list(self.history)
        stream = io.StringIO(newline='')
        writer = csv.DictWriter(stream, fieldnames=['host_time', *orion.STATUS_FIELDS])
        writer.writeheader(); writer.writerows(rows)
        return stream.getvalue().encode('utf-8')


def make_server(mission, port=8000):
    class Handler(BaseHTTPRequestHandler):
        def log_message(self, fmt, *args):
            pass  # polling would otherwise flood the terminal

        def respond(self, code, data, mime, filename=None):
            self.send_response(code)
            self.send_header('Content-Type', mime)
            self.send_header('Content-Length', str(len(data)))
            self.send_header('Cache-Control', 'no-store')
            self.send_header('X-Content-Type-Options', 'nosniff')
            if filename:
                self.send_header('Content-Disposition', f'attachment; filename="{filename}"')
            self.end_headers(); self.wfile.write(data)

        def json(self, code, obj):
            self.respond(code, json.dumps(obj).encode(), 'application/json; charset=utf-8')

        def local_request(self):
            # Refuse foreign Host/Origin values; no CORS, no remote access.
            allowed = {f'127.0.0.1:{self.server.server_port}', f'localhost:{self.server.server_port}'}
            origin = self.headers.get('Origin')
            return self.headers.get('Host') in allowed and (origin is None or origin in {'http://' + h for h in allowed})

        def do_GET(self):
            if not self.local_request():
                return self.json(403, {'error': 'Local requests only'})
            path = urlsplit(self.path).path
            if path == '/api/state':
                return self.json(200, mission.snapshot())
            if path == '/api/telemetry.csv':
                return self.respond(200, mission.csv_bytes(), 'text/csv; charset=utf-8', 'orion-telemetry.csv')
            files = {'/': ('index.html', 'text/html'), '/app.js': ('app.js', 'text/javascript'),
                     '/style.css': ('style.css', 'text/css')}
            if path in files:
                name, mime = files[path]
                return self.respond(200, (WEB / name).read_bytes(), mime + '; charset=utf-8')
            return self.json(404, {'error': 'Not found'})

        def do_POST(self):
            if not self.local_request():
                return self.json(403, {'error': 'Local requests only'})
            if urlsplit(self.path).path != '/api/command':
                return self.json(404, {'error': 'Not found'})
            try:
                n = int(self.headers.get('Content-Length', '0'))
                if not 0 < n <= 1024 or self.headers.get_content_type() != 'application/json':
                    raise ValueError('Expected a small JSON request')
                body = json.loads(self.rfile.read(n))
                if not isinstance(body, dict) or not isinstance(body.get('command'), str):
                    raise ValueError('Expected a command name')
                seq = mission.send(body['command'], body.get('arg'))
                return self.json(202, {'seq': seq, 'message': 'Sent; awaiting firmware reply'})
            except (ValueError, TypeError) as e:
                return self.json(400, {'error': str(e)})
            except ConnectionError as e:
                return self.json(503, {'error': str(e)})
    return ThreadingHTTPServer(('127.0.0.1', port), Handler)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('serial_port', help='ESP32 serial port, e.g. COM5')
    parser.add_argument('--baud', type=int, default=115200)
    parser.add_argument('--port', type=int, default=8000, help='Local HTTP port')
    parser.add_argument('--no-browser', action='store_true')
    args = parser.parse_args()
    mission = Mission(args.serial_port, args.baud)
    server = make_server(mission, args.port)
    worker = threading.Thread(target=mission.run, daemon=True)
    worker.start()
    url = f'http://127.0.0.1:{server.server_port}'
    print(f'ORION Mission Control: {url}\nSerial: {args.serial_port} at {args.baud}\nCtrl+C to stop.')
    if not args.no_browser:
        webbrowser.open(url)
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        mission.stop.set(); server.server_close(); worker.join(timeout=2)


if __name__ == '__main__':
    main()
