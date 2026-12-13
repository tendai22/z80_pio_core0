//
// crc16.c
//
// CRC16/XMODEM.
//

#include "crc16.h"

#define CRC16_POLY 0x1021u

uint16_t crc16_init(void)
{
    return 0x0000u;
}

uint16_t crc16_update(
    uint16_t crc,
    const void *buffer,
    size_t length)
{
    const uint8_t *p = buffer;

    while (length != 0u) {

        crc ^= (uint16_t)((uint32_t)*p++ << 8);
        --length;

        for (unsigned int bit = 0;
             bit < 8u;
             ++bit) {

            if ((crc & 0x8000u) != 0u) {

                crc = (uint16_t)(
                    ((uint32_t)crc << 1) ^
                    CRC16_POLY);

            } else {

                crc = (uint16_t)(
                    (uint32_t)crc << 1);
            }
        }
    }

    return crc;
}

uint16_t crc16_finish(uint16_t crc)
{
    return crc;
}

uint16_t crc16_compute(
    const void *buffer,
    size_t length)
{
    uint16_t crc = crc16_init();

    crc = crc16_update(
        crc, buffer, length);

    return crc16_finish(crc);
}
