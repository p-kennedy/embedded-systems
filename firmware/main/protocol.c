/**
 * @file protocol.c
 * @brief COBS framing, CRC-16/CCITT-FALSE and packet encode/decode.
 *        Pure C with no ESP-IDF dependency, so it can be unit-tested on a PC.
 */
#include "protocol.h"
#include <string.h>

uint16_t crc16_ccitt(const uint8_t *data, size_t len)
{
    uint16_t crc = 0xFFFF;
    while (len--)
    {
        crc ^= (uint16_t)(*data++) << 8;
        for (int i = 0; i < 8; i++)
        {
            crc = (crc & 0x8000) ? (uint16_t)((crc << 1) ^ 0x1021) : (uint16_t)(crc << 1);
        }
    }
    return crc;
}

/* COBS: replace every zero with the distance to the next one. */
static size_t cobs_encode(const uint8_t *in, size_t len, uint8_t *out)
{
    size_t code_at = 0, o = 1;
    uint8_t code = 1;
    for (size_t i = 0; i < len; i++)
    {
        if (in[i] != 0)
        {
            out[o++] = in[i];
            code++;
        }
        if (in[i] == 0 || code == 0xFF)
        {
            out[code_at] = code;
            code_at = o++;
            code = 1;
        }
    }
    out[code_at] = code;
    return o;
}

/* Returns the decoded length, or -1 if the frame is malformed. */
static int cobs_decode(const uint8_t *in, size_t len, uint8_t *out, size_t cap)
{
    size_t i = 0, o = 0;
    while (i < len)
    {
        const uint8_t code = in[i++];
        if (code == 0 || i + code - 1 > len)
        {
            return -1;
        }
        for (uint8_t k = 1; k < code; k++)
        {
            if (o >= cap)
            {
                return -1;
            }
            out[o++] = in[i++];
        }
        if (code != 0xFF && i < len)
        {
            if (o >= cap)
            {
                return -1;
            }
            out[o++] = 0;
        }
    }
    return (int)o;
}

size_t proto_encode(uint8_t type, uint16_t seq, const void *payload, uint8_t len, uint8_t *out)
{
    uint8_t pkt[PROTO_MAX_PACKET];
    if (len > PROTO_MAX_PAYLOAD)
    {
        len = PROTO_MAX_PAYLOAD;
    }
    pkt[0] = PROTO_VERSION;
    pkt[1] = type;
    pkt[2] = seq & 0xFF;
    pkt[3] = seq >> 8;
    pkt[4] = len;
    if (len)
    {
        memcpy(&pkt[PROTO_HDR_LEN], payload, len);
    }
    const uint16_t crc = crc16_ccitt(pkt, PROTO_HDR_LEN + len);
    pkt[PROTO_HDR_LEN + len] = crc & 0xFF;
    pkt[PROTO_HDR_LEN + len + 1] = crc >> 8;

    out[0] = 0;
    const size_t n = cobs_encode(pkt, PROTO_HDR_LEN + len + 2, &out[1]);
    out[n + 1] = 0;
    return n + 2;
}

int proto_decode(const uint8_t *frame, size_t len, packet_t *pkt)
{
    uint8_t raw[PROTO_MAX_PACKET];
    const int n = cobs_decode(frame, len, raw, sizeof raw);
    if (n < PROTO_HDR_LEN + 2 || raw[0] != PROTO_VERSION || raw[4] != n - PROTO_HDR_LEN - 2)
    {
        return NACK_BAD_FRAME;
    }
    const uint16_t crc = (uint16_t)(raw[n - 2] | (raw[n - 1] << 8));
    if (crc != crc16_ccitt(raw, (size_t)n - 2))
    {
        return NACK_BAD_FRAME;
    }
    pkt->type = raw[1];
    pkt->seq = (uint16_t)(raw[2] | (raw[3] << 8));
    pkt->len = raw[4];
    memcpy(pkt->payload, &raw[PROTO_HDR_LEN], pkt->len);
    return 0;
}
