# ORION host protocol

USB serial, 115200 8N1. Every packet is sent as `0x00 | COBS(packet) | 0x00`.
Bytes between packets are plain-text debug logs.

Packet, little-endian:

| Field   | Size | Notes                                                                  |
| ------- | ---- | ---------------------------------------------------------------------- |
| version | 1    | 1                                                                      |
| type    | 1    | see below                                                              |
| seq     | 2    | host picks it for commands; ACK/NACK echo it                           |
| len     | 1    | payload length, at most 64                                             |
| payload | len  |                                                                        |
| crc     | 2    | CRC-16/CCITT-FALSE (poly 0x1021, init 0xFFFF) over all bytes before it |

## Host → device

| Type | Command          | Payload                                                                    | Notes                                                                    |
| ---- | ---------------- | -------------------------------------------------------------------------- | ------------------------------------------------------------------------ |
| 0x01 | PING             | —                                                                          | also the heartbeat: the link counts as up for 3 s after any valid packet |
| 0x02 | GET_STATUS       | —                                                                          | ACK, then a STATUS packet                                                |
| 0x03 | LAUNCH           | —                                                                          | only in PRELAUNCH after the self-test                                    |
| 0x04 | START_SCIENCE    | —                                                                          | only in ORBIT                                                            |
| 0x05 | SET_LIGHT_TARGET | u8 requested PWM duty percent 0..100                                                          |                                                                          |
| 0x06 | SAFE_MODE        | —                                                                          | latches the HOST_SAFE fault                                              |
| 0x07 | RECOVER          | —                                                                          | only in SAFE, and only when no fault cause is active                     |
| 0x08 | INJECT_FAULT     | u8: 0 clear, 1 over-temp (+30 °C), 2 stale sensor, 3 CPU overload of comms |                                                                          |
| 0x09 | GET_STATS        | —                                                                          | ACK, then run-time stats as debug text                                   |

## Device → host

| Type | Message | Payload                                                                                                                 |
| ---- | ------- | ----------------------------------------------------------------------------------------------------------------------- |
| 0x80 | ACK     | u8 command type                                                                                                         |
| 0x81 | NACK    | u8 command type, u8 reason: 1 bad frame, 2 unknown command, 3 bad argument, 4 wrong state, 5 fault still active, 6 busy |
| 0x82 | STATUS  | `status_t` in `firmware/main/app.h` (39 bytes), every 500 ms while the link is up                                       |
| 0x83 | EVENT   | u32 time ms, u8 code, i16 argument                                                                                      |

Event codes: 1 boot, 2 state change (arg = new state), 3 fault (arg = fault
bits), 4 faults cleared, 5 low power, 6 thermal warning (arg = 0.1 °C),
7 reserved, 8 host link lost, 9 host link back, 10 deadline
miss.

Events go into a 64-entry ring buffer in the comms task and are only sent
while the link is up, at most 2 per 20 ms. After a disconnect the backlog is
replayed in order. If the ring fills up, the oldest event is dropped and
`events_dropped` in STATUS counts it.

States: 0 PRELAUNCH, 1 LAUNCH, 2 ORBIT, 3 SCIENCE, 4 LOW_POWER, 5 SAFE,
6 RECOVERY. Fault bits: 0 Emergency, 1 tilt, 2 stale, 3 over-temp,
4 host safe. Flag bits: 0 and 1 reserved, 2 low power, 3 thermal,
4 eclipse, 5 link, 6 overload.

## STATUS compatibility

The packed 39-byte layout is unchanged from protocol v1. The four-byte
signed slot at offset 17 is reserved and set to -1 by firmware; the host
ignores its value. This preserves all subsequent timing counter offsets.
`target_pct` is the requested duty; `actual_pct` is the integer applied duty
(derived from `pwm_pm`, which has 0.1 % resolution). Neither is a measured
brightness or current. The dashboard plots `pwm_pm` against `target_pct`.
Flag bits 0/1 and event ID 7 remain reserved; all active IDs retain their
original values.
