//
// xmodem_packet.h
//

#ifndef XMODEM_PACKET_H
#define XMODEM_PACKET_H

#include <stddef.h>
#include <stdint.h>

//
// XMODEM control characters.
//
#define XMODEM_SOH  0x01u
#define XMODEM_STX  0x02u
#define XMODEM_EOT  0x04u
#define XMODEM_ACK  0x06u
#define XMODEM_NAK  0x15u
#define XMODEM_CAN  0x18u
#define XMODEM_C    0x43u

//
// Packet sizes.
//
#define XMODEM_SOH_DATA_SIZE  128u
#define XMODEM_STX_DATA_SIZE 1024u

#define XMODEM_HEADER_SIZE     3u
#define XMODEM_CRC_SIZE        2u

#define XMODEM_PACKET_OVERHEAD \
    (XMODEM_HEADER_SIZE + XMODEM_CRC_SIZE)

#define XMODEM_SOH_PACKET_SIZE \
    (XMODEM_SOH_DATA_SIZE + XMODEM_PACKET_OVERHEAD)

#define XMODEM_STX_PACKET_SIZE \
    (XMODEM_STX_DATA_SIZE + XMODEM_PACKET_OVERHEAD)

#define XMODEM_MAX_PACKET_SIZE XMODEM_STX_PACKET_SIZE

#define XMODEM_FIRST_PACKET_NO 1u

//
// Packet processing result.
//
typedef enum {
    XMODEM_PACKET_OK = 0,
    XMODEM_PACKET_ERR_PARAM,
    XMODEM_PACKET_ERR_TYPE,
    XMODEM_PACKET_ERR_LENGTH,
    XMODEM_PACKET_ERR_CAPACITY,
    XMODEM_PACKET_ERR_NUMBER,
    XMODEM_PACKET_ERR_CRC
} xmodem_packet_result_t;

//
// Validated packet information.
//
// data points into the original packet buffer.
// The caller must preserve that buffer while
// using this information.
//
typedef struct {
    uint8_t packet_no;
    const uint8_t *data;
    size_t data_length;
} xmodem_packet_info_t;

//
// Return payload size for SOH or STX.
// Return zero for any other control character.
//
size_t xmodem_packet_data_length(uint8_t type);

//
// Build an XMODEM-CRC packet.
//
// data_length must be 128 or 1024.
// No padding is performed.
//
// Input data and output packet buffers
// must not overlap.
//
// packet_length must not overlap either buffer.
//
// On error, packet and packet_length
// remain unchanged.
//
xmodem_packet_result_t xmodem_packet_build(
    uint8_t *packet,
    size_t packet_capacity,
    uint8_t packet_no,
    const uint8_t *data,
    size_t data_length,
    size_t *packet_length);

//
// Validate an XMODEM-CRC packet.
//
// packet_length must be the exact packet size.
// Packet sequence checking is not performed.
//
// info must not overlap the packet buffer.
//
// On error, info remains unchanged.
// The packet buffer is never modified.
//
xmodem_packet_result_t xmodem_packet_validate(
    const uint8_t *packet,
    size_t packet_length,
    xmodem_packet_info_t *info);

//
// Packet number arithmetic.
//
static inline uint8_t xmodem_packet_next_no(
    uint8_t no)
{
    return (uint8_t)(no + 1u);
}

static inline uint8_t xmodem_packet_prev_no(
    uint8_t no)
{
    return (uint8_t)(no - 1u);
}

#endif // XMODEM_PACKET_H
