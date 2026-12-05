#include "link_proto.h"

#include <string.h>
#include "esp_rom_crc.h"

#define OFF_MAGIC   0
#define OFF_VERSION 2
#define OFF_TYPE    3
#define OFF_SEQ     4
#define OFF_STATUS  6
#define OFF_LEN     8
#define OFF_PAYLOAD 10
#define OFF_CRC     (OFF_PAYLOAD + LINK_PAYLOAD_MAX)

_Static_assert(OFF_CRC + 2 <= LINK_FRAME_SIZE, "frame too small");
_Static_assert(LINK_FRAME_SIZE % 4 == 0, "SPI DMA needs word-sized frames");

static void put_u16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static uint16_t get_u16(const uint8_t *p)
{
    return (uint16_t)(p[0] | (p[1] << 8));
}

/* CRC-16/X-25: non-zero for an all-zero frame, so an idle bus never validates. */
static uint16_t frame_crc(const uint8_t *frame)
{
    return (uint16_t)~esp_rom_crc16_le((uint16_t)~0u, frame, OFF_CRC);
}

static void encode_header(uint8_t *frame, link_type_t type, uint16_t seq)
{
    memset(frame, 0, LINK_FRAME_SIZE);
    put_u16(frame + OFF_MAGIC, LINK_MAGIC);
    frame[OFF_VERSION] = LINK_VERSION;
    frame[OFF_TYPE] = (uint8_t)type;
    put_u16(frame + OFF_SEQ, seq);
}

static void seal(uint8_t *frame)
{
    put_u16(frame + OFF_CRC, frame_crc(frame));
}

static esp_err_t check_header(const uint8_t *frame)
{
    if (get_u16(frame + OFF_MAGIC) != LINK_MAGIC || frame[OFF_VERSION] != LINK_VERSION) {
        return ESP_ERR_INVALID_VERSION;
    }
    if (get_u16(frame + OFF_CRC) != frame_crc(frame)) {
        return ESP_ERR_INVALID_CRC;
    }
    return ESP_OK;
}

bool link_payload_valid(const char *payload, size_t len)
{
    return payload != NULL && len >= 2 && len <= LINK_PAYLOAD_MAX && payload[0] == '{' &&
           payload[len - 1] == '}' && memchr(payload, '\0', len) == NULL;
}

esp_err_t link_encode_data(uint8_t frame[LINK_FRAME_SIZE], uint16_t seq, const char *payload, size_t len)
{
    if (!link_payload_valid(payload, len)) {
        return ESP_ERR_INVALID_ARG;
    }
    encode_header(frame, LINK_TYPE_DATA, seq);
    put_u16(frame + OFF_LEN, (uint16_t)len);
    memcpy(frame + OFF_PAYLOAD, payload, len);
    seal(frame);
    return ESP_OK;
}

void link_encode_poll(uint8_t frame[LINK_FRAME_SIZE], uint16_t seq)
{
    encode_header(frame, LINK_TYPE_POLL, seq);
    seal(frame);
}

void link_encode_reply(uint8_t frame[LINK_FRAME_SIZE], uint16_t ack_seq, link_status_t status)
{
    encode_header(frame, LINK_TYPE_REPLY, ack_seq);
    frame[OFF_STATUS] = (uint8_t)status;
    seal(frame);
}

esp_err_t link_decode_request(const uint8_t frame[LINK_FRAME_SIZE], link_type_t *type, uint16_t *seq,
                              link_msg_t *msg)
{
    if (get_u16(frame + OFF_MAGIC) == LINK_MAGIC) {
        *seq = get_u16(frame + OFF_SEQ);
    }
    esp_err_t err = check_header(frame);
    if (err != ESP_OK) {
        return err;
    }
    *type = (link_type_t)frame[OFF_TYPE];
    if (*type == LINK_TYPE_POLL) {
        return ESP_OK;
    }
    if (*type != LINK_TYPE_DATA) {
        return ESP_ERR_INVALID_ARG;
    }
    uint16_t len = get_u16(frame + OFF_LEN);
    if (!link_payload_valid((const char *)frame + OFF_PAYLOAD, len)) {
        return ESP_ERR_INVALID_ARG;
    }
    msg->len = len;
    memcpy(msg->payload, frame + OFF_PAYLOAD, len);
    msg->payload[len] = '\0';
    return ESP_OK;
}

esp_err_t link_decode_reply(const uint8_t frame[LINK_FRAME_SIZE], uint16_t *ack_seq, link_status_t *status)
{
    esp_err_t err = check_header(frame);
    if (err != ESP_OK) {
        return err;
    }
    if (frame[OFF_TYPE] != LINK_TYPE_REPLY) {
        return ESP_ERR_INVALID_ARG;
    }
    *ack_seq = get_u16(frame + OFF_SEQ);
    *status = (link_status_t)frame[OFF_STATUS];
    return ESP_OK;
}
