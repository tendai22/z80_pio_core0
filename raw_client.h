//
// raw_client.h
//
// Core1 synchronous RAW Flash client.
//

#ifndef RAW_CLIENT_H
#define RAW_CLIENT_H

#include <stdint.h>

#include "raw_protocol.h"

//
// Acquire exclusive RAW session.
//
uint32_t raw_acquire(uint32_t drive);

//
// Release RAW session.
//
uint32_t raw_release(void);

//
// Read LENGTH bytes into raw_buffer.
//
uint32_t raw_read(uint32_t offset,
                  uint32_t length);

//
// Write LENGTH bytes from raw_buffer.
//
uint32_t raw_write(uint32_t offset,
                   uint32_t length);

//
// Get detail of the last API result.
//
uint32_t raw_get_detail(void);

#endif // RAW_CLIENT_H