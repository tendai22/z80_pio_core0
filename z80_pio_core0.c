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

#define STRICT_ABORT 1

#if Z80_TEST_8_3_MODE >= 5 && Z80_TEST_8_3_MODE <= 7
#if !defined(STRICT_ABORT)
#error "FIFO abort tests require STRICT_ABORT"
#endif
#endif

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

#if Z80_TEST_8_3_MODE == 10
//
// Test 8-8 timing statistics.
//

typedef struct {
    uint32_t min_us;
    uint32_t max_us;
    uint64_t total_us;
    uint32_t count;
} test8_8_stats_t;
#endif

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

#if Z80_TEST_8_3_MODE != 0
//
// Core0 -> Core1
//
static atomic_bool test_access_armed = true;

//
// Core1 -> Core0
//
static atomic_bool test_access_reached = false;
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

static uint32_t test_invalid_original_gpio = 0u;

#endif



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

static bool z80_request_restart(void) {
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

#if Z80_TEST_8_3_MODE != 0

//
// Wait for Core1 to reach the test hook.
//
static bool test_wait_access_reached(void) {
    uint32_t start_us = time_us_32();

    while (!atomic_load_explicit(
        &test_access_reached,
        memory_order_acquire)) {

        if (z80_get_state() == Z80_STATE_ERROR) {
            return false;
        }

        if ((uint32_t)(time_us_32() - start_us) >= TEST_8_3_TIMEOUT_US) {

            return false;
        }

        tight_loop_contents();
    }

    return true;
}

#if Z80_TEST_8_3_MODE == 8 || Z80_TEST_8_3_MODE == 9

//
// Wait for autonomous error stop.
//

static bool test_wait_error(void) {

    uint32_t start_us = time_us_32();

    while (true) {

        if (z80_get_state() == Z80_STATE_ERROR) {
            return true;
        }

        if ((uint32_t)(time_us_32() - start_us) >=
            TEST_8_3_TIMEOUT_US) {

            return false;
        }

        tight_loop_contents();
    }
}

#endif
//
// Check physical safe-stop conditions.
//
// Called by Core0 only.
// Core1 must remain stopped during this check.
//

static bool test_check_safe_stop(void) {

    if (gpio_get(PIN_RESET)) {
        printf("STOPPED check: RESET# error\n");
        return false;
    }

    if (gpio_get(Z80_CLK_PIN) ||
        z80_clk_get_freq() != 0u) {

        printf("STOPPED check: CLK error\n");
        return false;
    }

    //
    // WAIT# must be SIO output High.
    //

    if (!gpio_get(PIN_WAIT) ||
        gpio_get_function(PIN_WAIT) != GPIO_FUNC_SIO ||
        !gpio_get_dir(PIN_WAIT)) {

        printf("STOPPED check: WAIT# error\n");
        return false;
    }

    //
    // DATA bus must be SIO input.
    //

    for (uint pin = PIN_D0;
         pin < PIN_D0 + 8u;
         pin++) {

        if (gpio_get_function(pin) != GPIO_FUNC_SIO ||
            gpio_get_dir(pin)) {

            printf("STOPPED check: D%u error\n",
                   pin - PIN_D0);

            return false;
        }
    }

    //
    // All Z80-related SMs must be disabled.
    //

    if (pio0->ctrl & PIO0_SM_MASK) {
        printf("STOPPED check: PIO0 error\n");
        return false;
    }

    if (pio1->ctrl & PIO1_SM_MASK) {
        printf("STOPPED check: PIO1 error\n");
        return false;
    }

    return true;
}

//
// Check safe stopped state.
//
// Called by Core0 only.
// Core1 must remain stopped during this check.
//

static bool test_check_stopped(void) {

    if (z80_get_state() != Z80_STATE_STOPPED) {
        printf("STOPPED check: state error\n");
        return false;
    }

    if (!test_check_safe_stop()) {
        return false;
    }
    //
    // Confirm normal stop.
    //

    if (atomic_load_explicit(
            &z80_error_code,
            memory_order_relaxed) != Z80_ERR_NONE) {

        printf("STOPPED check: error code\n");
        return false;
    }

    return true;
}

#endif

#if Z80_TEST_8_3_MODE == 8 || Z80_TEST_8_3_MODE == 9

static bool test_check_error_stopped(void) {

    if (z80_get_state() != Z80_STATE_ERROR) {

        printf("ERROR check: state error\n");
        return false;
    }

    if (!test_check_safe_stop()) {
        return false;
    }

    if (atomic_load_explicit(
            &z80_error_code,
            memory_order_relaxed) !=
        Z80_ERR_INVALID_CYCLE) {

        printf("ERROR check: error code\n");
        return false;
    }

    return true;
}

#endif
#if Z80_TEST_8_3_MODE == 8 || \
    Z80_TEST_8_3_MODE == 9

static bool test_check_invalid_cycle(void) {

    uint32_t original_gpio =
        test_invalid_original_gpio;

    uint32_t error_gpio =
        atomic_load_explicit(
            &z80_error_gpio,
            memory_order_relaxed);

    uint32_t original_cycle =
        z80_get_cycle(original_gpio);

    uint32_t error_cycle =
        z80_get_cycle(error_gpio);

    printf("Original GPIO : %08" PRIX32 "\n",
           original_gpio);

    printf("Error GPIO    : %08" PRIX32 "\n",
           error_gpio);

    printf("Original cycle: %u\n",
           (unsigned)original_cycle);

    printf("Error cycle   : %u\n",
           (unsigned)error_cycle);

    printf("GPIO XOR      : %08" PRIX32 "\n",
           original_gpio ^ error_gpio);

    printf("Original WAIT#: %u\n",
           (unsigned)((original_gpio >> PIN_WAIT) & 1u));

    //
    // Common check:
    // Only the WR# bit must have changed.
    //

    if ((original_gpio ^ error_gpio) !=
        (1u << PIN_WR)) {

        return false;
    }

#if Z80_TEST_8_3_MODE == 8

    uint16_t address =
        z80_get_address(error_gpio);

    printf("Error address : %04X\n",
           (unsigned)address);

    if (original_cycle != Z80_CYCLE_MEM_READ ||
        error_cycle != Z80_CYCLE_INVALID1 ||
        address != TEST_8_3_READ_ADDR ||
        !(original_gpio & (1u << PIN_WAIT))) {

        return false;
    }

#elif Z80_TEST_8_3_MODE == 9

    uint8_t port =
        z80_get_io_address(error_gpio);

    printf("Error port    : %02X\n",
           (unsigned)port);

    if (original_cycle != Z80_CYCLE_IO_READ ||
        error_cycle != Z80_CYCLE_INVALID0 ||
        port != TEST_8_5_READ_PORT ||
        (original_gpio & (1u << PIN_WAIT))) {

        return false;
    }

#endif

    return true;
}

#endif
#if Z80_TEST_8_3_MODE == 8 || \
    Z80_TEST_8_3_MODE == 9

static bool test_check_error_retention(void) {

#if Z80_TEST_8_3_MODE == 8

    printf("MEM[4000]: %02X\n",
           (unsigned)mem[0x4000u]);

    printf("MEM[4002]: %02X\n",
           (unsigned)mem[0x4002u]);

    return mem[0x4000u] == 0x55u &&
           mem[0x4002u] == 0xFFu;

#elif Z80_TEST_8_3_MODE == 9

    printf("IO[10]: %02X\n",
           (unsigned)io_test[0x10u]);

    printf("IO[11]: %02X\n",
           (unsigned)io_test[0x11u]);

    printf("MEM[4000]: %02X\n",
           (unsigned)mem[0x4000u]);

    printf("MEM[4001]: %02X\n",
           (unsigned)mem[0x4001u]);

    return io_test[0x10u] == 0x55u &&
           io_test[0x11u] == 0xAAu &&
           mem[0x4000u] == 0xFFu &&
           mem[0x4001u] == 0x55u;

#endif
}

#endif

#if Z80_TEST_8_3_MODE == 10
static void test8_8_stats_add(test8_8_stats_t *stats, uint32_t elapsed_us) {
    if (stats->count == 0u || elapsed_us < stats->min_us) {
        stats->min_us = elapsed_us;
    }
    if (elapsed_us > stats->max_us) {
        stats->max_us = elapsed_us;
    }
    stats->total_us += elapsed_us;
    stats->count++;
}

static void test8_8_stats_print(const char *name, const test8_8_stats_t *stats) {
    if (stats->count == 0u) {
        printf("%-12s: no samples\n", name);
        return;
    }
    uint32_t avg_us = (uint32_t)(stats->total_us / stats->count);
    printf("%-12s: %8" PRIu32
           " %8" PRIu32
           " %8" PRIu32
           " %8" PRIu32 "\n",
           name,
           stats->min_us,
           stats->max_us,
           avg_us,
           stats->count);
}

//
// Wait for initial startup.
//

static bool test8_8_wait_running(void) {

    uint32_t start_us = time_us_32();

    while (true) {

        z80_state_t state = z80_get_state();

        if (state == Z80_STATE_RUNNING) {
            return true;
        }

        if (state == Z80_STATE_ERROR) {
            return false;
        }

        if ((uint32_t)(time_us_32() - start_us) >=
            Z80_RESTART_TIMEOUT_US) {

            return false;
        }

        tight_loop_contents();
    }
}

//
// Wait for the completion marker.
//
// Do not access mem[] or io_test[]
// while Core1 is running.
//

static bool test8_8_wait_completion(void) {

    const uint32_t expected_result =
        Z80_WRITE_RESULT_VALID |
        (0x4003u << 8) |
        0xA5u;

    uint32_t start_us = time_us_32();

    while (true) {

        if (z80_get_state() != Z80_STATE_RUNNING) {

            return false;
        }

        uint32_t result =
            atomic_load_explicit(
                &z80_write_result,
                memory_order_relaxed);

        if (result == expected_result) {

            return true;
        }

        if ((uint32_t)(time_us_32() - start_us) >=
            TEST_8_8_TIMEOUT_US) {

            return false;
        }

        tight_loop_contents();
    }
}

//
// Check state and request flags.
//

static bool test8_8_check_control(
    z80_state_t expected_state) {

    if (z80_get_state() != expected_state) {

        printf("Control check: state error\n");
        return false;
    }

    if (atomic_load_explicit(
            &z80_reset_request,
            memory_order_relaxed)) {

        printf("Control check: RESET request remains\n");
        return false;
    }

    if (atomic_load_explicit(
            &z80_restart_request,
            memory_order_relaxed)) {

        printf("Control check: restart request remains\n");
        return false;
    }

    if (atomic_load_explicit(
            &z80_error_code,
            memory_order_relaxed) != Z80_ERR_NONE) {

        printf("Control check: error code\n");
        return false;
    }

    return true;
}

//
// Check execution results.
// Called only while STOPPED.
//

static bool test8_8_check_result(void) {

    if (mem[0x4000u] != 0x55u ||
        mem[0x4001u] != 0x55u ||
        mem[0x4002u] != 0xAAu ||
        mem[0x4003u] != 0xA5u ||
        io_test[0x10u] != 0x55u ||
        io_test[0x11u] != 0xAAu) {

        printf("Execution result: FAIL\n");

        for (uint i = 0u; i < 4u; i++) {

            printf("MEM[%04X]: %02X\n",
                   0x4000u + i,
                   (unsigned)mem[0x4000u + i]);
        }

        printf("IO[10]: %02X\n",
               (unsigned)io_test[0x10u]);

        printf("IO[11]: %02X\n",
               (unsigned)io_test[0x11u]);

        return false;
    }

    return true;
}

//
// Check retention area.
// Called only while STOPPED.
//

static bool test8_8_check_retention(void) {

    if (mem[0x4100u] != 0x12u ||
        mem[0x4101u] != 0x34u ||
        mem[0x4102u] != 0x56u ||
        mem[0x4103u] != 0x78u ||
        io_test[0x20u] != 0x5Au ||
        io_test[0x21u] != 0xA5u) {

        printf("Retention check: FAIL\n");

        for (uint i = 0u; i < 4u; i++) {

            printf("MEM[%04X]: %02X\n",
                   0x4100u + i,
                   (unsigned)mem[0x4100u + i]);
        }

        printf("IO[20]: %02X\n",
               (unsigned)io_test[0x20u]);

        printf("IO[21]: %02X\n",
               (unsigned)io_test[0x21u]);

        return false;
    }

    return true;
}

//
// Prepare the next execution.
// Called only while STOPPED.
//

static void test8_8_prepare_next(void) {

    //
    // Clear previous execution results.
    //

    mem[0x4000u] = 0xFFu;
    mem[0x4001u] = 0xFFu;
    mem[0x4002u] = 0xFFu;
    mem[0x4003u] = 0xFFu;

    io_test[0x10u] = 0xFFu;
    io_test[0x11u] = 0xFFu;

    //
    // Clear the previous completion notification.
    //

    atomic_store_explicit(
        &z80_write_result,
        0u,
        memory_order_relaxed);
}

//
// Get STOPPED hold time for each cycle.
// cycle starts from zero.
//

static uint32_t test8_8_get_hold_ms(
    uint32_t cycle) {

#if TEST_8_8_SUBTEST == 3

    static const uint32_t hold_ms[] = {
        0u,
        1u,
        10u,
        100u,
        1000u
    };

    return hold_ms[
        cycle % (sizeof(hold_ms) /
                 sizeof(hold_ms[0]))];

#else

    (void)cycle;

    return TEST_8_8_HOLD_MS;

#endif
}

//
// Record FIFO levels while STOPPED.
//

typedef struct {
    uint32_t data_out_tx;
    uint32_t cycle_detect_rx;
    uint32_t waitgen_tx;
} test8_8_fifo_t;

static test8_8_fifo_t test8_8_get_fifo(void) {

    test8_8_fifo_t fifo = {

        .data_out_tx =
            pio_sm_get_tx_fifo_level(
                pio0, SM_DATA_OUT),

        .cycle_detect_rx =
            pio_sm_get_rx_fifo_level(
                pio1, SM_CYCLE_DETECT),

        .waitgen_tx =
            pio_sm_get_tx_fifo_level(
                pio1, SM_WAITGEN)
    };

    return fifo;
}

//
// Print diagnostic information.
//
// Do not inspect mem[] or io_test[]
// unless a safe stopped state is confirmed.
//

static void test8_8_dump_status(void) {

    printf("State           : %u\n",
           (unsigned)z80_get_state());

    printf("RESET request   : %u\n",
           (unsigned)atomic_load_explicit(
               &z80_reset_request,
               memory_order_relaxed));

    printf("Restart request : %u\n",
           (unsigned)atomic_load_explicit(
               &z80_restart_request,
               memory_order_relaxed));

    printf("Error code      : %u\n",
           (unsigned)atomic_load_explicit(
               &z80_error_code,
               memory_order_relaxed));

    printf("Error GPIO      : %08" PRIX32 "\n",
           (uint32_t)atomic_load_explicit(
               &z80_error_gpio,
               memory_order_relaxed));

    printf("Current GPIO    : %08" PRIX32 "\n",
           (uint32_t)gpio_get_all());

    printf("Write result    : %08" PRIX32 "\n",
           (uint32_t)atomic_load_explicit(
               &z80_write_result,
               memory_order_relaxed));

    printf("PIO0 CTRL       : %08" PRIX32 "\n",
           (uint32_t)pio0->ctrl);

    printf("PIO1 CTRL       : %08" PRIX32 "\n",
           (uint32_t)pio1->ctrl);

    test8_8_fifo_t fifo = test8_8_get_fifo();

    printf("DATA_OUT TX     : %u\n",
           (unsigned)fifo.data_out_tx);

    printf("CYCLE_DETECT RX : %u\n",
           (unsigned)fifo.cycle_detect_rx);

    printf("WAITGEN TX      : %u\n",
           (unsigned)fifo.waitgen_tx);
}

//
// Request safe stop after a test failure.
//
// Core0 must not directly manipulate
// RESET, CLK, WAIT or PIO configuration.
//

static bool test8_8_fail_stop(void) {

    atomic_store_explicit(
        &z80_restart_request,
        false,
        memory_order_release);

    z80_state_t state = z80_get_state();

    if (state == Z80_STATE_STOPPED ||
        state == Z80_STATE_ERROR) {

        return test_check_safe_stop();
    }

    atomic_store_explicit(
        &z80_reset_request,
        true,
        memory_order_release);

    uint32_t start_us = time_us_32();

    while (true) {

        state = z80_get_state();

        if (state == Z80_STATE_STOPPED ||
            state == Z80_STATE_ERROR) {

            return test_check_safe_stop();
        }

        if ((uint32_t)(time_us_32() - start_us) >=
            Z80_STOP_TIMEOUT_US) {

            return false;
        }

        tight_loop_contents();
    }
}
#endif  // Z80_TEST_8_3_MODE == 10

//
// Core0 main
//
#if Z80_TEST_8_3_MODE == 0

int main(void) {
    z80_gpio_init();

    stdio_init_all();

    //
    // Wait for CDC connection.
    //
    sleep_ms(1000);

    printf("\n------ rp2350 start ------\n");
    printf("Test 5: Memory read/write test\n");

    z80_pio_init();
    z80_mem_init();

    multicore_launch_core1(z80_core1_entry);

    uint32_t previous_result = 0u;

    while (true) {

        uint32_t result = atomic_load_explicit(
            &z80_write_result,
            memory_order_relaxed);

        if ((result & Z80_WRITE_RESULT_VALID) &&
            (result != previous_result)) {

            previous_result = result;

            uint16_t address = (uint16_t)(result >> 8);
            uint8_t data = (uint8_t)result;

            printf("WRITE: address=%04X data=%02X\n",
                   (unsigned)address,
                   (unsigned)data);

            if (address >= 0x4000u &&
                address <= 0x40FFu &&
                data == (uint8_t)address) {

                printf("Memory write test: PASS\n");

            } else {

                printf("Memory write test: FAIL\n");

                while (true) {
                    tight_loop_contents();
                }
            }
        }

        sleep_ms(10);
    }
}

#elif Z80_TEST_8_3_MODE == 8 || Z80_TEST_8_3_MODE == 9

#if Z80_TEST_8_3_MODE == 8

#define TEST_8_7_NAME "Test 8-7-1"
#define TEST_8_7_ERROR "INVALID1"

#else

#define TEST_8_7_NAME "Test 8-7-2"
#define TEST_8_7_ERROR "INVALID0"

#endif

int main(void) {

    z80_gpio_init();

    stdio_init_all();

    sleep_ms(1000);

    printf("\n------ rp2350 start ------\n");
    printf(TEST_8_7_NAME ": " TEST_8_7_ERROR " safe stop\n");

    printf("Test mode: %u\n", (unsigned)Z80_TEST_8_3_MODE);

    z80_pio_init();
    z80_mem_init();

    //
    // Start Core1.
    //

    multicore_launch_core1(z80_core1_entry);

    //
    // Wait for autonomous error stop.
    // Do not issue a RESET request.
    //

    printf("Waiting for autonomous error stop\n");

    if (!test_wait_error()) {

        printf("ERROR wait: TIMEOUT\n");
        goto fail;
    }

    printf("ERROR state: reached\n");

    //
    // Confirm autonomous stop.
    //

    if (z80_reset_requested() ||
        z80_restart_requested()) {

        printf("Autonomous stop: FAIL\n");
        goto fail;
    }

    printf("Autonomous stop: PASS\n");

    //
    // Confirm physical safe stop.
    //

    if (!test_check_error_stopped()) {

        printf("Error stopped state: FAIL\n");
        goto fail;
    }

    printf("Error stopped state: OK\n");

    //
    // Confirm saved invalid bus cycle.
    //

    if (!test_check_invalid_cycle()) {

        printf(TEST_8_7_ERROR " detection: FAIL\n");
        goto fail;
    }

    printf(TEST_8_7_ERROR " detection: PASS\n");
    //
    // Confirm memory and I/O retention.
    //

    if (!test_check_error_retention()) {

        printf("Retention check: FAIL\n");
        goto fail;
    }

    printf("Retention check: PASS\n");
    //
    // Save error information.
    //

    uint32_t saved_error_gpio =
        atomic_load_explicit(
            &z80_error_gpio,
            memory_order_relaxed);

    //
    // Long ERROR hold test.
    //

    printf("Long ERROR hold test: start\n");

    printf("Hold time: %u ms\n",
           (unsigned)TEST_8_3_STOP_HOLD_MS);

    uint32_t gpio_before = gpio_get_all();

    sleep_ms(TEST_8_3_STOP_HOLD_MS);

    uint32_t gpio_after = gpio_get_all();

    printf("GPIO before hold: %08" PRIX32 "\n",
           gpio_before);

    printf("GPIO after hold : %08" PRIX32 "\n",
           gpio_after);

    printf("PIO0 CTRL: %08" PRIX32 "\n",
           (uint32_t)pio0->ctrl);

    printf("PIO1 CTRL: %08" PRIX32 "\n",
           (uint32_t)pio1->ctrl);

    if (!test_check_error_stopped()) {

        printf("Long ERROR hold test: FAIL\n");
        goto fail;
    }

    if (z80_reset_requested() ||
        z80_restart_requested() ||
        atomic_load_explicit(
            &z80_error_gpio,
            memory_order_relaxed) !=
            saved_error_gpio) {

        printf("Long ERROR hold test: FAIL\n");
        goto fail;
    }

    printf("Long ERROR hold test: PASS\n");

    //
    // Restart must be rejected in ERROR state.
    //

    printf("Restart rejection test: start\n");

    if (z80_request_restart()) {

        printf("Restart rejection test: FAIL\n");
        goto fail;
    }

    //
    // Confirm that the restart request was not
    // published and ERROR state is retained.
    //

    if (z80_restart_requested() ||
        z80_reset_requested() ||
        !test_check_error_stopped()) {

        printf("Restart rejection test: FAIL\n");
        goto fail;
    }

    if (atomic_load_explicit(
            &z80_error_gpio,
            memory_order_relaxed) !=
        saved_error_gpio) {

        printf("Error information retention: FAIL\n");
        goto fail;
    }

    printf("Restart rejection test: PASS\n");
    printf("Error information retention: PASS\n");

    //
    // Final retention check.
    //

    if (!test_check_error_retention()) {

        printf("Final retention check: FAIL\n");
        goto fail;
    }

    printf("Final retention check: PASS\n");

    printf(TEST_8_7_NAME ": PASS\n");

    while (true) {
        tight_loop_contents();
    }

fail:

    //
    // Emergency stop request on test failure only.
    //

    atomic_store_explicit(
        &z80_restart_request,
        false,
        memory_order_release);

    atomic_store_explicit(
        &z80_reset_request,
        true,
        memory_order_release);

    printf(TEST_8_7_NAME ": FAIL\n");

    printf("State: %u\n",
           (unsigned)z80_get_state());

    printf("Error: %u\n",
           (unsigned)atomic_load_explicit(
               &z80_error_code,
               memory_order_relaxed));

    printf("GPIO : %08" PRIX32 "\n",
           gpio_get_all());

    while (true) {
        tight_loop_contents();
    }
}

#elif Z80_TEST_8_3_MODE == 10

int main(void) {

    test8_8_stats_t stop_stats = {0};
    test8_8_stats_t restart_stats = {0};

    uint32_t cycle = 0u;
    uint32_t completed = 0u;

    uint32_t start_us;
    uint32_t stop_elapsed;
    uint32_t restart_elapsed;
    uint32_t hold_ms;

    test8_8_fifo_t fifo;

    const char *phase = "Initialization";

    //
    // Initial setup.
    // Executed only once.
    //

    z80_gpio_init();

    stdio_init_all();

    sleep_ms(1000);

    printf("\n------ rp2350 start ------\n");

    printf(TEST_8_8_NAME
           ": Repeated stop/restart\n");

    printf("Test mode   : %u\n",
           (unsigned)Z80_TEST_8_3_MODE);

    printf("Repeat count: %u\n",
           (unsigned)TEST_8_8_REPEAT);

#if TEST_8_8_SUBTEST == 3

    printf("STOPPED hold: variable\n");

#else

    printf("STOPPED hold: %u ms\n",
           (unsigned)TEST_8_8_HOLD_MS);

#endif

    z80_pio_init();
    z80_mem_init();

    //
    // Disable access fault injection.
    //

    atomic_store_explicit(
        &test_access_armed,
        false,
        memory_order_release);

    //
    // Clear initial completion notification.
    //

    atomic_store_explicit(
        &z80_write_result,
        0u,
        memory_order_relaxed);

    //
    // Launch Core1 only once.
    //

    multicore_launch_core1(z80_core1_entry);

    phase = "Initial startup";

    if (!test8_8_wait_running()) {

        goto fail;
    }

    if (!test8_8_check_control(
            Z80_STATE_RUNNING)) {

        goto fail;
    }

    printf("Initial RUNNING state: OK\n");

    //
    // Repeated stop/restart test.
    //

    for (cycle = 0u;
         cycle < TEST_8_8_REPEAT;
         cycle++) {

        //
        // Wait for Z80 test program completion.
        //

        phase = "Execution completion";

        if (!test8_8_wait_completion()) {

            goto fail;
        }

        //
        // Request stop.
        //

        phase = "Stop request";

        start_us = time_us_32();

        if (!z80_request_stop()) {

            goto fail;
        }

        stop_elapsed =
            (uint32_t)(time_us_32() - start_us);

        test8_8_stats_add(
            &stop_stats,
            stop_elapsed);

        //
        // Verify safe stopped state.
        //

        phase = "Stopped state";

        if (!test_check_stopped()) {

            goto fail;
        }

        if (!test8_8_check_control(
                Z80_STATE_STOPPED)) {

            goto fail;
        }

        //
        // Verify execution result and retention.
        //

        phase = "Execution result";

        if (!test8_8_check_result()) {

            goto fail;
        }

        phase = "Retention";

        if (!test8_8_check_retention()) {

            goto fail;
        }

        //
        // Record FIFO levels.
        //

        fifo = test8_8_get_fifo();

        //
        // Hold STOPPED state.
        //

        hold_ms = test8_8_get_hold_ms(cycle);

        if (hold_ms != 0u) {

            sleep_ms(hold_ms);
        }

        //
        // Check STOPPED state again after hold.
        //

        phase = "STOPPED hold";

        if (!test_check_stopped() ||
            !test8_8_check_control(
                Z80_STATE_STOPPED) ||
            !test8_8_check_result() ||
            !test8_8_check_retention()) {

            goto fail;
        }

        //
        // Prepare next execution while STOPPED.
        //

        test8_8_prepare_next();

        //
        // Request restart.
        //

        phase = "Restart request";

        start_us = time_us_32();

        if (!z80_request_restart()) {

            goto fail;
        }

        restart_elapsed =
            (uint32_t)(time_us_32() - start_us);

        test8_8_stats_add(
            &restart_stats,
            restart_elapsed);

        //
        // Verify RUNNING state and request flags.
        //

        phase = "Restarted state";

        if (!test8_8_check_control(
                Z80_STATE_RUNNING)) {

            goto fail;
        }

        //
        // Confirm that this restart actually
        // executes the Z80 test program.
        //

        phase = "Restart execution";

        if (!test8_8_wait_completion()) {

            goto fail;
        }

        completed++;

        //
        // Progress report.
        //

        if ((completed %
             TEST_8_8_LOG_INTERVAL) == 0u ||
            completed == TEST_8_8_REPEAT) {

            printf("Cycle %4" PRIu32
                   ": stop=%" PRIu32
                   " us, restart=%" PRIu32
                   " us, hold=%" PRIu32
                   " ms, FIFO=%u/%u/%u"
                   " PASS\n",

                   completed,
                   stop_elapsed,
                   restart_elapsed,
                   hold_ms,

                   (unsigned)fifo.data_out_tx,
                   (unsigned)fifo.cycle_detect_rx,
                   (unsigned)fifo.waitgen_tx);
        }
    }

    //
    // Final stop.
    // Verify the execution after the last restart.
    //

    phase = "Final execution";

    if (!test8_8_wait_completion()) {

        goto fail;
    }

    phase = "Final stop";

    start_us = time_us_32();

    if (!z80_request_stop()) {

        goto fail;
    }

    stop_elapsed =
        (uint32_t)(time_us_32() - start_us);

    printf("Final stop elapsed: %" PRIu32
           " us\n", stop_elapsed);

    phase = "Final stopped state";

    if (!test_check_stopped() ||
        !test8_8_check_control(
            Z80_STATE_STOPPED)) {

        goto fail;
    }

    printf("Final stopped state: OK\n");

    phase = "Final execution result";

    if (!test8_8_check_result()) {

        goto fail;
    }

    printf("Final execution result: PASS\n");

    phase = "Final retention";

    if (!test8_8_check_retention()) {

        goto fail;
    }

    printf("Memory retention: PASS\n");
    printf("I/O retention: PASS\n");
    printf("Request flags: OK\n");

    //
    // Print timing statistics.
    //

    printf("\nTiming statistics (us):\n");

    printf("                  MIN"
           "      MAX"
           "      AVG"
           "    COUNT\n");

    test8_8_stats_print(
        "Stop", &stop_stats);

    test8_8_stats_print(
        "Restart", &restart_stats);

    printf("\nCompleted cycles: %" PRIu32
           "/%u\n",

           completed,
           (unsigned)TEST_8_8_REPEAT);

    printf(TEST_8_8_NAME ": PASS\n");

    while (true) {

        tight_loop_contents();
    }

fail:

    printf("\n" TEST_8_8_NAME ": FAIL\n");

    printf("Failed cycle: %" PRIu32 "\n",
           cycle + 1u);

    printf("Completed cycles: %" PRIu32 "\n",
           completed);

    printf("Failed phase: %s\n", phase);

    //
    // Record failure information before
    // issuing an additional RESET request.
    //

    printf("\nFailure status:\n");

    test8_8_dump_status();

    //
    // Attempt safe stop.
    //

    bool safe = test8_8_fail_stop();

    printf("\nFailure safe stop: %s\n",
           safe ? "OK" : "NOT CONFIRMED");

    printf("\nFinal status:\n");

    test8_8_dump_status();

    printf("\nTiming statistics (us):\n");

    test8_8_stats_print(
        "Stop", &stop_stats);

    test8_8_stats_print(
        "Restart", &restart_stats);

    while (true) {

        tight_loop_contents();
    }
}
#else

int main(void) {
    z80_gpio_init();

    stdio_init_all();

    //
    // Wait for CDC connection.
    //
    sleep_ms(1000);

    printf("\n------ rp2350 start ------\n");

    printf("Test 8-3 mode: %u\n",
           (unsigned)Z80_TEST_8_3_MODE);

    z80_pio_init();
    z80_mem_init();

    multicore_launch_core1(z80_core1_entry);

    //
    // Wait for initial startup.
    //
    uint32_t start_us = time_us_32();

    while (z80_get_state() != Z80_STATE_RUNNING) {

        if (z80_get_state() == Z80_STATE_ERROR ||
            (uint32_t)(time_us_32() - start_us) >= Z80_RESTART_TIMEOUT_US) {

            printf("Initial startup: FAIL\n");
            goto fail;
        }

        tight_loop_contents();
    }

    //
    // Wait for the target memory access.
    //
    if (!test_wait_access_reached()) {
        printf("Access hook: TIMEOUT\n");
        goto fail;
    }

    printf("Access hook: reached\n");
#if Z80_TEST_8_3_MODE == 3

    //
    // Keep Z80 in WAIT state for observation.
    //

    printf("I/O WRITE WAIT test: start\n");

    sleep_ms(TEST_8_4_WAIT_MS);

    uint32_t wait_pins = gpio_get_all();

    printf("WAIT# : %u\n",
           (unsigned)((wait_pins >> PIN_WAIT) & 1u));

    printf("IORQ# : %u\n",
           (unsigned)((wait_pins >> PIN_IORQ) & 1u));

    printf("WR#   : %u\n",
           (unsigned)((wait_pins >> PIN_WR) & 1u));

    printf("WAITGEN PC: %u\n",
           (unsigned)pio_sm_get_pc(
               pio1, SM_WAITGEN));

    //
    // Confirm the I/O WRITE cycle is held.
    //

    if (z80_get_state() != Z80_STATE_RUNNING ||
        (wait_pins & (1u << PIN_WAIT)) ||
        (wait_pins & (1u << PIN_IORQ)) ||
        (wait_pins & (1u << PIN_WR))) {

        printf("I/O WRITE WAIT test: FAIL\n");

        goto fail;
    }

    printf("I/O WRITE WAIT test: PASS\n");
#elif Z80_TEST_8_3_MODE == 4

    //
    // Keep Z80 in WAIT state for observation.
    //

    printf("I/O READ WAIT test: start\n");

    sleep_ms(TEST_8_5_WAIT_MS);

    uint32_t wait_pins = gpio_get_all();

    uint8_t read_data =
        (uint8_t)(wait_pins >> PIN_D0);

    uint32_t waitgen_pc =
        pio_sm_get_pc(pio1, SM_WAITGEN);

    printf("WAIT# : %u\n",
           (unsigned)((wait_pins >> PIN_WAIT) & 1u));

    printf("IORQ# : %u\n",
           (unsigned)((wait_pins >> PIN_IORQ) & 1u));

    printf("RD#   : %u\n",
           (unsigned)((wait_pins >> PIN_RD) & 1u));

    printf("WR#   : %u\n",
           (unsigned)((wait_pins >> PIN_WR) & 1u));

    printf("DATA  : %02X\n",
           (unsigned)read_data);

    printf("WAITGEN PC: %u\n",
           (unsigned)waitgen_pc);

    //
    // Confirm the I/O READ cycle is held,
    // and the expected data is driven.
    //

    if (z80_get_state() != Z80_STATE_RUNNING ||
        (wait_pins & (1u << PIN_WAIT)) ||
        (wait_pins & (1u << PIN_IORQ)) ||
        (wait_pins & (1u << PIN_RD)) ||
        !(wait_pins & (1u << PIN_WR)) ||
        read_data != 0xAAu) {

        printf("I/O READ WAIT test: FAIL\n");
        goto fail;
    }

    printf("I/O READ WAIT test: PASS\n");
#elif Z80_TEST_8_3_MODE == 5

    //
    // Test 8-6-2:
    // Confirm actual TX FIFO FULL wait.
    //

    printf("DATA_OUT FIFO FULL test: start\n");

    sleep_ms(TEST_8_5_WAIT_MS);

    uint32_t wait_pins = gpio_get_all();

    bool sm_enabled =
        (pio0->ctrl & (1u << SM_DATA_OUT)) != 0u;

    bool tx_full =
        pio_sm_is_tx_fifo_full(pio0, SM_DATA_OUT);

    uint32_t tx_level =
        pio_sm_get_tx_fifo_level(pio0, SM_DATA_OUT);

    uint32_t waitgen_pc =
        pio_sm_get_pc(pio1, SM_WAITGEN);

    printf("RESET# : %u\n",
           (unsigned)((wait_pins >> PIN_RESET) & 1u));

    printf("WAIT#  : %u\n",
           (unsigned)((wait_pins >> PIN_WAIT) & 1u));

    printf("IORQ#  : %u\n",
           (unsigned)((wait_pins >> PIN_IORQ) & 1u));

    printf("RD#    : %u\n",
           (unsigned)((wait_pins >> PIN_RD) & 1u));

    printf("WR#    : %u\n",
           (unsigned)((wait_pins >> PIN_WR) & 1u));

    printf("DATA_OUT enabled : %u\n",
           (unsigned)sm_enabled);

    printf("DATA_OUT TX FULL : %u\n",
           (unsigned)tx_full);

    printf("DATA_OUT TX level: %u\n",
           (unsigned)tx_level);

    printf("WAITGEN PC: %u\n",
           (unsigned)waitgen_pc);

    if (z80_get_state() != Z80_STATE_RUNNING ||
        !(wait_pins & (1u << PIN_RESET)) ||
        (wait_pins & (1u << PIN_WAIT)) ||
        (wait_pins & (1u << PIN_IORQ)) ||
        (wait_pins & (1u << PIN_RD)) ||
        !(wait_pins & (1u << PIN_WR)) ||
        sm_enabled ||
        !tx_full ||
        tx_level != 4u ||
        waitgen_pc != off_waitgen + 3u) {

        printf("DATA_OUT FIFO FULL test: FAIL\n");
        goto fail;
    }

    printf("DATA_OUT FIFO FULL test: PASS\n");

#elif Z80_TEST_8_3_MODE == 6

    //
    // Test 8-6-3:
    // Confirm actual RX FIFO EMPTY wait.
    //

    printf("CYCLE_DETECT FIFO EMPTY test: start\n");

    sleep_ms(TEST_8_5_WAIT_MS);

    uint32_t wait_pins = gpio_get_all();

    uint32_t pio1_ctrl = pio1->ctrl;

    bool sm_enabled =
        (pio1_ctrl &
         (1u << SM_CYCLE_DETECT)) != 0u;

    bool waitgen_enabled =
        (pio1_ctrl &
         (1u << SM_WAITGEN)) != 0u;

    bool rx_empty =
        pio_sm_is_rx_fifo_empty(
            pio1, SM_CYCLE_DETECT);

    uint32_t rx_level =
        pio_sm_get_rx_fifo_level(
            pio1, SM_CYCLE_DETECT);

    uint32_t waitgen_pc =
        pio_sm_get_pc(pio1, SM_WAITGEN);

    printf("RESET# : %u\n",
           (unsigned)((wait_pins >> PIN_RESET) & 1u));

    printf("WAIT#  : %u\n",
           (unsigned)((wait_pins >> PIN_WAIT) & 1u));

    printf("IORQ#  : %u\n",
           (unsigned)((wait_pins >> PIN_IORQ) & 1u));

    printf("RD#    : %u\n",
           (unsigned)((wait_pins >> PIN_RD) & 1u));

    printf("WR#    : %u\n",
           (unsigned)((wait_pins >> PIN_WR) & 1u));

    printf("CYCLE_DETECT enabled : %u\n",
           (unsigned)sm_enabled);

    printf("CYCLE_DETECT RX EMPTY: %u\n",
           (unsigned)rx_empty);

    printf("CYCLE_DETECT RX level: %u\n",
           (unsigned)rx_level);

    printf("WAITGEN enabled: %u\n",
           (unsigned)waitgen_enabled);

    printf("WAITGEN PC: %u\n",
           (unsigned)waitgen_pc);

    if (z80_get_state() != Z80_STATE_RUNNING ||
        !(wait_pins & (1u << PIN_RESET)) ||
        (wait_pins & (1u << PIN_WAIT)) ||
        (wait_pins & (1u << PIN_IORQ)) ||
        (wait_pins & (1u << PIN_RD)) ||
        !(wait_pins & (1u << PIN_WR)) ||
        sm_enabled ||
        !rx_empty ||
        rx_level != 0u ||
        !waitgen_enabled ||
        waitgen_pc != off_waitgen + 3u) {

        printf("CYCLE_DETECT FIFO EMPTY test: FAIL\n");
        goto fail;
    }

    printf("CYCLE_DETECT FIFO EMPTY test: PASS\n");

#elif Z80_TEST_8_3_MODE == 7

    //
    // Test 8-6-4:
    // Confirm actual WAITGEN TX FIFO FULL wait.
    //

    printf("WAITGEN FIFO FULL test: start\n");

    sleep_ms(TEST_8_5_WAIT_MS);

    uint32_t wait_pins = gpio_get_all();

    uint32_t pio1_ctrl = pio1->ctrl;

    bool cycle_detect_enabled =
        (pio1_ctrl &
         (1u << SM_CYCLE_DETECT)) != 0u;

    bool waitgen_enabled =
        (pio1_ctrl &
         (1u << SM_WAITGEN)) != 0u;

    uint32_t rx_level =
        pio_sm_get_rx_fifo_level(
            pio1, SM_CYCLE_DETECT);

    bool tx_full =
        pio_sm_is_tx_fifo_full(
            pio1, SM_WAITGEN);

    uint32_t tx_level =
        pio_sm_get_tx_fifo_level(
            pio1, SM_WAITGEN);

    uint32_t waitgen_pc =
        pio_sm_get_pc(pio1, SM_WAITGEN);

    uint8_t bus_data =
        (uint8_t)((wait_pins >> PIN_D0) & 0xFFu);

    printf("RESET# : %u\n",
           (unsigned)((wait_pins >> PIN_RESET) & 1u));

    printf("WAIT#  : %u\n",
           (unsigned)((wait_pins >> PIN_WAIT) & 1u));

    printf("IORQ#  : %u\n",
           (unsigned)((wait_pins >> PIN_IORQ) & 1u));

    printf("RD#    : %u\n",
           (unsigned)((wait_pins >> PIN_RD) & 1u));

    printf("WR#    : %u\n",
           (unsigned)((wait_pins >> PIN_WR) & 1u));

    printf("DATA   : %02X\n",
           (unsigned)bus_data);

    printf("CYCLE_DETECT enabled : %u\n",
           (unsigned)cycle_detect_enabled);

    printf("CYCLE_DETECT RX level: %u\n",
           (unsigned)rx_level);

    printf("WAITGEN enabled : %u\n",
           (unsigned)waitgen_enabled);

    printf("WAITGEN TX FULL : %u\n",
           (unsigned)tx_full);

    printf("WAITGEN TX level: %u\n",
           (unsigned)tx_level);

    printf("WAITGEN PC: %u\n",
           (unsigned)waitgen_pc);

    if (z80_get_state() != Z80_STATE_RUNNING ||
        !(wait_pins & (1u << PIN_RESET)) ||
        (wait_pins & (1u << PIN_WAIT)) ||
        (wait_pins & (1u << PIN_IORQ)) ||
        (wait_pins & (1u << PIN_RD)) ||
        !(wait_pins & (1u << PIN_WR)) ||
        bus_data != 0xAAu ||
        !cycle_detect_enabled ||
        rx_level != 0u ||
        waitgen_enabled ||
        !tx_full ||
        tx_level != 4u ||
        waitgen_pc != off_waitgen + 3u) {

        printf("WAITGEN FIFO FULL test: FAIL\n");
        goto fail;
    }

    printf("WAITGEN FIFO FULL test: PASS\n");

#endif
    //
    // Issue RESET immediately.
    //
    start_us = time_us_32();

    if (!z80_request_stop()) {
        printf("Stop #1: FAIL\n");
        goto fail;
    }

    uint32_t stop_elapsed =
        (uint32_t)(time_us_32() - start_us);

    printf("Stop #1 elapsed: %" PRIu32 " us\n",
           stop_elapsed);

    if (!test_check_stopped()) {
        printf("Stopped state: FAIL\n");
        goto fail;
    }

    printf("Stopped state: OK\n");
#if Z80_TEST_8_3_MODE == 5

    //
    // Confirm that the TX FIFO contents
    // are preserved during STOPPED.
    //

    bool stopped_tx_full =
        pio_sm_is_tx_fifo_full(pio0, SM_DATA_OUT);

    uint32_t stopped_tx_level =
        pio_sm_get_tx_fifo_level(pio0, SM_DATA_OUT);

    printf("Stopped TX FULL : %u\n",
           (unsigned)stopped_tx_full);

    printf("Stopped TX level: %u\n",
           (unsigned)stopped_tx_level);

    if (!stopped_tx_full ||
        stopped_tx_level != 4u) {

        printf("FIFO retention: FAIL\n");
        goto fail;
    }

    printf("FIFO retention: PASS\n");

#elif Z80_TEST_8_3_MODE == 6

    //
    // Confirm that RX FIFO remains empty
    // during STOPPED.
    //

    bool stopped_rx_empty =
        pio_sm_is_rx_fifo_empty(
            pio1, SM_CYCLE_DETECT);

    uint32_t stopped_rx_level =
        pio_sm_get_rx_fifo_level(
            pio1, SM_CYCLE_DETECT);

    printf("Stopped RX EMPTY: %u\n",
           (unsigned)stopped_rx_empty);

    printf("Stopped RX level: %u\n",
           (unsigned)stopped_rx_level);

    if (!stopped_rx_empty ||
        stopped_rx_level != 0u) {

        printf("FIFO retention: FAIL\n");
        goto fail;
    }

    printf("FIFO retention: PASS\n");

#elif Z80_TEST_8_3_MODE == 7

    //
    // Confirm that WAITGEN TX FIFO contents
    // are preserved during STOPPED.
    //

    bool stopped_tx_full =
        pio_sm_is_tx_fifo_full(
            pio1, SM_WAITGEN);

    uint32_t stopped_tx_level =
        pio_sm_get_tx_fifo_level(
            pio1, SM_WAITGEN);

    printf("Stopped TX FULL : %u\n",
           (unsigned)stopped_tx_full);

    printf("Stopped TX level: %u\n",
           (unsigned)stopped_tx_level);

    if (!stopped_tx_full ||
        stopped_tx_level != 4u) {

        printf("FIFO retention: FAIL\n");
        goto fail;
    }

    printf("FIFO retention: PASS\n");

#endif
    //
    // Inspect memory only while Z80 is stopped.
    //

#if Z80_TEST_8_3_MODE == 1

    printf("MEM[4000]: %02X\n",
           (unsigned)mem[0x4000u]);

    printf("MEM[4002]: %02X\n",
           (unsigned)mem[0x4002u]);

    if (mem[0x4000u] != 0x55u ||
        mem[0x4002u] != 0xFFu) {

        printf("READ abort: FAIL\n");
        goto fail;
    }

    printf("READ abort: PASS\n");

#elif Z80_TEST_8_3_MODE == 2

    printf("MEM[4000]: %02X\n",
           (unsigned)mem[0x4000u]);

    printf("MEM[4001]: %02X\n",
           (unsigned)mem[0x4001u]);

    uint32_t result = atomic_load_explicit(
        &z80_write_result,
        memory_order_relaxed);

    printf("Write result: %08" PRIX32 "\n",
           result);

    if (mem[0x4000u] != 0x55u ||
        mem[0x4001u] != 0xFFu ||
        result != (Z80_WRITE_RESULT_VALID |
                   (0x4000u << 8) |
                   0x55u)) {

        printf("WRITE abort: FAIL\n");
        goto fail;
    }

    printf("WRITE abort: PASS\n");

    //
    // Replace only the program area.
    //
    memcpy(mem,
           test8_3_verify_program,
           sizeof(test8_3_verify_program));

#elif Z80_TEST_8_3_MODE == 3

    printf("IO[10]: %02X\n",
           (unsigned)io_test[0x10u]);

    printf("IO[11]: %02X\n",
           (unsigned)io_test[0x11u]);

    printf("MEM[4000]: %02X\n",
           (unsigned)mem[0x4000u]);

    if (io_test[0x10u] != 0x55u ||
        io_test[0x11u] != 0xFFu ||
        mem[0x4000u] != 0xFFu) {

        printf("I/O WRITE abort: FAIL\n");
        goto fail;
    }

    printf("I/O WRITE abort: PASS\n");
#elif Z80_TEST_8_3_MODE == 4 || Z80_TEST_8_3_MODE == 5 || \
    Z80_TEST_8_3_MODE == 6 || Z80_TEST_8_3_MODE == 7

    printf("IO[10]: %02X\n",
           (unsigned)io_test[0x10u]);

    printf("IO[11]: %02X\n",
           (unsigned)io_test[0x11u]);

    printf("MEM[4000]: %02X\n",
           (unsigned)mem[0x4000u]);

    printf("MEM[4001]: %02X\n",
           (unsigned)mem[0x4001u]);

    //
    // Confirm that the first I/O READ completed,
    // but the second I/O READ did not reach
    // the subsequent memory write.
    //

    if (io_test[0x10u] != 0x55u ||
        io_test[0x11u] != 0xAAu ||
        mem[0x4000u] != 0xFFu ||
        mem[0x4001u] != 0x55u) {

        printf("I/O READ abort: FAIL\n");
        goto fail;
    }

    printf("I/O READ abort: PASS\n");
#endif

    //
    // Initialize verification result.
    //
#if Z80_TEST_8_3_MODE == 1 || Z80_TEST_8_3_MODE == 2
    mem[0x4002u] = 0x00u;
#endif

    //
    // Disable the test hook before restart.
    //
    atomic_store_explicit(
        &test_access_armed,
        false,
        memory_order_release);

    //
    // Keep Z80 stopped for waveform observation.
    //
    // sleep_ms(500);
    //
    // Test 8-3-3a:
    // Long-duration STOPPED state.
    //

    printf("Long STOPPED test: start\n");

    printf("Hold time: %u ms\n",
           (unsigned)TEST_8_3_STOP_HOLD_MS);

    printf("GPIO before hold: %08" PRIX32 "\n",
           (uint32_t)gpio_get_all());

    sleep_ms(TEST_8_3_STOP_HOLD_MS);

    printf("GPIO after hold : %08" PRIX32 "\n",
           (uint32_t)gpio_get_all());

    if (!test_check_stopped()) {

        printf("Long STOPPED test: FAIL\n");
        goto fail;
    }

    printf("WAIT#     : %u\n",
           (unsigned)gpio_get(PIN_WAIT));

    printf("IORQ#     : %u\n",
           (unsigned)gpio_get(PIN_IORQ));

    printf("RD#       : %u\n",
           (unsigned)gpio_get(PIN_RD));

    printf("WR#       : %u\n",
           (unsigned)gpio_get(PIN_WR));

    printf("PIO0 CTRL : %08" PRIX32 "\n",
           (uint32_t)pio0->ctrl);

    printf("PIO1 CTRL : %08" PRIX32 "\n",
           (uint32_t)pio1->ctrl);

    printf("Long STOPPED test: PASS\n");
#if Z80_TEST_8_3_MODE == 5

    if (!pio_sm_is_tx_fifo_full(pio0, SM_DATA_OUT) ||
        pio_sm_get_tx_fifo_level(pio0, SM_DATA_OUT) != 4u) {

        printf("Long STOPPED FIFO retention: FAIL\n");
        goto fail;
    }

    printf("Long STOPPED FIFO retention: PASS\n");

#elif Z80_TEST_8_3_MODE == 6

    if (!pio_sm_is_rx_fifo_empty(
            pio1, SM_CYCLE_DETECT) ||
        pio_sm_get_rx_fifo_level(
            pio1, SM_CYCLE_DETECT) != 0u) {

        printf("Long STOPPED FIFO retention: FAIL\n");
        goto fail;
    }

    printf("Long STOPPED FIFO retention: PASS\n");

#elif Z80_TEST_8_3_MODE == 7

    if (!pio_sm_is_tx_fifo_full(
            pio1, SM_WAITGEN) ||
        pio_sm_get_tx_fifo_level(
            pio1, SM_WAITGEN) != 4u) {

        printf("Long STOPPED FIFO retention: FAIL\n");
        goto fail;
    }

    printf("Long STOPPED FIFO retention: PASS\n");

#endif
    //
    // Clear previous write result while STOPPED.
    //
    atomic_store_explicit(
        &z80_write_result,
        0u,
        memory_order_relaxed);

    //
    // Restart.
    //
    start_us = time_us_32();

    if (!z80_request_restart()) {
        printf("Restart: FAIL\n");
        goto fail;
    }

    printf("Restart elapsed: %" PRIu32 " us\n",
           (uint32_t)(time_us_32() - start_us));

//
// Wait for Z80 to publish the result.
//
#if Z80_TEST_8_3_MODE == 3 || Z80_TEST_8_3_MODE == 4 || \
    Z80_TEST_8_3_MODE == 5 || Z80_TEST_8_3_MODE == 6 || \
    Z80_TEST_8_3_MODE == 7
    const uint16_t result_address = 0x4000u;
#else
    const uint16_t result_address = 0x4002u;
#endif

    start_us = time_us_32();

    while (true) {

        uint32_t result = atomic_load_explicit(
            &z80_write_result,
            memory_order_relaxed);

        if ((result & Z80_WRITE_RESULT_VALID) &&
            (uint16_t)(result >> 8) == result_address) {

            break;
        }

        if (z80_get_state() == Z80_STATE_ERROR ||
            (uint32_t)(time_us_32() - start_us) >=
                TEST_8_3_TIMEOUT_US) {

            printf("Verification: TIMEOUT\n");
            goto fail;
        }

        tight_loop_contents();
    }
    //
    // Stop again before inspecting memory.
    //
    start_us = time_us_32();

    if (!z80_request_stop()) {
        printf("Stop #2: FAIL\n");
        goto fail;
    }

    printf("Stop #2 elapsed: %" PRIu32 " us\n",
           (uint32_t)(time_us_32() - start_us));

    if (!test_check_stopped()) {
        printf("Final stopped state: FAIL\n");
        goto fail;
    }

    printf("MEM[4000]: %02X\n",
           (unsigned)mem[0x4000u]);

    printf("MEM[4001]: %02X\n",
           (unsigned)mem[0x4001u]);

    printf("MEM[4002]: %02X\n",
           (unsigned)mem[0x4002u]);

#if Z80_TEST_8_3_MODE == 1

    if (mem[0x4000u] != 0x55u ||
        mem[0x4002u] != 0x55u) {

        goto fail;
    }

    printf("READ recovery: PASS\n");

#elif Z80_TEST_8_3_MODE == 2

    if (mem[0x4000u] != 0x55u ||
        mem[0x4001u] != 0xFFu ||
        mem[0x4002u] != 0xA5u) {

        goto fail;
    }

    printf("Memory retention: PASS\n");

#elif Z80_TEST_8_3_MODE == 3

    printf("IO[10]: %02X\n",
           (unsigned)io_test[0x10u]);

    printf("IO[11]: %02X\n",
           (unsigned)io_test[0x11u]);

    if (io_test[0x10u] != 0x55u ||
        io_test[0x11u] != 0xAAu ||
        mem[0x4000u] != 0xAAu) {

        printf("I/O WRITE recovery: FAIL\n");
        goto fail;
    }

    printf("I/O WRITE recovery: PASS\n");
#elif Z80_TEST_8_3_MODE == 4 || Z80_TEST_8_3_MODE == 5 || \
    Z80_TEST_8_3_MODE == 6 || Z80_TEST_8_3_MODE == 7

    printf("IO[10]: %02X\n",
           (unsigned)io_test[0x10u]);

    printf("IO[11]: %02X\n",
           (unsigned)io_test[0x11u]);

    if (io_test[0x10u] != 0x55u ||
        io_test[0x11u] != 0xAAu ||
        mem[0x4000u] != 0xAAu ||
        mem[0x4001u] != 0x55u) {

        printf("I/O READ recovery: FAIL\n");
        goto fail;
    }

    printf("I/O READ recovery: PASS\n");
#endif

#if Z80_TEST_8_3_MODE == 5

    bool recovered_tx_full =
        pio_sm_is_tx_fifo_full(pio0, SM_DATA_OUT);

    uint32_t recovered_tx_level =
        pio_sm_get_tx_fifo_level(pio0, SM_DATA_OUT);

    printf("Recovered TX FULL : %u\n",
           (unsigned)recovered_tx_full);

    printf("Recovered TX level: %u\n",
           (unsigned)recovered_tx_level);

    if (recovered_tx_full) {

        printf("FIFO recovery: FAIL\n");
        goto fail;
    }

    printf("FIFO recovery: PASS\n");

#elif Z80_TEST_8_3_MODE == 6

    //
    // RX FIFO state is diagnostic information only.
    //
    // Successful I/O READ proves that CYCLE_DETECT
    // and z80_io_cycle_ack() are operational again.
    //

    bool recovered_rx_empty =
        pio_sm_is_rx_fifo_empty(
            pio1, SM_CYCLE_DETECT);

    uint32_t recovered_rx_level =
        pio_sm_get_rx_fifo_level(
            pio1, SM_CYCLE_DETECT);

    printf("Recovered RX EMPTY: %u\n",
           (unsigned)recovered_rx_empty);

    printf("Recovered RX level: %u\n",
           (unsigned)recovered_rx_level);

    printf("FIFO recovery: PASS\n");

#elif Z80_TEST_8_3_MODE == 7

    //
    // Confirm that WAITGEN TX FIFO FULL
    // has been resolved.
    //

    bool recovered_tx_full =
        pio_sm_is_tx_fifo_full(
            pio1, SM_WAITGEN);

    uint32_t recovered_tx_level =
        pio_sm_get_tx_fifo_level(
            pio1, SM_WAITGEN);

    printf("Recovered TX FULL : %u\n",
           (unsigned)recovered_tx_full);

    printf("Recovered TX level: %u\n",
           (unsigned)recovered_tx_level);

    if (recovered_tx_full) {

        printf("FIFO recovery: FAIL\n");
        goto fail;
    }

    printf("FIFO recovery: PASS\n");

#endif

#if Z80_TEST_8_3_MODE == 7
    printf("Test 8-6-4: PASS\n");
#elif Z80_TEST_8_3_MODE == 6
    printf("Test 8-6-3: PASS\n");
#elif Z80_TEST_8_3_MODE == 5
    printf("Test 8-6-2: PASS\n");
#elif Z80_TEST_8_3_MODE == 4
    printf("Test 8-5: PASS\n");
#elif Z80_TEST_8_3_MODE == 3
    printf("Test 8-4: PASS\n");
#else
    printf("Test 8-3: PASS\n");
#endif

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

#if Z80_TEST_8_3_MODE == 7
    printf("Test 8-6-4: FAIL\n");
#elif Z80_TEST_8_3_MODE == 6
    printf("Test 8-6-3: FAIL\n");
#elif Z80_TEST_8_3_MODE == 5
    printf("Test 8-6-2: FAIL\n");
#elif Z80_TEST_8_3_MODE == 4
    printf("Test 8-5: FAIL\n");
#elif Z80_TEST_8_3_MODE == 3
    printf("Test 8-4: FAIL\n");
#else
    printf("Test 8-3: FAIL\n");
#endif

    printf("reset_request   : %u\n",
           (unsigned)atomic_load_explicit(
               &z80_reset_request,
               memory_order_acquire));

    printf("restart_request : %u\n",
           (unsigned)atomic_load_explicit(
               &z80_restart_request,
               memory_order_acquire));

    printf("state           : %u\n",
           (unsigned)z80_get_state());

    printf("GPIO            : %08" PRIX32 "\n",
           (uint32_t)gpio_get_all());

    printf("State: %u\n",
           (unsigned)z80_get_state());

    printf("Error: %u\n",
           (unsigned)atomic_load_explicit(
               &z80_error_code,
               memory_order_relaxed));

    while (true) {
        tight_loop_contents();
    }
}

#endif
