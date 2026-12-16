"""Offline dashboard integration test: simulated serial transport + localhost HTTP.
No physical board is required. This is not a firmware or hardware timing test.
Run from repository root: python tests/test_dashboard.py
"""
import importlib.util
import json
from pathlib import Path
import queue
import struct
import sys
import threading
import time
import types
import unittest
from urllib.request import Request, urlopen
from urllib.error import HTTPError
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'mission_control'))
# Allow offline testing even where pyserial cannot be installed.
if ('serial' not in sys.modules and importlib.util.find_spec('serial') is None) or (
        'serial' in sys.modules and not hasattr(sys.modules['serial'], 'serial_for_url')):
    stub = types.ModuleType('serial')
    stub.SerialException = type('SerialException', (OSError,), {})
    stub.serial_for_url = lambda *a, **k: None
    sys.modules['serial'] = stub
import orion
import dashboard


class FakeSerial:
    def __init__(self):
        self.incoming = queue.Queue()
        self.writes = []
        self.closed = False
        self.dtr = self.rts = True

    def open(self):
        self.closed = False

    def close(self):
        self.closed = True

    def read(self, n):
        if self.closed:
            raise dashboard.serial.SerialException('closed')
        try:
            return self.incoming.get(timeout=.03)
        except queue.Empty:
            return b''

    def write(self, data):
        self.writes.append(data)
        cmd, seq, payload = orion.decode(data[1:-1])
        reply = orion.encode(orion.ACK, seq, bytes([cmd]))
        if cmd == orion.CMDS['ping']:
            sample = dict.fromkeys(orion.STATUS_FIELDS, 0)
            sample.update(uptime_ms=1000, state=3, flags=32, target_pct=70,
                          actual_pct=65, pwm_pm=650, temp_dc=253, sun_pct=78,
                          knob_pct=20, battery_pm=842, reserved=-1,
                          cycles=50, max_exec_us=90, max_jitter_us=150)
            reply += orion.encode(orion.STATUS, 99, orion.STATUS_FMT.pack(*(sample[k] for k in orion.STATUS_FIELDS)))
        if cmd == orion.CMDS['stats']:
            reply += (b'\nTask Abs time CPU\ncontrol\t1234\t2%\r\nsensors\t20\t<1%\r\n'
                      b'comms\t333\t1%\r\ncontrol stack free: 2200 bytes\ninputs: emergency=clear tilt=clear\n\x00')
        if cmd == orion.CMDS['recover']:
            reply = orion.encode(orion.NACK, seq, bytes([cmd, 5]))
        self.incoming.put(reply)
        return len(data)


def wait_for(fn):
    deadline = time.monotonic() + 3
    while time.monotonic() < deadline:
        value = fn()
        if value:
            return value
        time.sleep(.02)
    raise AssertionError('Condition not reached')


class TestDashboard(unittest.TestCase):
    def test_serial_http_roundtrip(self):
        fake = FakeSerial()
        m = dashboard.Mission('COM_TEST')
        with patch.object(dashboard.serial, 'serial_for_url', return_value=fake):
            worker = threading.Thread(target=m.run, daemon=True); worker.start()
            server = dashboard.make_server(m, 0)
            http = threading.Thread(target=server.serve_forever, daemon=True); http.start()
            base = f'http://127.0.0.1:{server.server_port}'
            def get(path):
                with urlopen(base+path, timeout=2) as res:
                    return res.read()
            def post(command, arg=None):
                req = Request(base+'/api/command', data=json.dumps({'command':command,'arg':arg}).encode(), headers={'Content-Type':'application/json'})
                with urlopen(req, timeout=2) as res:
                    self.assertEqual(res.status, 202)
                    return json.loads(res.read())['seq']
            try:
                wait_for(lambda: m.snapshot()['live'])
                self.assertFalse(fake.dtr); self.assertFalse(fake.rts)
                data = json.loads(get('/api/state'))
                self.assertEqual(data['status']['state_name'], 'SCIENCE')
                self.assertEqual(data['status']['battery_pm'], 842)
                self.assertEqual(data['status']['pwm_pm'], 650)
                self.assertEqual(data['status']['flag_names'], ['LINK'])
                self.assertEqual(dashboard.named_bits(0x23, orion.FLAGS), ['LINK'])
                self.assertNotIn(b'Payload current', get('/'))
                self.assertIn(b'Applied PWM', get('/'))
                self.assertIn(b'ORION', get('/'))
                self.assertIn(b'function chart', get('/app.js'))
                self.assertIn(b'host_time,uptime_ms', get('/api/telemetry.csv'))
                seq = post('target', 70)
                wait_for(lambda: any(r['seq']==seq and r['result']=='ACK' for r in m.snapshot()['replies']))
                self.assertTrue(any(orion.decode(p[1:-1])==(orion.CMDS['target'],seq,b'F') for p in fake.writes))
                seq = post('recover')
                wait_for(lambda: any(r['seq']==seq and r['result']=='NACK' for r in m.snapshot()['replies']))
                post('stats')
                wait_for(lambda: m.snapshot()['stack_free'].get('control')==2200)
                self.assertEqual(m.snapshot()['cpu']['sensors']['percent'], '<1%')
                fake.incoming.put(orion.encode(orion.EVENT, 20, struct.pack('<IBh', 1234, 3, 1)))
                wait_for(lambda: any('EMERGENCY' in e['message'] for e in m.snapshot()['events']))
                with self.assertRaises(HTTPError) as err: post('target', 101)
                self.assertEqual(err.exception.code, 400)
                with self.assertRaises(HTTPError) as err: post('unknown')
                self.assertEqual(err.exception.code, 400)
                req = Request(base+'/api/command', data=b'{"command":"safe"}', headers={'Content-Type':'application/json','Origin':'https://example.com'})
                with self.assertRaises(HTTPError) as err: urlopen(req, timeout=2)
                self.assertEqual(err.exception.code, 403)
                # Simulated disconnect clears pending commands and marks data stale.
                m.stop.set(); worker.join(2)
                self.assertFalse(m.snapshot()['live'])
                with self.assertRaises(HTTPError) as err: post('safe')
                self.assertEqual(err.exception.code, 503)
            finally:
                m.stop.set(); worker.join(2); server.shutdown(); server.server_close(); http.join(2)

    def test_malformed_and_reboot(self):
        m = dashboard.Mission('COM_TEST')
        fields = dict.fromkeys(orion.STATUS_FIELDS, 0)
        fields['uptime_ms'] = 5000
        m.handle(orion.encode(orion.STATUS, 1, orion.STATUS_FMT.pack(*(fields[k] for k in orion.STATUS_FIELDS)))[1:-1])
        m.handle(orion.encode(orion.STATUS, 2, b'x')[1:-1])
        self.assertEqual(m.snapshot()['status']['uptime_ms'], 5000)
        self.assertEqual(m.snapshot()['invalid_chunks'], 1)
        fields['uptime_ms'] = 1
        m.handle(orion.encode(orion.STATUS, 3, orion.STATUS_FMT.pack(*(fields[k] for k in orion.STATUS_FIELDS)))[1:-1])
        self.assertEqual(len(m.history), 1)


if __name__ == '__main__':
    unittest.main(verbosity=2)
