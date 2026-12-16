"""Protocol checks for the host side: python -m pytest tests (or run directly).

The fixed frame below was produced by firmware/main/protocol.c, so this also
checks that the firmware and the host agree on the wire format."""
import os
import importlib.util
import types
import sys

sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "mission_control"))
if "serial" not in sys.modules and importlib.util.find_spec("serial") is None:
    sys.modules["serial"] = types.ModuleType("serial")  # codec-only test
import orion  # noqa: E402

FIRMWARE_FRAME = bytes.fromhex("0003018203010402050480a83700")  # STATUS, seq 0x0100, payload 00 05 00 80


def test_crc_check_value():
    assert orion.crc16(b"123456789") == 0x29B1  # CRC-16/CCITT-FALSE


def test_matches_firmware():
    assert orion.encode(0x82, 0x0100, bytes([0, 5, 0, 0x80])) == FIRMWARE_FRAME
    assert orion.decode(FIRMWARE_FRAME[1:-1]) == (0x82, 0x0100, bytes([0, 5, 0, 0x80]))


def test_roundtrip_and_corruption():
    for payload in (b"", b"\x00" * 10, bytes(range(64))):
        frame = orion.encode(0x05, 7, payload)[1:-1]
        assert b"\x00" not in frame
        assert orion.decode(frame) == (0x05, 7, payload)
        bad = bytearray(frame)
        bad[-2] ^= 0x01
        assert orion.decode(bytes(bad)) is None


def test_status_layout_and_reserved_bits():
    assert orion.STATUS_FMT.size == 39
    sample = dict.fromkeys(orion.STATUS_FIELDS, 0)
    sample.update(reserved=-1, pwm_pm=600, actual_pct=60, cycles=19605)
    raw = orion.STATUS_FMT.pack(*(sample[k] for k in orion.STATUS_FIELDS))
    assert raw[17:21] == b"\xff" * 4
    assert dict(zip(orion.STATUS_FIELDS, orion.STATUS_FMT.unpack(raw))) == sample
    assert orion.bits(0x23, orion.FLAGS) == "LINK"


if __name__ == "__main__":
    for name, fn in list(globals().items()):
        if name.startswith("test_"):
            fn()
    print("all protocol tests passed")
