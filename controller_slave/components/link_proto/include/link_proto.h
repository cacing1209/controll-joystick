#pragma once

/*
 * Wire format shared by the controller (SPI slave) and the ESP devices (SPI master).
 *
 * Every SPI transaction is exactly LINK_FRAME_SIZE bytes, full duplex:
 *   MOSI (device -> controller): request frame, type DATA or POLL
 *   MISO (controller -> device): reply frame describing the last DATA frame processed
 *
 * Request frame layout (little endian):
 *   0  u16  magic  (LINK_MAGIC)
 *   2  u8   version (LINK_VERSION)
 *   3  u8   type    (link_type_t)
 *   4  u16  seq
 *   6  u16  reserved (0)
 *   8  char device[32], NUL terminated, NUL padded
 *  40  i32  value
 *  44  i64  session_id
 *  52  u16  crc16 over bytes 0..51
 *  54  u16  reserved (0)
 *
 * Reply frame: same header with type LINK_TYPE_REPLY, seq = acknowledged seq,
 * byte 6 = link_status_t, payload zero, crc at 52.
 */

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define LINK_MAGIC           0x4B4Cu /* "LK" */
#define LINK_VERSION         1
#define LINK_DEVICE_MAX_LEN  31      /* characters, excluding NUL */
#define LINK_FRAME_SIZE      56      /* multiple of 4: required by SPI DMA */

typedef enum {
    LINK_TYPE_DATA  = 1, /* carries a link_msg_t */
    LINK_TYPE_POLL  = 2, /* no payload; only fetches the reply for the last DATA frame */
    LINK_TYPE_REPLY = 3, /* controller -> device */
} link_type_t;

typedef enum {
    LINK_STATUS_NONE      = 0, /* nothing processed yet */
    LINK_STATUS_OK        = 1, /* accepted (or duplicate of an accepted frame) */
    LINK_STATUS_BAD_CRC   = 2,
    LINK_STATUS_BAD_FRAME = 3, /* bad magic/version/type/device name or short transfer */
    LINK_STATUS_BUSY      = 4, /* controller queue full, frame dropped: retry later */
} link_status_t;

/* Message exchanged between devices and forwarded to the server. */
typedef struct {
    char device[LINK_DEVICE_MAX_LEN + 1];
    int32_t value;
    int64_t session_id;
} link_msg_t;

/* 1..31 chars, printable ASCII, no '"' or '\\' (the name is embedded verbatim in JSON). */
bool link_device_name_valid(const char *device);

/* ESP_ERR_INVALID_ARG if msg->device is not valid. */
esp_err_t link_encode_data(uint8_t frame[LINK_FRAME_SIZE], uint16_t seq, const link_msg_t *msg);
void link_encode_poll(uint8_t frame[LINK_FRAME_SIZE], uint16_t seq);
void link_encode_reply(uint8_t frame[LINK_FRAME_SIZE], uint16_t ack_seq, link_status_t status);

/*
 * Decodes a DATA/POLL frame. *seq is written whenever the magic matches, even if the CRC fails.
 * msg is filled only for LINK_TYPE_DATA.
 * Returns ESP_OK, ESP_ERR_INVALID_CRC, ESP_ERR_INVALID_VERSION (magic/version) or
 * ESP_ERR_INVALID_ARG (unknown type, invalid device name).
 */
esp_err_t link_decode_request(const uint8_t frame[LINK_FRAME_SIZE], link_type_t *type, uint16_t *seq,
                              link_msg_t *msg);

/* Returns ESP_OK, ESP_ERR_INVALID_CRC, ESP_ERR_INVALID_VERSION or ESP_ERR_INVALID_ARG (not a reply). */
esp_err_t link_decode_reply(const uint8_t frame[LINK_FRAME_SIZE], uint16_t *ack_seq, link_status_t *status);

#ifdef __cplusplus
}
#endif
