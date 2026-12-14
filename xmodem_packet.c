//
// xmodem_packet.c
//
// XMODEM-CRC packet processing.
//

#include "xmodem_packet.h"

#include <string.h>

#include "crc16.h"

//
// Packet format consistency.
//
_Static_assert(
    XMODEM_SOH_PACKET_SIZE == 133u,
    "Invalid SOH packet size");

_Static_assert(
    XMODEM_STX_PACKET_SIZE == 1029u,
    "Invalid STX packet size");

//
// Return payload size from packet type.
//
size_t xmodem_packet_data_length(uint8_t type)
{
    switch (type) {

    case XMODEM_SOH:
        return XMODEM_SOH_DATA_SIZE;

    case XMODEM_STX:
        return XMODEM_STX_DATA_SIZE;

    default:
        return 0u;
    }
}

//
// Build an XMODEM-CRC packet.
//
xmodem_packet_result_t xmodem_packet_build(
    uint8_t *packet,
    size_t packet_capacity,
    uint8_t packet_no,
    const uint8_t *data,
    size_t data_length,
    size_t *packet_length)
{
    //
    // Validate parameters.
    //
    if (packet == NULL ||
        data == NULL ||
        packet_length == NULL)
        return XMODEM_PACKET_ERR_PARAM;

    //
    // Select packet type.
    //
    uint8_t type;

    switch (data_length) {

    case XMODEM_SOH_DATA_SIZE:
        type = XMODEM_SOH;
        break;

    case XMODEM_STX_DATA_SIZE:
        type = XMODEM_STX;
        break;

    default:
        return XMODEM_PACKET_ERR_LENGTH;
    }

    //
    // Check output capacity.
    //
    size_t length =
        data_length + XMODEM_PACKET_OVERHEAD;

    if (packet_capacity < length)
        return XMODEM_PACKET_ERR_CAPACITY;

    //
    // All parameter checks completed.
    //
    uint16_t crc =
        crc16_compute(data, data_length);

    //
    // Header.
    //
    packet[0] = type;
    packet[1] = packet_no;
    packet[2] = (uint8_t)(packet_no ^ 0xFFu);

    //
    // Payload.
    //
    memcpy(
        &packet[XMODEM_HEADER_SIZE],
        data,
        data_length);

    //
    // CRC: high byte first.
    //
    packet[length - 2u] = (uint8_t)(crc >> 8);
    packet[length - 1u] = (uint8_t)crc;

    //
    // Publish packet length.
    //
    *packet_length = length;

    return XMODEM_PACKET_OK;
}

//
// Validate an XMODEM-CRC packet.
//
xmodem_packet_result_t xmodem_packet_validate(
    const uint8_t *packet,
    size_t packet_length,
    xmodem_packet_info_t *info)
{
    //
    // Validate parameters.
    //
    if (packet == NULL || info == NULL)
        return XMODEM_PACKET_ERR_PARAM;

    //
    // Check minimum length before reading type.
    //
    if (packet_length < 1u)
        return XMODEM_PACKET_ERR_LENGTH;

    //
    // Determine payload size.
    //
    size_t data_length =
        xmodem_packet_data_length(packet[0]);

    if (data_length == 0u)
        return XMODEM_PACKET_ERR_TYPE;

    //
    // Check exact packet length.
    //
    size_t expected_length =
        data_length + XMODEM_PACKET_OVERHEAD;

    if (packet_length != expected_length)
        return XMODEM_PACKET_ERR_LENGTH;

    //
    // Check packet number and complement.
    //
    if ((uint8_t)(packet[1] ^ packet[2]) != 0xFFu)
        return XMODEM_PACKET_ERR_NUMBER;

    //
    // Payload pointer.
    //
    const uint8_t *data =
        &packet[XMODEM_HEADER_SIZE];

    //
    // Extract received CRC.
    //
    uint16_t received_crc = (uint16_t)(
        ((uint32_t)packet[packet_length - 2u] << 8) |
        (uint32_t)packet[packet_length - 1u]);

    //
    // Calculate payload CRC.
    //
    uint16_t calculated_crc =
        crc16_compute(data, data_length);

    if (received_crc != calculated_crc)
        return XMODEM_PACKET_ERR_CRC;

    //
    // All checks completed.
    // Publish validated packet information.
    //
    info->packet_no = packet[1];
    info->data = data;
    info->data_length = data_length;

    return XMODEM_PACKET_OK;
}


