//
// raw_protocol.h
//  flash raw(read/write 4k sector) commands on Core1
//

#ifndef RAW_PROTOCOL_H
#define RAW_PROTOCOL_H

#include <stdint.h>

#define RAW_BLOCK_SIZE 4096u

//
// RAW commands.
//
#define RAW_CMD_NONE       0u
#define RAW_CMD_ACQUIRE    1u
#define RAW_CMD_RELEASE    2u
#define RAW_CMD_READ       3u
#define RAW_CMD_WRITE      4u

//
// RAW service error codes.
//
#define RAW_ERR_OK          0u
#define RAW_ERR_COMMAND     1u
#define RAW_ERR_DRIVE       2u
#define RAW_ERR_ALIGNMENT   3u
#define RAW_ERR_LENGTH      4u
#define RAW_ERR_RANGE       5u
#define RAW_ERR_BUSY        6u
#define RAW_ERR_OWNER       7u
#define RAW_ERR_READ        8u
#define RAW_ERR_ERASE       9u
#define RAW_ERR_PROGRAM    10u
#define RAW_ERR_VERIFY     11u
#define RAW_ERR_TIMEOUT    12u
#define RAW_ERR_INTERNAL   13u

//
// Shared control registers.
//
// Core1:
//   command, drive, offset, length
//   trigger = 1
//   result  = 0
//
// Core0:
//   ack
//   error, detail
//   result  = 1
//   trigger = 0
//
typedef struct {
    volatile uint32_t trigger;
    volatile uint32_t ack;
    volatile uint32_t result;
    volatile uint32_t error;

    volatile uint32_t command;
    volatile uint32_t drive;
    volatile uint32_t offset;
    volatile uint32_t length;
    volatile uint32_t detail;
} raw_shared_t;

_Static_assert(sizeof(raw_shared_t) == 36u,
               "Invalid RAW shared structure size");

_Static_assert(_Alignof(raw_shared_t) >= 4u,
               "Invalid RAW shared alignment");

_Static_assert(__atomic_always_lock_free(4, 0),
               "RAW requires lock-free 32-bit atomics");

extern raw_shared_t raw_shared;

extern uint8_t raw_buffer[RAW_BLOCK_SIZE];

//
// Shared flag access.
//
static inline uint32_t raw_flag_load(
    const volatile uint32_t *p)
{
    return __atomic_load_n(p, __ATOMIC_ACQUIRE);
}

static inline void raw_flag_store(
    volatile uint32_t *p,
    uint32_t value)
{
    __atomic_store_n(p, value, __ATOMIC_RELEASE);
}

#endif // RAW_PROTOCOL_H
