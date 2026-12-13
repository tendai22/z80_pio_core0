//
// crc16.h
//

#ifndef CRC16_H
#define CRC16_H

#include <stddef.h>
#include <stdint.h>

//
// CRC16/XMODEM.
//
// init -> update (one or more times) -> finish
//
uint16_t crc16_init(void);

uint16_t crc16_update(
    uint16_t crc,
    const void *buffer,
    size_t length);

uint16_t crc16_finish(uint16_t crc);

//
// One-shot calculation.
//
uint16_t crc16_compute(
    const void *buffer,
    size_t length);

#endif // CRC16_H
