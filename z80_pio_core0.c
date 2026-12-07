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
#include "z80_pio_internal.h"
#include "z80_test_code.h"
#include "z80_test.h"

#define STRICT_ABORT 1

#if Z80_TEST_8_3_MODE >= 5 && Z80_TEST_8_3_MODE <= 7
#if !defined(STRICT_ABORT)
#error "FIFO abort tests require STRICT_ABORT"
#endif
#endif


//
// Core0 -> Core1
//

atomic_bool z80_reset_request = false;
atomic_bool z80_restart_request = false;

//
// Core1 -> Core0
//

atomic_uint z80_state = Z80_STATE_STARTING;
atomic_uint z80_error_code = Z80_ERR_NONE;
atomic_uint z80_error_gpio = 0u;

#if Z80_TEST_8_3_MODE != 0
//
// Core0 -> Core1
//
atomic_bool test_access_armed = true;

//
// Core1 -> Core0
//
atomic_bool test_access_reached = false;
#endif
#if Z80_TEST_8_3_MODE == 5

//
// Core1 only:
// TX FIFO fault injection completed.
//

static bool test_data_out_fault_injected = false;

#endif
#if Z80_TEST_8_3_MODE == 6

//
// Core1 only:
// RX FIFO fault injection completed.
//

static bool test_cycle_detect_fault_injected = false;

#endif
#if Z80_TEST_8_3_MODE == 7

//
// Core1 only:
// WAITGEN TX FIFO fault injection completed.
//

static bool test_waitgen_fault_injected = false;

#endif
#if Z80_TEST_8_3_MODE == 8 || Z80_TEST_8_3_MODE == 9

//
// Test 8-7-1:
// Original GPIO snapshot before fault injection.
//

uint32_t test_invalid_original_gpio = 0u;

#endif




//
// Core1: Publish execution state.
//

static inline void z80_set_state(z80_state_t state) {
    atomic_store_explicit(&z80_state, (unsigned int)state, memory_order_release);
}


#if Z80_TEST_8_3_MODE != 0

static inline bool test_access_is_armed(void) {
    return atomic_load_explicit(
        &test_access_armed,
        memory_order_acquire);
}

//
// Core1: Suspend memory access processing
// until RESET is requested.
//
// TEST pin remains High during this wait.
//

static void
__time_critical_func(test_access_wait_reset)(void) {
    TEST_SET();

    atomic_store_explicit(
        &test_access_reached,
        true,
        memory_order_release);

    while (!z80_reset_requested()) {
        tight_loop_contents();
    }

    TEST_CLR();
}

#endif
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

_Atomic uint32_t z80_write_result = 0u;

void z80_mem_init(void) {
    memset(mem, 0x00, sizeof(mem));
    z80_test_code();
}

//
// PIO program offsets
//

static uint off_pindirs;
static uint off_data_out;
static uint off_cycle_detect;
uint off_waitgen;

static bool pio_initialized = false;

//
// Initial GPIO configuration
//

void z80_gpio_init(void) {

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
// Stop PIO state machines and isolate the Z80 bus.
//
// Preconditions:
//   Z80 RESET asserted.
//   Called by Core1 only.
//
// WAIT# retains its current level.
// DATA bus becomes Hi-Z.
// FIFO contents are preserved.
//

static void z80_pio_stop(void) {

    //
    // Disconnect data bus from PIO.
    // Prepare SIO input direction before switching.
    //

    gpio_set_dir_in_masked(Z80_DATA_MASK);

    for (uint pin = PIN_D0; pin < PIN_D0 + 8u; pin++) {
        gpio_set_function(pin, GPIO_FUNC_SIO);
    }

    //
    // Transfer the current WAIT# level to SIO.
    //

    bool wait_level = gpio_get(PIN_WAIT);

    gpio_put(PIN_WAIT, wait_level);
    gpio_set_dir(PIN_WAIT, GPIO_OUT);
    gpio_set_function(PIN_WAIT, GPIO_FUNC_SIO);

    //
    // Stop all Z80-related state machines.
    //

    pio_set_sm_mask_enabled(pio0, PIO0_SM_MASK, false);
    pio_set_sm_mask_enabled(pio1, PIO1_SM_MASK, false);
}

//
// PIO reset and start.
//
// Preconditions:
//   Z80 RESET asserted.
//   Z80 CLK running.
//   Z80 bus control signals inactive.
//   No concurrent PIO access.
//   All Z80-related SMs stopped.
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

    // z80_pio_reset();

    printf("PIO0 set_pindirs : %u\n", off_pindirs);
    printf("PIO0 data_out    : %u\n", off_data_out);
    printf("PIO1 cycle_detect: %u\n", off_cycle_detect);
    printf("PIO1 waitgen     : %u\n", off_waitgen);
    printf("PIO initialized\n");
}

//
// Z80 bus access helpers
//




static inline uint8_t z80_io_read(uint8_t port) {
    return io_test[port];
}

static inline void z80_io_write(uint8_t port, uint8_t data) {
    io_test[port] = data;
}

#if Z80_TEST_8_3_MODE == 5

//
// Test 8-6-2:
// Stop SM_DATA_OUT and fill its TX FIFO.
//
// Called by Core1 only.
//
// Preconditions:
//   Z80 is held in an I/O READ cycle by WAIT#.
//

static bool test_data_out_fifo_full(void) {
    //
    // Stop SM_DATA_OUT only.
    //
    pio_sm_set_enabled(pio0, SM_DATA_OUT, false);
    //
    // Fill TX FIFO with dummy data.
    //
    // Maximum FIFO depth is 8 words.
    //
    for (uint i = 0; i < 8u; i++) {
        if (z80_reset_requested()) {
            return false;
        }
        if (pio_sm_is_tx_fifo_full(pio0, SM_DATA_OUT)) {
            break;
        }
        pio_sm_put(pio0, SM_DATA_OUT, 0x00u);
    }

    //
    // Confirm TX FIFO FULL.
    //

    if (!pio_sm_is_tx_fifo_full(pio0, SM_DATA_OUT)) {
        return false;
    }
    test_data_out_fault_injected = true;
    return true;
}

#endif

#if Z80_TEST_8_3_MODE == 6

// static bool test_cycle_detect_fault_injected = false;

static bool test_cycle_detect_fifo_empty(void) {

    //
    // Stop SM_CYCLE_DETECT only.
    //

    pio_sm_set_enabled(pio1, SM_CYCLE_DETECT, false);

    //
    // Drain RX FIFO.
    //

    for (uint i = 0; i < 8u; i++) {

        if (z80_reset_requested()) {
            return false;
        }

        if (pio_sm_is_rx_fifo_empty(
                pio1, SM_CYCLE_DETECT)) {
            break;
        }

        (void)pio_sm_get(pio1, SM_CYCLE_DETECT);
    }

    //
    // Confirm RX FIFO EMPTY.
    //

    if (!pio_sm_is_rx_fifo_empty(
            pio1, SM_CYCLE_DETECT)) {
        return false;
    }

    test_cycle_detect_fault_injected = true;

    return true;
}

#endif
#if Z80_TEST_8_3_MODE == 7

//
// Test 8-6-4:
// Stop SM_WAITGEN and fill its TX FIFO.
//
// Called by Core1 only.
//
// Preconditions:
//   Z80 is held in an I/O READ cycle by WAIT#.
//   Read data has already been supplied.
//   SM_WAITGEN is stalled at pull block.
//

static bool test_waitgen_fifo_full(void) {

    if (z80_reset_requested()) {
        return false;
    }

    //
    // Confirm WAIT# assertion.
    //

    if (gpio_get(PIN_WAIT)) {
        return false;
    }

    //
    // Confirm WAITGEN is waiting for a release token.
    //

    if (pio_sm_get_pc(pio1, SM_WAITGEN) !=
        off_waitgen + 3u) {

        return false;
    }

    if (!pio_sm_is_tx_fifo_empty(
            pio1, SM_WAITGEN)) {

        return false;
    }

    //
    // Stop SM_WAITGEN only.
    //

    pio_sm_set_enabled(
        pio1, SM_WAITGEN, false);

    //
    // Fill TX FIFO with dummy data.
    //
    // Maximum FIFO depth is 8 words.
    //

    for (uint i = 0; i < 8u; i++) {

        if (z80_reset_requested()) {
            return false;
        }

        if (pio_sm_is_tx_fifo_full(
                pio1, SM_WAITGEN)) {
            break;
        }

        pio_sm_put(
            pio1, SM_WAITGEN, 0x00u);
    }

    //
    // Confirm TX FIFO FULL.
    //

    if (!pio_sm_is_tx_fifo_full(
            pio1, SM_WAITGEN)) {

        return false;
    }

    //
    // Confirm WAIT# is still asserted.
    //

    if (gpio_get(PIN_WAIT)) {
        return false;
    }

    test_waitgen_fault_injected = true;

    return true;
}

#endif

#if !defined(STRICT_ABORT)
static inline void z80_data_out(uint8_t data) {
    pio_sm_put_blocking(pio0, SM_DATA_OUT, (uint32_t)data);
}
#else
static inline bool z80_data_out(uint8_t data) {

    while (pio_sm_is_tx_fifo_full(pio0, SM_DATA_OUT)) {

#if Z80_TEST_8_3_MODE == 5
        //
        // Test 8-6-2:
        // Notify Core0 that the actual FIFO wait
        // loop has been reached.
        //
        if (test_data_out_fault_injected) {
            test_data_out_fault_injected = false;
            TEST_SET();
            atomic_store_explicit(
                &test_access_reached,
                true,
                memory_order_release);
        }
#endif

        if (z80_reset_requested()) {
            return false;
        }
        tight_loop_contents();
    }
    if (z80_reset_requested()) {
        return false;
    }
    pio_sm_put(pio0, SM_DATA_OUT, (uint32_t)data);
    return true;
}

#endif

//
// I/O cycle notification
//

#if !defined(STRICT_ABORT)
static inline void z80_io_cycle_ack(void) {
    (void)pio_sm_get_blocking(pio1, SM_CYCLE_DETECT);
}
#else
static inline bool z80_io_cycle_ack(void) {
    while (pio_sm_is_rx_fifo_empty(pio1, SM_CYCLE_DETECT)) {
#if Z80_TEST_8_3_MODE == 6

        if (test_cycle_detect_fault_injected) {

            test_cycle_detect_fault_injected = false;

            TEST_SET();

            atomic_store_explicit(
                &test_access_reached,
                true,
                memory_order_release);
        }

#endif
        if (z80_reset_requested()) {
            return false;
        }

        tight_loop_contents();
    }

    if (z80_reset_requested()) {
        return false;
    }

    (void)pio_sm_get(pio1, SM_CYCLE_DETECT);
    return true;
}
#endif

//
// Release WAIT#
//

#if !defined(STRICT_ABORT)
static inline void z80_wait_release(void) {
    pio_sm_put_blocking(pio1, SM_WAITGEN, 0u);
}
#else
static inline bool z80_wait_release(void) {
    while (pio_sm_is_tx_fifo_full(pio1, SM_WAITGEN)) {
#if Z80_TEST_8_3_MODE == 7

        //
        // Test 8-6-4:
        // Notify Core0 that the actual FIFO wait
        // loop has been reached.
        //

        if (test_waitgen_fault_injected) {

            test_waitgen_fault_injected = false;

            TEST_SET();

            atomic_store_explicit(
                &test_access_reached,
                true,
                memory_order_release);
        }

#endif
        if (z80_reset_requested()) {
            return false;
        }

        tight_loop_contents();
    }

    if (z80_reset_requested()) {
        return false;
    }

    pio_sm_put(pio1, SM_WAITGEN, 0u);
    return true;
}
#endif
//
// STEP 4-3: Z80 memory read/write test
//

static z80_bus_exit_t __time_critical_func(z80_bus_loop)(void) {
    while (true) {
        if (z80_reset_requested()) {
            return Z80_BUS_EXIT_RESET_REQUEST;
        }
        uint32_t pins = gpio_get_all();
#if Z80_TEST_8_3_MODE == 8

        //
        // Test 8-7-1:
        // Inject INVALID1 during a memory read.
        //

        if (z80_get_cycle(pins) == Z80_CYCLE_MEM_READ &&
            z80_get_address(pins) == TEST_8_3_READ_ADDR &&
            test_access_is_armed()) {

            //
            // Save the original GPIO snapshot.
            //

            test_invalid_original_gpio = pins;

            //
            // MEM_READ (5) -> INVALID1 (1).
            //
            // Force WR# Low in the software snapshot only.
            //

            pins &= ~(1u << PIN_WR);

            TEST_SET();
        }

#endif
#if Z80_TEST_8_3_MODE == 9
    dispatch_cycle:
#endif
        switch (z80_get_cycle(pins)) {
        //
        // Memory read
        //
        case Z80_CYCLE_MEM_READ: {
            TEST_SET();
            uint16_t address = z80_get_address(pins);
            uint8_t data = mem[address];
#if defined(STRICT_ABORT)
            if (!z80_data_out(data)) {
                TEST_CLR();
                return Z80_BUS_EXIT_RESET_REQUEST;
            }
#else
            z80_data_out(data);
#endif
#if Z80_TEST_8_3_MODE == 1

            //
            // Test hook: abort READ processing
            // after supplying read data.
            //
            if (address == TEST_8_3_READ_ADDR &&
                test_access_is_armed()) {

                test_access_wait_reset();

                return Z80_BUS_EXIT_RESET_REQUEST;
            }

#endif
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

#if Z80_TEST_8_3_MODE == 2

            //
            // Test hook: suspend an uncommitted write.
            //
            if (address == TEST_8_3_WRITE_ADDR &&
                test_access_is_armed()) {

                test_access_wait_reset();

                return Z80_BUS_EXIT_RESET_REQUEST;
            }

#endif

            //
            // Capture the last GPIO snapshot
            // while WR# is asserted.
            //
            while (true) {

                pins = gpio_get_all();

                if (pins & (1u << PIN_WR)) {
                    break;
                }

                //
                // Abort an uncommitted write on RESET request.
                //
                if (z80_reset_requested()) {
                    TEST_CLR();
                    return Z80_BUS_EXIT_RESET_REQUEST;
                }

                TOGGLE();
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
            uint32_t result =
                Z80_WRITE_RESULT_VALID |
                ((uint32_t)address << 8) |
                (uint32_t)mem[address];

            atomic_store_explicit(
                &z80_write_result,
                result,
                memory_order_relaxed);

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
#if defined(STRICT_ABORT)
            if (!z80_io_cycle_ack()) {
                TEST_CLR();
                return Z80_BUS_EXIT_RESET_REQUEST;
            }
#else
            z80_io_cycle_ack();
#endif
            //
            // Confirm WAIT# assertion.
            //
            while (gpio_get(PIN_WAIT)) {
                if (z80_reset_requested()) {
                    TEST_CLR();
                    return Z80_BUS_EXIT_RESET_REQUEST;
                }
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
#if Z80_TEST_8_3_MODE == 3

            //
            // Test 8-4:
            // Suspend I/O WRITE before committing data.
            //
            // WAIT# remains asserted.
            //

            if (port == TEST_8_4_WRITE_PORT &&
                test_access_is_armed()) {

                test_access_wait_reset();

                //
                // Do NOT execute I/O service.
                // Do NOT release WAIT#.
                //

                return Z80_BUS_EXIT_RESET_REQUEST;
            }

#endif
            //
            // Abort uncommitted I/O WRITE.
            //
            if (z80_reset_requested()) {
                TEST_CLR();
                return Z80_BUS_EXIT_RESET_REQUEST;
            }

            //
            // Execute I/O service.
            //
            z80_io_write(port, data);
            //
            // Release WAIT#.
            //
#if defined(STRICT_ABORT)
            if (!z80_wait_release()) {
                TEST_CLR();
                return Z80_BUS_EXIT_RESET_REQUEST;
            }
#else
            z80_wait_release();
#endif
            //
            // Wait until WR# is negated.
            //
            while (!(gpio_get_all() & (1u << PIN_WR))) {
                if (z80_reset_requested()) {
                    TEST_CLR();
                    return Z80_BUS_EXIT_RESET_REQUEST;
                }
                TOGGLE();
                tight_loop_contents();
            }
            TEST_SET();
            //
            // Wait until IORQ# is negated.
            //
            while (!(gpio_get_all() & (1u << PIN_IORQ))) {
                if (z80_reset_requested()) {
                    TEST_CLR();
                    return Z80_BUS_EXIT_RESET_REQUEST;
                }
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
#if Z80_TEST_8_3_MODE == 6

            if (port == TEST_8_5_READ_PORT &&
                test_access_is_armed()) {

                if (!test_cycle_detect_fifo_empty()) {

                    TEST_CLR();

                    if (z80_reset_requested()) {
                        return Z80_BUS_EXIT_RESET_REQUEST;
                    }

                    return Z80_BUS_EXIT_INTERNAL_ERROR;
                }
            }

#endif
#if defined(STRICT_ABORT)
            if (!z80_io_cycle_ack()) {
                TEST_CLR();
                return Z80_BUS_EXIT_RESET_REQUEST;
            }
#else
            z80_io_cycle_ack();
#endif

            //
            // Confirm WAIT# assertion.
            //

            while (gpio_get(PIN_WAIT)) {

                if (z80_reset_requested()) {
                    TEST_CLR();
                    return Z80_BUS_EXIT_RESET_REQUEST;
                }

                tight_loop_contents();
            }
#if Z80_TEST_8_3_MODE == 9

            //
            // Test 8-7-2:
            // Inject INVALID0 during an I/O READ
            // with WAIT# asserted.
            //

            if (port == TEST_8_5_READ_PORT &&
                test_access_is_armed()) {

                //
                // Acquire a fresh GPIO snapshot after
                // WAIT# has been asserted.
                //

                uint32_t original_gpio = gpio_get_all();

                //
                // Confirm the fault injection conditions.
                //

                if (z80_get_cycle(original_gpio) ==
                        Z80_CYCLE_IO_READ &&
                    z80_get_io_address(original_gpio) ==
                        TEST_8_5_READ_PORT &&
                    !(original_gpio & (1u << PIN_WAIT))) {

                    //
                    // Save the original GPIO snapshot.
                    //

                    test_invalid_original_gpio = original_gpio;

                    //
                    // IO_READ (4) -> INVALID0 (0).
                    //
                    // Force WR# Low in the software snapshot only.
                    //

                    pins = original_gpio & ~(1u << PIN_WR);

                    //
                    // Redispatch the modified GPIO snapshot.
                    //

                    goto dispatch_cycle;
                }
            }

#endif
            //
            // Abort before executing I/O service.
            //

            if (z80_reset_requested()) {
                TEST_CLR();
                return Z80_BUS_EXIT_RESET_REQUEST;
            }

            //
            // Execute I/O service.
            //

            uint8_t data = z80_io_read(port);
#if Z80_TEST_8_3_MODE == 5
            //
            // Test 8-6-2:
            // Inject TX FIFO FULL before supplying read data.
            //
            if (port == TEST_8_5_READ_PORT && test_access_is_armed()) {
                if (!test_data_out_fifo_full()) {
                    TEST_CLR();
                    if (z80_reset_requested()) {
                        return Z80_BUS_EXIT_RESET_REQUEST;
                    }
                    return Z80_BUS_EXIT_INTERNAL_ERROR;
                }
            }
#endif

            //
            // Drive Z80 data bus.
            //
#if defined(STRICT_ABORT)
            if (!z80_data_out(data)) {
                TEST_CLR();
                return Z80_BUS_EXIT_RESET_REQUEST;
            }
#else
            z80_data_out(data);
#endif
            //
            // Allow read data to settle.
            // Temporary delay for initial testing.
            //

            busy_wait_us_32(1u);

#if Z80_TEST_8_3_MODE == 4

            //
            // Test 8-5:
            // Suspend I/O READ after driving data bus,
            // but before releasing WAIT#.
            //

            if (port == TEST_8_5_READ_PORT &&
                test_access_is_armed()) {

                test_access_wait_reset();

                //
                // Do NOT release WAIT#.
                // Common stop processing will make
                // the data bus Hi-Z.
                //

                TEST_CLR();

                return Z80_BUS_EXIT_RESET_REQUEST;
            }

#endif

            //
            // Abort before releasing WAIT#.
            //

            if (z80_reset_requested()) {
                TEST_CLR();
                return Z80_BUS_EXIT_RESET_REQUEST;
            }
#if Z80_TEST_8_3_MODE == 7

            //
            // Test 8-6-4:
            // Inject TX FIFO FULL before releasing WAIT#.
            //

            if (port == TEST_8_5_READ_PORT &&
                test_access_is_armed()) {

                if (!test_waitgen_fifo_full()) {

                    TEST_CLR();

                    if (z80_reset_requested()) {
                        return Z80_BUS_EXIT_RESET_REQUEST;
                    }

                    return Z80_BUS_EXIT_INTERNAL_ERROR;
                }
            }

#endif

            //
            // Release WAIT#.
            //

#if defined(STRICT_ABORT)

            if (!z80_wait_release()) {
                TEST_CLR();
                return Z80_BUS_EXIT_RESET_REQUEST;
            }

#else

            z80_wait_release();

#endif
            //
            // Wait until RD# is negated.
            //

            while (!(gpio_get_all() & (1u << PIN_RD))) {

                if (z80_reset_requested()) {
                    TEST_CLR();
                    return Z80_BUS_EXIT_RESET_REQUEST;
                }

                TOGGLE();
                tight_loop_contents();
            }

            TEST_SET();

            //
            // Wait until IORQ# is negated.
            //

            while (!(gpio_get_all() & (1u << PIN_IORQ))) {

                if (z80_reset_requested()) {
                    TEST_CLR();
                    return Z80_BUS_EXIT_RESET_REQUEST;
                }

                TOGGLE();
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
    // Isolate the data bus and stop PIO.
    // Preserve the current WAIT# level.
    //

    z80_pio_stop();

    //
    // Keep CLK running while RESET is asserted.
    //

    busy_wait_us_32(Z80_RESET_HOLD_US);

    //
    // Release WAIT# under SIO control.
    //

    gpio_put(PIN_WAIT, 1);

    //
    // Stop Z80 clock.
    //

    if (!z80_clk_stop()) {

        atomic_store_explicit(
            &z80_error_code,
            Z80_ERR_INTERNAL,
            memory_order_relaxed);

        z80_set_state(Z80_STATE_ERROR);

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

        z80_set_state(Z80_STATE_ERROR);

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
//   PIO programs loaded.
//   All Z80-related SMs stopped.
//   DATA bus is SIO input.
//   WAIT# is SIO output High.
//
// RESET remains asserted on return.
//

static bool
__time_critical_func(z80_start_sequence)(void) {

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
    // Start CLK while PIO remains stopped.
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
    // Recover Z80 internal state by RESET
    // with CLK running.
    //

    busy_wait_us_32(Z80_RESET_HOLD_US);

    //
    // Confirm inactive bus control signals
    // BEFORE enabling PIO.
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
    // Reinitialize and start PIO.
    //

    z80_pio_reset();

    //
    // Ensure initial data output is NOP.
    //
#if defined(STRICT_ABORT)
    if (!z80_data_out(0x00u)) {
        atomic_store_explicit(
            &z80_error_code,
            Z80_ERR_INTERNAL,
            memory_order_relaxed);
        return false;
    }
#else
    z80_data_out(0x00u);
#endif
    busy_wait_us_32(10u);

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
    // Confirm bus remains idle after PIO startup.
    //

    pins = gpio_get_all();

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

    return true;
}

//
// Core1 entry
//

__attribute__((noinline)) void __time_critical_func(z80_core1_entry)(void) {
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
            // Establish safe hardware state.
            //

            gpio_put(PIN_RESET, 0);

            z80_set_state(Z80_STATE_STOPPING);

            z80_pio_stop();

            if (z80_clk_get_freq() != 0u) {

                busy_wait_us_32(Z80_RESET_HOLD_US);

                gpio_put(PIN_WAIT, 1);

                (void)z80_clk_stop();

            } else {

                gpio_put(PIN_WAIT, 1);
            }

            //
            // Preserve startup error information.
            //

            z80_set_state(Z80_STATE_ERROR);

            //
            // Automatic recovery is not supported yet.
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

bool z80_request_stop(void) {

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

bool z80_request_restart(void) {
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

        if ((uint32_t)(time_us_32() - start_us) >= Z80_RESTART_TIMEOUT_US) {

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

int main(void) {
    return z80_test_main();
}
