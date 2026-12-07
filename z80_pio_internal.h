#ifndef Z80_PIO_INTERNAL_H
#define Z80_PIO_INTERNAL_H

#include <stdint.h>
#include <stdatomic.h>
#include "z80_test_config.h"
#include "pico/stdlib.h"
#include "z80_pio_core0.h"

//
// Z80 GPIO assignment
//

#define PIN_D0 16u
#define PIN_IORQ 24u
#define PIN_RD 25u
#define PIN_WR 26u
#define PIN_WAIT 27u
#define PIN_RESET 28u

#define Z80_DATA_MASK (0xFFu << PIN_D0)

//
// PIO state machine assignment
//

#define SM_DIR_LOW 0u
#define SM_DIR_HIGH 1u
#define SM_DATA_OUT 2u

#define SM_CYCLE_DETECT 0u
#define SM_WAITGEN 1u

#define PIO0_SM_MASK 0x07u
#define PIO1_SM_MASK 0x03u

//
// Initial development configuration
//

#define Z80_USE_TEST_PIN 1

#if Z80_USE_TEST_PIN

#define PIN_TEST 15u
#define Z80_ADDRESS_MASK 0x7FFFu

#define TOGGLE() gpio_xor_mask(1u << PIN_TEST)
#define TEST_SET() gpio_set_mask(1u << PIN_TEST)
#define TEST_CLR() gpio_clr_mask(1u << PIN_TEST)

#else

#define Z80_ADDRESS_MASK 0xFFFFu

#define TOGGLE() ((void)0)
#define TEST_SET() ((void)0)
#define TEST_CLR() ((void)0)

#endif

//
// Z80 clock configuration
//

#define Z80_INITIAL_CLK_HZ 100000u
#define Z80_RESET_HOLD_US 1000u

#define Z80_STOP_TIMEOUT_US 100000u
#define Z80_RESTART_TIMEOUT_US 100000u

//
// Z80 bus loop exit reason
//

typedef enum {
    Z80_BUS_EXIT_RESET_REQUEST = 0,
    Z80_BUS_EXIT_INVALID_CYCLE,
    Z80_BUS_EXIT_INTERNAL_ERROR
} z80_bus_exit_t;

//
// Z80 bus cycle
//
// bit 0: IORQ#
// bit 1: RD#
// bit 2: WR#
//

#define Z80_CYCLE_INVALID0 0u
#define Z80_CYCLE_INVALID1 1u
#define Z80_CYCLE_IO_WRITE 2u
#define Z80_CYCLE_MEM_WRITE 3u
#define Z80_CYCLE_IO_READ 4u
#define Z80_CYCLE_MEM_READ 5u
#define Z80_CYCLE_IO_PENDING 6u
#define Z80_CYCLE_IDLE 7u

//
// Memory write result:
//
// bit 31    : Valid
// bit 23-8  : Address
// bit 7-0   : Data
//

#define Z80_WRITE_RESULT_VALID 0x80000000u


extern _Alignas(2) uint8_t mem[65536];
extern uint8_t io_test[256];

// Shared control and diagnostic state.
extern atomic_bool z80_reset_request;
extern atomic_bool z80_restart_request;
extern atomic_uint z80_state;
extern atomic_uint z80_error_code;
extern atomic_uint z80_error_gpio;
extern _Atomic uint32_t z80_write_result;
extern uint off_waitgen;

// Internal initialization (Core0 only).
void z80_gpio_init(void);
void z80_mem_init(void);

static inline bool z80_reset_requested(void) {
    return atomic_load_explicit(&z80_reset_request, memory_order_relaxed);
}

static inline bool z80_restart_requested(void) {
    return atomic_load_explicit(&z80_restart_request, memory_order_acquire);
}

static inline z80_state_t z80_get_state(void) {
    return (z80_state_t)atomic_load_explicit(&z80_state, memory_order_acquire);
}

static inline uint32_t z80_get_cycle(uint32_t pins) {
    return (pins >> PIN_IORQ) & 7u;
}

static inline uint16_t z80_get_address(uint32_t pins) {
    return (uint16_t)(pins & Z80_ADDRESS_MASK);
}

static inline uint8_t z80_get_io_address(uint32_t pins) {
    return (uint8_t)pins;
}

#endif // Z80_PIO_INTERNAL_H
