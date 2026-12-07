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
//
// MODE=5: DATA_OUT TX FIFO FULL
//

#if Z80_TEST_8_3_MODE == 5

bool z80_test_data_out_inject(uint8_t port);
void z80_test_data_out_wait(void);

#define Z80_TEST_HOOK_DATA_OUT_INJECT(port)          \
    do {                                            \
        if (!z80_test_data_out_inject(port)) {       \
            TEST_CLR();                             \
            if (z80_reset_requested()) {            \
                return Z80_BUS_EXIT_RESET_REQUEST;  \
            }                                       \
            return Z80_BUS_EXIT_INTERNAL_ERROR;     \
        }                                           \
    } while (0)

#define Z80_TEST_HOOK_DATA_OUT_WAIT()                \
    z80_test_data_out_wait()

#else

#define Z80_TEST_HOOK_DATA_OUT_INJECT(port) ((void)0)
#define Z80_TEST_HOOK_DATA_OUT_WAIT()       ((void)0)

#endif
//
// MODE=6: CYCLE_DETECT RX FIFO EMPTY
//

#if Z80_TEST_8_3_MODE == 6

bool z80_test_cycle_detect_inject(uint8_t port);
void z80_test_cycle_detect_wait(void);

#define Z80_TEST_HOOK_CYCLE_DETECT_INJECT(port)      \
    do {                                           \
        if (!z80_test_cycle_detect_inject(port)) {  \
            TEST_CLR();                            \
            if (z80_reset_requested()) {           \
                return Z80_BUS_EXIT_RESET_REQUEST; \
            }                                      \
            return Z80_BUS_EXIT_INTERNAL_ERROR;    \
        }                                          \
    } while (0)

#define Z80_TEST_HOOK_CYCLE_DETECT_WAIT()            \
    z80_test_cycle_detect_wait()

#else

#define Z80_TEST_HOOK_CYCLE_DETECT_INJECT(port) ((void)0)
#define Z80_TEST_HOOK_CYCLE_DETECT_WAIT()       ((void)0)

#endif
//
// MODE=7: WAITGEN TX FIFO FULL
//

#if Z80_TEST_8_3_MODE == 7

bool z80_test_waitgen_inject(uint8_t port);
void z80_test_waitgen_wait(void);

#define Z80_TEST_HOOK_WAITGEN_INJECT(port)           \
    do {                                            \
        if (!z80_test_waitgen_inject(port)) {        \
            TEST_CLR();                             \
            if (z80_reset_requested()) {            \
                return Z80_BUS_EXIT_RESET_REQUEST;  \
            }                                       \
            return Z80_BUS_EXIT_INTERNAL_ERROR;     \
        }                                           \
    } while (0)

#define Z80_TEST_HOOK_WAITGEN_WAIT()                 \
    z80_test_waitgen_wait()

#else

#define Z80_TEST_HOOK_WAITGEN_INJECT(port) ((void)0)
#define Z80_TEST_HOOK_WAITGEN_WAIT()       ((void)0)

#endif
//
// MODE=8: INVALID1 bus cycle injection
//

#if Z80_TEST_8_3_MODE == 8

void z80_test_invalid1(uint32_t *pins);

#define Z80_TEST_HOOK_INVALID1(pins) \
    z80_test_invalid1(&(pins))

#else

#define Z80_TEST_HOOK_INVALID1(pins) ((void)0)

#endif
//
// MODE=9: INVALID0 bus cycle injection
//

#if Z80_TEST_8_3_MODE == 9

bool z80_test_invalid0(uint8_t port, uint32_t *pins);

#define Z80_TEST_HOOK_INVALID0(port, pins)       \
    do {                                        \
        if (z80_test_invalid0((port), &(pins))) { \
            goto dispatch_cycle;                \
        }                                       \
    } while (0)

#define Z80_TEST_DISPATCH_LABEL() dispatch_cycle:

#else

#define Z80_TEST_HOOK_INVALID0(port, pins) ((void)0)

#define Z80_TEST_DISPATCH_LABEL()

#endif

#endif // Z80_TEST_H
