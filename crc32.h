//
// crc32.h
//

#ifndef CRC32_H
#define CRC32_H

#include <stddef.h>
#include <stdint.h>

//
// CRC32/ISO-HDLC.
//
// init -> update (one or more times) -> finish
//
uint32_t crc32_init(void);

uint32_t crc32_update(
    uint32_t crc,
    const void *buffer,
    size_t length);

uint32_t crc32_finish(uint32_t crc);

//
// One-shot calculation.
//
uint32_t crc32_compute(
    const void *buffer,
    size_t length);

#endif // CRC32_H