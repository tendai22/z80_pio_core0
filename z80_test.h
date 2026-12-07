#ifndef Z80_TEST_H
#define Z80_TEST_H

#include <stdint.h>
#include <stdatomic.h>
#include <stdbool.h>
#include "z80_test_config.h"

int z80_test_main(void);

// Temporary shared hook state; move into z80_test.c in R3-R5.
#if Z80_TEST_8_3_MODE != 0
extern atomic_bool test_access_armed;
extern atomic_bool test_access_reached;
#endif
#if Z80_TEST_8_3_MODE == 8 || Z80_TEST_8_3_MODE == 9
extern uint32_t test_invalid_original_gpio;
#endif
//
// Core1 test hooks: Memory READ
//

#if Z80_TEST_8_3_MODE == 1

bool z80_test_mem_read(uint16_t address);

#define Z80_TEST_HOOK_MEM_READ(address)              \
    do {                                            \
        if (z80_test_mem_read(address)) {            \
            return Z80_BUS_EXIT_RESET_REQUEST;       \
        }                                           \
    } while (0)

#else

#define Z80_TEST_HOOK_MEM_READ(address) ((void)0)

#endif

//
// Core1 test hooks: Memory WRITE
//

#if Z80_TEST_8_3_MODE == 2

bool z80_test_mem_write(uint16_t address);

#define Z80_TEST_HOOK_MEM_WRITE(address)             \
    do {                                            \
        if (z80_test_mem_write(address)) {           \
            return Z80_BUS_EXIT_RESET_REQUEST;       \
        }                                           \
    } while (0)

#else

#define Z80_TEST_HOOK_MEM_WRITE(address) ((void)0)

#endif

//
// Core1 test hooks: I/O WRITE
//

#if Z80_TEST_8_3_MODE == 3

bool z80_test_io_write(uint8_t port);

#define Z80_TEST_HOOK_IO_WRITE(port)                 \
    do {                                            \
        if (z80_test_io_write(port)) {               \
            return Z80_BUS_EXIT_RESET_REQUEST;       \
        }                                           \
    } while (0)

#else

#define Z80_TEST_HOOK_IO_WRITE(port) ((void)0)

#endif

//
// Core1 test hooks: I/O READ
//

#if Z80_TEST_8_3_MODE == 4

bool z80_test_io_read(uint8_t port);

#define Z80_TEST_HOOK_IO_READ(port)                  \
    do {                                            \
        if (z80_test_io_read(port)) {                \
            return Z80_BUS_EXIT_RESET_REQUEST;       \
        }                                           \
    } while (0)

#else

#define Z80_TEST_HOOK_IO_READ(port) ((void)0)

#endif

#endif // Z80_TEST_H
