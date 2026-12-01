#include "link_proto.h"

#include <string.h>
#include "esp_rom_crc.h"

#define OFF_MAGIC   0
#define OFF_VERSION 2
#define OFF_TYPE    3
#define OFF_SEQ     4
#define OFF_STATUS  6
#define OFF_DEVICE  8
#define OFF_VALUE   40
#define OFF_SESSION 44
#define OFF_CRC     52

#define DEVICE_FIELD_LEN (LINK_DEVICE_MAX_LEN + 1)

_Static_assert(OFF_DEVICE + DEVICE_FIELD_LEN == OFF_VALUE, "device field overlaps value");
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

static void put_u64(uint8_t *p, uint64_t v, int bytes)
{
    for (int i = 0; i < bytes; i++) {
        p[i] = (uint8_t)(v >> (8 * i));
    }
}

static uint64_t get_u64(const uint8_t *p, int bytes)
{
    uint64_t v = 0;
    for (int i = 0; i < bytes; i++) {
        v |= (uint64_t)p[i] << (8 * i);
    }
    return v;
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

bool link_device_name_valid(const char *device)
{
    if (device == NULL) {
        return false;
    }
    size_t len = strnlen(device, DEVICE_FIELD_LEN);
    if (len == 0 || len > LINK_DEVICE_MAX_LEN) {
        return false;
    }
    for (size_t i = 0; i < len; i++) {
        char c = device[i];
        if (c < 0x20 || c > 0x7E || c == '"' || c == '\\') {
            return false;
        }
    }
    return true;
}

esp_err_t link_encode_data(uint8_t frame[LINK_FRAME_SIZE], uint16_t seq, const link_msg_t *msg)
{
    if (msg == NULL || !link_device_name_valid(msg->device)) {
        return ESP_ERR_INVALID_ARG;
    }
    encode_header(frame, LINK_TYPE_DATA, seq);
    memcpy(frame + OFF_DEVICE, msg->device, strlen(msg->device));
    put_u64(frame + OFF_VALUE, (uint32_t)msg->value, 4);
    put_u64(frame + OFF_SESSION, (uint64_t)msg->session_id, 8);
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
    memcpy(msg->device, frame + OFF_DEVICE, DEVICE_FIELD_LEN);
    if (msg->device[LINK_DEVICE_MAX_LEN] != '\0' || !link_device_name_valid(msg->device)) {
        return ESP_ERR_INVALID_ARG;
    }
    msg->value = (int32_t)(uint32_t)get_u64(frame + OFF_VALUE, 4);
    msg->session_id = (int64_t)get_u64(frame + OFF_SESSION, 8);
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
