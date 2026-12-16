/**
 * @file protocol.h
 * @brief ORION host link: COBS-framed binary packets with CRC-16.
 *
 * Packet (little-endian), before COBS encoding:
 *   ver u8 | type u8 | seq u16 | len u8 | payload[len] | crc16 u16
 * The CRC is CRC-16/CCITT-FALSE over everything before it. On the wire each
 * packet is 0x00 | COBS(packet) | 0x00, so plain-text debug logs between
 * packets are easy to tell apart. Full table in docs/protocol.md.
 */
#pragma once
#include <stddef.h>
#include <stdint.h>

#define PROTO_VERSION 1
#define PROTO_MAX_PAYLOAD 64
#define PROTO_HDR_LEN 5
#define PROTO_MAX_PACKET (PROTO_HDR_LEN + PROTO_MAX_PAYLOAD + 2)
#define PROTO_MAX_WIRE (PROTO_MAX_PACKET + PROTO_MAX_PACKET / 254 + 3)

/* Host -> device commands */
enum
{
    CMD_PING = 0x01,
    CMD_GET_STATUS,
    CMD_LAUNCH,
    CMD_START_SCIENCE,
    CMD_SET_LIGHT_TARGET,
    CMD_SAFE_MODE,
    CMD_RECOVER,
    CMD_INJECT_FAULT,
    CMD_GET_STATS, /* prints task run-time stats as a debug log */
};

/* Device -> host */
enum
{
    MSG_ACK = 0x80,
    MSG_NACK,
    MSG_STATUS,
    MSG_EVENT
};

/* NACK reasons */
enum
{
    NACK_BAD_FRAME = 1,
    NACK_UNKNOWN_CMD,
    NACK_BAD_ARG,
    NACK_BAD_STATE,
    NACK_FAULT_ACTIVE,
    NACK_BUSY
};

typedef struct
{
    uint8_t type;
    uint16_t seq;
    uint8_t len;
    uint8_t payload[PROTO_MAX_PAYLOAD];
} packet_t;

uint16_t crc16_ccitt(const uint8_t *data, size_t len);

/** Build a framed packet in out (>= PROTO_MAX_WIRE bytes). Returns its length. */
size_t proto_encode(uint8_t type, uint16_t seq, const void *payload, uint8_t len, uint8_t *out);

/** Decode one COBS frame (without the 0x00 delimiters).
 *  Returns 0 on success, or a NACK reason. */
int proto_decode(const uint8_t *frame, size_t len, packet_t *pkt);
