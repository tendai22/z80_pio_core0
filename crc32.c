//
// crc32.c
//
// CRC32/ISO-HDLC.
//

#include "crc32.h"

#define CRC32_POLY 0xEDB88320u

uint32_t crc32_init(void)
{
    return 0xFFFFFFFFu;
}

uint32_t crc32_update(
    uint32_t crc,
    const void *buffer,
    size_t length)
{
    const uint8_t *p = buffer;

    while (length != 0u) {

        crc ^= *p++;
        --length;

        for (unsigned int bit = 0;
             bit < 8u;
             ++bit) {

            uint32_t mask =
                0u - (crc & 1u);

            crc = (crc >> 1) ^
                  (CRC32_POLY & mask);
        }
    }

    return crc;
}

uint32_t crc32_finish(uint32_t crc)
{
    return crc ^ 0xFFFFFFFFu;
}

uint32_t crc32_compute(
    const void *buffer,
    size_t length)
{
    uint32_t crc = crc32_init();

    crc = crc32_update(
        crc, buffer, length);

    return crc32_finish(crc);
}