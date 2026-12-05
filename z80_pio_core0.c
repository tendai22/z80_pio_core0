//
// z80_pio_core0.c: main function
//
#include <inttypes.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "pico/multicore.h"
#include "pico/stdlib.h"

#include "hardware/clocks.h"
#include "hardware/pio.h"
#include "hardware/sync.h"

#include "z80_clk.h"
#include "z80_rp2350a.pio.h"
#include "z80_test_code.h"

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
// Z80 execution state
//

typedef enum {
    Z80_STATE_STOPPED = 0,
    Z80_STATE_STARTING,
    Z80_STATE_RUNNING,
    Z80_STATE_STOPPING,
    Z80_STATE_ERROR
} z80_state_t;

//
// Z80 bus loop exit reason
//

typedef enum {
    Z80_BUS_EXIT_RESET_REQUEST = 0,
    Z80_BUS_EXIT_INVALID_CYCLE,
    Z80_BUS_EXIT_INTERNAL_ERROR
} z80_bus_exit_t;

//
// Z80 error code
//

typedef enum {
    Z80_ERR_NONE = 0,
    Z80_ERR_INVALID_CYCLE,
    Z80_ERR_CLOCK_START,
    Z80_ERR_BUS_NOT_IDLE,
    Z80_ERR_WAIT_NOT_HIGH,
    Z80_ERR_INTERNAL
} z80_error_t;

//
// Core0 -> Core1
//

static atomic_bool z80_reset_request = false;
static atomic_bool z80_restart_request = false;

//
// Core1 -> Core0
//

static atomic_uint z80_state = Z80_STATE_STARTING;
static atomic_uint z80_error_code = Z80_ERR_NONE;
static atomic_uint z80_error_gpio = 0u;

//
// Core1: Check RESET request.
//

static inline bool z80_reset_requested(void) {
    return atomic_load_explicit(&z80_reset_request, memory_order_relaxed);
}

//
// Core1: Check restart request.
//

static inline bool z80_restart_requested(void) {
    return atomic_load_explicit(&z80_restart_request, memory_order_acquire);
}
//
// Core1: Publish execution state.
//

static inline void z80_set_state(z80_state_t state) {
    atomic_store_explicit(&z80_state, (unsigned int)state, memory_order_release);
}

//
// Core0: Get execution state.
//

static inline z80_state_t z80_get_state(void) {
    return (z80_state_t)atomic_load_explicit(&z80_state, memory_order_acquire);
}

//
// Z80 main memory
// Reserved for STEP 4 and later.
//

_Alignas(2) uint8_t mem[65536];

//
// I/O registers for bus access test
//

uint8_t io_test[256];

#define Z80_TEST_WRITE_ADDRESS 0x4000u
#define Z80_TEST_WRITE_DATA 0x55u

//
// Memory write result:
//
// bit 31    : Valid
// bit 23-8  : Address
// bit 7-0   : Data
//

#define Z80_WRITE_RESULT_VALID 0x80000000u

static _Atomic uint32_t z80_write_result = 0u;

static void z80_mem_init(void) {
    memset(mem, 0x00, sizeof(mem));
    z80_test_code();
}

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
// PIO program offsets
//

static uint off_pindirs;
static uint off_data_out;
static uint off_cycle_detect;
static uint off_waitgen;

static bool pio_initialized = false;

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
// Initial GPIO configuration
//

static void z80_gpio_init(void) {

    //
    // RESET# assert
    //

    gpio_init(PIN_RESET);
    gpio_put(PIN_RESET, 0);
    gpio_set_dir(PIN_RESET, GPIO_OUT);

    //
    // CLK: Low
    //

    gpio_init(Z80_CLK_PIN);
    gpio_put(Z80_CLK_PIN, 0);
    gpio_set_dir(Z80_CLK_PIN, GPIO_OUT);

    //
    // WAIT# idle = High
    //

    gpio_init(PIN_WAIT);
    gpio_put(PIN_WAIT, 1);
    gpio_set_dir(PIN_WAIT, GPIO_OUT);

    //
    // Address, data and control bus
    //

    for (uint pin = 0; pin <= PIN_WR; pin++) {
        gpio_init(pin);
        gpio_set_dir(pin, GPIO_IN);
        gpio_disable_pulls(pin);
    }

    //
    // Control signal pull-ups
    //

    gpio_pull_up(PIN_IORQ);
    gpio_pull_up(PIN_RD);
    gpio_pull_up(PIN_WR);

    //
    // Restore normal RD input.
    // No STEP 2 input override.
    //

    gpio_set_inover(PIN_RD, GPIO_OVERRIDE_NORMAL);

#if Z80_USE_TEST_PIN
    gpio_put(PIN_TEST, 0);
    gpio_set_dir(PIN_TEST, GPIO_OUT);
#endif
}

//
// PIO reset
//
// Preconditions:
//   Z80 RESET asserted.
//   Z80 CLK stopped.
//   No concurrent PIO access.
//

void z80_pio_reset(void) {

    PIO p0 = pio0;
    PIO p1 = pio1;

    if (!pio_initialized) {
        panic("PIO not initialized");
    }

    //
    // Data bus: temporarily return to SIO input.
    //

    for (uint pin = PIN_D0; pin < PIN_D0 + 8u; pin++) {
        gpio_set_dir(pin, GPIO_IN);
        gpio_set_function(pin, GPIO_FUNC_SIO);
    }

    //
    // WAIT# idle = High
    //

    gpio_put(PIN_WAIT, 1);
    gpio_set_dir(PIN_WAIT, GPIO_OUT);
    gpio_set_function(PIN_WAIT, GPIO_FUNC_SIO);

    //
    // Stop all state machines.
    //

    pio_set_sm_mask_enabled(p0, PIO0_SM_MASK, false);
    pio_set_sm_mask_enabled(p1, PIO1_SM_MASK, false);

    //
    // PIO0 SM0 / SM1
    // Data bus direction control
    //

    for (uint sm = SM_DIR_LOW; sm <= SM_DIR_HIGH; sm++) {

        uint pin = PIN_D0 + sm * 4u;

        pio_sm_config c =
            set_pindirs_program_get_default_config(off_pindirs);

        sm_config_set_in_pins(&c, PIN_RD);
        sm_config_set_in_pin_count(&c, 1);
        sm_config_set_sideset_pins(&c, pin);
        sm_config_set_clkdiv(&c, 1.0f);

        //
        // Initial PC = 1: Hi-Z
        //

        pio_sm_init(p0, sm, off_pindirs + 1u, &c);

        pio_sm_set_consecutive_pindirs(
            p0, sm, pin, 4, false);
    }

    //
    // PIO0 SM2
    // Data output
    //

    {
        pio_sm_config c =
            data_out_program_get_default_config(off_data_out);

        sm_config_set_out_pins(&c, PIN_D0, 8);
        sm_config_set_out_shift(&c, true, true, 8);
        sm_config_set_clkdiv(&c, 1.0f);

        pio_sm_init(p0, SM_DATA_OUT, off_data_out, &c);

        //
        // Initial output latch = 0x00
        //

        pio_sm_set_pins_with_mask(
            p0, SM_DATA_OUT, 0u, Z80_DATA_MASK);
    }

    //
    // PIO1 SM0
    // I/O cycle detection
    //

    {
        pio_sm_config c =
            cycle_detect_program_get_default_config(
                off_cycle_detect);

        sm_config_set_in_pins(&c, PIN_IORQ);
        sm_config_set_in_pin_count(&c, 1);
        sm_config_set_in_shift(&c, false, true, 1);
        sm_config_set_clkdiv(&c, 1.0f);

        pio_sm_init(
            p1, SM_CYCLE_DETECT, off_cycle_detect, &c);
    }

    //
    // PIO1 SM1
    // WAIT generation
    //

    {
        pio_sm_config c =
            waitgen_program_get_default_config(off_waitgen);

        sm_config_set_in_pins(&c, PIN_IORQ);
        sm_config_set_in_pin_count(&c, 1);
        sm_config_set_set_pins(&c, PIN_WAIT, 1);
        sm_config_set_clkdiv(&c, 1.0f);

        pio_sm_init(p1, SM_WAITGEN, off_waitgen, &c);

        pio_sm_exec(
            p1, SM_WAITGEN,
            pio_encode_set(pio_pins, 1));

        pio_sm_set_consecutive_pindirs(
            p1, SM_WAITGEN, PIN_WAIT, 1, true);
    }

    //
    // Clear all FIFOs.
    //

    for (uint sm = 0; sm < 3u; sm++) {
        pio_sm_clear_fifos(p0, sm);
    }

    for (uint sm = 0; sm < 2u; sm++) {
        pio_sm_clear_fifos(p1, sm);
    }

    //
    // GPIO function select
    //

    for (uint pin = PIN_D0; pin < PIN_D0 + 8u; pin++) {
        pio_gpio_init(p0, pin);
    }

    pio_gpio_init(p1, PIN_WAIT);

    //
    // Synchronous SM start
    //

    pio_enable_sm_mask_in_sync(p0, PIO0_SM_MASK);
    pio_enable_sm_mask_in_sync(p1, PIO1_SM_MASK);
}

//
// PIO initialization
//

void z80_pio_init(void) {

    PIO p0 = pio0;
    PIO p1 = pio1;

    if (pio_initialized) {
        panic("PIO already initialized");
    }

    //
    // Claim state machines.
    //

    pio_sm_claim(p0, SM_DIR_LOW);
    pio_sm_claim(p0, SM_DIR_HIGH);
    pio_sm_claim(p0, SM_DATA_OUT);

    pio_sm_claim(p1, SM_CYCLE_DETECT);
    pio_sm_claim(p1, SM_WAITGEN);

    //
    // Load PIO programs.
    //
    off_pindirs = pio_add_program(p0, &set_pindirs_program);
    off_data_out = pio_add_program(p0, &data_out_program);
    off_cycle_detect = pio_add_program(p1, &cycle_detect_program);
    off_waitgen = pio_add_program(p1, &waitgen_program);
    //
    // set_pindirs requires origin 0.
    //

    if (off_pindirs != 0u) {
        panic("Invalid set_pindirs offset");
    }

    pio_initialized = true;

    z80_pio_reset();

    printf("PIO0 set_pindirs : %u\n", off_pindirs);
    printf("PIO0 data_out    : %u\n", off_data_out);
    printf("PIO1 cycle_detect: %u\n", off_cycle_detect);
    printf("PIO1 waitgen     : %u\n", off_waitgen);
    printf("PIO initialized\n");
}

//
// Z80 bus access helpers
//

static inline uint32_t z80_get_cycle(uint32_t pins) {
    return (pins >> PIN_IORQ) & 7u;
}

static inline uint16_t z80_get_address(uint32_t pins) {
    return (uint16_t)(pins & Z80_ADDRESS_MASK);
}

static inline uint8_t z80_get_io_address(uint32_t pins) {
    return (uint8_t)pins;
}

static inline uint8_t z80_io_read(uint8_t port) {
    return io_test[port];
}

static inline void z80_io_write(uint8_t port, uint8_t data) {
    io_test[port] = data;
}

static inline void z80_data_out(uint8_t data) {
    pio_sm_put_blocking(
        pio0, SM_DATA_OUT, (uint32_t)data);
}

//
// I/O cycle notification
//

static inline void z80_io_cycle_ack(void) {
    (void)pio_sm_get_blocking(pio1, SM_CYCLE_DETECT);
}

//
// Release WAIT#
//

static inline void z80_wait_release(void) {
    pio_sm_put_blocking(pio1, SM_WAITGEN, 0u);
}
//
// STEP 4-3: Z80 memory read/write test
//

static z80_bus_exit_t __time_critical_func(z80_bus_loop)(void) {
    while (true) {
        if (z80_reset_requested()) {
            return Z80_BUS_EXIT_RESET_REQUEST;
        }
        uint32_t pins = gpio_get_all();
        switch (z80_get_cycle(pins)) {
        //
        // Memory read
        //
        case Z80_CYCLE_MEM_READ: {
            TEST_SET();
            uint16_t address = z80_get_address(pins);
            uint8_t data = mem[address];
            z80_data_out(data);
            //
            // Wait until RD# is negated.
            //
            while (!(gpio_get_all() & (1u << PIN_RD))) {
                if (z80_reset_requested()) {
                    return Z80_BUS_EXIT_RESET_REQUEST;
                }
                TOGGLE();
                tight_loop_contents();
            }
            TEST_CLR();
            break;
        }

            //
            // Memory write
            //

        case Z80_CYCLE_MEM_WRITE: {
            TEST_SET();
            uint16_t address = z80_get_address(pins);
            uint32_t write_pins = pins;
            //
            // Capture the last GPIO snapshot
            // while WR# is asserted.
            //
            while (true) {
                pins = gpio_get_all();
                if (pins & (1u << PIN_WR)) {
                    break;
                }
                write_pins = pins;
            }
            //
            // Extract write data.
            //
            uint8_t data = (uint8_t)(write_pins >> PIN_D0);
            //
            // Write to Z80 main memory.
            //
            mem[address] = data;
            //
            // Publish memory write result to Core0.
            //
            uint32_t result = Z80_WRITE_RESULT_VALID | ((uint32_t)address << 8) | (uint32_t)mem[address];
            atomic_store_explicit(&z80_write_result, result, memory_order_relaxed);
            TEST_CLR();
            break;
        }
            //
            // I/O write with WAIT
            //

        case Z80_CYCLE_IO_WRITE: {
            TEST_SET();
            uint8_t port = z80_get_io_address(pins);
            //
            // Consume I/O cycle notification.
            //
            z80_io_cycle_ack();
            //
            // Confirm WAIT# assertion.
            //
            while (gpio_get(PIN_WAIT)) {
                tight_loop_contents();
            }
            //
            // Allow write data to settle.
            // Temporary delay for initial testing.
            //
            busy_wait_us_32(1u);
            //
            // Capture write data while WR# is asserted.
            //
            uint32_t write_pins = gpio_get_all();
            uint8_t data = (uint8_t)(write_pins >> PIN_D0);
            //
            // Execute I/O service.
            //
            z80_io_write(port, data);
            //
            // Release WAIT#.
            //
            z80_wait_release();
            //
            // Wait until WR# is negated.
            //
            while (!(gpio_get_all() & (1u << PIN_WR))) {
                TOGGLE();
                tight_loop_contents();
            }
            TEST_SET();
            //
            // Wait until IORQ# is negated.
            //
            while (!(gpio_get_all() & (1u << PIN_IORQ))) {
                TOGGLE();
                tight_loop_contents();
            }
            TEST_CLR();
            break;
        }
            //
            // I/O read with WAIT
            //

        case Z80_CYCLE_IO_READ: {
            TEST_SET();
            uint8_t port = z80_get_io_address(pins);
            //
            // Consume I/O cycle notification.
            //
            z80_io_cycle_ack();
            //
            // Confirm WAIT# assertion.
            //
            while (gpio_get(PIN_WAIT)) {
                tight_loop_contents();
            }
            //
            // Execute I/O service.
            //
            uint8_t data = z80_io_read(port);
            //
            // Supply read data to Z80.
            //
            z80_data_out(data);
            //
            // Temporary delay to ensure data output
            // before releasing WAIT#.
            //
            busy_wait_us_32(1u);
            //
            // Release WAIT#.
            //
            z80_wait_release();
            //
            // Wait until RD# is negated.
            //
            while (!(gpio_get_all() & (1u << PIN_RD))) {
                TOGGLE();
                tight_loop_contents();
            }
            TEST_SET();
            //
            // Wait until IORQ# is negated.
            //
            while (!(gpio_get_all() & (1u << PIN_IORQ))) {
                tight_loop_contents();
            }
            TEST_CLR();
            break;
        }
        //
        // Idle
        //
        case Z80_CYCLE_IDLE:
        case Z80_CYCLE_IO_PENDING:
            break;
        //
        // Unexpected bus cycle
        //
        default:
            atomic_store_explicit(&z80_error_gpio, pins, memory_order_relaxed);
            return Z80_BUS_EXIT_INVALID_CYCLE;
        }
    }
}

//
// Stop Z80 execution safely.
//
// Called by Core1 only.
// Z80 clock is running on entry.
//
// Return:
//   true  : Safe stop completed.
//   false : Safe stop could not be confirmed.
//

static bool
__time_critical_func(z80_stop_sequence)(
    z80_bus_exit_t reason) {
    z80_set_state(Z80_STATE_STOPPING);

    //
    // Assert RESET before releasing WAIT#.
    //

    gpio_put(PIN_RESET, 0);

    TEST_CLR();

    //
    // Keep CLK running while RESET is asserted.
    //

    busy_wait_us_32(Z80_RESET_HOLD_US);

    //
    // Stop Z80 clock.
    //

    if (!z80_clk_stop()) {

        atomic_store_explicit(
            &z80_error_code,
            Z80_ERR_INTERNAL,
            memory_order_relaxed);

        return false;
    }

    //
    // RESET asserted.
    // CLK stopped.
    //
    // Reinitialize all PIO state machines.
    //

    z80_pio_reset();

    //
    // Confirm inactive bus control signals.
    //

    uint32_t pins = gpio_get_all();

    if (z80_get_cycle(pins) != Z80_CYCLE_IDLE) {

        atomic_store_explicit(
            &z80_error_gpio,
            pins,
            memory_order_relaxed);

        atomic_store_explicit(
            &z80_error_code,
            Z80_ERR_BUS_NOT_IDLE,
            memory_order_relaxed);

        return false;
    }

    //
    // Confirm WAIT# is inactive.
    //

    if (!gpio_get(PIN_WAIT)) {

        atomic_store_explicit(
            &z80_error_gpio,
            gpio_get_all(),
            memory_order_relaxed);

        atomic_store_explicit(
            &z80_error_code,
            Z80_ERR_WAIT_NOT_HIGH,
            memory_order_relaxed);

        return false;
    }

    //
    // Publish final state.
    //

    switch (reason) {

    case Z80_BUS_EXIT_RESET_REQUEST:

        z80_set_state(Z80_STATE_STOPPED);
        break;

    case Z80_BUS_EXIT_INVALID_CYCLE:

        atomic_store_explicit(
            &z80_error_code,
            Z80_ERR_INVALID_CYCLE,
            memory_order_relaxed);

        z80_set_state(Z80_STATE_ERROR);
        break;

    default:

        atomic_store_explicit(
            &z80_error_code,
            Z80_ERR_INTERNAL,
            memory_order_relaxed);

        z80_set_state(Z80_STATE_ERROR);
        break;
    }

    return true;
}

//
// Start Z80 clock and prepare for execution.
//
// Called by Core1 only.
//
// Preconditions:
//   RESET asserted.
//   CLK stopped.
//   PIO initialized.
//
// RESET remains asserted on return.
//

static bool
__time_critical_func(z80_start_sequence)(void)
{
    z80_set_state(Z80_STATE_STARTING);

    atomic_store_explicit(
        &z80_error_code,
        Z80_ERR_NONE,
        memory_order_relaxed);

    atomic_store_explicit(
        &z80_error_gpio,
        0u,
        memory_order_relaxed);

    gpio_put(PIN_RESET, 0);

    TEST_CLR();

    //
    // Ensure initial data output is NOP.
    //

    z80_data_out(0x00u);

    busy_wait_us_32(10u);

    //
    // Start CLK with RESET asserted.
    //

    uint32_t freq =
        z80_clk_start(Z80_INITIAL_CLK_HZ);

    if (freq == 0u) {

        atomic_store_explicit(
            &z80_error_code,
            Z80_ERR_CLOCK_START,
            memory_order_relaxed);

        return false;
    }

    //
    // Hold RESET for sufficient clock cycles.
    //

    busy_wait_us_32(Z80_RESET_HOLD_US);

    //
    // Confirm inactive bus control signals.
    //

    uint32_t pins = gpio_get_all();

    if (z80_get_cycle(pins) != Z80_CYCLE_IDLE) {

        atomic_store_explicit(
            &z80_error_gpio,
            pins,
            memory_order_relaxed);

        atomic_store_explicit(
            &z80_error_code,
            Z80_ERR_BUS_NOT_IDLE,
            memory_order_relaxed);

        return false;
    }

    //
    // Confirm WAIT# is inactive.
    //

    if (!gpio_get(PIN_WAIT)) {

        atomic_store_explicit(
            &z80_error_gpio,
            gpio_get_all(),
            memory_order_relaxed);

        atomic_store_explicit(
            &z80_error_code,
            Z80_ERR_WAIT_NOT_HIGH,
            memory_order_relaxed);

        return false;
    }

    return true;
}

//
// Core1 entry
//

__attribute__((noinline))
void __time_critical_func(z80_core1_entry)(void)
{
    //
    // Core1 takes over RESET control.
    //

    gpio_put(PIN_RESET, 0);

    TEST_CLR();

    //
    // Initialize clock generator.
    // Performed only once.
    //

    z80_clk_init();

    while (true) {

        //
        // Common startup sequence.
        //

        if (!z80_start_sequence()) {

            //
            // Startup failed.
            // Keep RESET asserted and attempt CLK stop.
            //

            gpio_put(PIN_RESET, 0);

            z80_set_state(Z80_STATE_STOPPING);

            (void)z80_clk_stop();

            //
            // Test 8-2:
            // Startup failure recovery is not yet supported.
            // Core0 detects the response timeout.
            //

            while (true) {
                tight_loop_contents();
            }
        }

        //
        // Disable Core1 interrupts.
        //

        uint32_t irq_state =
            save_and_disable_interrupts();

        //
        // Release Z80 RESET#.
        //

        gpio_put(PIN_RESET, 1);

        z80_set_state(Z80_STATE_RUNNING);

        //
        // Z80 execution starts.
        //

        z80_bus_exit_t reason = z80_bus_loop();

        //
        // Stop Z80 safely.
        //

        bool stopped = z80_stop_sequence(reason);

        //
        // Restore Core1 interrupts.
        //

        restore_interrupts(irq_state);

        //
        // Check stop result.
        //

        if (!stopped) {

            while (true) {
                tight_loop_contents();
            }
        }

        //
        // Test 8-2:
        // Only normal stop/restart is supported.
        //

        if (reason != Z80_BUS_EXIT_RESET_REQUEST) {

            while (true) {
                tight_loop_contents();
            }
        }

        //
        // Wait for restart request.
        //
        // Core0 clears RESET request before
        // issuing restart request.
        //

        while (true) {

            if (z80_restart_requested() &&
                !z80_reset_requested()) {

                break;
            }

            tight_loop_contents();
        }

        //
        // Return to the common startup sequence.
        //
    }
}

//
// Core0 functions
//

//
// Core0: Request Z80 stop.
//
// Return:
//   true  : Z80 safely stopped.
//   false : Timeout or unexpected state.
//

static bool z80_request_stop(void) {

    z80_state_t state = z80_get_state();

    if (state == Z80_STATE_STOPPED) {
        return true;
    }

    if (state != Z80_STATE_RUNNING) {
        return false;
    }

    //
    // Issue RESET request.
    //

    atomic_store_explicit(
        &z80_reset_request,
        true,
        memory_order_release);

    uint32_t start_us = time_us_32();

    while (true) {

        state = z80_get_state();

        if (state == Z80_STATE_STOPPED) {

            atomic_store_explicit(
                &z80_reset_request,
                false,
                memory_order_release);

            return true;
        }

        if (state == Z80_STATE_ERROR) {
            return false;
        }

        if ((uint32_t)(time_us_32() - start_us) >= Z80_STOP_TIMEOUT_US) {

            //
            // Keep RESET request asserted.
            //

            return false;
        }

        tight_loop_contents();
    }
}

//
// Core0: Request Z80 restart.
//
// Return:
//   true  : Z80 is running.
//   false : Timeout or unexpected state.
//

static bool z80_request_restart(void)
{
    //
    // Restart is permitted only from STOPPED.
    //

    if (z80_get_state() != Z80_STATE_STOPPED) {
        return false;
    }

    //
    // RESET request must have been cleared.
    //

    if (atomic_load_explicit(
            &z80_reset_request,
            memory_order_relaxed)) {

        return false;
    }

    //
    // Issue restart request.
    //

    atomic_store_explicit(
        &z80_restart_request,
        true,
        memory_order_release);

    uint32_t start_us = time_us_32();

    while (true) {

        z80_state_t state = z80_get_state();

        if (state == Z80_STATE_RUNNING) {

            //
            // Restart completed.
            //

            atomic_store_explicit(
                &z80_restart_request,
                false,
                memory_order_release);

            return true;
        }

        if (state == Z80_STATE_ERROR) {

            atomic_store_explicit(
                &z80_restart_request,
                false,
                memory_order_release);

            return false;
        }

        if ((uint32_t)(time_us_32() - start_us)
                >= Z80_RESTART_TIMEOUT_US) {

            //
            // Cancel restart request and request RESET.
            // No further restart is attempted.
            //

            atomic_store_explicit(
                &z80_restart_request,
                false,
                memory_order_release);

            atomic_store_explicit(
                &z80_reset_request,
                true,
                memory_order_release);

            return false;
        }

        tight_loop_contents();
    }
}

//
// Core0 main
//

int main(void)
{
    z80_gpio_init();

    stdio_init_all();

    //
    // Wait for CDC connection.
    //

    sleep_ms(1000);

    printf("\n------ rp2350 start ------\n");

    z80_pio_init();

    z80_mem_init();

    multicore_launch_core1(z80_core1_entry);

    //
    // Wait for initial startup.
    //

    uint32_t start_us = time_us_32();

    while (z80_get_state() != Z80_STATE_RUNNING) {

        if (z80_get_state() == Z80_STATE_ERROR ||
            (uint32_t)(time_us_32() - start_us)
                >= Z80_RESTART_TIMEOUT_US) {

            printf("Test 8-2: STARTUP FAIL\n");
            goto fail;
        }

        tight_loop_contents();
    }

    printf("Test 8-2: Initial RUNNING\n");

    //
    // First execution period.
    //

    sleep_ms(500);

    //
    // First stop.
    //

    printf("Test 8-2: RESET request #1\n");

    start_us = time_us_32();

    if (!z80_request_stop()) {

        printf("Test 8-2: STOP #1 FAIL\n");
        goto fail;
    }

    printf("Stop #1 elapsed: %" PRIu32 " us\n",
           (uint32_t)(time_us_32() - start_us));

    printf("Test 8-2: STOPPED #1\n");

    //
    // Keep Z80 stopped for 500 ms.
    //

    sleep_ms(500);

    //
    // Restart Z80.
    //

    printf("Test 8-2: Restart request\n");

    start_us = time_us_32();

    if (!z80_request_restart()) {

        printf("Test 8-2: RESTART FAIL\n");
        goto fail;
    }

    printf("Restart elapsed: %" PRIu32 " us\n",
           (uint32_t)(time_us_32() - start_us));

    printf("Test 8-2: Restarted RUNNING\n");

    //
    // Second execution period.
    //

    sleep_ms(500);

    //
    // Final stop.
    //

    printf("Test 8-2: RESET request #2\n");

    start_us = time_us_32();

    if (!z80_request_stop()) {

        printf("Test 8-2: STOP #2 FAIL\n");
        goto fail;
    }

    printf("Stop #2 elapsed: %" PRIu32 " us\n",
           (uint32_t)(time_us_32() - start_us));

    printf("Test 8-2: STOPPED #2\n");

    //
    // Check final state.
    //

    uint32_t pins = gpio_get_all();

    printf("GPIO: %08" PRIX32 "\n", pins);

    printf("RESET#: %u\n",
           (unsigned int)gpio_get(PIN_RESET));

    printf("WAIT# : %u\n",
           (unsigned int)gpio_get(PIN_WAIT));

    printf("State : %u\n",
           (unsigned int)z80_get_state());

    printf("Error : %u\n",
           atomic_load_explicit(
               &z80_error_code,
               memory_order_relaxed));

    if (z80_get_state() != Z80_STATE_STOPPED ||
        gpio_get(PIN_RESET) ||
        !gpio_get(PIN_WAIT) ||
        gpio_get(Z80_CLK_PIN) ||
        z80_get_cycle(pins) != Z80_CYCLE_IDLE ||
        atomic_load_explicit(
            &z80_error_code,
            memory_order_relaxed) != Z80_ERR_NONE) {

        goto fail;
    }

    printf("Test 8-2: PASS\n");

    while (true) {
        tight_loop_contents();
    }

fail:

    atomic_store_explicit(
        &z80_restart_request,
        false,
        memory_order_release);

    atomic_store_explicit(
        &z80_reset_request,
        true,
        memory_order_release);

    printf("Test 8-2: FAIL\n");

    printf("State : %u\n",
           (unsigned int)z80_get_state());

    printf("Error : %u\n",
           atomic_load_explicit(
               &z80_error_code,
               memory_order_relaxed));

    while (true) {
        tight_loop_contents();
    }
}
