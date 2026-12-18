//
// z80_test.c: Core0 test control and verification
//
#include <inttypes.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "pico/multicore.h"
#include "pico/stdlib.h"

#include "hardware/pio.h"
#include "hardware/sync.h"
#include "tusb.h"

#include "z80_clk.h"
#include "z80_pio_internal.h"
#include "z80_test_code.h"

#include "cdc_console.h"
#include "cpm_io.h"
#include "flp_protocol.h"
#include "io_shared.h"
#include "vuart.h"

#include "z80_test.h"

#if Z80_TEST_8_3_MODE <= 18
//
// Shared test control
//
#if Z80_TEST_8_3_MODE == 13

typedef enum {
    TEST_WAIT_NONE = 0,
    TEST_WAIT_WRITE,
    TEST_WAIT_READ
} test_wait_target_t;

// Core0 -> Core1
static atomic_uint test_wait_target = TEST_WAIT_NONE;

#endif

#if Z80_TEST_8_3_MODE != 0

// Core0 -> Core1
static atomic_bool test_access_armed = true;

// Core1 -> Core0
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
// Common test access control
//

#if (Z80_TEST_8_3_MODE >= 1 && Z80_TEST_8_3_MODE <= 9) || \
    Z80_TEST_8_3_MODE == 13

static inline bool test_access_is_armed(void) {
    return atomic_load_explicit(
        &test_access_armed,
        memory_order_acquire);
}

#endif

#if (Z80_TEST_8_3_MODE >= 1 && Z80_TEST_8_3_MODE <= 4) || \
    Z80_TEST_8_3_MODE == 13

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

static bool __time_critical_func(test_data_out_fifo_full)(void) {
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

//
// Inject DATA_OUT TX FIFO FULL.
//

bool __time_critical_func(z80_test_data_out_inject)(
    uint8_t port) {

    if (port != TEST_8_5_READ_PORT ||
        !test_access_is_armed()) {

        return true;
    }

    return test_data_out_fifo_full();
}

//
// Notify Core0 when the actual TX FIFO wait
// loop has been reached.
//

void __time_critical_func(z80_test_data_out_wait)(void) {

    if (test_data_out_fault_injected) {

        test_data_out_fault_injected = false;

        TEST_SET();

        atomic_store_explicit(
            &test_access_reached,
            true,
            memory_order_release);
    }
}

#endif
#if Z80_TEST_8_3_MODE == 6

// static bool test_cycle_detect_fault_injected = false;

static bool __time_critical_func(test_cycle_detect_fifo_empty)(void) {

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

//
// Inject CYCLE_DETECT RX FIFO EMPTY.
//

bool __time_critical_func(z80_test_cycle_detect_inject)(
    uint8_t port) {

    if (port != TEST_8_5_READ_PORT ||
        !test_access_is_armed()) {

        return true;
    }

    return test_cycle_detect_fifo_empty();
}

//
// Notify Core0 when the actual RX FIFO wait
// loop has been reached.
//

void __time_critical_func(z80_test_cycle_detect_wait)(void) {

    if (test_cycle_detect_fault_injected) {

        test_cycle_detect_fault_injected = false;

        TEST_SET();

        atomic_store_explicit(
            &test_access_reached,
            true,
            memory_order_release);
    }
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

static bool __time_critical_func(test_waitgen_fifo_full)(void) {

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

//
// Inject WAITGEN TX FIFO FULL.
//

bool __time_critical_func(z80_test_waitgen_inject)(
    uint8_t port) {

    if (port != TEST_8_5_READ_PORT ||
        !test_access_is_armed()) {

        return true;
    }

    return test_waitgen_fifo_full();
}

//
// Notify Core0 when the actual TX FIFO wait
// loop has been reached.
//

void __time_critical_func(z80_test_waitgen_wait)(void) {

    if (test_waitgen_fault_injected) {

        test_waitgen_fault_injected = false;

        TEST_SET();

        atomic_store_explicit(
            &test_access_reached,
            true,
            memory_order_release);
    }
}

#endif

//
// MODE=8: INVALID1 bus cycle injection
//

#if Z80_TEST_8_3_MODE == 8

void __time_critical_func(z80_test_invalid1)(
    uint32_t *pins) {

    //
    // Test 8-7-1:
    // Inject INVALID1 during a memory read.
    //

    if (z80_get_cycle(*pins) == Z80_CYCLE_MEM_READ &&
        z80_get_address(*pins) == TEST_8_3_READ_ADDR &&
        test_access_is_armed()) {

        //
        // Save the original GPIO snapshot.
        //

        test_invalid_original_gpio = *pins;

        //
        // MEM_READ (5) -> INVALID1 (1).
        //
        // Force WR# Low in the software snapshot only.
        //

        *pins &= ~(1u << PIN_WR);

        TEST_SET();
    }
}

#endif
//
// MODE=9: INVALID0 bus cycle injection
//

#if Z80_TEST_8_3_MODE == 9

bool __time_critical_func(z80_test_invalid0)(
    uint8_t port,
    uint32_t *pins) {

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

            *pins = original_gpio & ~(1u << PIN_WR);

            //
            // Request redispatch of the modified
            // GPIO snapshot.
            //

            return true;
        }
    }

    return false;
}

#endif

//
// MODE=1: Memory READ abort
//

#if Z80_TEST_8_3_MODE == 1

bool __time_critical_func(z80_test_mem_read)(
    uint16_t address) {

    if (address != TEST_8_3_READ_ADDR ||
        !test_access_is_armed()) {
        return false;
    }

    // Read data has already been supplied.
    test_access_wait_reset();

    return true;
}

#endif

//
// MODE=2: Memory WRITE abort
//

#if Z80_TEST_8_3_MODE == 2

bool __time_critical_func(z80_test_mem_write)(
    uint16_t address) {

    if (address != TEST_8_3_WRITE_ADDR ||
        !test_access_is_armed()) {
        return false;
    }

    // Memory write has not been committed.
    test_access_wait_reset();

    return true;
}

#endif

//
// MODE=3: I/O WRITE abort
//

#if Z80_TEST_8_3_MODE == 3 || Z80_TEST_8_3_MODE == 13

bool __time_critical_func(z80_test_io_write)(
    uint8_t port) {

#if Z80_TEST_8_3_MODE == 13

    if (port != TEST_WAIT_WRITE_PORT ||
        atomic_load_explicit(
            &test_wait_target,
            memory_order_acquire) != TEST_WAIT_WRITE) {

        return false;
    }

#else

    if (port != TEST_8_4_WRITE_PORT) {
        return false;
    }

#endif

    // WAIT# remains asserted.
    // Do NOT execute I/O service.
    test_access_wait_reset();

    return true;
}

#endif

//
// MODE=4: I/O READ abort
//

#if Z80_TEST_8_3_MODE == 4 || Z80_TEST_8_3_MODE == 13

bool __time_critical_func(z80_test_io_read)(
    uint8_t port) {

#if Z80_TEST_8_3_MODE == 13

    if (port != TEST_WAIT_READ_PORT ||
        atomic_load_explicit(
            &test_wait_target,
            memory_order_acquire) != TEST_WAIT_READ) {

        return false;
    }

#else

    if (port != TEST_8_5_READ_PORT) {
        return false;
    }

#endif

    // Read data has already been supplied.
    // WAIT# remains asserted.
    test_access_wait_reset();

    TEST_CLR();

    return true;
}

#endif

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
        1000u};

    return hold_ms[cycle % (sizeof(hold_ms) /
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
                pio1, SM_WAITGEN)};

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
#endif // Z80_TEST_8_3_MODE == 10

//
// Core0 main
//
#if Z80_TEST_8_3_MODE == 0

int z80_test_main(void) {
    z80_gpio_init();

    stdio_init_all();

    //
    // Wait for CDC connection.
    //
    cdc_wait_connected();

    printf("\n------ rp2350 start ------\n");
    printf("Test 5: Memory read/write test\n");

    z80_pio_init();
    z80_mem_init();
    z80_test_code();

    multicore_launch_core1(z80_core1_entry);

    uint32_t previous_result = 0u;
    uint16_t previous_address = 0u;

    uint32_t cycle_count = 0u;
    uint32_t sample_count = 0u;

    bool first_sample = true;
    bool cycle_started = false;

    while (true) {

        uint32_t result = atomic_load_explicit(
            &z80_write_result,
            memory_order_relaxed);

        if ((result & Z80_WRITE_RESULT_VALID) &&
            (result != previous_result)) {

            previous_result = result;

            uint16_t address = (uint16_t)(result >> 8);
            uint8_t data = (uint8_t)result;

            //
            // Check every observed write result.
            //
            if (address < 0x4000u ||
                address > 0x40FFu ||
                data != (uint8_t)address) {

                printf("Memory write test: cycle=%lu FAIL\n",
                       (unsigned long)(cycle_count + 1u));

                printf("WRITE: address=%04X data=%02X expected=%02X\n",
                       (unsigned)address,
                       (unsigned)data,
                       (unsigned)(uint8_t)address);

                while (true) {
                    tight_loop_contents();
                }
            }

            //
            // Detect address wraparound.
            //
            if (!first_sample &&
                address < previous_address) {

                //
                // Report the completed cycle.
                // Ignore the initial partial cycle.
                //
                if (cycle_started) {

                    cycle_count++;

                    printf("Memory write test: "
                           "cycle=%lu samples=%lu PASS\n",
                           (unsigned long)cycle_count,
                           (unsigned long)sample_count);
                }

                cycle_started = true;
                sample_count = 0u;
            }

            sample_count++;

            previous_address = address;
            first_sample = false;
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

int z80_test_main(void) {

    z80_gpio_init();

    stdio_init_all();

    cdc_wait_connected();

    printf("\n------ rp2350 start ------\n");
    printf(TEST_8_7_NAME ": " TEST_8_7_ERROR " safe stop\n");

    printf("Test mode: %u\n", (unsigned)Z80_TEST_8_3_MODE);

    z80_pio_init();
    z80_mem_init();
    z80_test_code();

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

int z80_test_main(void) {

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

    cdc_wait_connected();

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
    z80_test_code();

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
           " us\n",
           stop_elapsed);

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
#elif Z80_TEST_8_3_MODE == 11

#if Z80_USE_TEST_PIN
#error "64K memory test requires A15"
#endif

//
// Generate memory test pattern.
//
static uint8_t test64k_pattern(
    unsigned int pattern,
    uint32_t addr) {
    switch (pattern) {
    case 0:
        return 0x00u;

    case 1:
        return 0xFFu;

    case 2:
        return 0x55u;

    case 3:
        return 0xAAu;

    case 4:
        return (uint8_t)(addr ^ (addr >> 8));

    case 5:
        return (uint8_t)~(addr ^ (addr >> 8));

    default:
        return 0u;
    }
}

//
// Check shared memory sentinel.
//
static bool test64k_check_shared(void) {
    for (unsigned int i = 0;
         i < IO_SHARED_SIZE; ++i) {

        uint8_t expected = (uint8_t)(0xA0u + i);
        uint8_t actual = io_shared[i];

        if (actual != expected) {
            printf(
                "Shared[%02X]: actual=%02X expected=%02X\n",
                (unsigned)i,
                (unsigned)actual,
                (unsigned)expected);

            return false;
        }
    }

    return true;
}

//
// RP2350-side destructive memory test.
//
// Core1 must not access mem[] during this test.
//
static bool test64k_host_memory(void) {
    volatile uint8_t *p = mem;

    for (unsigned int pattern = 0;
         pattern < 6u; ++pattern) {

        // Fill entire memory.
        for (uint32_t addr = 0;
             addr < sizeof(mem); ++addr) {

            p[addr] = test64k_pattern(pattern, addr);
        }

        // Verify entire memory.
        for (uint32_t addr = 0;
             addr < sizeof(mem); ++addr) {

            uint8_t expected =
                test64k_pattern(pattern, addr);

            uint8_t actual = p[addr];

            if (actual != expected) {
                printf(
                    "MEM[%04X]: actual=%02X expected=%02X\n",
                    (unsigned)addr,
                    (unsigned)actual,
                    (unsigned)expected);

                return false;
            }
        }

        if (!test64k_check_shared()) {
            return false;
        }

        printf(
            "Host memory pattern %u: PASS\n",
            pattern);
    }

    return true;
}

//
// Check shared memory -> main memory independence.
//
// Main memory contains pattern 5.
//
static bool test64k_shared_write(void) {
    io_shared_init();

    for (unsigned int i = 0;
         i < IO_SHARED_SIZE; ++i) {

        if (io_shared[i] != 0u) {
            return false;
        }

        io_shared[i] = (uint8_t)(0xA0u + i);
    }

    for (uint32_t addr = 0;
         addr < sizeof(mem); ++addr) {

        if (mem[addr] != test64k_pattern(5u, addr)) {
            printf(
                "Shared write affected MEM[%04X]\n",
                (unsigned)addr);

            return false;
        }
    }

    return test64k_check_shared();
}

//
// Wait for Z80 completion.
//
// Do not inspect mem[] while Core1 is running.
//
static bool test64k_wait_completion(uint8_t *status) {
    uint32_t start_us = time_us_32();
    uint32_t last_progress_us = time_us_32();

    while (true) {
        uint32_t result = atomic_load_explicit(
            &z80_write_result,
            memory_order_relaxed);

        if ((result & Z80_WRITE_RESULT_VALID) &&
            (uint16_t)(result >> 8) ==
                TEST_64K_RESULT_ADDR) {

            *status = (uint8_t)result;
            printf("\n");
            return true;
        }

        if (z80_get_state() == Z80_STATE_ERROR) {
            printf("\n");
            printf("Z80 entered ERROR state\n");
            return false;
        }

        if ((uint32_t)(time_us_32() - start_us) >=
            TEST_64K_TIMEOUT_US) {
            printf("\n");
            printf("Z80 memory test: TIMEOUT\n");
            return false;
        }
        uint32_t now_us = time_us_32();

        if ((uint32_t)(now_us - last_progress_us) >= 5000000u) {
            last_progress_us = now_us;
            printf("*");
        }
        tight_loop_contents();
    }
}

//
// Verify final memory contents.
//
// Called only while Z80 is safely stopped.
//
static bool test64k_verify_memory(void) {
    for (uint32_t addr = TEST_64K_START_ADDR;
         addr < sizeof(mem); ++addr) {

        uint8_t expected = test64k_pattern(5u, addr);
        uint8_t actual = mem[addr];

        if (actual != expected) {
            printf(
                "Z80 MEM[%04X]: actual=%02X expected=%02X\n",
                (unsigned)addr,
                (unsigned)actual,
                (unsigned)expected);

            return false;
        }
    }

    return true;
}

//
// Check representative A15 address pairs.
//
static bool test64k_check_a15(void) {
    static const uint16_t addresses[] = {
        0x2000u,
        0x4000u,
        0x6000u,
        0x7FFFu};

    for (unsigned int i = 0;
         i < sizeof(addresses) / sizeof(addresses[0]);
         ++i) {

        uint16_t low = addresses[i];
        uint16_t high = low | 0x8000u;

        uint8_t a = mem[low];
        uint8_t b = mem[high];

        bool ok =
            a == test64k_pattern(5u, low) &&
            b == test64k_pattern(5u, high) &&
            (a ^ b) == 0x80u;

        printf(
            "A15: %04X=%02X %04X=%02X %s\n",
            (unsigned)low,
            (unsigned)a,
            (unsigned)high,
            (unsigned)b,
            ok ? "PASS" : "FAIL");

        if (!ok) {
            return false;
        }
    }

    return true;
}

//
// CP/M Step 2-5 main test. (mode == 11)
//
int z80_test_main(void) {
    bool core1_started = false;
    bool stopped = false;

    uint8_t status = 0u;
    uint32_t start_us;
    uint32_t elapsed_us;

    const char *phase = "Initialization";

    z80_gpio_init();

    stdio_init_all();
    cdc_wait_connected();

    printf("\n------ rp2350 start ------\n");
    printf("CP/M Step 2-5: 64KiB memory test\n");

    z80_pio_init();
    z80_mem_init();

    //
    // Core1 has not been launched.
    // Destructive memory test is safe here.
    //
    io_shared_init();

    for (unsigned int i = 0;
         i < IO_SHARED_SIZE; ++i) {

        io_shared[i] = (uint8_t)(0xA0u + i);
    }

    phase = "Host 64KiB memory test";

    if (!test64k_host_memory()) {
        goto fail;
    }

    printf("2-5-2: Host 64KiB memory: PASS\n");

    phase = "Shared -> memory independence";

    if (!test64k_shared_write()) {
        goto fail;
    }

    printf("Shared -> memory: PASS\n");

    //
    // Prepare Z80 test program.
    //
    phase = "Z80 program loading";

    memset(mem, 0, sizeof(mem));
    z80_test_code();

    if (!test64k_check_shared()) {
        goto fail;
    }

    atomic_store_explicit(
        &test_access_armed,
        false,
        memory_order_release);

    atomic_store_explicit(
        &z80_write_result,
        0u,
        memory_order_relaxed);

    //
    // Start Z80 memory test.
    //
    phase = "Z80 memory test";

    printf("Z80 memory test: start\n");

    start_us = time_us_32();

    multicore_launch_core1(z80_core1_entry);
    core1_started = true;

    if (!test64k_wait_completion(&status)) {
        goto fail;
    }

    elapsed_us =
        (uint32_t)(time_us_32() - start_us);

    //
    // Stop before inspecting memory.
    //
    phase = "Safe stop";

    if (!z80_request_stop()) {
        goto fail;
    }

    if (!test_check_stopped()) {
        goto fail;
    }

    stopped = true;

    printf("Z80 stopped: OK\n");

    phase = "Z80 execution result";

    if (status != TEST_64K_PASS ||
        mem[TEST_64K_RESULT_ADDR] != TEST_64K_PASS) {

        printf(
            "Z80 result: %02X\n",
            (unsigned)status);

        goto fail;
    }

    printf(
        "Z80 execution time: %" PRIu32 " us\n",
        elapsed_us);

    phase = "Z80 memory verification";

    if (!test64k_verify_memory()) {
        goto fail;
    }

    printf("2-5-3: Z80 memory access: PASS\n");

    phase = "A15 verification";

    if (!test64k_check_a15()) {
        goto fail;
    }

    printf("2-5-1: A15 separation: PASS\n");

    //
    // E000h-E01Fh was included in both
    // Z80 pattern passes and host verification.
    //
    printf("2-5-4: E000-E01F memory: PASS\n");

    phase = "Memory -> shared independence";

    if (!test64k_check_shared()) {
        goto fail;
    }

    printf("Memory -> shared: PASS\n");
    printf("2-5-5: Shared independence: PASS\n");

    //
    // Restore shared registers to idle state.
    //
    io_shared_init();

    printf("\nCP/M Step 2-5: PASS\n");

    while (true) {
        tight_loop_contents();
    }

fail:
    printf("\nCP/M Step 2-5: FAIL\n");
    printf("Failed phase: %s\n", phase);

    if (core1_started && !stopped) {

        if (z80_request_stop() &&
            test_check_stopped()) {

            stopped = true;
        }
    }

    if (!core1_started || stopped) {

        io_shared_init();

    } else {

        atomic_store_explicit(
            &z80_restart_request,
            false,
            memory_order_release);

        atomic_store_explicit(
            &z80_reset_request,
            true,
            memory_order_release);

        printf("Safe stop not confirmed\n");
    }

    while (true) {
        tight_loop_contents();
    }
}

#elif Z80_TEST_8_3_MODE == 12

#if Z80_USE_TEST_PIN
#error "I/O address decode test requires A15"
#endif

//
// Wait for Z80 to publish the test result.
//
static bool test_io_wait_completion(uint8_t *status) {

    uint32_t start_us = time_us_32();

    while (true) {

        uint32_t result = atomic_load_explicit(
            &z80_write_result,
            memory_order_relaxed);

        if ((result & Z80_WRITE_RESULT_VALID) &&
            (uint16_t)(result >> 8) ==
                TEST_IO_RESULT_ADDR) {

            *status = (uint8_t)result;

            return true;
        }

        if (z80_get_state() == Z80_STATE_ERROR) {

            printf("Z80 entered ERROR state\n");

            return false;
        }

        if ((uint32_t)(time_us_32() - start_us) >=
            TEST_IO_TIMEOUT_US) {

            printf("Z80 I/O test: TIMEOUT\n");

            return false;
        }

        tight_loop_contents();
    }
}

//
// Decode Z80 test result.
//
static const char *test_io_result_string(uint8_t status) {

    switch (status) {

    case TEST_IO_PASS:
        return "PASS";

    case TEST_IO_FAIL_DECODE:
        return "Upper address decode: FAIL";

    case TEST_IO_FAIL_NORMAL:
        return "Normal pattern: FAIL";

    case TEST_IO_FAIL_INVERT:
        return "Inverted pattern: FAIL";

    default:
        return "Unknown result";
    }
}

//
// Verify all 256 I/O ports.
//
// Core1 must remain stopped during this check.
//
static bool test_io_verify_ports(void) {

    unsigned int errors = 0u;

    for (unsigned int port = 0;
         port < sizeof(io_test); ++port) {

        uint8_t expected = (uint8_t)~port;
        uint8_t actual = io_test[port];

        if (actual != expected) {

            printf(
                "IO[%02X]: actual=%02X expected=%02X\n",
                port,
                (unsigned)actual,
                (unsigned)expected);

            ++errors;
        }
    }

    printf("I/O ports checked: %u\n",
           (unsigned)sizeof(io_test));

    printf("I/O port errors  : %u\n",
           errors);

    return errors == 0u;
}

//
// CP/M Step 2-6:
// I/O address decode and independence test.
//
int z80_test_main(void) {

    bool core1_started = false;
    bool stopped = false;

    uint8_t status = 0u;

    uint32_t start_us;
    uint32_t elapsed_us;

    const char *phase = "Initialization";

    z80_gpio_init();

    stdio_init_all();
    cdc_wait_connected();

    printf("\n------ rp2350 start ------\n");
    printf("CP/M Step 2-6: I/O address decode test\n");
    printf("Test mode: %u\n",
           (unsigned)Z80_TEST_8_3_MODE);

    z80_pio_init();
    z80_mem_init();

    //
    // Prepare test program.
    // Core1 has not been launched.
    //

    phase = "Z80 program loading";

    io_shared_init();

    memset(mem, 0, sizeof(mem));

    z80_test_code();

    atomic_store_explicit(
        &test_access_armed,
        false,
        memory_order_release);

    atomic_store_explicit(
        &z80_write_result,
        0u,
        memory_order_relaxed);

    //
    // Start Z80 test.
    //

    phase = "Z80 I/O test";

    printf("Z80 I/O test: start\n");

    start_us = time_us_32();

    multicore_launch_core1(z80_core1_entry);

    core1_started = true;

    if (!test_io_wait_completion(&status)) {

        goto fail;
    }

    elapsed_us =
        (uint32_t)(time_us_32() - start_us);

    //
    // Stop Z80 before inspecting memory and I/O.
    //

    phase = "Safe stop";

    if (!z80_request_stop()) {

        goto fail;
    }

    if (!test_check_stopped()) {

        goto fail;
    }

    stopped = true;

    printf("Z80 stopped: OK\n");

    printf("Z80 execution time: %" PRIu32 " us\n",
           elapsed_us);

    //
    // Verify Z80 execution result.
    //

    phase = "Z80 execution result";

    printf("Z80 result: %02X (%s)\n",
           (unsigned)status,
           test_io_result_string(status));

    if (mem[TEST_IO_RESULT_ADDR] != status) {

        printf("Result notification mismatch\n");

        goto fail;
    }

    if (status != TEST_IO_PASS) {

        goto fail;
    }

    printf("2-6-1: Upper address decode: PASS\n");
    printf("Normal pattern: PASS\n");
    printf("Inverted pattern: PASS\n");

    //
    // Verify final contents of all I/O ports.
    //

    phase = "I/O port verification";

    if (!test_io_verify_ports()) {

        goto fail;
    }

    //
    // Representative I/O port values.
    //

    printf("IO[00]: %02X\n",
           (unsigned)io_test[0x00u]);

    printf("IO[10]: %02X\n",
           (unsigned)io_test[0x10u]);

    printf("IO[7F]: %02X\n",
           (unsigned)io_test[0x7Fu]);

    printf("IO[80]: %02X\n",
           (unsigned)io_test[0x80u]);

    printf("IO[FF]: %02X\n",
           (unsigned)io_test[0xFFu]);

    printf("2-6-2: I/O port independence: PASS\n");

    printf("\nMODE 12: PASS\n");

    while (true) {

        tight_loop_contents();
    }

fail:

    printf("\nMODE 12: FAIL\n");

    printf("Failed phase: %s\n", phase);

    //
    // Attempt safe stop if Core1 is running.
    //

    if (core1_started && !stopped) {

        if (z80_request_stop() &&
            test_check_stopped()) {

            stopped = true;
        }
    }

    if (core1_started && !stopped) {

        atomic_store_explicit(
            &z80_restart_request,
            false,
            memory_order_release);

        atomic_store_explicit(
            &z80_reset_request,
            true,
            memory_order_release);

        printf("Safe stop not confirmed\n");
    }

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

#elif Z80_TEST_8_3_MODE == 13

#if Z80_USE_TEST_PIN
#error "MODE 13 requires A15"
#endif

//
// Prepare next execution.
//
// Called before launching Core1,
// or while Core1 is safely stopped.
//
static void test_wait_prepare(test_wait_target_t target) {

    atomic_store_explicit(
        &test_access_armed,
        false,
        memory_order_release);

    //
    // Initialize verification area.
    //

    mem[0x4000u] = 0xFFu;
    mem[0x4001u] = 0xFFu;
    mem[0x4002u] = 0xFFu;
    mem[0x4003u] = 0xFFu;

    io_test[0x10u] = 0xFFu;
    io_test[0x11u] = 0xFFu;

    atomic_store_explicit(
        &z80_write_result,
        0u,
        memory_order_relaxed);

    atomic_store_explicit(
        &test_access_reached,
        false,
        memory_order_relaxed);

    atomic_store_explicit(
        &test_wait_target,
        target,
        memory_order_release);

    atomic_store_explicit(
        &test_access_armed,
        target != TEST_WAIT_NONE,
        memory_order_release);
}

//
// Wait for initial RUNNING state.
//
static bool test_wait_running(void) {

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
            TEST_WAIT_TIMEOUT_US) {

            return false;
        }

        tight_loop_contents();
    }
}

//
// Check request flags after safe stop.
//
static bool test_wait_check_requests(void) {

    if (z80_reset_requested()) {

        printf("RESET request remains asserted\n");
        return false;
    }

    if (z80_restart_requested()) {

        printf("Restart request remains asserted\n");
        return false;
    }

    return true;
}

//
// Common safe stop verification.
//
static bool test_wait_check_stopped(void) {

    return test_check_stopped() &&
           test_wait_check_requests();
}

//
// Check active I/O cycle while Core1
// is waiting for RESET.
//
static bool test_wait_check_active(
    test_wait_target_t target) {

    uint32_t pins = gpio_get_all();

    uint32_t expected_cycle =
        target == TEST_WAIT_WRITE
            ? Z80_CYCLE_IO_WRITE
            : Z80_CYCLE_IO_READ;

    if (z80_get_state() != Z80_STATE_RUNNING) {

        printf("WAIT check: state error\n");
        return false;
    }

    if (!(pins & (1u << PIN_RESET))) {

        printf("WAIT check: RESET# is Low\n");
        return false;
    }

    if (pins & (1u << PIN_WAIT)) {

        printf("WAIT check: WAIT# is High\n");
        return false;
    }

    if (z80_get_cycle(pins) != expected_cycle) {

        printf("WAIT check: bus cycle error\n");
        return false;
    }

    if (z80_get_io_address(pins) != 0x11u) {

        printf("WAIT check: port address error\n");
        return false;
    }

    if (z80_clk_get_freq() == 0u) {

        printf("WAIT check: CLK stopped\n");
        return false;
    }

    return true;
}

//
// Verify memory and I/O values.
//
// Called only after safe stop.
//
static bool test_wait_check_values(
    test_wait_target_t target) {

    uint8_t expected[6];

    expected[0] = 0x55u;
    expected[1] =
        target == TEST_WAIT_WRITE ? 0xFFu : 0x55u;

    expected[2] =
        target == TEST_WAIT_NONE ? 0xAAu : 0xFFu;

    expected[3] =
        target == TEST_WAIT_NONE ? 0xA5u : 0xFFu;

    expected[4] = 0x55u;

    expected[5] =
        target == TEST_WAIT_WRITE ? 0xFFu : 0xAAu;

    uint8_t actual[6] = {
        mem[0x4000u],
        mem[0x4001u],
        mem[0x4002u],
        mem[0x4003u],
        io_test[0x10u],
        io_test[0x11u]};

    static const char *const names[] = {
        "MEM[4000]",
        "MEM[4001]",
        "MEM[4002]",
        "MEM[4003]",
        "IO[10]",
        "IO[11]"};

    bool ok = true;

    for (unsigned int i = 0; i < 6u; ++i) {

        if (actual[i] != expected[i]) {

            printf(
                "%s: actual=%02X expected=%02X\n",
                names[i],
                (unsigned)actual[i],
                (unsigned)expected[i]);

            ok = false;
        }
    }

    return ok;
}

//
// Check unrelated memory and I/O retention.
//
// Initial values are set by z80_test_code().
//
static bool test_wait_check_retention(void) {

    if (mem[0x4100u] != 0x12u ||
        mem[0x4101u] != 0x34u ||
        mem[0x4102u] != 0x56u ||
        mem[0x4103u] != 0x78u) {

        printf("Memory retention: FAIL\n");
        return false;
    }

    if (io_test[0x20u] != 0x5Au ||
        io_test[0x21u] != 0xA5u) {

        printf("I/O retention: FAIL\n");
        return false;
    }

    return true;
}

//
// Wait for normal execution completion.
//
static bool test_wait_completion(void) {

    const uint32_t expected_result =
        Z80_WRITE_RESULT_VALID |
        (TEST_WAIT_RESULT_ADDR << 8) |
        TEST_WAIT_PASS;

    uint32_t start_us = time_us_32();

    while (true) {

        uint32_t result = atomic_load_explicit(
            &z80_write_result,
            memory_order_relaxed);

        if (result == expected_result) {
            return true;
        }

        if (z80_get_state() == Z80_STATE_ERROR) {
            return false;
        }

        if ((uint32_t)(time_us_32() - start_us) >=
            TEST_WAIT_TIMEOUT_US) {

            printf("Recovery execution: TIMEOUT\n");
            return false;
        }

        tight_loop_contents();
    }
}

//
// Restart without fault injection,
// verify normal execution, and stop again.
//
static bool test_wait_recovery(void) {

    test_wait_prepare(TEST_WAIT_NONE);

    if (!z80_request_restart()) {

        printf("Recovery restart: FAIL\n");
        return false;
    }

    if (!test_wait_completion()) {

        printf("Recovery completion: FAIL\n");
        return false;
    }

    if (!z80_request_stop()) {

        printf("Recovery stop: FAIL\n");
        return false;
    }

    if (!test_wait_check_stopped()) {
        return false;
    }

    if (!test_wait_check_values(TEST_WAIT_NONE)) {
        return false;
    }

    if (!test_wait_check_retention()) {
        return false;
    }

    return true;
}

//
// Execute one WAIT abort test.
//
// Core1 is already running.
// Fault injection has been armed.
//
static bool test_wait_abort(
    test_wait_target_t target,
    uint32_t *stop_elapsed) {

    //
    // Wait until Core1 reaches the test hook.
    //

    if (!test_wait_access_reached()) {

        printf("WAIT hook: TIMEOUT\n");
        return false;
    }

    if (!test_wait_check_active(target)) {
        return false;
    }

    //
    // Keep Z80 stalled in WAIT.
    //

    sleep_ms(TEST_WAIT_HOLD_MS);

    //
    // Confirm that the same I/O cycle
    // is still active.
    //

    if (!test_wait_check_active(target)) {
        return false;
    }

    //
    // Issue RESET request using normal API.
    //

    uint32_t start_us = time_us_32();

    if (!z80_request_stop()) {

        printf("WAIT abort stop: FAIL\n");
        return false;
    }

    *stop_elapsed =
        (uint32_t)(time_us_32() - start_us);

    //
    // Verify physical and logical stop state.
    //

    if (!test_wait_check_stopped()) {
        return false;
    }

    //
    // Verify aborted instruction effects.
    //

    if (!test_wait_check_values(target)) {
        return false;
    }

    if (!test_wait_check_retention()) {
        return false;
    }

    return true;
}

//
// CP/M Step 2-6:
// RESET recovery during I/O WAIT.
//
int z80_test_main(void) {

    bool core1_started = false;

    uint32_t stop_elapsed = 0u;
    unsigned int completed = 0u;

    const char *phase = "Initialization";

    z80_gpio_init();

    stdio_init_all();
    cdc_wait_connected();

    printf("\n------ rp2350 start ------\n");

    printf("CP/M Step 2-6: RESET recovery during WAIT\n");
    printf("Test mode   : %u\n",
           (unsigned)Z80_TEST_8_3_MODE);

    printf("Repeat count: %u per target\n",
           (unsigned)TEST_WAIT_REPEAT);

    printf("WAIT hold   : %u ms\n",
           (unsigned)TEST_WAIT_HOLD_MS);

    z80_pio_init();
    z80_mem_init();

    io_shared_init();

    memset(mem, 0, sizeof(mem));

    z80_test_code();

    //
    // Prepare first WRITE abort test.
    //

    test_wait_prepare(TEST_WAIT_WRITE);

    phase = "Initial startup";

    multicore_launch_core1(z80_core1_entry);

    core1_started = true;

    if (!test_wait_running()) {
        goto fail;
    }

    printf("Initial RUNNING state: OK\n");

    //
    // Execute WRITE and READ abort tests.
    //

    for (unsigned int target_index = 0u;
         target_index < 2u;
         ++target_index) {

        test_wait_target_t target =
            target_index == 0u
                ? TEST_WAIT_WRITE
                : TEST_WAIT_READ;

        const char *name =
            target == TEST_WAIT_WRITE
                ? "I/O WRITE"
                : "I/O READ";

        printf("\n%s abort test\n", name);

        for (unsigned int cycle = 0u;
             cycle < TEST_WAIT_REPEAT;
             ++cycle) {

            //
            // First execution has already started.
            // All later executions start from STOPPED.
            //

            if (target_index != 0u || cycle != 0u) {

                phase = "Abort test restart";

                test_wait_prepare(target);

                if (!z80_request_restart()) {
                    goto fail;
                }
            }

            //
            // Abort active WAIT cycle.
            //

            phase = target == TEST_WAIT_WRITE
                        ? "I/O WRITE abort"
                        : "I/O READ abort";

            if (!test_wait_abort(
                    target,
                    &stop_elapsed)) {

                goto fail;
            }

            //
            // Verify normal operation after restart.
            //

            phase = "Recovery execution";

            if (!test_wait_recovery()) {
                goto fail;
            }

            ++completed;

            printf(
                "%s cycle %2u: "
                "stop=%" PRIu32 " us, "
                "abort=PASS, recovery=PASS\n",
                name,
                cycle + 1u,
                stop_elapsed);
        }

        printf("%s abort/recovery: PASS\n", name);
    }

    //
    // Final state verification.
    //

    phase = "Final verification";

    if (!test_wait_check_stopped() ||
        !test_wait_check_retention()) {

        goto fail;
    }

    printf("\nCompleted cycles: %u/%u\n",
           completed,
           (unsigned)(TEST_WAIT_REPEAT * 2u));

    printf("Final stopped state: OK\n");
    printf("Memory retention: PASS\n");
    printf("I/O retention: PASS\n");
    printf("Request flags: OK\n");

    printf("2-6-3: RESET during WAIT: PASS\n");
    printf("2-6-4: RESET recovery: PASS\n");

    printf("\nMODE 13: PASS\n");

    while (true) {
        tight_loop_contents();
    }

fail:

    printf("\nMODE 13: FAIL\n");
    printf("Failed phase: %s\n", phase);
    printf("Completed cycles: %u\n", completed);

    //
    // Attempt safe stop.
    // Do not access mem[] or io_test[]
    // until safe stop has been confirmed.
    //

    if (core1_started) {

        if (z80_get_state() == Z80_STATE_RUNNING) {
            (void)z80_request_stop();
        }

        if (!test_check_stopped()) {

            atomic_store_explicit(
                &z80_restart_request,
                false,
                memory_order_release);

            atomic_store_explicit(
                &z80_reset_request,
                true,
                memory_order_release);

            printf("Safe stop not confirmed\n");
        }
    }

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

#elif Z80_TEST_8_3_MODE == 14

static bool test_cpm_io_wait_completion(void) {

    uint32_t start_us = time_us_32();

    while (true) {

        uint32_t result = atomic_load_explicit(
            &z80_write_result,
            memory_order_relaxed);

        if ((result & Z80_WRITE_RESULT_VALID) &&
            (uint16_t)(result >> 8) ==
                TEST_CPM_IO_RESULT_ADDR) {

            return (uint8_t)result ==
                   TEST_CPM_IO_PASS;
        }

        if (z80_get_state() == Z80_STATE_ERROR) {

            printf("Z80 entered ERROR state\n");
            return false;
        }

        if ((uint32_t)(time_us_32() - start_us) >=
            TEST_CPM_IO_TIMEOUT_US) {

            printf("CP/M I/O test: TIMEOUT\n");
            return false;
        }

        tight_loop_contents();
    }
}

static uint8_t test_cpm_io_expected(uint8_t port) {

    switch (port) {

    case 0x00u:
    case 0x01u:
    case 0x02u:
        return 0x00u;

    case 0x05u:
        return 0x1Au;

    default:
        return 0xFFu;
    }
}

static bool test_cpm_io_verify(
    uint16_t base,
    const char *name) {

    unsigned int errors = 0u;

    for (unsigned int port = 0;
         port < 256u; ++port) {

        uint8_t expected =
            test_cpm_io_expected((uint8_t)port);

        uint8_t actual = mem[base + port];

        if (actual != expected) {

            printf(
                "%s IO[%02X]: actual=%02X expected=%02X\n",
                name,
                port,
                (unsigned)actual,
                (unsigned)expected);

            ++errors;
        }
    }

    printf("%s: checked=256 errors=%u %s\n",
           name,
           errors,
           errors == 0u ? "PASS" : "FAIL");

    return errors == 0u;
}

static void test_cpm_io_set_sentinels(void) {

    for (unsigned int i = 0;
         i < sizeof(io_test); ++i) {

        io_test[i] = (uint8_t)~i;
    }

    for (unsigned int i = 0;
         i < IO_SHARED_SIZE; ++i) {

        io_shared[i] = (uint8_t)(0xA0u + i);
    }
}

static bool test_cpm_io_check_sentinels(void) {

    unsigned int io_errors = 0u;
    unsigned int shared_errors = 0u;

    for (unsigned int i = 0;
         i < sizeof(io_test); ++i) {

        if (io_test[i] != (uint8_t)~i) {

            printf("io_test[%02X] modified\n", i);
            ++io_errors;
        }
    }

    for (unsigned int i = 0;
         i < IO_SHARED_SIZE; ++i) {

        if (io_shared[i] !=
            (uint8_t)(0xA0u + i)) {

            printf("io_shared[%02X] modified\n", i);
            ++shared_errors;
        }
    }

    printf("io_test retention: %s\n",
           io_errors == 0u ? "PASS" : "FAIL");

    printf("io_shared retention: %s\n",
           shared_errors == 0u ? "PASS" : "FAIL");

    return io_errors == 0u &&
           shared_errors == 0u;
}

int z80_test_main(void) {

    bool core1_started = false;
    bool stopped = false;
    bool before_ok;
    bool after_ok;
    bool retention_ok;

    uint32_t start_us;
    uint32_t elapsed_us;

    const char *phase = "Initialization";

    z80_gpio_init();

    stdio_init_all();
    cdc_wait_connected();

    printf("\n------ rp2350 start ------\n");
    printf("CP/M Step 3-2: Basic I/O service test\n");
    printf("Test mode: %u\n",
           (unsigned)Z80_TEST_8_3_MODE);

    z80_pio_init();
    z80_mem_init();

    //
    // Prepare test environment.
    // Core1 has not been launched.
    //

    phase = "Test preparation";

    io_shared_init();

    memset(mem, 0, sizeof(mem));

    z80_test_code();

    test_cpm_io_set_sentinels();

    atomic_store_explicit(
        &test_access_armed,
        false,
        memory_order_release);

    //
    // First execution and restart verification.
    //

    for (unsigned int run = 0;
         run < 2u; ++run) {

        printf("\nRun %u: start\n", run + 1u);

        //
        // Core1 is not running here.
        //

        memset(&mem[TEST_CPM_IO_BEFORE_ADDR],
               0xCC, 256u);

        memset(&mem[TEST_CPM_IO_AFTER_ADDR],
               0xCC, 256u);

        mem[TEST_CPM_IO_RESULT_ADDR] = 0x00u;

        atomic_store_explicit(
            &z80_write_result,
            0u,
            memory_order_relaxed);

        phase = "Z80 start/restart";

        start_us = time_us_32();

        if (run == 0u) {

            multicore_launch_core1(z80_core1_entry);
            core1_started = true;

        } else {

            stopped = false;

            if (!z80_request_restart()) {
                goto fail;
            }
        }

        stopped = false;

        phase = "Z80 execution";

        if (!test_cpm_io_wait_completion()) {
            goto fail;
        }

        elapsed_us =
            (uint32_t)(time_us_32() - start_us);

        //
        // Stop before inspecting memory.
        //

        phase = "Safe stop";

        if (!z80_request_stop() ||
            !test_check_stopped()) {

            goto fail;
        }

        stopped = true;

        printf("Z80 stopped: OK\n");

        printf("Z80 execution time: %" PRIu32 " us\n",
               elapsed_us);

        phase = "Completion marker";

        if (mem[TEST_CPM_IO_RESULT_ADDR] !=
            TEST_CPM_IO_PASS) {

            goto fail;
        }

        printf("Z80 completion marker: A5\n");

        //
        // Verify both readback areas.
        //

        phase = "I/O readback verification";

        before_ok = test_cpm_io_verify(
            TEST_CPM_IO_BEFORE_ADDR,
            "Before OUT");

        after_ok = test_cpm_io_verify(
            TEST_CPM_IO_AFTER_ADDR,
            "After OUT");

        retention_ok =
            test_cpm_io_check_sentinels();

        if (!before_ok ||
            !after_ok ||
            !retention_ok) {

            goto fail;
        }

        printf("Run %u: PASS\n", run + 1u);
    }

    //
    // Restore shared registers to idle state.
    // Core1 remains stopped.
    //

    io_shared_init();

    printf("\nMODE 14: PASS\n");

    while (true) {
        tight_loop_contents();
    }

fail:

    printf("\nMODE 14: FAIL\n");
    printf("Failed phase: %s\n", phase);

    if (core1_started && !stopped) {

        if (z80_request_stop() &&
            test_check_stopped()) {

            stopped = true;
        }
    }

    if (!core1_started || stopped) {

        io_shared_init();

    } else {

        atomic_store_explicit(
            &z80_restart_request,
            false,
            memory_order_release);

        atomic_store_explicit(
            &z80_reset_request,
            true,
            memory_order_release);

        printf("Safe stop not confirmed\n");
    }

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
#elif Z80_TEST_8_3_MODE == 15

static unsigned int vuart_test_count;
static unsigned int vuart_test_errors;

static void vuart_test_check(
    const char *name,
    unsigned int actual,
    unsigned int expected) {

    ++vuart_test_count;

    if (actual != expected) {

        ++vuart_test_errors;

        printf(
            "FAIL: %s actual=%02X expected=%02X\n",
            name, actual, expected);
    }
}

static void vuart_test_report(
    const char *name,
    unsigned int start_count,
    unsigned int start_errors) {

    unsigned int count =
        vuart_test_count - start_count;

    unsigned int errors =
        vuart_test_errors - start_errors;

    printf("%s: checks=%u errors=%u %s\n",
           name,
           count,
           errors,
           errors == 0u ? "PASS" : "FAIL");
}

static void vuart_test_status(void) {

    unsigned int start_count = vuart_test_count;
    unsigned int start_errors = vuart_test_errors;

    static const uint8_t expected[16] = {
        0x00, 0x01, 0x00, 0x00,
        0x02, 0x03, 0x02, 0x02,
        0x00, 0x01, 0x00, 0x00,
        0x00, 0x01, 0x00, 0x00};

    io_shared_init();

    for (unsigned int i = 0; i < 16u; ++i) {

        IO_VOLATILE(PUTCH_TXREADY) =
            (i >> 0) & 1u;

        IO_VOLATILE(PUTCH_TRIGGER) =
            (i >> 1) & 1u;

        IO_VOLATILE(GETCH_RXREADY) =
            (i >> 2) & 1u;

        IO_VOLATILE(GETCH_ACK) =
            (i >> 3) & 1u;

        vuart_test_check(
            "STATUS combination",
            vuart_read_status(),
            expected[i]);

        //
        // STATUS read must have no side effects.
        //

        vuart_test_check(
            "STATUS TXREADY retention",
            IO_VOLATILE(PUTCH_TXREADY),
            (i >> 0) & 1u);

        vuart_test_check(
            "STATUS TRIGGER retention",
            IO_VOLATILE(PUTCH_TRIGGER),
            (i >> 1) & 1u);

        vuart_test_check(
            "STATUS RXREADY retention",
            IO_VOLATILE(GETCH_RXREADY),
            (i >> 2) & 1u);

        vuart_test_check(
            "STATUS ACK retention",
            IO_VOLATILE(GETCH_ACK),
            (i >> 3) & 1u);
    }

    vuart_test_report(
        "A: STATUS",
        start_count, start_errors);
}

static void vuart_test_tx(void) {

    unsigned int start_count = vuart_test_count;
    unsigned int start_errors = vuart_test_errors;

    io_shared_init();

    IO_VOLATILE(PUTCH_DATA) = 0xCCu;

    //
    // B-1: Write without transmit grant.
    //

    vuart_write_data(0x55u);

    vuart_test_check(
        "TX no grant: DATA",
        IO_VOLATILE(PUTCH_DATA), 0xCCu);

    vuart_test_check(
        "TX no grant: TRIGGER",
        IO_VOLATILE(PUTCH_TRIGGER), 0u);

    vuart_test_check(
        "TX no grant: TXREADY",
        IO_VOLATILE(PUTCH_TXREADY), 0u);

    //
    // B-2: Core0 issues transmit grant.
    //

    IO_VOLATILE(PUTCH_TXREADY) = 1u;

    vuart_test_check(
        "TX grant: STATUS",
        vuart_read_status(), 0x01u);

    //
    // B-3: Core1 publishes transmit request.
    //

    vuart_write_data(0x55u);

    vuart_test_check(
        "TX publish: DATA",
        IO_VOLATILE(PUTCH_DATA), 0x55u);

    vuart_test_check(
        "TX publish: TRIGGER",
        IO_VOLATILE(PUTCH_TRIGGER), 1u);

    vuart_test_check(
        "TX publish: TXREADY",
        IO_VOLATILE(PUTCH_TXREADY), 1u);

    vuart_test_check(
        "TX publish: STATUS",
        vuart_read_status(), 0x00u);

    //
    // B-4: Reject another write while busy.
    //

    vuart_write_data(0xAAu);

    vuart_test_check(
        "TX busy: DATA retention",
        IO_VOLATILE(PUTCH_DATA), 0x55u);

    vuart_test_check(
        "TX busy: TRIGGER",
        IO_VOLATILE(PUTCH_TRIGGER), 1u);

    vuart_test_check(
        "TX busy: TXREADY",
        IO_VOLATILE(PUTCH_TXREADY), 1u);

    //
    // B-5: Core0 completion, intermediate state.
    //

    IO_VOLATILE(PUTCH_TXREADY) = 0u;

    vuart_test_check(
        "TX completing: STATUS",
        vuart_read_status(), 0x00u);

    vuart_write_data(0xAAu);

    vuart_test_check(
        "TX completing: DATA retention",
        IO_VOLATILE(PUTCH_DATA), 0x55u);

    //
    // B-6: Core0 completes request.
    //

    __dmb();

    IO_VOLATILE(PUTCH_TRIGGER) = 0u;

    vuart_test_check(
        "TX completed: STATUS",
        vuart_read_status(), 0x00u);

    //
    // B-7: Next transmit grant.
    //

    IO_VOLATILE(PUTCH_TXREADY) = 1u;

    vuart_test_check(
        "TX next grant: STATUS",
        vuart_read_status(), 0x01u);

    vuart_write_data(0xAAu);

    vuart_test_check(
        "TX next request: DATA",
        IO_VOLATILE(PUTCH_DATA), 0xAAu);

    vuart_test_check(
        "TX next request: TRIGGER",
        IO_VOLATILE(PUTCH_TRIGGER), 1u);

    vuart_test_report(
        "B: TX handshake",
        start_count, start_errors);
}

static void vuart_test_rx(void) {

    unsigned int start_count = vuart_test_count;
    unsigned int start_errors = vuart_test_errors;

    io_shared_init();

    IO_VOLATILE(GETCH_DATA) = 0xCCu;

    //
    // C-1: Read without receive data.
    //

    vuart_test_check(
        "RX empty: DATA",
        vuart_read_data(), 0x00u);

    vuart_test_check(
        "RX empty: ACK",
        IO_VOLATILE(GETCH_ACK), 0u);

    //
    // C-2: Core0 publishes receive data.
    //

    IO_VOLATILE(GETCH_DATA) = 0x55u;

    __dmb();

    IO_VOLATILE(GETCH_RXREADY) = 1u;

    vuart_test_check(
        "RX published: STATUS",
        vuart_read_status(), 0x02u);

    //
    // C-3: Core1 reads receive data.
    //

    vuart_test_check(
        "RX read: DATA",
        vuart_read_data(), 0x55u);

    vuart_test_check(
        "RX read: ACK",
        IO_VOLATILE(GETCH_ACK), 1u);

    vuart_test_check(
        "RX read: RXREADY",
        IO_VOLATILE(GETCH_RXREADY), 1u);

    vuart_test_check(
        "RX read: STATUS",
        vuart_read_status(), 0x00u);

    //
    // C-4: Reject duplicate read.
    //

    vuart_test_check(
        "RX duplicate read",
        vuart_read_data(), 0x00u);

    vuart_test_check(
        "RX duplicate: ACK",
        IO_VOLATILE(GETCH_ACK), 1u);

    //
    // C-5: Core0 completion, intermediate state.
    //

    IO_VOLATILE(GETCH_RXREADY) = 0u;

    vuart_test_check(
        "RX completing: STATUS",
        vuart_read_status(), 0x00u);

    vuart_test_check(
        "RX completing: DATA",
        vuart_read_data(), 0x00u);

    //
    // C-6: Core0 completes acknowledgement.
    //

    __dmb();

    IO_VOLATILE(GETCH_ACK) = 0u;

    vuart_test_check(
        "RX completed: STATUS",
        vuart_read_status(), 0x00u);

    //
    // C-7: Next receive data.
    //

    IO_VOLATILE(GETCH_DATA) = 0xAAu;

    __dmb();

    IO_VOLATILE(GETCH_RXREADY) = 1u;

    vuart_test_check(
        "RX next data: STATUS",
        vuart_read_status(), 0x02u);

    vuart_test_check(
        "RX next data: DATA",
        vuart_read_data(), 0xAAu);

    vuart_test_check(
        "RX next data: ACK",
        IO_VOLATILE(GETCH_ACK), 1u);

    vuart_test_report(
        "C: RX handshake",
        start_count, start_errors);
}

static void vuart_test_all_data(void) {

    unsigned int start_count = vuart_test_count;
    unsigned int start_errors = vuart_test_errors;

    io_shared_init();

    for (unsigned int i = 0; i < 256u; ++i) {

        uint8_t data = (uint8_t)i;

        //
        // TX test.
        //

        IO_VOLATILE(PUTCH_TXREADY) = 1u;

        vuart_write_data(data);

        vuart_test_check(
            "TX all data: DATA",
            IO_VOLATILE(PUTCH_DATA), data);

        vuart_test_check(
            "TX all data: TRIGGER",
            IO_VOLATILE(PUTCH_TRIGGER), 1u);

        vuart_test_check(
            "TX all data: STATUS",
            vuart_read_status(), 0x00u);

        //
        // Simulate Core0 TX completion.
        //

        IO_VOLATILE(PUTCH_TXREADY) = 0u;

        __dmb();

        IO_VOLATILE(PUTCH_TRIGGER) = 0u;

        //
        // RX test.
        //

        IO_VOLATILE(GETCH_DATA) = data;

        __dmb();

        IO_VOLATILE(GETCH_RXREADY) = 1u;

        vuart_test_check(
            "RX all data: STATUS",
            vuart_read_status(), 0x02u);

        vuart_test_check(
            "RX all data: DATA",
            vuart_read_data(), data);

        vuart_test_check(
            "RX all data: ACK",
            IO_VOLATILE(GETCH_ACK), 1u);

        vuart_test_check(
            "RX all data: duplicate read",
            vuart_read_data(), 0x00u);

        //
        // Simulate Core0 RX completion.
        //

        IO_VOLATILE(GETCH_RXREADY) = 0u;

        __dmb();

        IO_VOLATILE(GETCH_ACK) = 0u;
    }

    vuart_test_report(
        "D: All 256 data patterns",
        start_count, start_errors);
}

static void vuart_test_independence(void) {

    unsigned int start_count = vuart_test_count;
    unsigned int start_errors = vuart_test_errors;

    io_shared_init();

    //
    // Protect non-USART shared registers.
    //

    for (unsigned int i = 0x06u;
         i < IO_SHARED_SIZE; ++i) {

        io_shared[i] = (uint8_t)(0xA0u + i);
    }

    //
    // Both TX and RX ready.
    //

    IO_VOLATILE(PUTCH_TXREADY) = 1u;

    IO_VOLATILE(GETCH_DATA) = 0xAAu;

    __dmb();

    IO_VOLATILE(GETCH_RXREADY) = 1u;

    vuart_test_check(
        "TX/RX ready: STATUS",
        vuart_read_status(), 0x03u);

    //
    // Transmit must not affect receive state.
    //

    vuart_write_data(0x55u);

    vuart_test_check(
        "TX/RX after TX: STATUS",
        vuart_read_status(), 0x02u);

    vuart_test_check(
        "TX/RX after TX: RXDATA",
        IO_VOLATILE(GETCH_DATA), 0xAAu);

    vuart_test_check(
        "TX/RX after TX: RXREADY",
        IO_VOLATILE(GETCH_RXREADY), 1u);

    vuart_test_check(
        "TX/RX after TX: ACK",
        IO_VOLATILE(GETCH_ACK), 0u);

    //
    // Receive must not affect transmit state.
    //

    vuart_test_check(
        "TX/RX read DATA",
        vuart_read_data(), 0xAAu);

    vuart_test_check(
        "TX/RX after RX: STATUS",
        vuart_read_status(), 0x00u);

    vuart_test_check(
        "TX/RX after RX: TXDATA",
        IO_VOLATILE(PUTCH_DATA), 0x55u);

    vuart_test_check(
        "TX/RX after RX: TRIGGER",
        IO_VOLATILE(PUTCH_TRIGGER), 1u);

    vuart_test_check(
        "TX/RX after RX: TXREADY",
        IO_VOLATILE(PUTCH_TXREADY), 1u);

    //
    // Check non-USART shared registers.
    //

    for (unsigned int i = 0x06u;
         i < IO_SHARED_SIZE; ++i) {

        vuart_test_check(
            "Non-USART register retention",
            io_shared[i],
            (uint8_t)(0xA0u + i));
    }

    vuart_test_report(
        "E: Register independence",
        start_count, start_errors);
}

int z80_test_main(void) {

    z80_gpio_init();

    stdio_init_all();
    cdc_wait_connected();

    printf("\n------ rp2350 start ------\n");
    printf("CP/M Step 3-3: Virtual USART unit test\n");
    printf("Test mode: %u\n",
           (unsigned)Z80_TEST_8_3_MODE);

    //
    // Core1 is not launched.
    // Z80 remains in RESET.
    //

    vuart_test_count = 0u;
    vuart_test_errors = 0u;

    io_shared_init();

    uint32_t start_us = time_us_32();

    vuart_test_status();
    vuart_test_tx();
    vuart_test_rx();
    vuart_test_all_data();
    vuart_test_independence();

    uint32_t elapsed_us =
        (uint32_t)(time_us_32() - start_us);

    //
    // Restore shared registers.
    //

    io_shared_init();

    printf("\nTotal checks: %u\n",
           vuart_test_count);

    printf("Total errors: %u\n",
           vuart_test_errors);

    printf("Elapsed time: %" PRIu32 " us\n",
           elapsed_us);

    printf("MODE 15: %s\n",
           vuart_test_errors == 0u
               ? "PASS"
               : "FAIL");

    while (true) {
        tight_loop_contents();
    }
}

#elif Z80_TEST_8_3_MODE == 16

static unsigned int fdc_test_count;
static unsigned int fdc_test_errors;

static void fdc_test_check(
    const char *name,
    unsigned int actual,
    unsigned int expected) {

    ++fdc_test_count;

    if (actual != expected) {

        ++fdc_test_errors;

        // Limit error output.
        if (fdc_test_errors <= 32u) {

            printf(
                "FAIL: %s actual=%04X expected=%04X\n",
                name, actual, expected);
        }
    }
}

static void fdc_test_report(
    const char *name,
    unsigned int start_count,
    unsigned int start_errors) {

    unsigned int count =
        fdc_test_count - start_count;

    unsigned int errors =
        fdc_test_errors - start_errors;

    printf("%s: checks=%u errors=%u %s\n",
           name,
           count,
           errors,
           errors == 0u ? "PASS" : "FAIL");
}

static void fdc_test_set_dma(uint16_t address) {

    cpm_io_write(DMAL, (uint8_t)address);
    cpm_io_write(DMAH, (uint8_t)(address >> 8));
}

static void fdc_test_set_params(
    uint8_t drive,
    uint8_t track,
    uint8_t sector,
    uint16_t dma) {

    cpm_io_write(FDCD, drive);
    cpm_io_write(FDCT, track);
    cpm_io_write(FDCS, sector);

    fdc_test_set_dma(dma);
}

static void fdc_test_check_result(
    const char *name,
    uint8_t expected_error) {

    uint8_t expected_status =
        expected_error == FLP_ERR_OK ? 0u : 1u;

    fdc_test_check(
        name,
        cpm_io_read(FDCST),
        expected_status);

    fdc_test_check(
        name,
        cpm_io_get_last_error(),
        expected_error);
}

static void fdc_test_execute(
    const char *name,
    uint8_t command,
    uint8_t expected_error) {

    cpm_io_write(FDCOP, command);

    fdc_test_check_result(name, expected_error);
}

static void fdc_test_initial_values(void) {

    unsigned int start_count = fdc_test_count;
    unsigned int start_errors = fdc_test_errors;

    cpm_io_init();

    fdc_test_check(
        "Initial FDCD", cpm_io_read(FDCD), 0u);

    fdc_test_check(
        "Initial FDCT", cpm_io_read(FDCT), 0u);

    fdc_test_check(
        "Initial FDCS", cpm_io_read(FDCS), 1u);

    fdc_test_check(
        "Initial DMAL", cpm_io_read(DMAL), 0x80u);

    fdc_test_check(
        "Initial DMAH", cpm_io_read(DMAH), 0u);

    fdc_test_check(
        "Initial FDCOP", cpm_io_read(FDCOP), 0xFFu);

    fdc_test_check_result(
        "Initial status", FLP_ERR_OK);

    fdc_test_report(
        "A: Initial values",
        start_count, start_errors);
}

static void fdc_test_registers(void) {

    unsigned int start_count = fdc_test_count;
    unsigned int start_errors = fdc_test_errors;

    static const uint8_t ports[] = {
        FDCD, FDCT, FDCS, DMAL, DMAH};

    cpm_io_init();

    for (unsigned int p = 0;
         p < sizeof(ports) / sizeof(ports[0]);
         ++p) {

        for (unsigned int i = 0; i < 256u; ++i) {

            cpm_io_write(ports[p], (uint8_t)i);

            fdc_test_check(
                "Register readback",
                cpm_io_read(ports[p]),
                i);
        }
    }

    fdc_test_report(
        "B: Register readback",
        start_count, start_errors);
}

static void fdc_test_drives(void) {

    unsigned int start_count = fdc_test_count;
    unsigned int start_errors = fdc_test_errors;

    cpm_io_init();

    for (unsigned int i = 0; i < 256u; ++i) {

        uint8_t expected =
            i <= 1u ? FLP_ERR_OK : FLP_ERR_DRIVE;

        cpm_io_write(FDCD, (uint8_t)i);

        fdc_test_check(
            "Drive retention",
            cpm_io_read(FDCD), i);

        fdc_test_check_result(
            "Drive selection", expected);

        fdc_test_execute(
            "Drive READ", 0u, expected);

        fdc_test_execute(
            "Drive WRITE", 1u, expected);
    }

    fdc_test_report(
        "C: Drive validation",
        start_count, start_errors);
}

static void fdc_test_tracks(void) {

    unsigned int start_count = fdc_test_count;
    unsigned int start_errors = fdc_test_errors;

    cpm_io_init();

    for (unsigned int i = 0; i < 256u; ++i) {

        uint8_t expected =
            i <= 76u ? FLP_ERR_OK : FLP_ERR_CHS;

        cpm_io_write(FDCT, (uint8_t)i);

        fdc_test_execute(
            "Track READ", 0u, expected);

        fdc_test_execute(
            "Track WRITE", 1u, expected);
    }

    fdc_test_report(
        "D: Track validation",
        start_count, start_errors);
}

static void fdc_test_sectors(void) {

    unsigned int start_count = fdc_test_count;
    unsigned int start_errors = fdc_test_errors;

    cpm_io_init();

    for (unsigned int i = 0; i < 256u; ++i) {

        uint8_t expected =
            (i >= 1u && i <= 26u)
                ? FLP_ERR_OK
                : FLP_ERR_CHS;

        cpm_io_write(FDCS, (uint8_t)i);

        fdc_test_execute(
            "Sector READ", 0u, expected);

        fdc_test_execute(
            "Sector WRITE", 1u, expected);
    }

    fdc_test_report(
        "E: Sector validation",
        start_count, start_errors);
}

static void fdc_test_dma(void) {

    unsigned int start_count = fdc_test_count;
    unsigned int start_errors = fdc_test_errors;

    cpm_io_init();

    for (uint32_t i = 0; i < 65536u; ++i) {

        uint8_t expected =
            i <= 0xFF80u
                ? FLP_ERR_OK
                : FLP_ERR_BUFFER;

        fdc_test_set_dma((uint16_t)i);

        fdc_test_check(
            "DMA low",
            cpm_io_read(DMAL),
            i & 0xFFu);

        fdc_test_check(
            "DMA high",
            cpm_io_read(DMAH),
            i >> 8);

        fdc_test_execute(
            "DMA READ", 0u, expected);

        fdc_test_execute(
            "DMA WRITE", 1u, expected);
    }

    fdc_test_report(
        "F: DMA validation",
        start_count, start_errors);
}

static void fdc_test_commands(void) {

    unsigned int start_count = fdc_test_count;
    unsigned int start_errors = fdc_test_errors;

    cpm_io_init();

    for (unsigned int i = 0; i < 256u; ++i) {

        uint8_t expected =
            i <= 1u
                ? FLP_ERR_OK
                : FLP_ERR_COMMAND;

        fdc_test_execute(
            "Command validation",
            (uint8_t)i,
            expected);

        fdc_test_check(
            "FDCOP readback",
            cpm_io_read(FDCOP),
            0xFFu);
    }

    fdc_test_report(
        "G: Command validation",
        start_count, start_errors);
}

static void fdc_test_priority(void) {

    unsigned int start_count = fdc_test_count;
    unsigned int start_errors = fdc_test_errors;

    cpm_io_init();

    fdc_test_set_params(
        0xFFu, 0xFFu, 0xFFu, 0xFFFFu);

    fdc_test_execute(
        "Priority COMMAND",
        0xFFu, FLP_ERR_COMMAND);

    fdc_test_execute(
        "Priority DRIVE",
        0u, FLP_ERR_DRIVE);

    cpm_io_write(FDCD, 0u);

    fdc_test_execute(
        "Priority track CHS",
        0u, FLP_ERR_CHS);

    cpm_io_write(FDCT, 0u);

    fdc_test_execute(
        "Priority sector CHS",
        0u, FLP_ERR_CHS);

    cpm_io_write(FDCS, 1u);

    fdc_test_execute(
        "Priority BUFFER",
        0u, FLP_ERR_BUFFER);

    fdc_test_set_dma(0xFF80u);

    fdc_test_execute(
        "Priority OK",
        0u, FLP_ERR_OK);

    fdc_test_report(
        "H: Error priority",
        start_count, start_errors);
}

static void fdc_test_status_retention(void) {

    unsigned int start_count = fdc_test_count;
    unsigned int start_errors = fdc_test_errors;

    cpm_io_init();

    //
    // Generate a COMMAND error.
    //

    fdc_test_execute(
        "Generate COMMAND error",
        0xFFu, FLP_ERR_COMMAND);

    //
    // Repeated status reads must not clear errors.
    //

    for (unsigned int i = 0; i < 16u; ++i) {

        fdc_test_check_result(
            "Repeated status read",
            FLP_ERR_COMMAND);
    }

    //
    // FDCST writes must be ignored.
    //

    for (unsigned int i = 0; i < 256u; ++i) {

        cpm_io_write(FDCST, (uint8_t)i);

        fdc_test_check_result(
            "Status write ignored",
            FLP_ERR_COMMAND);
    }

    //
    // Parameter writes must retain status.
    //

    static const uint8_t ports[] = {
        FDCT, FDCS, DMAL, DMAH};

    for (unsigned int p = 0;
         p < sizeof(ports) / sizeof(ports[0]);
         ++p) {

        for (unsigned int i = 0; i < 256u; ++i) {

            cpm_io_write(ports[p], (uint8_t)i);

            fdc_test_check_result(
                "Parameter status retention",
                FLP_ERR_COMMAND);
        }
    }

    //
    // Valid drive selection clears errors.
    //

    cpm_io_write(FDCD, 1u);

    fdc_test_check_result(
        "Valid drive clears error",
        FLP_ERR_OK);

    //
    // Other invalid parameters still remain.
    //

    fdc_test_execute(
        "Revalidate CHS",
        0u, FLP_ERR_CHS);

    cpm_io_write(FDCT, 76u);
    cpm_io_write(FDCS, 26u);

    fdc_test_check_result(
        "CHS error retained",
        FLP_ERR_CHS);

    fdc_test_execute(
        "Revalidate DMA",
        0u, FLP_ERR_BUFFER);

    fdc_test_set_dma(0xFF80u);

    fdc_test_check_result(
        "BUFFER error retained",
        FLP_ERR_BUFFER);

    fdc_test_execute(
        "Recover by valid READ",
        0u, FLP_ERR_OK);

    fdc_test_execute(
        "Valid WRITE",
        1u, FLP_ERR_OK);

    fdc_test_report(
        "I: Status retention",
        start_count, start_errors);
}

static void fdc_test_independence(void) {

    unsigned int start_count = fdc_test_count;
    unsigned int start_errors = fdc_test_errors;

    //
    // Prepare memory sentinels.
    //

    for (uint32_t i = 0; i < 65536u; ++i) {

        mem[i] = (uint8_t)(i ^ (i >> 8));
    }

    for (unsigned int i = 0; i < 256u; ++i) {

        io_test[i] = (uint8_t)(i ^ 0xFFu);
    }

    for (unsigned int i = 0;
         i < IO_SHARED_SIZE; ++i) {

        io_shared[i] = (uint8_t)(0xA0u + i);
    }

    //
    // Initialization must not affect other regions.
    //

    cpm_io_init();

    //
    // Valid READ/WRITE operations.
    //

    static const uint16_t dma_addresses[] = {
        0x0000u,
        0x0080u,
        0x4000u,
        0xE000u,
        0xFF80u};

    for (unsigned int i = 0;
         i < sizeof(dma_addresses) /
                 sizeof(dma_addresses[0]);
         ++i) {

        fdc_test_set_params(
            1u, 76u, 26u, dma_addresses[i]);

        fdc_test_execute(
            "Independent READ",
            0u, FLP_ERR_OK);

        fdc_test_execute(
            "Independent WRITE",
            1u, FLP_ERR_OK);
    }

    //
    // Invalid operations.
    //

    fdc_test_execute(
        "Independent COMMAND error",
        0xFFu, FLP_ERR_COMMAND);

    cpm_io_write(FDCD, 0xFFu);

    fdc_test_execute(
        "Independent DRIVE error",
        0u, FLP_ERR_DRIVE);

    cpm_io_write(FDCD, 0u);
    cpm_io_write(FDCT, 0xFFu);

    fdc_test_execute(
        "Independent CHS error",
        0u, FLP_ERR_CHS);

    cpm_io_write(FDCT, 0u);

    fdc_test_set_dma(0xFFFFu);

    fdc_test_execute(
        "Independent BUFFER error",
        0u, FLP_ERR_BUFFER);

    //
    // Verify all memory regions.
    //

    for (uint32_t i = 0; i < 65536u; ++i) {

        fdc_test_check(
            "Memory retention",
            mem[i],
            (uint8_t)(i ^ (i >> 8)));
    }

    for (unsigned int i = 0; i < 256u; ++i) {

        fdc_test_check(
            "io_test retention",
            io_test[i],
            (uint8_t)(i ^ 0xFFu));
    }

    for (unsigned int i = 0;
         i < IO_SHARED_SIZE; ++i) {

        fdc_test_check(
            "io_shared retention",
            io_shared[i],
            (uint8_t)(0xA0u + i));
    }

    io_shared_init();

    fdc_test_report(
        "J: Independence",
        start_count, start_errors);
}

static void fdc_test_reset(void) {

    unsigned int start_count = fdc_test_count;
    unsigned int start_errors = fdc_test_errors;

    cpm_io_init();

    //
    // Modify all FDC state.
    //

    fdc_test_set_params(
        0xFFu, 76u, 26u, 0x1234u);

    fdc_test_execute(
        "Pre-reset error",
        0u, FLP_ERR_DRIVE);

    //
    // Simulate FDC initialization on Z80 RESET.
    //

    cpm_io_init();

    fdc_test_check(
        "Reset FDCD", cpm_io_read(FDCD), 0u);

    fdc_test_check(
        "Reset FDCT", cpm_io_read(FDCT), 0u);

    fdc_test_check(
        "Reset FDCS", cpm_io_read(FDCS), 1u);

    fdc_test_check(
        "Reset DMAL", cpm_io_read(DMAL), 0x80u);

    fdc_test_check(
        "Reset DMAH", cpm_io_read(DMAH), 0u);

    fdc_test_check(
        "Reset FDCOP", cpm_io_read(FDCOP), 0xFFu);

    fdc_test_check_result(
        "Reset status",
        FLP_ERR_OK);

    fdc_test_execute(
        "Post-reset READ",
        0u, FLP_ERR_OK);

    fdc_test_execute(
        "Post-reset WRITE",
        1u, FLP_ERR_OK);

    fdc_test_report(
        "K: Reset initialization",
        start_count, start_errors);
}

int z80_test_main(void) {

    z80_gpio_init();

    stdio_init_all();
    cdc_wait_connected();

    printf("\n------ rp2350 start ------\n");
    printf("CP/M Step 3-4: Virtual FDC unit test\n");
    printf("Test mode: %u\n",
           (unsigned)Z80_TEST_8_3_MODE);

    //
    // Core1 is not launched.
    // Z80 remains in RESET.
    //

    fdc_test_count = 0u;
    fdc_test_errors = 0u;

    io_shared_init();

    uint32_t start_us = time_us_32();

    fdc_test_initial_values();
    fdc_test_registers();
    fdc_test_drives();
    fdc_test_tracks();
    fdc_test_sectors();
    fdc_test_dma();
    fdc_test_commands();
    fdc_test_priority();
    fdc_test_status_retention();
    fdc_test_independence();
    fdc_test_reset();

    uint32_t elapsed_us =
        (uint32_t)(time_us_32() - start_us);

    //
    // Restore FDC and shared registers.
    //

    cpm_io_init();
    io_shared_init();

    printf("\nTotal checks: %u\n",
           fdc_test_count);

    printf("Total errors: %u\n",
           fdc_test_errors);

    printf("Elapsed time: %" PRIu32 " us\n",
           elapsed_us);

    printf("MODE 16: %s\n",
           fdc_test_errors == 0u
               ? "PASS"
               : "FAIL");

    while (true) {
        tight_loop_contents();
    }
}

#elif Z80_TEST_8_3_MODE == 17

static unsigned int cpm17_count;
static unsigned int cpm17_errors;

//
// Diagnostic context.
//

static unsigned int cpm17_port;
static unsigned int cpm17_data;

static void cpm17_check(
    const char *name,
    unsigned int actual,
    unsigned int expected) {

    ++cpm17_count;

    if (actual != expected) {

        ++cpm17_errors;

        if (cpm17_errors <= 32u) {

            printf(
                "FAIL: %s port=%02X data=%02X "
                "actual=%04X expected=%04X\n",
                name,
                cpm17_port,
                cpm17_data,
                actual,
                expected);
        }
    }
}

static void cpm17_report(
    const char *name,
    unsigned int start_count,
    unsigned int start_errors) {

    unsigned int count =
        cpm17_count - start_count;

    unsigned int errors =
        cpm17_errors - start_errors;

    printf("%s: checks=%u errors=%u %s\n",
           name,
           count,
           errors,
           errors == 0u ? "PASS" : "FAIL");
}

static uint8_t cpm17_expected_initial(
    uint8_t port) {

    switch (port) {

    case 0x00u:
    case 0x01u:
    case 0x02u:
    case 0x0Au:
    case 0x0Bu:
    case 0x0Eu:
    case 0x10u:
        return 0x00u;

    case 0x05u:
        return 0x1Au;

    case 0x0Cu:
        return 0x01u;

    case 0x0Fu:
        return 0x80u;

    default:
        return 0xFFu;
    }
}

static void cpm17_set_fdc(
    uint8_t drive,
    uint8_t track,
    uint8_t sector,
    uint16_t dma) {

    cpm_io_write(0x0Au, drive);
    cpm_io_write(0x0Bu, track);
    cpm_io_write(0x0Cu, sector);
    cpm_io_write(0x0Fu, (uint8_t)dma);
    cpm_io_write(0x10u, (uint8_t)(dma >> 8));
}

static void cpm17_check_fdc(
    uint8_t drive,
    uint8_t track,
    uint8_t sector,
    uint16_t dma,
    uint8_t error) {

    cpm17_check(
        "FDCD", cpm_io_read(0x0Au), drive);

    cpm17_check(
        "FDCT", cpm_io_read(0x0Bu), track);

    cpm17_check(
        "FDCS", cpm_io_read(0x0Cu), sector);

    cpm17_check(
        "DMAL", cpm_io_read(0x0Fu),
        dma & 0xFFu);

    cpm17_check(
        "DMAH", cpm_io_read(0x10u),
        dma >> 8);

    cpm17_check(
        "FDCST", cpm_io_read(0x0Eu),
        error == 0u ? 0u : 1u);

    cpm17_check(
        "FDCOP", cpm_io_read(0x0Du), 0xFFu);

    cpm17_check(
        "FDC last error",
        cpm_io_get_last_error(), error);
}

#define CPM17_USART_REG_COUNT 6u

static void cpm17_save_usart(
    uint8_t *saved) {

    for (unsigned int i = 0;
         i < CPM17_USART_REG_COUNT;
         ++i) {

        saved[i] = io_shared[i];
    }
}

static void cpm17_check_usart(
    const uint8_t *expected) {

    for (unsigned int i = 0;
         i < CPM17_USART_REG_COUNT;
         ++i) {

        cpm17_check(
            "USART register retention",
            io_shared[i],
            expected[i]);
    }
}

static void cpm17_tx_grant(void) {

    IO_VOLATILE(PUTCH_TXREADY) = 1u;
}

static void cpm17_tx_complete(void) {

    IO_VOLATILE(PUTCH_TXREADY) = 0u;

    __dmb();

    IO_VOLATILE(PUTCH_TRIGGER) = 0u;
}

static void cpm17_rx_publish(uint8_t data) {

    IO_VOLATILE(GETCH_DATA) = data;

    __dmb();

    IO_VOLATILE(GETCH_RXREADY) = 1u;
}

static void cpm17_rx_complete(void) {

    IO_VOLATILE(GETCH_RXREADY) = 0u;

    __dmb();

    IO_VOLATILE(GETCH_ACK) = 0u;
}

static void cpm17_test_initial_read(void) {

    unsigned int start_count = cpm17_count;
    unsigned int start_errors = cpm17_errors;

    io_shared_init();
    cpm_io_init();

    for (unsigned int pass = 0;
         pass < 2u;
         ++pass) {

        for (unsigned int p = 0;
             p < 256u;
             ++p) {

            cpm17_port = p;
            cpm17_data = 0u;

            cpm17_check(
                "Initial port read",
                cpm_io_read((uint8_t)p),
                cpm17_expected_initial(
                    (uint8_t)p));
        }
    }

    cpm17_report(
        "A: Initial port read",
        start_count, start_errors);
}

static void cpm17_test_write_dispatch(void) {

    unsigned int start_count = cpm17_count;
    unsigned int start_errors = cpm17_errors;

    for (unsigned int p = 0;
         p < 256u;
         ++p) {

        uint8_t expected_shared[IO_SHARED_SIZE] = {0};

        uint8_t expected_error = 0u;

        io_shared_init();
        cpm_io_init();

        cpm17_tx_grant();

        expected_shared[PUTCH_TXREADY] = 1u;

        cpm17_port = p;
        cpm17_data = 0x55u;

        cpm_io_write((uint8_t)p, 0x55u);

        //
        // Expected shared register changes.
        //

        if (p == 0x01u) {

            expected_shared[PUTCH_DATA] = 0x55u;
            expected_shared[PUTCH_TRIGGER] = 1u;
        }

        //
        // Expected FDC errors.
        //

        if (p == 0x0Au) {

            expected_error = 2u;

        } else if (p == 0x0Du) {

            expected_error = 1u;
        }

        //
        // Verify all 256 port responses.
        //

        for (unsigned int q = 0;
             q < 256u;
             ++q) {

            uint8_t expected =
                cpm17_expected_initial((uint8_t)q);

            if (q == 0x00u) {

                expected =
                    p == 0x01u ? 0u : 1u;

            } else if (
                q == p &&
                (p == 0x0Au ||
                 p == 0x0Bu ||
                 p == 0x0Cu ||
                 p == 0x0Fu ||
                 p == 0x10u)) {

                expected = 0x55u;

            } else if (q == 0x0Eu) {

                expected =
                    expected_error == 0u ? 0u : 1u;
            }

            cpm17_check(
                "OUT dispatch readback",
                cpm_io_read((uint8_t)q),
                expected);
        }

        cpm17_check(
            "OUT dispatch last error",
            cpm_io_get_last_error(),
            expected_error);

        //
        // Verify all shared registers.
        //

        for (unsigned int i = 0;
             i < IO_SHARED_SIZE;
             ++i) {

            cpm17_check(
                "OUT dispatch shared",
                io_shared[i],
                expected_shared[i]);
        }
    }

    cpm17_report(
        "B: OUT dispatch",
        start_count, start_errors);
}

static void cpm17_test_usart(void) {

    unsigned int start_count = cpm17_count;
    unsigned int start_errors = cpm17_errors;

    static const uint8_t patterns[] = {
        0x00u, 0x55u, 0xAAu, 0xFFu};

    for (unsigned int i = 0;
         i < sizeof(patterns);
         ++i) {

        uint8_t data = patterns[i];

        cpm17_port = 0x01u;
        cpm17_data = data;

        io_shared_init();
        cpm_io_init();

        IO_VOLATILE(PUTCH_DATA) = 0xCCu;

        //
        // TX without grant.
        //

        cpm17_check(
            "TX initial status",
            cpm_io_read(0x00u), 0u);

        cpm_io_write(0x01u, data);

        cpm17_check(
            "TX rejected data",
            IO_VOLATILE(PUTCH_DATA), 0xCCu);

        cpm17_check(
            "TX rejected trigger",
            IO_VOLATILE(PUTCH_TRIGGER), 0u);

        //
        // TX with grant.
        //

        cpm17_tx_grant();

        cpm17_check(
            "TX ready",
            cpm_io_read(0x00u), 1u);

        cpm_io_write(0x01u, data);

        cpm17_check(
            "TX accepted data",
            IO_VOLATILE(PUTCH_DATA), data);

        cpm17_check(
            "TX accepted trigger",
            IO_VOLATILE(PUTCH_TRIGGER), 1u);

        cpm17_check(
            "TX busy status",
            cpm_io_read(0x00u), 0u);

        //
        // Reject a second write while busy.
        //

        cpm_io_write(
            0x01u, (uint8_t)(data ^ 0xFFu));

        cpm17_check(
            "TX busy data retention",
            IO_VOLATILE(PUTCH_DATA), data);

        cpm17_tx_complete();

        cpm17_check(
            "TX complete status",
            cpm_io_read(0x00u), 0u);

        cpm17_tx_grant();

        cpm17_check(
            "TX next grant",
            cpm_io_read(0x00u), 1u);

        //
        // RX empty.
        //

        io_shared_init();

        cpm17_check(
            "RX empty data",
            cpm_io_read(0x01u), 0u);

        //
        // RX publish.
        //

        cpm17_rx_publish(data);

        cpm17_check(
            "RX ready",
            cpm_io_read(0x00u), 2u);

        cpm17_check(
            "RX repeated status",
            cpm_io_read(0x00u), 2u);

        cpm17_check(
            "RX received data",
            cpm_io_read(0x01u), data);

        cpm17_check(
            "RX ACK",
            IO_VOLATILE(GETCH_ACK), 1u);

        cpm17_check(
            "RX consumed status",
            cpm_io_read(0x00u), 0u);

        cpm17_check(
            "RX duplicate read",
            cpm_io_read(0x01u), 0u);

        cpm17_rx_complete();

        cpm17_check(
            "RX complete ACK",
            IO_VOLATILE(GETCH_ACK), 0u);

        cpm17_check(
            "RX complete status",
            cpm_io_read(0x00u), 0u);

        //
        // Simultaneous TX/RX readiness.
        //

        cpm17_tx_grant();
        cpm17_rx_publish(data);

        cpm17_check(
            "TX/RX ready",
            cpm_io_read(0x00u), 3u);
    }

    cpm17_report(
        "C: USART port access",
        start_count, start_errors);
}

static void cpm17_test_fdc(void) {

    unsigned int start_count = cpm17_count;
    unsigned int start_errors = cpm17_errors;

    static const struct {
        uint8_t drive;
        uint8_t track;
        uint8_t sector;
        uint16_t dma;
        uint8_t command;
        uint8_t error;
    } cases[] = {

        {0u, 0u, 1u, 0x0080u, 0u, 0u},
        {1u, 76u, 26u, 0xFF80u, 1u, 0u},
        {2u, 0u, 1u, 0x0080u, 0u, 2u},
        {0u, 77u, 1u, 0x0080u, 0u, 3u},
        {0u, 0u, 0u, 0x0080u, 0u, 3u},
        {0u, 0u, 1u, 0xFF81u, 1u, 4u},
        {0u, 0u, 1u, 0x0080u, 0xFFu, 1u},
        {0u, 0u, 1u, 0xE000u, 0u, 0u}};

    cpm_io_init();

    for (unsigned int i = 0;
         i < sizeof(cases) / sizeof(cases[0]);
         ++i) {

        cpm17_port = 0x0Du;
        cpm17_data = cases[i].command;

        cpm17_set_fdc(
            cases[i].drive,
            cases[i].track,
            cases[i].sector,
            cases[i].dma);

        cpm_io_write(
            0x0Du, cases[i].command);

        cpm17_check_fdc(
            cases[i].drive,
            cases[i].track,
            cases[i].sector,
            cases[i].dma,
            cases[i].error);
    }

    cpm17_report(
        "D: FDC port access",
        start_count, start_errors);
}

static void cpm17_check_fdc_sentinel(void) {

    cpm17_check_fdc(
        1u, 76u, 26u, 0x1234u, 1u);
}

static void cpm17_test_usart_to_fdc(void) {

    unsigned int start_count = cpm17_count;
    unsigned int start_errors = cpm17_errors;

    io_shared_init();
    cpm_io_init();

    cpm17_set_fdc(
        1u, 76u, 26u, 0x1234u);

    cpm_io_write(0x0Du, 0xFFu);

    cpm17_check_fdc_sentinel();

    cpm17_port = 0x01u;
    cpm17_data = 0x55u;

    //
    // Rejected TX.
    //

    cpm_io_write(0x01u, 0x55u);

    cpm17_check_fdc_sentinel();

    //
    // Accepted TX.
    //

    cpm17_tx_grant();
    cpm_io_write(0x01u, 0x55u);

    cpm17_check_fdc_sentinel();

    //
    // TX busy write.
    //

    cpm_io_write(0x01u, 0xAAu);

    cpm17_check_fdc_sentinel();

    //
    // TX completion.
    //

    cpm17_tx_complete();

    cpm17_check_fdc_sentinel();

    //
    // RX publication and status read.
    //

    cpm17_rx_publish(0xAAu);

    cpm17_check(
        "RX status",
        cpm_io_read(0x00u), 2u);

    cpm17_check_fdc_sentinel();

    //
    // RX consumption.
    //

    cpm17_check(
        "RX data",
        cpm_io_read(0x01u), 0xAAu);

    cpm17_check_fdc_sentinel();

    //
    // Duplicate RX read.
    //

    cpm17_check(
        "RX duplicate",
        cpm_io_read(0x01u), 0u);

    cpm17_check_fdc_sentinel();

    //
    // RX completion.
    //

    cpm17_rx_complete();

    cpm17_check_fdc_sentinel();

    cpm17_report(
        "E: USART to FDC independence",
        start_count, start_errors);
}

static void cpm17_set_usart_state(
    unsigned int state) {

    static const uint8_t states[4][4] = {

        // TXREADY, TRIGGER, RXREADY, ACK

        {0u, 0u, 0u, 0u},
        {1u, 0u, 1u, 0u},
        {1u, 1u, 1u, 1u},
        {0u, 1u, 0u, 1u}};

    io_shared_init();

    IO_VOLATILE(PUTCH_DATA) = 0x55u;
    IO_VOLATILE(GETCH_DATA) = 0xAAu;

    IO_VOLATILE(PUTCH_TXREADY) =
        states[state][0];

    IO_VOLATILE(PUTCH_TRIGGER) =
        states[state][1];

    IO_VOLATILE(GETCH_RXREADY) =
        states[state][2];

    IO_VOLATILE(GETCH_ACK) =
        states[state][3];
}

static void cpm17_test_fdc_to_usart(void) {

    unsigned int start_count = cpm17_count;
    unsigned int start_errors = cpm17_errors;

    for (unsigned int state = 0;
         state < 4u;
         ++state) {

        uint8_t saved[CPM17_USART_REG_COUNT];

        uint8_t expected_status =
            state == 1u ? 3u : 0u;

        cpm17_set_usart_state(state);
        cpm_io_init();

        cpm17_save_usart(saved);

        cpm17_check(
            "Initial USART status",
            cpm_io_read(0x00u),
            expected_status);

        static const struct {
            uint8_t port;
            uint8_t data;
        } operations[] = {

            {0x0Au, 1u},
            {0x0Bu, 76u},
            {0x0Cu, 26u},
            {0x0Fu, 0x80u},
            {0x10u, 0xFFu},

            // Valid READ / WRITE.
            {0x0Du, 0u},
            {0x0Du, 1u},

            // Invalid command.
            {0x0Du, 0xFFu},

            // Invalid drive.
            {0x0Au, 0xFFu},
            {0x0Du, 0u},

            // Restore drive, invalid CHS.
            {0x0Au, 0u},
            {0x0Bu, 0xFFu},
            {0x0Du, 0u},

            // Restore track, invalid DMA.
            {0x0Bu, 0u},
            {0x0Fu, 0x81u},
            {0x0Du, 0u}};

        for (unsigned int i = 0;
             i < sizeof(operations) /
                     sizeof(operations[0]);
             ++i) {

            cpm17_port = operations[i].port;
            cpm17_data = operations[i].data;

            cpm_io_write(
                operations[i].port,
                operations[i].data);

            cpm17_check_usart(saved);

            cpm17_check(
                "USART status retention",
                cpm_io_read(0x00u),
                expected_status);
        }
    }

    cpm17_report(
        "F: FDC to USART independence",
        start_count, start_errors);
}

static bool cpm17_is_ignored_port(
    uint8_t port) {

    switch (port) {

    case 0x01u: // USART_DATA
    case 0x0Au: // FDCD
    case 0x0Bu: // FDCT
    case 0x0Cu: // FDCS
    case 0x0Du: // FDCOP
    case 0x0Fu: // DMAL
    case 0x10u: // DMAH
        return false;

    default:
        return true;
    }
}

static void cpm17_test_ignored_writes(void) {

    unsigned int start_count = cpm17_count;
    unsigned int start_errors = cpm17_errors;

    unsigned int port_count = 0u;
    unsigned int write_count = 0u;

    uint8_t saved[CPM17_USART_REG_COUNT];

    io_shared_init();
    cpm_io_init();

    //
    // Prepare FDC sentinel with an error.
    //

    cpm17_set_fdc(
        1u, 76u, 26u, 0x1234u);

    cpm_io_write(0x0Du, 0xFFu);

    //
    // Prepare both TX and RX readiness.
    //

    IO_VOLATILE(PUTCH_DATA) = 0xCCu;

    cpm17_tx_grant();
    cpm17_rx_publish(0xAAu);

    cpm17_save_usart(saved);

    for (unsigned int p = 0;
         p < 256u;
         ++p) {

        if (!cpm17_is_ignored_port((uint8_t)p)) {

            continue;
        }

        ++port_count;

        uint8_t expected_read =
            cpm17_expected_initial((uint8_t)p);

        if (p == 0x00u) {

            expected_read = 3u;

        } else if (p == 0x0Eu) {

            expected_read = 1u;
        }

        for (unsigned int data = 0;
             data < 256u;
             ++data) {

            cpm17_port = p;
            cpm17_data = data;

            cpm_io_write(
                (uint8_t)p,
                (uint8_t)data);

            ++write_count;

            //
            // Verify all FDC state.
            //

            cpm17_check_fdc_sentinel();

            //
            // Verify the target port response.
            //

            cpm17_check(
                "Ignored port readback",
                cpm_io_read((uint8_t)p),
                expected_read);

            //
            // Verify USART state after the read.
            //

            cpm17_check_usart(saved);
        }
    }

    cpm17_check(
        "Ignored port count",
        port_count, 249u);

    cpm17_check(
        "Ignored write count",
        write_count, 63744u);

    printf("   Ignored ports: %u\n", port_count);
    printf("   OUT operations: %u\n", write_count);

    cpm17_report(
        "G: Ignored writes",
        start_count, start_errors);
}

static void cpm17_prepare_memory(void) {

    for (uint32_t i = 0;
         i < 65536u;
         ++i) {

        mem[i] = (uint8_t)(i ^ (i >> 8));
    }

    for (unsigned int i = 0;
         i < 256u;
         ++i) {

        io_test[i] = (uint8_t)(i ^ 0xFFu);
    }
}

static void cpm17_test_initialization(void) {

    unsigned int start_count = cpm17_count;
    unsigned int start_errors = cpm17_errors;

    //
    // H-1: cpm_io_init() must preserve io_shared[].
    //

    cpm17_set_fdc(
        1u, 76u, 26u, 0x1234u);

    cpm_io_write(0x0Du, 0xFFu);

    for (unsigned int i = 0;
         i < IO_SHARED_SIZE;
         ++i) {

        io_shared[i] = (uint8_t)(0xA0u + i);
    }

    cpm_io_init();

    cpm17_check_fdc(
        0u, 0u, 1u, 0x0080u, 0u);

    for (unsigned int i = 0;
         i < IO_SHARED_SIZE;
         ++i) {

        cpm17_check(
            "cpm_io_init shared retention",
            io_shared[i],
            (uint8_t)(0xA0u + i));
    }

    //
    // H-2: io_shared_init() must preserve FDC.
    //

    cpm17_set_fdc(
        1u, 76u, 26u, 0x1234u);

    cpm_io_write(0x0Du, 0xFFu);

    io_shared_init();

    cpm17_check_fdc_sentinel();

    for (unsigned int i = 0;
         i < IO_SHARED_SIZE;
         ++i) {

        cpm17_check(
            "io_shared_init zero",
            io_shared[i], 0u);
    }

    //
    // H-3: Verify all memory sentinels.
    //

    for (uint32_t i = 0;
         i < 65536u;
         ++i) {

        cpm17_check(
            "Main memory retention",
            mem[i],
            (uint8_t)(i ^ (i >> 8)));
    }

    for (unsigned int i = 0;
         i < 256u;
         ++i) {

        cpm17_check(
            "io_test retention",
            io_test[i],
            (uint8_t)(i ^ 0xFFu));
    }

    cpm17_report(
        "H: Initialization independence",
        start_count, start_errors);
}

int z80_test_main(void) {

    z80_gpio_init();

    stdio_init_all();
    cdc_wait_connected();

    printf("\n------ rp2350 start ------\n");
    printf("CP/M Step 3-5: Integrated I/O unit test\n");

    printf("Test mode: %u\n",
           (unsigned)Z80_TEST_8_3_MODE);

    //
    // Core1 is not launched.
    // Z80 remains in RESET.
    //

    cpm17_count = 0u;
    cpm17_errors = 0u;

    cpm17_port = 0u;
    cpm17_data = 0u;

    io_shared_init();
    cpm_io_init();

    uint32_t start_us = time_us_32();

    //
    // Prepare memory before all test groups.
    //

    cpm17_prepare_memory();

    cpm17_test_initial_read();
    cpm17_test_write_dispatch();
    cpm17_test_usart();
    cpm17_test_fdc();
    cpm17_test_usart_to_fdc();
    cpm17_test_fdc_to_usart();
    cpm17_test_ignored_writes();
    cpm17_test_initialization();

    uint32_t elapsed_us =
        (uint32_t)(time_us_32() - start_us);

    //
    // Restore device state.
    //

    cpm_io_init();
    io_shared_init();

    printf("\nTotal checks: %u\n",
           cpm17_count);

    printf("Total errors: %u\n",
           cpm17_errors);

    printf("Elapsed time: %" PRIu32 " us\n",
           elapsed_us);

    printf("MODE 17: %s\n",
           cpm17_errors == 0u
               ? "PASS"
               : "FAIL");

    while (true) {
        tight_loop_contents();
    }
}

#elif Z80_TEST_8_3_MODE == 18
//
// Group K: Fault injection configuration.
//

#ifndef CPM18_FAULT_CASE
#error "CPM18_FAULT_CASE is not defined"
#endif

#if CPM18_FAULT_CASE < 0 || CPM18_FAULT_CASE > 7
#error "Invalid CPM18_FAULT_CASE"
#endif

#if CPM18_FAULT_CASE >= 7
#error "Selected Group K case is not implemented yet"
#endif

//
// CP/M Step 3-6:
// Dual-core virtual USART test.
//
// Development stage 3-6-6:
// Test control framework,
// initial state test,
// basic TX/RX tests,
// continuous TX/RX and full-duplex stress tests,
// random delay stress tests,
// deterministic long-hold tests,
// invalid access and intermediate-state tests,
// non-interference and restart tests.
//

#define CPM18_START_TIMEOUT_US 1000000u
#define CPM18_PROGRESS_TIMEOUT_US 2000000u
#define CPM18_GROUP_TIMEOUT_US 60000000u
#define CPM18_STOP_TIMEOUT_US 1000000u

#define CPM18_BASIC_TRANSFER_SIZE 256u

#define CPM18_STRESS_TRANSFER_SIZE (1024u * 1024u)

#define CPM18_TX_RANDOM_SEED 0x12345678u
#define CPM18_RX_RANDOM_SEED 0x87654321u

//
// PRNG seeds for delay generation.
//
// Independent of transfer data PRNG.
//
#define CPM18_DELAY_TRANSFER_SIZE (4u * 1024u)

#define CPM18_CORE0_TX_DELAY_SEED 0x13579BDFu
#define CPM18_CORE0_RX_DELAY_SEED 0x2468ACE1u

#define CPM18_CORE1_TX_DELAY_SEED 0xA5A51234u
#define CPM18_CORE1_RX_DELAY_SEED 0x5A5A5678u

#define CPM18_STATUS_DELAY_SEED 0x31415926u

#define CPM18_HOLD_REPEAT 10u
#define CPM18_HOLD_CHECK_US 10u

#define CPM18_IO_TIMEOUT_US 1000000u

#define CPM18_TEST_DATA_1 0xA5u
#define CPM18_TEST_DATA_2 0x5Au
#define CPM18_TEST_DATA_3 0xC3u

//
// Group J: Non-interference and restart tests.
//

#define CPM18_J_MEM_SIZE 65536u
#define CPM18_J_IO_SIZE 256u
#define CPM18_J_SHARED_SIZE 32u
#define CPM18_J_SHARED_FIRST 0x06u

#define CPM18_J_MEM_XOR 0xA5u
#define CPM18_J_IO_XOR 0x5Au
#define CPM18_J_SHARED_BASE 0xC0u

//
// Core1 execution state.
//

typedef enum {
    CPM18_STATE_BOOTING = 0,
    CPM18_STATE_IDLE,
    CPM18_STATE_RUNNING,
    CPM18_STATE_DONE,
    CPM18_STATE_STOPPED
} cpm18_state_t;

//
// Test command.
//

typedef enum {
    CPM18_CMD_NONE = 0,
    CPM18_CMD_TEST_A,
    CPM18_CMD_TEST_B,
    CPM18_CMD_TEST_C,
    CPM18_CMD_TEST_D,
    CPM18_CMD_TEST_E,
    CPM18_CMD_TEST_F,
    CPM18_CMD_TEST_G,

    //
    // Direct I/O operations for groups H/I.
    //

    CPM18_CMD_READ_STATUS,
    CPM18_CMD_READ_DATA,
    CPM18_CMD_WRITE_DATA,

    //
    // FDC sentinel operations for group J.
    //

    CPM18_CMD_J_FDC_SETUP,
    CPM18_CMD_J_FDC_CHECK,

    CPM18_CMD_STOP
} cpm18_command_t;

//
// Hold test type.
//

typedef enum {
    CPM18_HOLD_TX_GRANT = 0,
    CPM18_HOLD_TX_PENDING,
    CPM18_HOLD_RX_READY,
    CPM18_HOLD_RX_ACK

} cpm18_hold_type_t;

//
// Test control registers.
//
// Core0 -> Core1
//

static atomic_uint cpm18_command;
static atomic_uint cpm18_request;
static atomic_uint cpm18_abort;

//
// Core1 -> Core0
//

static atomic_uint cpm18_state;
static atomic_uint cpm18_ack;

#if CPM18_FAULT_CASE == 4

//
// Core1 -> Core0:
// Core1 completion notification is intentionally withheld.
//

static atomic_uint cpm18_k4_injected;

#endif

//
// Direct I/O command parameters.
//
// Written by Core0 before REQUEST.
// Read by Core1 after acquiring REQUEST.
//

static uint8_t cpm18_io_write_data;

//
// Direct I/O command result.
//
// Written by Core1 before ACK.
// Read by Core0 after acquiring ACK.
//

static uint8_t cpm18_io_read_data;

//
// Core1 test result.
//
// Written by Core1.
// Read by Core0 only after completion ACK.
//

typedef struct {
    uint32_t checks;
    uint32_t errors;

    uint32_t tx_count;
    uint32_t rx_count;

    uint32_t tx_errors;
    uint32_t rx_errors;

} cpm18_result_t;

static cpm18_result_t cpm18_result;

//
// Transfer data pattern.
//

typedef enum {
    CPM18_PATTERN_SEQUENTIAL = 0,
    CPM18_PATTERN_RANDOM,
    CPM18_PATTERN_FIXED
} cpm18_pattern_t;

//
// Non-blocking delay control.
//
// Each instance is owned by one core.
//

typedef struct {
    bool active;

    uint32_t start_us;
    uint32_t duration_us;

    uint32_t count;
    uint32_t max_us;
    uint64_t total_us;

} cpm18_delay_t;

//
// Deterministic protocol test statistics.
//

typedef struct {
    uint32_t checks;
    uint32_t errors;
    uint32_t cases;
    uint32_t hold_samples;
    uint32_t io_operations;

    uint64_t total_hold_us;

} cpm18_hi_stats_t;

static cpm18_hi_stats_t cpm18_hi_stats;

//
// Transfer configuration.
//
// Written by Core0 before issuing a command.
// Read by Core1 after acquiring REQUEST.
//

typedef struct {
    uint32_t tx_target;
    uint32_t rx_target;

    cpm18_pattern_t tx_pattern;
    cpm18_pattern_t rx_pattern;

    //
    // 0: Random delay disabled.
    //

    uint32_t delay_max_us;

} cpm18_transfer_config_t;

static cpm18_transfer_config_t cpm18_config;

//
// Core0 transfer state.
//
// Accessed only by Core0.
//

typedef struct {
    uint32_t tx_granted;
    uint32_t tx_consumed;

    uint32_t rx_published;
    uint32_t rx_acked;

    uint32_t tx_errors;
    uint32_t protocol_errors;

    //
    // Transfer data PRNG states.
    //

    uint32_t tx_random_state;
    uint32_t rx_random_state;

    //
    // Delay PRNG states.
    //

    uint32_t tx_delay_random_state;
    uint32_t rx_delay_random_state;

    //
    // Independent delay controls.
    //

    cpm18_delay_t tx_grant_delay;
    cpm18_delay_t tx_consume_delay;

    cpm18_delay_t rx_publish_delay;
    cpm18_delay_t rx_release_delay;

} cpm18_core0_transfer_t;

static cpm18_core0_transfer_t cpm18_core0_transfer;

//
// Core1 delay statistics.
//
// Written only by Core1.
// Read by Core0 after command ACK.
//

typedef struct {
    cpm18_delay_t status_delay;
    cpm18_delay_t tx_delay;
    cpm18_delay_t rx_delay;

} cpm18_core1_delay_stats_t;

static cpm18_core1_delay_stats_t cpm18_core1_delay_stats;

// ============================================================
// Test control helpers
// ============================================================

static void cpm18_set_state(cpm18_state_t state) {

    atomic_store_explicit(
        &cpm18_state,
        (unsigned int)state,
        memory_order_release);
}

static cpm18_state_t cpm18_get_state(void) {

    return (cpm18_state_t)atomic_load_explicit(
        &cpm18_state,
        memory_order_acquire);
}

static bool cpm18_abort_requested(void) {

    return atomic_load_explicit(
               &cpm18_abort,
               memory_order_relaxed) != 0u;
}

static void cpm18_request_abort(void) {

    atomic_store_explicit(
        &cpm18_abort,
        1u,
        memory_order_relaxed);
}

//
// Check final USART handshake state.
//
// Call while Core1 is quiescent.
//

static bool cpm18_usart_is_idle(void) {

    return IO_VOLATILE(PUTCH_TRIGGER) == 0u &&
           IO_VOLATILE(PUTCH_TXREADY) == 0u &&
           IO_VOLATILE(GETCH_ACK) == 0u &&
           IO_VOLATILE(GETCH_RXREADY) == 0u;
}

//
// Check an expected value.
//

static bool cpm18_hi_check(
    const char *name,
    uint32_t actual,
    uint32_t expected) {

    ++cpm18_hi_stats.checks;

    if (actual == expected) {
        return true;
    }

    ++cpm18_hi_stats.errors;

    printf(
        "ERROR: %s actual=%08" PRIX32
        " expected=%08" PRIX32 "\n",
        name,
        actual,
        expected);

    return false;
}

//
// Verify idle state.
//

static bool cpm18_hi_check_idle(void) {

    return cpm18_hi_check(
        "USART idle",
        cpm18_usart_is_idle() ? 1u : 0u,
        1u);
}

//
// Verify TX shared-register state.
//

static bool cpm18_hi_check_tx(
    uint8_t ready,
    uint8_t trigger,
    uint8_t data) {

    return cpm18_hi_check(
               "PUTCH_TXREADY",
               IO_VOLATILE(PUTCH_TXREADY),
               ready) &&

           cpm18_hi_check(
               "PUTCH_TRIGGER",
               IO_VOLATILE(PUTCH_TRIGGER),
               trigger) &&

           cpm18_hi_check(
               "PUTCH_DATA",
               IO_VOLATILE(PUTCH_DATA),
               data);
}

//
// Verify RX shared-register state.
//

static bool cpm18_hi_check_rx(
    uint8_t ready,
    uint8_t ack,
    uint8_t data) {

    return cpm18_hi_check(
               "GETCH_RXREADY",
               IO_VOLATILE(GETCH_RXREADY),
               ready) &&

           cpm18_hi_check(
               "GETCH_ACK",
               IO_VOLATILE(GETCH_ACK),
               ack) &&

           cpm18_hi_check(
               "GETCH_DATA",
               IO_VOLATILE(GETCH_DATA),
               data);
}

//
// Publish an RX byte.
//

static bool cpm18_hi_rx_publish(
    uint8_t data) {

    if (!cpm18_hi_check(
            "RX publish: RXREADY",
            IO_VOLATILE(GETCH_RXREADY),
            0u) ||

        !cpm18_hi_check(
            "RX publish: ACK",
            IO_VOLATILE(GETCH_ACK),
            0u)) {

        return false;
    }

    IO_VOLATILE(GETCH_DATA) = data;

    __dmb();

    IO_VOLATILE(GETCH_RXREADY) = 1u;

    return true;
}

//
// Complete an acknowledged RX byte.
//

static bool cpm18_hi_rx_complete(
    uint8_t expected) {

    __dmb();

    if (!cpm18_hi_check_rx(
            1u, 1u, expected)) {

        return false;
    }

    IO_VOLATILE(GETCH_RXREADY) = 0u;

    __dmb();

    IO_VOLATILE(GETCH_ACK) = 0u;

    return true;
}

//
// Wait for command completion.
//

static bool cpm18_wait_ack(
    unsigned int request,
    uint32_t timeout_us) {

    uint32_t start_us = time_us_32();

    while (true) {

        unsigned int ack =
            atomic_load_explicit(
                &cpm18_ack,
                memory_order_acquire);

        if (ack == request) {
            return true;
        }

        if ((uint32_t)(time_us_32() - start_us) >= timeout_us) {

            return false;
        }

        tight_loop_contents();
    }
}

//
// Execute one direct I/O operation on Core1.
//

//
// Publish a command from Core0 to Core1.
//
// Command parameters must be prepared before
// publishing REQUEST with release semantics.
//

static unsigned int cpm18_issue_command(
    cpm18_command_t command) {

    unsigned int request =
        atomic_load_explicit(
            &cpm18_request,
            memory_order_relaxed) +
        1u;

    atomic_store_explicit(
        &cpm18_command,
        (unsigned int)command,
        memory_order_relaxed);

    atomic_store_explicit(
        &cpm18_request,
        request,
        memory_order_release);

    return request;
}

//
// Execute a single Core1 I/O operation.
//
// Used by long-hold and invalid-access tests.
// Wait for command ACK before accessing the result.
//

static bool cpm18_hi_io(
    cpm18_command_t command,
    uint8_t write_data,
    uint8_t *read_data) {

    cpm18_state_t state =
        cpm18_get_state();

    if (state != CPM18_STATE_IDLE &&
        state != CPM18_STATE_DONE) {

        ++cpm18_hi_stats.errors;

        cpm18_request_abort();

        printf("ERROR: Core1 not ready\n");

        return false;
    }

    //
    // Publish command parameters.
    //

    cpm18_io_write_data = write_data;

    unsigned int request =
        cpm18_issue_command(command);

    //
    // Wait for command completion.
    //

    if (!cpm18_wait_ack(
            request,
            CPM18_IO_TIMEOUT_US)) {

        ++cpm18_hi_stats.errors;

        cpm18_request_abort();

        printf("ERROR: Direct I/O timeout\n");

        return false;
    }

    ++cpm18_hi_stats.io_operations;

    if (!cpm18_hi_check(
            "Core1 completion",
            cpm18_get_state(),
            CPM18_STATE_DONE)) {

        return false;
    }

    if (!cpm18_hi_check(
            "Core1 command errors",
            cpm18_result.errors,
            0u)) {

        return false;
    }

    //
    // Read result only after acquiring ACK.
    //

    if (read_data != NULL) {

        *read_data =
            cpm18_io_read_data;
    }

    return true;
}

//
// Read STATUS and verify the complete byte.
//

static bool cpm18_hi_status(
    uint8_t expected) {

    uint8_t actual;

    if (!cpm18_hi_io(
            CPM18_CMD_READ_STATUS,
            0u,
            &actual)) {

        return false;
    }

    return cpm18_hi_check(
        "USART STATUS",
        actual,
        expected);
}

//
// Read DATA and verify the received byte.
//

static bool cpm18_hi_read(
    uint8_t expected) {

    uint8_t actual;

    if (!cpm18_hi_io(
            CPM18_CMD_READ_DATA,
            0u,
            &actual)) {

        return false;
    }

    return cpm18_hi_check(
        "USART DATA IN",
        actual,
        expected);
}

//
// Write DATA through product I/O API.
//

static bool cpm18_hi_write(
    uint8_t data) {

    return cpm18_hi_io(
        CPM18_CMD_WRITE_DATA,
        data,
        NULL);
}

//
// Issue a TX grant.
//

static bool cpm18_hi_tx_grant(void) {

    if (!cpm18_hi_check(
            "TX grant: TXREADY",
            IO_VOLATILE(PUTCH_TXREADY),
            0u) ||

        !cpm18_hi_check(
            "TX grant: TRIGGER",
            IO_VOLATILE(PUTCH_TRIGGER),
            0u)) {

        return false;
    }

    IO_VOLATILE(PUTCH_TXREADY) = 1u;

    return true;
}

//
// Complete a TX request.
//

static bool cpm18_hi_tx_complete(
    uint8_t expected) {

    __dmb();

    if (!cpm18_hi_check_tx(
            1u, 1u, expected)) {

        return false;
    }

    IO_VOLATILE(PUTCH_TXREADY) = 0u;

    __dmb();

    IO_VOLATILE(PUTCH_TRIGGER) = 0u;

    return true;
}

//
// Check retained handshake state.
//

static bool cpm18_hi_check_hold_state(
    cpm18_hold_type_t type,
    uint8_t data) {

    switch (type) {

    case CPM18_HOLD_TX_GRANT:

        return cpm18_hi_check_tx(
                   1u, 0u, data) &&

               cpm18_hi_check(
                   "Inactive RXREADY",
                   IO_VOLATILE(GETCH_RXREADY),
                   0u) &&

               cpm18_hi_check(
                   "Inactive ACK",
                   IO_VOLATILE(GETCH_ACK),
                   0u);

    case CPM18_HOLD_TX_PENDING:

        return cpm18_hi_check_tx(
                   1u, 1u, data) &&

               cpm18_hi_check(
                   "Inactive RXREADY",
                   IO_VOLATILE(GETCH_RXREADY),
                   0u) &&

               cpm18_hi_check(
                   "Inactive ACK",
                   IO_VOLATILE(GETCH_ACK),
                   0u);

    case CPM18_HOLD_RX_READY:

        return cpm18_hi_check_rx(
                   1u, 0u, data) &&

               cpm18_hi_check(
                   "Inactive TXREADY",
                   IO_VOLATILE(PUTCH_TXREADY),
                   0u) &&

               cpm18_hi_check(
                   "Inactive TRIGGER",
                   IO_VOLATILE(PUTCH_TRIGGER),
                   0u);

    case CPM18_HOLD_RX_ACK:

        return cpm18_hi_check_rx(
                   1u, 1u, data) &&

               cpm18_hi_check(
                   "Inactive TXREADY",
                   IO_VOLATILE(PUTCH_TXREADY),
                   0u) &&

               cpm18_hi_check(
                   "Inactive TRIGGER",
                   IO_VOLATILE(PUTCH_TRIGGER),
                   0u);

    default:

        return cpm18_hi_check(
            "Invalid hold type",
            1u,
            0u);
    }
}

//
// Probe USART through Core1 during a hold.
//

static bool cpm18_hi_probe_hold(
    cpm18_hold_type_t type) {

    switch (type) {

    case CPM18_HOLD_TX_GRANT:

        return cpm18_hi_status(0x01u);

    case CPM18_HOLD_TX_PENDING:

        return cpm18_hi_status(0x00u);

    case CPM18_HOLD_RX_READY:

        return cpm18_hi_status(0x02u);

    case CPM18_HOLD_RX_ACK:

        return cpm18_hi_status(0x00u) &&
               cpm18_hi_read(0x00u);

    default:

        return cpm18_hi_check(
            "Invalid hold probe",
            1u,
            0u);
    }
}

//
// Hold a specific handshake state.
//
// Core0 does not execute normal USART polls.
// Core1 performs periodic status/data probes.
//

static bool cpm18_hi_hold(
    cpm18_hold_type_t type,
    uint8_t data,
    uint32_t hold_us) {

    uint32_t start_us = time_us_32();

    uint32_t last_probe_us = start_us;

    //
    // Initial state verification.
    //

    if (!cpm18_hi_check_hold_state(
            type, data)) {

        return false;
    }

    //
    // Initial Core1 probe.
    //

    if (!cpm18_hi_probe_hold(type)) {

        return false;
    }

    last_probe_us = time_us_32();

    //
    // Hold and repeatedly verify state.
    //

    while ((uint32_t)(time_us_32() - start_us) < hold_us) {

        if (cpm18_abort_requested()) {

            return false;
        }

        if (!cpm18_hi_check_hold_state(
                type, data)) {

            return false;
        }

        ++cpm18_hi_stats.hold_samples;

        uint32_t now_us = time_us_32();

        //
        // Periodic Core1-side probe.
        //

        if ((uint32_t)(now_us - last_probe_us) >= CPM18_HOLD_CHECK_US) {

            if (!cpm18_hi_probe_hold(type)) {

                return false;
            }

            last_probe_us = time_us_32();
        }

        tight_loop_contents();
    }

    //
    // Final Core1 probe and state verification.
    //

    if (!cpm18_hi_probe_hold(type) ||

        !cpm18_hi_check_hold_state(
            type, data)) {

        return false;
    }

    uint32_t elapsed_us =
        (uint32_t)(time_us_32() - start_us);

    cpm18_hi_stats.total_hold_us +=
        elapsed_us;

    return cpm18_hi_check(
        "Minimum hold duration",
        elapsed_us >= hold_us ? 1u : 0u,
        1u);
}

//
// H-1: Irrevocable TX grant.
//

static bool cpm18_test_h1(
    uint32_t hold_us,
    uint8_t data) {

    if (!cpm18_hi_check_idle()) {
        return false;
    }

    uint8_t previous_data =
        IO_VOLATILE(PUTCH_DATA);

    //
    // Grant and observe TXRDY.
    //

    if (!cpm18_hi_tx_grant() ||
        !cpm18_hi_status(0x01u)) {

        return false;
    }

    //
    // Hold the granted state.
    //

    if (!cpm18_hi_hold(
            CPM18_HOLD_TX_GRANT,
            previous_data,
            hold_us)) {

        return false;
    }

    //
    // Execute DATA OUT.
    //

    return cpm18_hi_write(data) &&

           cpm18_hi_check_tx(
               1u, 1u, data) &&

           cpm18_hi_tx_complete(data) &&

           cpm18_hi_status(0x00u) &&

           cpm18_hi_check_idle();
}

//
// H-2: Pending TX data retention.
//

static bool cpm18_test_h2(
    uint32_t hold_us,
    uint8_t data) {

    if (!cpm18_hi_check_idle() ||

        !cpm18_hi_tx_grant() ||

        !cpm18_hi_status(0x01u) ||

        !cpm18_hi_write(data)) {

        return false;
    }

    //
    // Hold the published TX request.
    //

    if (!cpm18_hi_hold(
            CPM18_HOLD_TX_PENDING,
            data,
            hold_us)) {

        return false;
    }

    return cpm18_hi_tx_complete(data) &&

           cpm18_hi_status(0x00u) &&

           cpm18_hi_check_idle();
}

//
// H-3: Unread RX data retention.
//

static bool cpm18_test_h3(
    uint32_t hold_us,
    uint8_t data) {

    if (!cpm18_hi_check_idle() ||

        !cpm18_hi_rx_publish(data) ||

        !cpm18_hi_status(0x02u)) {

        return false;
    }

    //
    // Hold unread RX data.
    //

    if (!cpm18_hi_hold(
            CPM18_HOLD_RX_READY,
            data,
            hold_us)) {

        return false;
    }

    return cpm18_hi_read(data) &&

           cpm18_hi_check_rx(
               1u, 1u, data) &&

           cpm18_hi_rx_complete(data) &&

           cpm18_hi_status(0x00u) &&

           cpm18_hi_check_idle();
}

//
// H-4: Pending RX ACK retention.
//

static bool cpm18_test_h4(
    uint32_t hold_us,
    uint8_t data) {

    if (!cpm18_hi_check_idle() ||

        !cpm18_hi_rx_publish(data) ||

        !cpm18_hi_status(0x02u) ||

        !cpm18_hi_read(data)) {

        return false;
    }

    //
    // Hold ACK without releasing RXREADY.
    //

    if (!cpm18_hi_hold(
            CPM18_HOLD_RX_ACK,
            data,
            hold_us)) {

        return false;
    }

    //
    // Complete the original RX request.
    //

    if (!cpm18_hi_rx_complete(data) ||

        !cpm18_hi_status(0x00u) ||

        !cpm18_hi_check_idle()) {

        return false;
    }

    //
    // Verify that the next byte is accepted.
    //

    uint8_t next_data =
        (uint8_t)(data ^ 0xFFu);

    return cpm18_hi_rx_publish(next_data) &&

           cpm18_hi_status(0x02u) &&

           cpm18_hi_read(next_data) &&

           cpm18_hi_rx_complete(next_data) &&

           cpm18_hi_check_idle();
}

// ============================================================
// Core1 test functions
// ============================================================

static void cpm18_core1_check(
    unsigned int actual,
    unsigned int expected) {

    ++cpm18_result.checks;

    if (actual != expected) {
        ++cpm18_result.errors;
    }
}

//
// Group A: Initial device state.
//

static void cpm18_core1_test_a(void) {

    cpm18_result.checks = 0u;
    cpm18_result.errors = 0u;

    //
    // USART initial state.
    //

    cpm18_core1_check(
        cpm_io_read(0x00u), 0x00u);

    cpm18_core1_check(
        cpm_io_read(0x01u), 0x00u);

    //
    // FDC initial state.
    //

    cpm18_core1_check(
        cpm_io_read(0x0Au), 0x00u);

    cpm18_core1_check(
        cpm_io_read(0x0Bu), 0x00u);

    cpm18_core1_check(
        cpm_io_read(0x0Cu), 0x01u);

    cpm18_core1_check(
        cpm_io_read(0x0Du), 0xFFu);

    cpm18_core1_check(
        cpm_io_read(0x0Eu), 0x00u);

    cpm18_core1_check(
        cpm_io_read(0x0Fu), 0x80u);

    cpm18_core1_check(
        cpm_io_read(0x10u), 0x00u);

    cpm18_core1_check(
        cpm_io_get_last_error(), 0u);
}

//
// Group J: Verify FDC sentinel state.
//
// Called by Core1 only.
//

static void cpm18_core1_j_fdc_check(void) {

    cpm18_core1_check(
        cpm_io_read(0x0Au), 0x01u);

    cpm18_core1_check(
        cpm_io_read(0x0Bu), 0x35u);

    cpm18_core1_check(
        cpm_io_read(0x0Cu), 0x17u);

    cpm18_core1_check(
        cpm_io_read(0x0Du), 0xFFu);

    cpm18_core1_check(
        cpm_io_read(0x0Eu), 0x01u);

    cpm18_core1_check(
        cpm_io_read(0x0Fu), 0x5Au);

    cpm18_core1_check(
        cpm_io_read(0x10u), 0xA5u);

    cpm18_core1_check(
        cpm_io_get_last_error(), 0x01u);
}

//
// Group J: Initialize FDC sentinel state.
//
// Called by Core1 only.
//

static void cpm18_core1_j_fdc_setup(void) {

    //
    // Select drive B.
    //

    cpm_io_write(0x0Au, 0x01u);

    //
    // Set valid CHS and DMA parameters.
    //

    cpm_io_write(0x0Bu, 0x35u);
    cpm_io_write(0x0Cu, 0x17u);

    cpm_io_write(0x0Fu, 0x5Au);
    cpm_io_write(0x10u, 0xA5u);

    //
    // Issue an invalid FDC command.
    //
    // FDCST      = 01h
    // last_error = FLP_ERR_COMMAND
    //

    cpm_io_write(0x0Du, 0xFFu);

    //
    // Verify initial sentinel state.
    //

    cpm18_core1_j_fdc_check();
}

//
// xorshift32 pseudo-random generator.
//
// State must be initialized to a non-zero value.
//

static inline uint32_t cpm18_random_next(
    uint32_t *state) {

    uint32_t x = *state;

    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;

    *state = x;

    return x;
}

//
// Generate transfer data.
//
// The random state is advanced only when
// a byte is generated for an actual transfer.
//

static inline uint8_t cpm18_transfer_data(
    cpm18_pattern_t pattern,
    uint32_t index,
    uint32_t *random_state) {

    static const uint8_t fixed_pattern[] = {
        0x00u,
        0xFFu,
        0x55u,
        0xAAu};

    switch (pattern) {

    case CPM18_PATTERN_SEQUENTIAL:

        return (uint8_t)index;

    case CPM18_PATTERN_RANDOM:

        return (uint8_t)cpm18_random_next(
            random_state);

    case CPM18_PATTERN_FIXED:

        return fixed_pattern[index & 3u];

    default:

        return 0u;
    }
}

//
// Non-blocking random delay.
//
// Return true when the operation may proceed.
//
// A new random duration is selected only
// when a new delay starts.
//

static inline bool cpm18_delay_ready(
    cpm18_delay_t *delay,
    uint32_t *random_state,
    uint32_t max_us,
    uint32_t now_us) {

    //
    // Delay disabled.
    //

    if (max_us == 0u) {
        return true;
    }

    //
    // Start a new delay.
    //

    if (!delay->active) {

        delay->duration_us =
            cpm18_random_next(random_state) % (max_us + 1u);

        delay->start_us = now_us;
        delay->active = true;

        //
        // Record selected delay duration.
        //

        ++delay->count;

        delay->total_us +=
            delay->duration_us;

        if (delay->duration_us > delay->max_us) {

            delay->max_us =
                delay->duration_us;
        }
    }

    //
    // Check elapsed time.
    //
    // Unsigned subtraction handles timer wrap.
    //

    if ((uint32_t)(now_us - delay->start_us) < delay->duration_us) {

        return false;
    }

    //
    // Delay completed.
    //

    delay->active = false;

    return true;
}

//
// Core1 transfer processing.
//
// Access virtual USART through product I/O APIs.
// Never access io_shared[] directly.
//

static void cpm18_core1_transfer(void) {

    const uint32_t tx_target =
        cpm18_config.tx_target;

    const uint32_t rx_target =
        cpm18_config.rx_target;

    const cpm18_pattern_t tx_pattern =
        cpm18_config.tx_pattern;

    const cpm18_pattern_t rx_pattern =
        cpm18_config.rx_pattern;

    uint32_t tx_count = 0u;
    uint32_t rx_count = 0u;

    uint32_t tx_errors = 0u;
    uint32_t rx_errors = 0u;

    //
    // Core1-local PRNG states.
    //

    uint32_t tx_random_state =
        CPM18_TX_RANDOM_SEED;

    uint32_t rx_random_state =
        CPM18_RX_RANDOM_SEED;

    while (tx_count < tx_target ||
           rx_count < rx_target) {

        //
        // Emergency stop check.
        //

        if (cpm18_abort_requested()) {
            break;
        }

        //
        // Read virtual USART status.
        //

        uint8_t status =
            cpm_io_read(USART_STATUS);

        //
        // TX processing.
        //

        if (tx_count < tx_target &&
            (status & USART_TXRDY) != 0u) {

            uint8_t data =
                cpm18_transfer_data(
                    tx_pattern,
                    tx_count,
                    &tx_random_state);

            cpm_io_write(USART_DATA, data);

            ++tx_count;
        }

        //
        // RX processing.
        //

        if (rx_count < rx_target &&
            (status & USART_RXRDY) != 0u) {

            uint8_t expected =
                cpm18_transfer_data(
                    rx_pattern,
                    rx_count,
                    &rx_random_state);

            uint8_t actual =
                cpm_io_read(USART_DATA);

            if (actual != expected) {
                ++rx_errors;
            }

            ++rx_count;
        }

        tight_loop_contents();
    }

    //
    // Store local results.
    // Published later by command ACK.
    //

    cpm18_result.tx_count = tx_count;
    cpm18_result.rx_count = rx_count;

    cpm18_result.tx_errors = tx_errors;
    cpm18_result.rx_errors = rx_errors;

    cpm18_result.checks = rx_count;
    cpm18_result.errors = tx_errors + rx_errors;
}

//
// Core1 transfer with independent random delays.
//
// Access virtual USART through product I/O APIs.
// Never access io_shared[] directly.
//

static void cpm18_core1_transfer_delayed(void) {

    const uint32_t tx_target =
        cpm18_config.tx_target;

    const uint32_t rx_target =
        cpm18_config.rx_target;

    const cpm18_pattern_t tx_pattern =
        cpm18_config.tx_pattern;

    const cpm18_pattern_t rx_pattern =
        cpm18_config.rx_pattern;

    const uint32_t delay_max_us =
        cpm18_config.delay_max_us;

    uint32_t tx_count = 0u;
    uint32_t rx_count = 0u;

    uint32_t rx_errors = 0u;

    //
    // Independent data PRNG states.
    //

    uint32_t tx_random_state =
        CPM18_TX_RANDOM_SEED;

    uint32_t rx_random_state =
        CPM18_RX_RANDOM_SEED;

    //
    // Independent delay PRNG states.
    //

    uint32_t tx_delay_random_state =
        CPM18_CORE1_TX_DELAY_SEED;

    uint32_t rx_delay_random_state =
        CPM18_CORE1_RX_DELAY_SEED;

    uint32_t status_delay_random_state =
        CPM18_STATUS_DELAY_SEED;

    //
    // Local handshake states.
    //

    bool tx_pending = false;
    bool rx_pending = false;

    cpm18_core1_delay_stats_t *d =
        &cpm18_core1_delay_stats;

    while (tx_count < tx_target ||
           rx_count < rx_target) {

        if (cpm18_abort_requested()) {
            break;
        }

        uint32_t now_us = time_us_32();

        //
        // STATUS polling.
        //
        // Poll only if at least one direction
        // is waiting for READY.
        //

        bool need_status =
            (tx_count < tx_target && !tx_pending) ||
            (rx_count < rx_target && !rx_pending);

        if (need_status &&
            cpm18_delay_ready(
                &d->status_delay,
                &status_delay_random_state,
                delay_max_us,
                now_us)) {

            uint8_t status =
                cpm_io_read(USART_STATUS);

            //
            // Latch TX grant.
            //

            if (tx_count < tx_target &&
                !tx_pending &&
                (status & USART_TXRDY) != 0u) {

                tx_pending = true;
            }

            //
            // Latch RX availability.
            //

            if (rx_count < rx_target &&
                !rx_pending &&
                (status & USART_RXRDY) != 0u) {

                rx_pending = true;
            }
        }

        //
        // TX processing.
        //
        // Do not recheck TXRDY after delay.
        //

        if (tx_pending &&
            cpm18_delay_ready(
                &d->tx_delay,
                &tx_delay_random_state,
                delay_max_us,
                time_us_32())) {

            uint8_t data =
                cpm18_transfer_data(
                    tx_pattern,
                    tx_count,
                    &tx_random_state);

            cpm_io_write(USART_DATA, data);

            ++tx_count;

            tx_pending = false;
        }

        //
        // RX processing.
        //
        // Do not recheck RXRDY after delay.
        //

        if (rx_pending &&
            cpm18_delay_ready(
                &d->rx_delay,
                &rx_delay_random_state,
                delay_max_us,
                time_us_32())) {

            uint8_t expected =
                cpm18_transfer_data(
                    rx_pattern,
                    rx_count,
                    &rx_random_state);

            uint8_t actual =
                cpm_io_read(USART_DATA);

            if (actual != expected) {
                ++rx_errors;
            }

            ++rx_count;

            rx_pending = false;
        }

        tight_loop_contents();
    }

    //
    // Publish results later through command ACK.
    //

    cpm18_result.tx_count = tx_count;
    cpm18_result.rx_count = rx_count;

    cpm18_result.tx_errors = 0u;
    cpm18_result.rx_errors = rx_errors;

    cpm18_result.checks = rx_count;
    cpm18_result.errors = rx_errors;
}

// ============================================================
// Core1 entry
// ============================================================

static void cpm18_core1_entry(void) {

    unsigned int last_request = 0u;

    //
    // Initialize Core1-owned device state.
    //

    cpm_io_init();

    cpm18_set_state(CPM18_STATE_IDLE);

    while (true) {

        //
        // Emergency stop request.
        //

        if (cpm18_abort_requested()) {
            break;
        }

        //
        // Wait for a new request.
        //

        unsigned int request =
            atomic_load_explicit(
                &cpm18_request,
                memory_order_acquire);

        if (request == last_request) {

            tight_loop_contents();
            continue;
        }

        //
        // The command is published by REQUEST.
        //

        cpm18_command_t command =
            (cpm18_command_t)atomic_load_explicit(
                &cpm18_command,
                memory_order_relaxed);

        if (command == CPM18_CMD_STOP) {
            break;
        }

        cpm18_set_state(CPM18_STATE_RUNNING);

        //
        // Clear previous command result.
        //

        cpm18_result =
            (cpm18_result_t){0};

        cpm18_core1_delay_stats =
            (cpm18_core1_delay_stats_t){0};

        //
        // Execute requested test.
        //

        switch (command) {

        case CPM18_CMD_TEST_A:

            cpm18_core1_test_a();
            break;

        case CPM18_CMD_TEST_B:
        case CPM18_CMD_TEST_C:
        case CPM18_CMD_TEST_D:
        case CPM18_CMD_TEST_E:
        case CPM18_CMD_TEST_F:

            cpm18_core1_transfer();
            break;

        case CPM18_CMD_TEST_G:

            cpm18_core1_transfer_delayed();
            break;

        case CPM18_CMD_READ_STATUS:

            cpm18_io_read_data =
                cpm_io_read(USART_STATUS);

            break;

        case CPM18_CMD_READ_DATA:

            cpm18_io_read_data =
                cpm_io_read(USART_DATA);

            break;

        case CPM18_CMD_WRITE_DATA:

            cpm_io_write(
                USART_DATA,
                cpm18_io_write_data);

            break;

        case CPM18_CMD_J_FDC_SETUP:

            cpm18_core1_j_fdc_setup();

            break;

        case CPM18_CMD_J_FDC_CHECK:

            cpm18_core1_j_fdc_check();

            break;

        default:
            cpm18_result.errors = 1u;
            break;
        }

#if CPM18_FAULT_CASE == 4

        //
        // K-4:
        // Withhold normal command completion.
        //
        // TEST_A must complete normally.
        //

        if (command == CPM18_CMD_TEST_B &&
            !cpm18_abort_requested() &&
            cpm18_result.tx_count ==
                cpm18_config.tx_target &&
            cpm18_result.rx_count ==
                cpm18_config.rx_target) {

            atomic_store_explicit(
                &cpm18_k4_injected,
                1u,
                memory_order_release);

            //
            // Remain RUNNING.
            // Do not publish DONE or ACK.
            //

            while (!cpm18_abort_requested()) {
                tight_loop_contents();
            }

            //
            // Exit the command processing loop.
            // Publish STOPPED through the normal path.
            //

            break;
        }

#endif

        last_request = request;

        cpm18_set_state(CPM18_STATE_DONE);

        //
        // Publish test result.
        //

        atomic_store_explicit(
            &cpm18_ack,
            last_request,
            memory_order_release);
    }

    //
    // No further access to device state
    // or test results after STOPPED.
    //

    cpm18_set_state(CPM18_STATE_STOPPED);

    while (true) {
        tight_loop_contents();
    }
}

// ============================================================
// Core0 test control
// ============================================================

static bool cpm18_control_init(void) {

    atomic_init(
        &cpm18_command, CPM18_CMD_NONE);

    atomic_init(&cpm18_request, 0u);
    atomic_init(&cpm18_abort, 0u);

    atomic_init(
        &cpm18_state, CPM18_STATE_BOOTING);

    atomic_init(&cpm18_ack, 0u);
#if CPM18_FAULT_CASE == 4
    atomic_init(&cpm18_k4_injected, 0u);
#endif

    cpm18_result.checks = 0u;
    cpm18_result.errors = 0u;

#if CPM18_FAULT_CASE == 4
    if (!atomic_is_lock_free(&cpm18_k4_injected)) {
        return false;
    }
#endif
    //
    // Test management must not introduce
    // hidden lock-based synchronization.
    //

    return atomic_is_lock_free(&cpm18_command) &&
           atomic_is_lock_free(&cpm18_request) &&
           atomic_is_lock_free(&cpm18_abort) &&
           atomic_is_lock_free(&cpm18_state) &&
           atomic_is_lock_free(&cpm18_ack);
}

//
// Wait for Core1 execution state.
//

static bool cpm18_wait_state(
    cpm18_state_t expected,
    uint32_t timeout_us) {

    uint32_t start_us = time_us_32();

    while (true) {

        if (cpm18_get_state() == expected) {
            return true;
        }

        if ((uint32_t)(time_us_32() - start_us) >= timeout_us) {

            return false;
        }

        tight_loop_contents();
    }
}

// ============================================================
// Group A: Initial state test
// ============================================================

static bool cpm18_test_a(void) {

    unsigned int checks = 0u;
    unsigned int errors = 0u;

    //
    // Check initial shared registers.
    // Core1 is idle.
    //

    for (unsigned int i = 0;
         i < IO_SHARED_SIZE;
         ++i) {

        ++checks;

        if (io_shared[i] != 0u) {

            ++errors;

            printf(
                "FAIL: Initial shared[%02X]=%02X\n",
                i,
                (unsigned int)io_shared[i]);
        }
    }

    //
    // Execute initial device test on Core1.
    //

    unsigned int request =
        cpm18_issue_command(CPM18_CMD_TEST_A);

    if (!cpm18_wait_ack(
            request,
            CPM18_START_TIMEOUT_US)) {

        printf("A: Core1 command timeout\n");

        return false;
    }

    //
    // Result is now available.
    //

    checks += cpm18_result.checks;
    errors += cpm18_result.errors;

    //
    // Verify completion state.
    //

    ++checks;

    if (cpm18_get_state() != CPM18_STATE_DONE) {

        ++errors;

        printf("FAIL: Core1 completion state\n");
    }

    //
    // Verify that the initial reads
    // did not change shared registers.
    //

    for (unsigned int i = 0;
         i < IO_SHARED_SIZE;
         ++i) {

        ++checks;

        if (io_shared[i] != 0u) {

            ++errors;

            printf(
                "FAIL: Shared retention[%02X]=%02X\n",
                i,
                (unsigned int)io_shared[i]);
        }
    }

    printf(
        "A: Initial state: "
        "checks=%u errors=%u %s\n",
        checks,
        errors,
        errors == 0u ? "PASS" : "FAIL");

    return errors == 0u;
}

// ============================================================
// Core1 stop control
// ============================================================

static bool cpm18_stop_core1(bool normal) {
    if (normal) {

        cpm18_issue_command(CPM18_CMD_STOP);

    } else {

        cpm18_request_abort();
    }

    return cpm18_wait_state(
        CPM18_STATE_STOPPED,
        CPM18_STOP_TIMEOUT_US);
}

//
// Core0 mock CDC TX service.
//
// Non-blocking, including random delays.
//

static void cpm18_tx_poll(void) {

    cpm18_core0_transfer_t *s =
        &cpm18_core0_transfer;

    const uint32_t delay_max_us =
        cpm18_config.delay_max_us;

    //
    // Consume pending TX request.
    //

    if (IO_VOLATILE(PUTCH_TRIGGER) != 0u) {

        //
        // Random delay before consuming data.
        //

        if (delay_max_us != 0u &&
            !cpm18_delay_ready(
                &s->tx_consume_delay,
                &s->tx_delay_random_state,
                delay_max_us,
                time_us_32())) {

            return;
        }

        //
        // Acquire published TX data.
        //

        __dmb();

        uint8_t actual =
            IO_VOLATILE(PUTCH_DATA);

        //
        // Validate request state.
        //

        if (IO_VOLATILE(PUTCH_TRIGGER) != 1u ||
            IO_VOLATILE(PUTCH_TXREADY) != 1u ||
            s->tx_consumed >= s->tx_granted ||
            s->tx_consumed >= cpm18_config.tx_target) {

            ++s->protocol_errors;
        }

        //
        // Verify received byte.
        //

        uint8_t expected =
            cpm18_transfer_data(
                cpm18_config.tx_pattern,
                s->tx_consumed,
                &s->tx_random_state);

        if (actual != expected) {
            ++s->tx_errors;
        }

        //
        // Release TX request.
        //

        IO_VOLATILE(PUTCH_TXREADY) = 0u;

        __dmb();

        IO_VOLATILE(PUTCH_TRIGGER) = 0u;

        ++s->tx_consumed;

        return;
    }

    //
    // Issue a new grant.
    //

    if (s->tx_granted == s->tx_consumed &&
        s->tx_granted < cpm18_config.tx_target) {

        //
        // Random delay before issuing grant.
        //

        if (delay_max_us != 0u &&
            !cpm18_delay_ready(
                &s->tx_grant_delay,
                &s->tx_delay_random_state,
                delay_max_us,
                time_us_32())) {

            return;
        }

        __dmb();

        if (IO_VOLATILE(PUTCH_TXREADY) != 0u) {

            ++s->protocol_errors;
            return;
        }

        //
        // Publish irrevocable grant.
        //

        IO_VOLATILE(PUTCH_TXREADY) = 1u;

        ++s->tx_granted;
    }
}

//
// Core0 mock CDC RX service.
//
// Non-blocking, including random delays.
//

static void cpm18_rx_poll(void) {

    cpm18_core0_transfer_t *s =
        &cpm18_core0_transfer;

    const uint32_t delay_max_us =
        cpm18_config.delay_max_us;

    //
    // Release acknowledged RX data.
    //

    if (IO_VOLATILE(GETCH_ACK) != 0u) {

        //
        // Random delay before ACK release.
        //

        if (delay_max_us != 0u &&
            !cpm18_delay_ready(
                &s->rx_release_delay,
                &s->rx_delay_random_state,
                delay_max_us,
                time_us_32())) {

            return;
        }

        __dmb();

        //
        // Validate ACK state.
        //

        if (IO_VOLATILE(GETCH_ACK) != 1u ||
            IO_VOLATILE(GETCH_RXREADY) != 1u ||
            s->rx_acked >= s->rx_published ||
            s->rx_acked >= cpm18_config.rx_target) {

            ++s->protocol_errors;
        }

        //
        // Release RX data.
        //

        IO_VOLATILE(GETCH_RXREADY) = 0u;

        __dmb();

        IO_VOLATILE(GETCH_ACK) = 0u;

        ++s->rx_acked;

        return;
    }

    //
    // Publish next RX byte.
    //

    if (s->rx_published == s->rx_acked &&
        s->rx_published < cpm18_config.rx_target) {

        //
        // Random delay before publishing data.
        //

        if (delay_max_us != 0u &&
            !cpm18_delay_ready(
                &s->rx_publish_delay,
                &s->rx_delay_random_state,
                delay_max_us,
                time_us_32())) {

            return;
        }

        __dmb();

        if (IO_VOLATILE(GETCH_RXREADY) != 0u) {

            ++s->protocol_errors;
            return;
        }

        uint8_t data =
            cpm18_transfer_data(
                cpm18_config.rx_pattern,
                s->rx_published,
                &s->rx_random_state);

        IO_VOLATILE(GETCH_DATA) = data;

        __dmb();

        IO_VOLATILE(GETCH_RXREADY) = 1u;

        ++s->rx_published;
    }
}

static bool cpm18_core0_transfer_done(void) {

    const cpm18_core0_transfer_t *s =
        &cpm18_core0_transfer;

    return s->tx_granted == cpm18_config.tx_target &&
           s->tx_consumed == cpm18_config.tx_target &&
           s->rx_published == cpm18_config.rx_target &&
           s->rx_acked == cpm18_config.rx_target;
}

//
// Transfer failure reasons.
//
// Used by normal transfer tests and
// fault injection tests.
//

typedef enum {
    CPM18_FAILURE_NONE = 0,
    CPM18_FAILURE_PROTOCOL,
    CPM18_FAILURE_TX_TIMEOUT,
    CPM18_FAILURE_RX_TIMEOUT,
    CPM18_FAILURE_COMPLETION_TIMEOUT,
    CPM18_FAILURE_GROUP_TIMEOUT,
    CPM18_FAILURE_ABORT
} cpm18_failure_t;

//
// Group K-1 through K-3 configuration.
//

#define CPM18_K_TRANSFER_SIZE 256u
#define CPM18_K_STALL_COUNT 64u
#define CPM18_K_TIMEOUT_MARGIN_US 10000u

#define CPM18_K5_ABORT_MARGIN_US 100u

#define CPM18_K6_TX_INTERVAL_US 500000u
#define CPM18_K6_MIN_COUNT 119u
#define CPM18_K6_MAX_COUNT 121u
#if CPM18_FAULT_CASE != 0

//
// Group K test result.
//
// Owned exclusively by Core0.
//

typedef struct {
    bool injected;

    cpm18_failure_t expected_failure;
    cpm18_failure_t actual_failure;

    uint32_t injection_elapsed_us;
    uint32_t transfer_elapsed_us;
    uint32_t stop_elapsed_us;

    uint32_t tx_at_injection;
    uint32_t rx_at_injection;

    uint32_t tx_at_failure;
    uint32_t rx_at_failure;

    bool abort_observed;

    bool expected_stopped;
    bool actual_stopped;

    bool core1_result_accessed;
    bool shared_reinitialized;

    //
    // K-4 completion notification verification.
    //

    bool completion_withheld;

    //
    // K-6 TX pacing and progress statistics.
    //

    uint32_t last_tx_grant_elapsed_us;
    uint32_t last_tx_progress_elapsed_us;
    uint32_t max_tx_progress_gap_us;

} cpm18_k_result_t;

static cpm18_k_result_t cpm18_k_result;

//
// K-4 completion notification verification.
//

bool completion_withheld;

//
// K-6 TX pacing and progress statistics.
//

uint32_t last_tx_grant_elapsed_us;
uint32_t last_tx_progress_elapsed_us;
uint32_t max_tx_progress_gap_us;

#endif

//
// Convert failure reason to diagnostic text.
//

static const char *cpm18_failure_name(
    cpm18_failure_t failure) {

    switch (failure) {

    case CPM18_FAILURE_NONE:
        return "None";

    case CPM18_FAILURE_PROTOCOL:
        return "Protocol violation";

    case CPM18_FAILURE_TX_TIMEOUT:
        return "TX progress timeout";

    case CPM18_FAILURE_RX_TIMEOUT:
        return "RX progress timeout";

    case CPM18_FAILURE_COMPLETION_TIMEOUT:
        return "Core1 completion timeout";

    case CPM18_FAILURE_GROUP_TIMEOUT:
        return "Transfer group timeout";

    case CPM18_FAILURE_ABORT:
        return "Abort requested";

    default:
        return "Unknown failure";
    }
}

#if CPM18_FAULT_CASE != 0

//
// Initialize Group K result.
//

static void cpm18_k_result_init(
    cpm18_failure_t expected_failure,
    bool expected_stopped) {

    cpm18_k_result =
        (cpm18_k_result_t){

            .expected_failure =
                expected_failure,

            .expected_stopped =
                expected_stopped};
}

#endif

#if CPM18_FAULT_CASE >= 1 && CPM18_FAULT_CASE <= 3

//
// Group K-1 through K-3:
// Inject a progress stall.
//
// Called by Core0 only.
//
// Do not modify shared USART registers directly.
//

static void cpm18_k_poll(uint32_t start_us) {

    cpm18_k_result_t *r =
        &cpm18_k_result;

    const cpm18_core0_transfer_t *s =
        &cpm18_core0_transfer;

    //
    // Execute TX service unless TX is stalled.
    //

#if CPM18_FAULT_CASE == 1 || CPM18_FAULT_CASE == 3

    if (s->tx_consumed < CPM18_K_STALL_COUNT) {
        cpm18_tx_poll();
    }

#else

    cpm18_tx_poll();

#endif

    //
    // Execute RX service unless RX is stalled.
    //

#if CPM18_FAULT_CASE == 2

    if (s->rx_acked < CPM18_K_STALL_COUNT) {
        cpm18_rx_poll();
    }

#elif CPM18_FAULT_CASE == 3

    //
    // Limit RX progress before TX fault injection.
    // Release this limit after injection.
    //

    if (r->injected ||
        s->rx_acked < CPM18_K_STALL_COUNT) {

        cpm18_rx_poll();
    }

#else

    cpm18_rx_poll();

#endif

    //
    // Record the injection point exactly once.
    //

    if (!r->injected) {

#if CPM18_FAULT_CASE == 2

        bool reached =
            s->rx_acked == CPM18_K_STALL_COUNT;

#else

        bool reached =
            s->tx_consumed == CPM18_K_STALL_COUNT;

#endif

        if (reached) {

            r->tx_at_injection = s->tx_consumed;
            r->rx_at_injection = s->rx_acked;

            r->injection_elapsed_us =
                (uint32_t)(time_us_32() - start_us);

            r->injected = true;
        }
    }
}

#endif

#if CPM18_FAULT_CASE >= 4 && CPM18_FAULT_CASE <= 6

//
// Group K-4 through K-6:
// Completion timeout, abort and group timeout.
//
// Called by Core0 only.
//

static void cpm18_k_poll_extended(uint32_t start_us) {

    cpm18_k_result_t *r =
        &cpm18_k_result;

    const cpm18_core0_transfer_t *s =
        &cpm18_core0_transfer;

#if CPM18_FAULT_CASE == 4

    //
    // Continue normal TX/RX services.
    //

    cpm18_tx_poll();
    cpm18_rx_poll();

    //
    // Both the Core1 injection notification
    // and Core0 transfer completion are required.
    //

    if (!r->injected &&
        atomic_load_explicit(
            &cpm18_k4_injected,
            memory_order_acquire) != 0u &&
        cpm18_core0_transfer_done()) {

        r->completion_withheld = true;

        r->tx_at_injection = s->tx_consumed;
        r->rx_at_injection = s->rx_acked;

        r->injection_elapsed_us =
            (uint32_t)(time_us_32() - start_us);

        r->injected = true;
    }

#elif CPM18_FAULT_CASE == 5

    //
    // Request abort at a completed
    // TX handshake boundary.
    //

    if (!r->injected) {

        cpm18_tx_poll();
        cpm18_rx_poll();

        if (s->tx_consumed ==
            CPM18_K_STALL_COUNT) {

            r->tx_at_injection = s->tx_consumed;
            r->rx_at_injection = s->rx_acked;

            r->injection_elapsed_us =
                (uint32_t)(time_us_32() - start_us);

            r->injected = true;

            cpm18_request_abort();
        }
    }

#elif CPM18_FAULT_CASE == 6

    uint32_t elapsed_us =
        (uint32_t)(time_us_32() - start_us);

    //
    // Activate deterministic TX pacing.
    //

    if (!r->injected) {

        r->tx_at_injection = s->tx_consumed;
        r->rx_at_injection = s->rx_acked;
        r->injection_elapsed_us = elapsed_us;

        r->injected = true;
    }

    uint32_t granted_before = s->tx_granted;

    //
    // Always service an outstanding grant.
    //
    // Issue a new grant only when its interval
    // has elapsed.
    //
    // Do not issue a grant near the group
    // timeout boundary.
    //

    if (s->tx_granted != s->tx_consumed) {

        cpm18_tx_poll();

    } else if (
        elapsed_us <
            CPM18_GROUP_TIMEOUT_US -
                CPM18_K_TIMEOUT_MARGIN_US &&
        (s->tx_granted == 0u ||
         (uint32_t)(elapsed_us -
                    r->last_tx_grant_elapsed_us) >=
             CPM18_K6_TX_INTERVAL_US)) {

        cpm18_tx_poll();
    }

    if (s->tx_granted != granted_before) {

        r->last_tx_grant_elapsed_us =
            (uint32_t)(time_us_32() - start_us);
    }

    cpm18_rx_poll();

#endif
}

#endif

//
// Execute Core0 services while waiting
// for Core1 transfer completion.
//
// Independent TX/RX progress monitoring.
//
// Return CPM18_FAILURE_NONE on success,
// otherwise return the detected failure reason.
//

static cpm18_failure_t cpm18_run_transfer(
    unsigned int request,
    uint32_t *elapsed_us) {

    uint32_t start_us = time_us_32();

    uint32_t last_tx_progress_us = start_us;
    uint32_t last_rx_progress_us = start_us;

    uint32_t last_tx_progress = 0u;
    uint32_t last_rx_progress = 0u;

    bool core1_done = false;

    //
    // R8-02: Structured failure reason.
    //

    cpm18_failure_t failure =
        CPM18_FAILURE_NONE;

    while (true) {

        //
        // R8-01: Detect an abort request
        // before executing mock CDC services.
        //

        if (cpm18_abort_requested()) {

            failure = CPM18_FAILURE_ABORT;
            break;
        }

        //
        // Non-blocking mock CDC services.
        //

#if CPM18_FAULT_CASE >= 1 && CPM18_FAULT_CASE <= 3

        cpm18_k_poll(start_us);

#elif CPM18_FAULT_CASE >= 4 && CPM18_FAULT_CASE <= 6

        cpm18_k_poll_extended(start_us);

#else

        cpm18_tx_poll();
        cpm18_rx_poll();

#endif

        //
        // Check Core1 command completion.
        //

        if (!core1_done) {

            unsigned int ack =
                atomic_load_explicit(
                    &cpm18_ack,
                    memory_order_relaxed);

            if (ack == request) {

                ack = atomic_load_explicit(
                    &cpm18_ack,
                    memory_order_acquire);

                if (ack == request) {
                    core1_done = true;
                }
            }
        }

        uint32_t now_us = time_us_32();

        //
        // Stop on protocol violation.
        //

        if (cpm18_core0_transfer.protocol_errors != 0u) {

            failure = CPM18_FAILURE_PROTOCOL;
            break;
        }

        //
        // Check abort again before accepting
        // normal transfer completion.
        //

        if (cpm18_abort_requested()) {

            failure = CPM18_FAILURE_ABORT;
            break;
        }

        //
        // Both Core1 and Core0 must finish.
        //

        if (core1_done &&
            cpm18_core0_transfer_done()) {

            *elapsed_us =
                (uint32_t)(now_us - start_us);

            return CPM18_FAILURE_NONE;
        }

        //
        // Independent TX progress.
        //

        uint32_t tx_progress =
            cpm18_core0_transfer.tx_consumed;

        if (tx_progress != last_tx_progress) {
#if CPM18_FAULT_CASE == 6

            uint32_t gap_us =
                (uint32_t)(now_us - last_tx_progress_us);

            if (gap_us >
                cpm18_k_result.max_tx_progress_gap_us) {

                cpm18_k_result.max_tx_progress_gap_us =
                    gap_us;
            }

            cpm18_k_result.last_tx_progress_elapsed_us =
                (uint32_t)(now_us - start_us);

#endif
            last_tx_progress = tx_progress;
            last_tx_progress_us = now_us;
        }

        //
        // Independent RX progress.
        //

        uint32_t rx_progress =
            cpm18_core0_transfer.rx_acked;

        if (rx_progress != last_rx_progress) {

            last_rx_progress = rx_progress;
            last_rx_progress_us = now_us;
        }

        //
        // TX progress timeout.
        //

        if (tx_progress < cpm18_config.tx_target &&
            (uint32_t)(now_us - last_tx_progress_us) >=
                CPM18_PROGRESS_TIMEOUT_US) {

            failure = CPM18_FAILURE_TX_TIMEOUT;
            break;
        }

        //
        // RX progress timeout.
        //

        if (rx_progress < cpm18_config.rx_target &&
            (uint32_t)(now_us - last_rx_progress_us) >=
                CPM18_PROGRESS_TIMEOUT_US) {

            failure = CPM18_FAILURE_RX_TIMEOUT;
            break;
        }

        //
        // Core1 completion timeout.
        //
        // Core0 transfer has finished, but Core1
        // has not published command ACK.
        //

        if (!core1_done &&
            cpm18_core0_transfer_done()) {

            uint32_t tx_elapsed =
                (uint32_t)(now_us - last_tx_progress_us);

            uint32_t rx_elapsed =
                (uint32_t)(now_us - last_rx_progress_us);

            if (tx_elapsed >= CPM18_PROGRESS_TIMEOUT_US &&
                rx_elapsed >= CPM18_PROGRESS_TIMEOUT_US) {

                failure =
                    CPM18_FAILURE_COMPLETION_TIMEOUT;

                break;
            }
        }

        //
        // Overall group timeout.
        //

        if ((uint32_t)(now_us - start_us) >=
            CPM18_GROUP_TIMEOUT_US) {

            failure = CPM18_FAILURE_GROUP_TIMEOUT;
            break;
        }

        tight_loop_contents();
    }

    //
    // Failure path.
    //
    // Request abort before printing diagnostics.
    //

    *elapsed_us =
        (uint32_t)(time_us_32() - start_us);

    cpm18_request_abort();

#if CPM18_FAULT_CASE != 0

    cpm18_k_result.actual_failure = failure;

    cpm18_k_result.transfer_elapsed_us =
        *elapsed_us;

    cpm18_k_result.tx_at_failure =
        cpm18_core0_transfer.tx_consumed;

    cpm18_k_result.rx_at_failure =
        cpm18_core0_transfer.rx_acked;

    cpm18_k_result.abort_observed =
        cpm18_abort_requested();

#endif

    printf(
        "ERROR: %s\n",
        cpm18_failure_name(failure));

    return failure;
}

//
// Print selected delay statistics.
//

static void cpm18_print_delay_stats(
    const char *name,
    const cpm18_delay_t *d) {

    uint32_t average_us = 0u;

    if (d->count != 0u) {

        average_us =
            (uint32_t)(d->total_us / d->count);
    }

    printf(
        "   %-18s count=%" PRIu32
        " avg=%" PRIu32
        " max=%" PRIu32 " us\n",
        name,
        d->count,
        average_us,
        d->max_us);
}

//
// Validate per-operation delay statistics.
//

static bool cpm18_check_delay(
    const cpm18_delay_t *d,
    uint32_t expected_count,
    uint32_t delay_max_us) {

    return !d->active &&
           d->count == expected_count &&
           d->max_us <= delay_max_us &&
           d->total_us <=
               (uint64_t)d->count * delay_max_us &&
           (expected_count == 0u ||
            d->max_us != 0u);
}

//
// Verify random delay coverage.
//
// Call only after Core1 command ACK.
//

static bool cpm18_check_delay_stats(void) {

    const cpm18_core0_transfer_t *s =
        &cpm18_core0_transfer;

    const cpm18_core1_delay_stats_t *d =
        &cpm18_core1_delay_stats;

    uint32_t tx_target =
        cpm18_config.tx_target;

    uint32_t rx_target =
        cpm18_config.rx_target;

    uint32_t max_us =
        cpm18_config.delay_max_us;

    printf("   Delay statistics:\n");

    cpm18_print_delay_stats(
        "C0 TX grant",
        &s->tx_grant_delay);

    cpm18_print_delay_stats(
        "C0 TX consume",
        &s->tx_consume_delay);

    cpm18_print_delay_stats(
        "C0 RX publish",
        &s->rx_publish_delay);

    cpm18_print_delay_stats(
        "C0 RX release",
        &s->rx_release_delay);

    cpm18_print_delay_stats(
        "C1 STATUS",
        &d->status_delay);

    cpm18_print_delay_stats(
        "C1 TX",
        &d->tx_delay);

    cpm18_print_delay_stats(
        "C1 RX",
        &d->rx_delay);

    //
    // Per-byte delay checks.
    //

    bool pass =
        cpm18_check_delay(
            &s->tx_grant_delay,
            tx_target,
            max_us) &&

        cpm18_check_delay(
            &s->tx_consume_delay,
            tx_target,
            max_us) &&

        cpm18_check_delay(
            &s->rx_publish_delay,
            rx_target,
            max_us) &&

        cpm18_check_delay(
            &s->rx_release_delay,
            rx_target,
            max_us) &&

        cpm18_check_delay(
            &d->tx_delay,
            tx_target,
            max_us) &&

        cpm18_check_delay(
            &d->rx_delay,
            rx_target,
            max_us);

    //
    // STATUS polling count is not fixed.
    //

    bool status_ok =
        !d->status_delay.active &&
        d->status_delay.count != 0u &&
        d->status_delay.max_us != 0u &&
        d->status_delay.max_us <= max_us &&
        d->status_delay.total_us <=
            (uint64_t)d->status_delay.count *
                max_us;

    pass = pass && status_ok;

    printf(
        "   Delay coverage: %s\n",
        pass ? "PASS" : "FAIL");

    return pass;
}

//
// Common transfer test.
//
// Used by groups B through G.
// Also reused by group J for restart verification.
//

static bool cpm18_test_transfer(
    const char *name,
    cpm18_command_t command,
    uint32_t tx_target,
    uint32_t rx_target,
    cpm18_pattern_t tx_pattern,
    cpm18_pattern_t rx_pattern,
    uint32_t delay_max_us) {

    //
    // Core1 must be waiting for a new command.
    //

    cpm18_state_t state =
        cpm18_get_state();

    if (state != CPM18_STATE_IDLE &&
        state != CPM18_STATE_DONE) {

        printf("%s: Invalid Core1 state\n", name);

        return false;
    }

    //
    // Previous transfer must be fully released.
    //

    if (!cpm18_usart_is_idle()) {

        printf("%s: USART not idle\n", name);

        return false;
    }

    //
    // Initialize Core0-local transfer state.
    //

    cpm18_core0_transfer =
        (cpm18_core0_transfer_t){

            .tx_random_state =
                CPM18_TX_RANDOM_SEED,

            .rx_random_state =
                CPM18_RX_RANDOM_SEED,

            .tx_delay_random_state =
                CPM18_CORE0_TX_DELAY_SEED,

            .rx_delay_random_state =
                CPM18_CORE0_RX_DELAY_SEED};

    //
    // Configure transfer.
    //
    // Published by REQUEST.
    //

    cpm18_config.tx_target = tx_target;
    cpm18_config.rx_target = rx_target;

    cpm18_config.tx_pattern = tx_pattern;
    cpm18_config.rx_pattern = rx_pattern;

    cpm18_config.delay_max_us = delay_max_us;

    printf("\n%s\n", name);

    if (delay_max_us != 0u) {

        printf(
            "   Random delay: 0..%" PRIu32 " us\n",
            delay_max_us);
    }
    //
    // Start Core1 transfer.
    //

    unsigned int request =
        cpm18_issue_command(command);

    uint32_t elapsed_us = 0u;

    cpm18_failure_t failure =
        cpm18_run_transfer(
            request,
            &elapsed_us);

    bool completed =
        failure == CPM18_FAILURE_NONE;

    //
    // Core0-local diagnostic information.
    // Safe to print even after timeout.
    //

    printf(
        "   TX granted=%" PRIu32
        " consumed=%" PRIu32 "\n",
        cpm18_core0_transfer.tx_granted,
        cpm18_core0_transfer.tx_consumed);

    printf(
        "   RX published=%" PRIu32
        " acked=%" PRIu32 "\n",
        cpm18_core0_transfer.rx_published,
        cpm18_core0_transfer.rx_acked);

    if (!completed) {

        printf(
            "   Protocol errors=%" PRIu32 "\n",
            cpm18_core0_transfer.protocol_errors);

        printf(
            "   Elapsed=%" PRIu32 " us\n",
            elapsed_us);

        printf("   FAIL\n");

        //
        // Do not read Core1 result here.
        //

        return false;
    }

    //
    // Core1 result is available after ACK.
    //

    printf(
        "   Core1 TX=%" PRIu32
        " RX=%" PRIu32 "\n",
        cpm18_result.tx_count,
        cpm18_result.rx_count);

    //
    // Verify random delay coverage.
    //

    bool delay_ok = true;

    if (delay_max_us != 0u) {

        delay_ok =
            cpm18_check_delay_stats();
    }
    //
    // Data error count.
    //

    uint32_t data_errors =
        cpm18_core0_transfer.tx_errors +
        cpm18_result.tx_errors +
        cpm18_result.rx_errors;

    //
    // Verify final transfer counts.
    //

    bool counts_ok =
        cpm18_core0_transfer_done() &&
        cpm18_result.tx_count == tx_target &&
        cpm18_result.rx_count == rx_target;

    //
    // Verify final handshake state.
    //

    bool idle_ok =
        cpm18_usart_is_idle();

    bool state_ok =
        cpm18_get_state() == CPM18_STATE_DONE;

    printf(
        "   Data errors=%" PRIu32 "\n",
        data_errors);

    printf(
        "   Protocol errors=%" PRIu32 "\n",
        cpm18_core0_transfer.protocol_errors);

    printf(
        "   Transfer counts: %s\n",
        counts_ok ? "PASS" : "FAIL");

    printf(
        "   USART idle: %s\n",
        idle_ok ? "PASS" : "FAIL");

    printf(
        "   Core1 completion: %s\n",
        state_ok ? "PASS" : "FAIL");

    //
    // Throughput measurement.
    //

    printf(
        "   Elapsed=%" PRIu32 " us\n",
        elapsed_us);

    if (elapsed_us != 0u) {

        uint64_t tx_throughput =
            (uint64_t)cpm18_core0_transfer.tx_consumed * 1000000ull / elapsed_us;

        uint64_t rx_throughput =
            (uint64_t)cpm18_core0_transfer.rx_acked * 1000000ull / elapsed_us;

        uint64_t total_bytes =
            (uint64_t)cpm18_core0_transfer.tx_consumed +
            (uint64_t)cpm18_core0_transfer.rx_acked;

        uint64_t total_throughput =
            total_bytes * 1000000ull /
            elapsed_us;

        if (tx_target != 0u) {

            printf(
                "   TX throughput=%" PRIu64 " B/s\n",
                tx_throughput);
        }

        if (rx_target != 0u) {

            printf(
                "   RX throughput=%" PRIu64 " B/s\n",
                rx_throughput);
        }

        printf(
            "   Total throughput=%" PRIu64 " B/s\n",
            total_throughput);
    }

    //
    // Final group result.
    //

    bool pass =
        counts_ok &&
        idle_ok &&
        state_ok &&
        delay_ok &&
        data_errors == 0u &&
        cpm18_result.errors == 0u &&
        cpm18_core0_transfer.protocol_errors == 0u;

    printf(
        "   %s\n",
        pass ? "PASS" : "FAIL");

    return pass;
}

//
// Group B: Basic TX.
//

static bool cpm18_test_b(void) {

    return cpm18_test_transfer(
        "B: Basic TX",
        CPM18_CMD_TEST_B,
        CPM18_BASIC_TRANSFER_SIZE,
        0u,
        CPM18_PATTERN_SEQUENTIAL,
        CPM18_PATTERN_SEQUENTIAL,
        0u);
}

static bool cpm18_test_c(void) {

    return cpm18_test_transfer(
        "C: Basic RX",
        CPM18_CMD_TEST_C,
        0u,
        CPM18_BASIC_TRANSFER_SIZE,
        CPM18_PATTERN_SEQUENTIAL,
        CPM18_PATTERN_SEQUENTIAL,
        0u);
}

static bool cpm18_test_d(void) {

    return cpm18_test_transfer(
        "D: Continuous TX (1 MiB)",
        CPM18_CMD_TEST_D,
        CPM18_STRESS_TRANSFER_SIZE,
        0u,
        CPM18_PATTERN_RANDOM,
        CPM18_PATTERN_RANDOM,
        0u);
}

static bool cpm18_test_e(void) {

    return cpm18_test_transfer(
        "E: Continuous RX (1 MiB)",
        CPM18_CMD_TEST_E,
        0u,
        CPM18_STRESS_TRANSFER_SIZE,
        CPM18_PATTERN_RANDOM,
        CPM18_PATTERN_RANDOM,
        0u);
}

static bool cpm18_test_f(void) {

    return cpm18_test_transfer(
        "F: Full duplex (1 MiB each)",
        CPM18_CMD_TEST_F,
        CPM18_STRESS_TRANSFER_SIZE,
        CPM18_STRESS_TRANSFER_SIZE,
        CPM18_PATTERN_RANDOM,
        CPM18_PATTERN_RANDOM,
        0u);
}

//
// Group G: Random delay stress tests.
//

static bool cpm18_test_g(void) {

    //
    // G-1: 0..10 us.
    //

    if (!cpm18_test_transfer(
            "G-1: Random delay (0..10 us)",
            CPM18_CMD_TEST_G,
            CPM18_DELAY_TRANSFER_SIZE,
            CPM18_DELAY_TRANSFER_SIZE,
            CPM18_PATTERN_RANDOM,
            CPM18_PATTERN_RANDOM,
            10u)) {

        return false;
    }

    //
    // G-2: 0..100 us.
    //

    if (!cpm18_test_transfer(
            "G-2: Random delay (0..100 us)",
            CPM18_CMD_TEST_G,
            CPM18_DELAY_TRANSFER_SIZE,
            CPM18_DELAY_TRANSFER_SIZE,
            CPM18_PATTERN_RANDOM,
            CPM18_PATTERN_RANDOM,
            100u)) {

        return false;
    }

    //
    // G-3: 0..1000 us.
    //

    if (!cpm18_test_transfer(
            "G-3: Random delay (0..1000 us)",
            CPM18_CMD_TEST_G,
            CPM18_DELAY_TRANSFER_SIZE,
            CPM18_DELAY_TRANSFER_SIZE,
            CPM18_PATTERN_RANDOM,
            CPM18_PATTERN_RANDOM,
            1000u)) {

        return false;
    }

    printf("\nG: Random delay tests: PASS\n");

    return true;
}

//
// Group H: Deterministic long-hold tests.
//

static bool cpm18_test_h(void) {

    static const uint32_t hold_times[] = {
        100u,
        1000u,
        10000u,
        100000u};

    static const char *const names[] = {
        "H-1: TX grant retention",
        "H-2: TX pending retention",
        "H-3: RX data retention",
        "H-4: RX ACK retention"};

    typedef bool (*hold_test_fn_t)(
        uint32_t hold_us,
        uint8_t data);

    static const hold_test_fn_t tests[] = {
        cpm18_test_h1,
        cpm18_test_h2,
        cpm18_test_h3,
        cpm18_test_h4};

    cpm18_hi_stats =
        (cpm18_hi_stats_t){0};

    printf("\nH: Long hold tests\n");

    uint32_t start_us = time_us_32();

    for (unsigned int test = 0u;
         test < 4u;
         ++test) {

        printf("\n%s\n", names[test]);

        for (unsigned int t = 0u;
             t < 4u;
             ++t) {

            uint32_t hold_us =
                hold_times[t];

            uint32_t before_checks =
                cpm18_hi_stats.checks;

            uint32_t before_samples =
                cpm18_hi_stats.hold_samples;

            uint64_t before_hold_us =
                cpm18_hi_stats.total_hold_us;

            for (unsigned int repeat = 0u;
                 repeat < CPM18_HOLD_REPEAT;
                 ++repeat) {

                uint32_t unused_random_state =
                    CPM18_TX_RANDOM_SEED;

                uint8_t data =
                    cpm18_transfer_data(
                        CPM18_PATTERN_FIXED,
                        repeat,
                        &unused_random_state);

                //
                // H-4 must use non-zero data.
                //

                if (test == 3u && data == 0u) {

                    data = CPM18_TEST_DATA_1;
                }

                if (!tests[test](
                        hold_us,
                        data)) {

                    cpm18_request_abort();

                    printf(
                        "   FAIL: hold=%" PRIu32
                        " us repeat=%u\n",
                        hold_us,
                        repeat + 1u);

                    return false;
                }

                ++cpm18_hi_stats.cases;
            }

            printf(
                "   Hold=%" PRIu32
                " us repeat=%u"
                " checks=%" PRIu32
                " samples=%" PRIu32
                " actual=%" PRIu64
                " us PASS\n",

                hold_us,

                (unsigned int)CPM18_HOLD_REPEAT,

                cpm18_hi_stats.checks -
                    before_checks,

                cpm18_hi_stats.hold_samples -
                    before_samples,

                cpm18_hi_stats.total_hold_us -
                    before_hold_us);
        }
    }

    uint32_t elapsed_us =
        (uint32_t)(time_us_32() - start_us);

    bool pass =
        cpm18_hi_stats.cases == 160u &&
        cpm18_hi_stats.errors == 0u &&
        cpm18_hi_stats.total_hold_us >=
            4444000ull &&
        cpm18_hi_check_idle();

    printf("\nH: Summary\n");

    printf(
        "   Cases=%" PRIu32 "\n",
        cpm18_hi_stats.cases);

    printf(
        "   Checks=%" PRIu32 "\n",
        cpm18_hi_stats.checks);

    printf(
        "   Hold samples=%" PRIu32 "\n",
        cpm18_hi_stats.hold_samples);

    printf(
        "   Core1 I/O operations=%" PRIu32 "\n",
        cpm18_hi_stats.io_operations);

    printf(
        "   Errors=%" PRIu32 "\n",
        cpm18_hi_stats.errors);

    printf(
        "   Total hold=%" PRIu64 " us\n",
        cpm18_hi_stats.total_hold_us);

    printf(
        "   Elapsed=%" PRIu32 " us\n",
        elapsed_us);

    printf(
        "H: Long hold tests: %s\n",
        pass ? "PASS" : "FAIL");

    return pass;
}

//
// I-1: OUT without TX grant.
//

static bool cpm18_test_i1(void) {

    if (!cpm18_hi_check_idle()) {
        return false;
    }

    uint8_t previous_data =
        IO_VOLATILE(PUTCH_DATA);

    uint8_t rejected_data =
        (uint8_t)(previous_data ^ 0xFFu);

    return cpm18_hi_status(0x00u) &&

           cpm18_hi_write(rejected_data) &&

           cpm18_hi_check_tx(
               0u, 0u, previous_data) &&

           //
           // Verify normal TX recovery.
           //

           cpm18_hi_tx_grant() &&

           cpm18_hi_status(0x01u) &&

           cpm18_hi_write(CPM18_TEST_DATA_1) &&

           cpm18_hi_tx_complete(
               CPM18_TEST_DATA_1) &&

           cpm18_hi_check_idle();
}

//
// I-2: Duplicate OUT while TX is pending.
//

static bool cpm18_test_i2(void) {

    return cpm18_hi_check_idle() &&

           cpm18_hi_tx_grant() &&

           cpm18_hi_status(0x01u) &&

           cpm18_hi_write(
               CPM18_TEST_DATA_1) &&

           cpm18_hi_check_tx(
               1u, 1u, CPM18_TEST_DATA_1) &&

           cpm18_hi_status(0x00u) &&

           //
           // Invalid second OUT.
           //

           cpm18_hi_write(
               CPM18_TEST_DATA_2) &&

           cpm18_hi_check_tx(
               1u, 1u, CPM18_TEST_DATA_1) &&

           //
           // Consume the original byte.
           //

           cpm18_hi_tx_complete(
               CPM18_TEST_DATA_1) &&

           //
           // Verify next valid TX.
           //

           cpm18_hi_tx_grant() &&

           cpm18_hi_status(0x01u) &&

           cpm18_hi_write(
               CPM18_TEST_DATA_3) &&

           cpm18_hi_tx_complete(
               CPM18_TEST_DATA_3) &&

           cpm18_hi_check_idle();
}

//
// I-3: IN without RX data.
//

static bool cpm18_test_i3(void) {

    //
    // Leave non-zero stale RX data.
    //

    if (!cpm18_hi_check_idle() ||

        !cpm18_hi_rx_publish(
            CPM18_TEST_DATA_1) ||

        !cpm18_hi_read(
            CPM18_TEST_DATA_1) ||

        !cpm18_hi_rx_complete(
            CPM18_TEST_DATA_1)) {

        return false;
    }

    //
    // DATA remains, but RXREADY is zero.
    //

    return cpm18_hi_check_rx(
               0u, 0u, CPM18_TEST_DATA_1) &&

           cpm18_hi_status(0x00u) &&

           cpm18_hi_read(0x00u) &&

           cpm18_hi_check_rx(
               0u, 0u, CPM18_TEST_DATA_1) &&

           //
           // Verify normal RX recovery.
           //

           cpm18_hi_rx_publish(
               CPM18_TEST_DATA_2) &&

           cpm18_hi_status(0x02u) &&

           cpm18_hi_read(
               CPM18_TEST_DATA_2) &&

           cpm18_hi_rx_complete(
               CPM18_TEST_DATA_2) &&

           cpm18_hi_check_idle();
}

//
// I-4: Duplicate IN while RX ACK is pending.
//

static bool cpm18_test_i4(void) {

    return cpm18_hi_check_idle() &&

           cpm18_hi_rx_publish(
               CPM18_TEST_DATA_1) &&

           cpm18_hi_status(0x02u) &&

           cpm18_hi_read(
               CPM18_TEST_DATA_1) &&

           cpm18_hi_check_rx(
               1u, 1u, CPM18_TEST_DATA_1) &&

           cpm18_hi_status(0x00u) &&

           //
           // Invalid duplicate reads.
           //

           cpm18_hi_read(0x00u) &&

           cpm18_hi_read(0x00u) &&

           cpm18_hi_check_rx(
               1u, 1u, CPM18_TEST_DATA_1) &&

           //
           // Release the original request.
           //

           cpm18_hi_rx_complete(
               CPM18_TEST_DATA_1) &&

           //
           // Verify next valid RX.
           //

           cpm18_hi_rx_publish(
               CPM18_TEST_DATA_2) &&

           cpm18_hi_status(0x02u) &&

           cpm18_hi_read(
               CPM18_TEST_DATA_2) &&

           cpm18_hi_rx_complete(
               CPM18_TEST_DATA_2) &&

           cpm18_hi_check_idle();
}

//
// I-5: Observe intermediate TX release state.
//

static bool cpm18_test_i5(void) {

    if (!cpm18_hi_check_idle() ||

        !cpm18_hi_tx_grant() ||

        !cpm18_hi_status(0x01u) ||

        !cpm18_hi_write(
            CPM18_TEST_DATA_1) ||

        !cpm18_hi_check_tx(
            1u, 1u, CPM18_TEST_DATA_1)) {

        return false;
    }

    //
    // Release phase 1.
    //
    // Keep TRIGGER asserted.
    //

    IO_VOLATILE(PUTCH_TXREADY) = 0u;

    __dmb();

    //
    // Force Core1 access while the
    // intermediate state is retained.
    //

    if (!cpm18_hi_check_tx(
            0u, 1u, CPM18_TEST_DATA_1) ||

        !cpm18_hi_status(0x00u) ||

        !cpm18_hi_write(
            CPM18_TEST_DATA_2) ||

        !cpm18_hi_check_tx(
            0u, 1u, CPM18_TEST_DATA_1) ||

        !cpm18_hi_status(0x00u)) {

        return false;
    }

    //
    // Release phase 2.
    //

    __dmb();

    IO_VOLATILE(PUTCH_TRIGGER) = 0u;

    if (!cpm18_hi_check_tx(
            0u, 0u, CPM18_TEST_DATA_1) ||

        !cpm18_hi_status(0x00u) ||

        !cpm18_hi_check_idle()) {

        return false;
    }

    //
    // Verify next grant and transfer.
    //

    return cpm18_hi_tx_grant() &&

           cpm18_hi_status(0x01u) &&

           cpm18_hi_write(
               CPM18_TEST_DATA_3) &&

           cpm18_hi_tx_complete(
               CPM18_TEST_DATA_3) &&

           cpm18_hi_check_idle();
}

//
// I-6: Observe intermediate RX release state.
//

static bool cpm18_test_i6(void) {

    if (!cpm18_hi_check_idle() ||

        !cpm18_hi_rx_publish(
            CPM18_TEST_DATA_1) ||

        !cpm18_hi_status(0x02u) ||

        !cpm18_hi_read(
            CPM18_TEST_DATA_1) ||

        !cpm18_hi_check_rx(
            1u, 1u, CPM18_TEST_DATA_1)) {

        return false;
    }

    //
    // Release phase 1.
    //
    // Keep ACK asserted.
    //

    IO_VOLATILE(GETCH_RXREADY) = 0u;

    __dmb();

    //
    // Force Core1 access while the
    // intermediate state is retained.
    //

    if (!cpm18_hi_check_rx(
            0u, 1u, CPM18_TEST_DATA_1) ||

        !cpm18_hi_status(0x00u) ||

        !cpm18_hi_read(0x00u) ||

        !cpm18_hi_check_rx(
            0u, 1u, CPM18_TEST_DATA_1) ||

        !cpm18_hi_status(0x00u)) {

        return false;
    }

    //
    // Release phase 2.
    //

    __dmb();

    IO_VOLATILE(GETCH_ACK) = 0u;

    if (!cpm18_hi_check_rx(
            0u, 0u, CPM18_TEST_DATA_1) ||

        !cpm18_hi_status(0x00u) ||

        !cpm18_hi_check_idle()) {

        return false;
    }

    //
    // Verify next RX publication.
    //

    return cpm18_hi_rx_publish(
               CPM18_TEST_DATA_3) &&

           cpm18_hi_status(0x02u) &&

           cpm18_hi_read(
               CPM18_TEST_DATA_3) &&

           cpm18_hi_rx_complete(
               CPM18_TEST_DATA_3) &&

           cpm18_hi_check_idle();
}

//
// Group I: Deterministic invalid-access
// and intermediate-state tests.
//

static bool cpm18_test_i(void) {

    static const char *const names[] = {
        "I-1: OUT without grant",
        "I-2: Duplicate OUT",
        "I-3: IN without RX data",
        "I-4: Duplicate IN",
        "I-5: Intermediate TX release",
        "I-6: Intermediate RX release"};

    typedef bool (*invalid_test_fn_t)(void);

    static const invalid_test_fn_t tests[] = {
        cpm18_test_i1,
        cpm18_test_i2,
        cpm18_test_i3,
        cpm18_test_i4,
        cpm18_test_i5,
        cpm18_test_i6};

    cpm18_hi_stats =
        (cpm18_hi_stats_t){0};

    printf("\nI: Invalid access tests\n");

    uint32_t start_us = time_us_32();

    for (unsigned int test = 0u;
         test < 6u;
         ++test) {

        uint32_t before_checks =
            cpm18_hi_stats.checks;

        for (unsigned int repeat = 0u;
             repeat < 10u;
             ++repeat) {

            if (!tests[test]()) {

                cpm18_request_abort();

                printf(
                    "%s repeat=%u FAIL\n",
                    names[test],
                    repeat + 1u);

                return false;
            }

            ++cpm18_hi_stats.cases;
        }

        printf(
            "%s: repeat=10"
            " checks=%" PRIu32
            " PASS\n",

            names[test],

            cpm18_hi_stats.checks -
                before_checks);
    }

    uint32_t elapsed_us =
        (uint32_t)(time_us_32() - start_us);

    bool pass =
        cpm18_hi_stats.cases == 60u &&
        cpm18_hi_stats.errors == 0u &&
        cpm18_hi_check_idle();

    printf("\nI: Summary\n");

    printf(
        "   Cases=%" PRIu32 "\n",
        cpm18_hi_stats.cases);

    printf(
        "   Checks=%" PRIu32 "\n",
        cpm18_hi_stats.checks);

    printf(
        "   Core1 I/O operations=%" PRIu32 "\n",
        cpm18_hi_stats.io_operations);

    printf(
        "   Errors=%" PRIu32 "\n",
        cpm18_hi_stats.errors);

    printf(
        "   Elapsed=%" PRIu32 " us\n",
        elapsed_us);

    printf(
        "I: Invalid access tests: %s\n",
        pass ? "PASS" : "FAIL");

    return pass;
}

// ============================================================
// Group J: Non-interference and restart tests
// ============================================================

typedef struct {
    uint32_t checks;
    uint32_t errors;
} cpm18_j_stats_t;

static cpm18_j_stats_t cpm18_j_stats;

//
// Check one expected value.
//

static bool cpm18_j_check(
    const char *name,
    uint32_t index,
    uint32_t actual,
    uint32_t expected) {

    ++cpm18_j_stats.checks;

    if (actual == expected) {
        return true;
    }

    ++cpm18_j_stats.errors;

    printf(
        "ERROR: %s[%04" PRIX32 "]"
        " actual=%02" PRIX32
        " expected=%02" PRIX32 "\n",
        name,
        index,
        actual,
        expected);

    return false;
}

//
// Expected main memory pattern.
//

static inline uint8_t cpm18_j_mem_data(
    uint32_t address) {

    return (uint8_t)((address >> 8) ^
                     address ^
                     CPM18_J_MEM_XOR);
}

//
// Expected test I/O pattern.
//

static inline uint8_t cpm18_j_io_data(
    uint32_t port) {

    return (uint8_t)(port ^ CPM18_J_IO_XOR);
}

//
// Expected non-USART shared-register pattern.
//

static inline uint8_t cpm18_j_shared_data(
    uint32_t offset) {

    return (uint8_t)(CPM18_J_SHARED_BASE + offset);
}

//
// Verify that Core1 has no outstanding command.
//

static bool cpm18_j_check_quiescent(void) {

    unsigned int request =
        atomic_load_explicit(
            &cpm18_request,
            memory_order_relaxed);

    unsigned int ack =
        atomic_load_explicit(
            &cpm18_ack,
            memory_order_acquire);

    cpm18_state_t state =
        cpm18_get_state();

    bool state_ok =
        state == CPM18_STATE_IDLE ||
        state == CPM18_STATE_DONE;

    return cpm18_j_check(
               "Core1 quiescent",
               0u,
               state_ok ? 1u : 0u,
               1u) &&

           cpm18_j_check(
               "Request/ACK",
               0u,
               ack,
               request) &&

           cpm18_j_check(
               "Abort requested",
               0u,
               cpm18_abort_requested() ? 1u : 0u,
               0u);
}

//
// Verify USART idle state.
//

static bool cpm18_j_check_idle(void) {

    return cpm18_j_check(
               "PUTCH_TXREADY",
               PUTCH_TXREADY,
               IO_VOLATILE(PUTCH_TXREADY),
               0u) &&

           cpm18_j_check(
               "PUTCH_TRIGGER",
               PUTCH_TRIGGER,
               IO_VOLATILE(PUTCH_TRIGGER),
               0u) &&

           cpm18_j_check(
               "GETCH_RXREADY",
               GETCH_RXREADY,
               IO_VOLATILE(GETCH_RXREADY),
               0u) &&

           cpm18_j_check(
               "GETCH_ACK",
               GETCH_ACK,
               IO_VOLATILE(GETCH_ACK),
               0u);
}

//
// Execute an FDC sentinel operation on Core1.
//

static bool cpm18_j_fdc_command(
    cpm18_command_t command) {

    if (!cpm18_j_check_quiescent()) {
        return false;
    }

    unsigned int request =
        cpm18_issue_command(command);

    //
    // Wait for Core1 to publish its result.
    //

    if (!cpm18_wait_ack(
            request,
            CPM18_IO_TIMEOUT_US)) {

        ++cpm18_j_stats.errors;

        cpm18_request_abort();

        printf("ERROR: Group J FDC timeout\n");

        return false;
    }

    //
    // Result access is safe after acquiring ACK.
    //

    cpm18_j_stats.checks +=
        cpm18_result.checks;

    cpm18_j_stats.errors +=
        cpm18_result.errors;

    bool pass =
        cpm18_j_check(
            "FDC check count",
            0u,
            cpm18_result.checks,
            8u) &&

        cpm18_j_check(
            "FDC errors",
            0u,
            cpm18_result.errors,
            0u) &&

        cpm18_j_check_quiescent();

    if (!pass) {
        cpm18_request_abort();
    }

    return pass;
}

//
// Verify all 64 KiB of main memory.
//

static bool cpm18_j_check_mem(void) {

    for (uint32_t address = 0u;
         address < CPM18_J_MEM_SIZE;
         ++address) {

        if (!cpm18_j_check(
                "MEM",
                address,
                mem[address],
                cpm18_j_mem_data(address))) {

            return false;
        }
    }

    return true;
}

//
// Verify all 256 test I/O registers.
//

static bool cpm18_j_check_io(void) {

    for (uint32_t port = 0u;
         port < CPM18_J_IO_SIZE;
         ++port) {

        if (!cpm18_j_check(
                "IO_TEST",
                port,
                io_test[port],
                cpm18_j_io_data(port))) {

            return false;
        }
    }

    return true;
}

//
// Verify non-USART shared registers.
//
// initialized == false:
//     Original sentinel pattern.
//
// initialized == true:
//     Zero values after io_shared_init().
//

static bool cpm18_j_check_shared(
    bool initialized) {

    for (uint32_t offset =
             CPM18_J_SHARED_FIRST;

         offset < CPM18_J_SHARED_SIZE;

         ++offset) {

        uint8_t expected =
            initialized
                ? 0u
                : cpm18_j_shared_data(offset);

        if (!cpm18_j_check(
                "IO_SHARED",
                offset,
                IO_VOLATILE(offset),
                expected)) {

            return false;
        }
    }

    return true;
}

//
// Prepare retention sentinels before groups B-I.
//

static bool cpm18_j_prepare(void) {

    cpm18_j_stats =
        (cpm18_j_stats_t){0};

    printf("\nJ: Prepare retention sentinels\n");

    uint32_t start_us = time_us_32();

    //
    // Confirm safe initial conditions.
    //

    if (!cpm18_j_check_quiescent() ||
        !cpm18_j_check_idle()) {

        return false;
    }

    //
    // Initialize all 64 KiB of main memory.
    //

    for (uint32_t address = 0u;
         address < CPM18_J_MEM_SIZE;
         ++address) {

        mem[address] =
            cpm18_j_mem_data(address);
    }

    //
    // Initialize all 256 test I/O registers.
    //

    for (uint32_t port = 0u;
         port < CPM18_J_IO_SIZE;
         ++port) {

        io_test[port] =
            cpm18_j_io_data(port);
    }

    //
    // Initialize non-USART shared registers.
    //
    // Leave offsets 00h-05h untouched.
    //

    for (uint32_t offset =
             CPM18_J_SHARED_FIRST;

         offset < CPM18_J_SHARED_SIZE;

         ++offset) {

        IO_VOLATILE(offset) =
            cpm18_j_shared_data(offset);
    }

    //
    // Verify the initial sentinel contents.
    //

    if (!cpm18_j_check_mem() ||
        !cpm18_j_check_io() ||
        !cpm18_j_check_shared(false)) {

        return false;
    }

    //
    // Initialize Core1-owned FDC state.
    //

    if (!cpm18_j_fdc_command(
            CPM18_CMD_J_FDC_SETUP)) {

        return false;
    }

    //
    // Verify that FDC setup did not affect
    // memory or shared registers.
    //

    if (!cpm18_j_check_mem() ||
        !cpm18_j_check_io() ||
        !cpm18_j_check_shared(false) ||
        !cpm18_j_check_idle()) {

        return false;
    }

    uint32_t elapsed_us =
        (uint32_t)(time_us_32() - start_us);

    printf("   MEM: 65536 bytes PASS\n");
    printf("   IO_TEST: 256 bytes PASS\n");
    printf("   IO_SHARED: 26 bytes PASS\n");
    printf("   FDC sentinel: PASS\n");

    printf(
        "   Checks=%" PRIu32
        " errors=%" PRIu32 "\n",
        cpm18_j_stats.checks,
        cpm18_j_stats.errors);

    printf(
        "   Elapsed=%" PRIu32 " us\n",
        elapsed_us);

    printf("J: Sentinel preparation: PASS\n");

    return true;
}

//
// J-1 through J-5:
// Verify retention after groups B-I.
//

static bool cpm18_j_check_retention(void) {

    printf("\nJ: Non-interference tests\n");

    if (!cpm18_j_check_quiescent() ||
        !cpm18_j_check_idle()) {

        return false;
    }

    printf("J-1: USART idle: PASS\n");

    if (!cpm18_j_check_mem()) {
        return false;
    }

    printf(
        "J-2: MEM retention:"
        " 65536 bytes PASS\n");

    if (!cpm18_j_check_io()) {
        return false;
    }

    printf(
        "J-3: IO_TEST retention:"
        " 256 bytes PASS\n");

    if (!cpm18_j_check_shared(false)) {
        return false;
    }

    printf(
        "J-4: IO_SHARED retention:"
        " 26 bytes PASS\n");

    if (!cpm18_j_fdc_command(
            CPM18_CMD_J_FDC_CHECK)) {

        return false;
    }

    printf(
        "J-5: FDC retention:"
        " 8 checks PASS\n");

    return true;
}

//
// J-6: Reinitialize shared registers.
//
// Core1 remains alive but quiescent.
//

static bool cpm18_j_reinitialize(void) {

    //
    // Confirm that no command or
    // USART handshake is outstanding.
    //

    if (!cpm18_j_check_quiescent() ||
        !cpm18_j_check_idle()) {

        return false;
    }

    //
    // Reinitialize shared registers only.
    //

    io_shared_init();

    __dmb();

    //
    // Verify all 32 shared bytes.
    //

    for (uint32_t offset = 0u;
         offset < CPM18_J_SHARED_SIZE;
         ++offset) {

        if (!cpm18_j_check(
                "IO_SHARED init",
                offset,
                IO_VOLATILE(offset),
                0u)) {

            return false;
        }
    }

    //
    // Verify that unrelated state
    // was not initialized.
    //

    if (!cpm18_j_check_mem() ||
        !cpm18_j_check_io() ||
        !cpm18_j_fdc_command(
            CPM18_CMD_J_FDC_CHECK) ||
        !cpm18_j_check_idle()) {

        return false;
    }

    printf(
        "J-6: IO_SHARED reinitialize:"
        " 32 bytes PASS\n");

    printf("   MEM retention: PASS\n");
    printf("   IO_TEST retention: PASS\n");
    printf("   FDC retention: PASS\n");

    return true;
}

//
// J-7: Repeat basic TX/RX tests.
//

static bool cpm18_j_restart(void) {

    printf("\nJ-7: Restart USART tests\n");

    if (!cpm18_j_check_quiescent() ||
        !cpm18_j_check_idle()) {

        return false;
    }

    //
    // Reuse existing basic transfer tests.
    //

    if (!cpm18_test_b()) {
        return false;
    }

    if (!cpm18_test_c()) {
        return false;
    }

    //
    // Verify completion of both transfers.
    //

    if (!cpm18_j_check_quiescent() ||
        !cpm18_j_check_idle()) {

        return false;
    }

    printf("J-7: USART restart: PASS\n");

    return true;
}

//
// J-8: Final non-interference check.
//

static bool cpm18_j_check_final(void) {

    if (!cpm18_j_check_quiescent() ||
        !cpm18_j_check_idle()) {

        return false;
    }

    //
    // Verify original memory and I/O patterns.
    //

    if (!cpm18_j_check_mem() ||
        !cpm18_j_check_io()) {

        return false;
    }

    //
    // Non-USART shared registers must
    // retain their initialized zero values.
    //

    if (!cpm18_j_check_shared(true)) {
        return false;
    }

    //
    // FDC state must remain unchanged.
    //

    if (!cpm18_j_fdc_command(
            CPM18_CMD_J_FDC_CHECK)) {

        return false;
    }

    //
    // Final USART state.
    //

    if (!cpm18_j_check_idle()) {
        return false;
    }

    printf("\nJ-8: Final retention\n");

    printf("   MEM: 65536 bytes PASS\n");
    printf("   IO_TEST: 256 bytes PASS\n");
    printf("   IO_SHARED: 26 bytes PASS\n");
    printf("   FDC: 8 checks PASS\n");
    printf("   USART idle: PASS\n");
    printf("   Core1 quiescent: PASS\n");

    printf("J-8: Final retention: PASS\n");

    return true;
}

//
// Group J:
// Non-interference and restart tests.
//

static bool cpm18_test_j(void) {

    uint32_t start_us = time_us_32();

    uint32_t before_checks =
        cpm18_j_stats.checks;

    bool pass =
        cpm18_j_check_retention() &&
        cpm18_j_reinitialize() &&
        cpm18_j_restart() &&
        cpm18_j_check_final();

    pass =
        pass &&
        cpm18_j_stats.errors == 0u;

    if (!pass) {
        cpm18_request_abort();
    }

    uint32_t elapsed_us =
        (uint32_t)(time_us_32() - start_us);

    printf("\nJ: Summary\n");

    printf(
        "   Final phase checks=%" PRIu32 "\n",
        cpm18_j_stats.checks -
            before_checks);

    printf(
        "   Total checks=%" PRIu32 "\n",
        cpm18_j_stats.checks);

    printf(
        "   Errors=%" PRIu32 "\n",
        cpm18_j_stats.errors);

    printf(
        "   Elapsed=%" PRIu32 " us\n",
        elapsed_us);

    printf(
        "J: Non-interference and restart: %s\n",
        pass ? "PASS" : "FAIL");

    return pass;
}

//
// Stop Core1 and perform safe finalization.
//
// Do not access Core1-owned results or
// shared registers unless STOPPED is confirmed.
//

static bool cpm18_finish_core1(bool normal) {

#if CPM18_FAULT_CASE != 0

    uint32_t stop_start_us = time_us_32();

#endif

    bool stopped =
        cpm18_stop_core1(normal);

#if CPM18_FAULT_CASE != 0

    cpm18_k_result.stop_elapsed_us =
        (uint32_t)(time_us_32() - stop_start_us);

    cpm18_k_result.actual_stopped = stopped;

#endif

    printf(
        "\nCore1 stop: %s\n",
        stopped ? "PASS" : "FAIL");

    if (!stopped) {

        printf(
            "ERROR: Core1 quiescence "
            "not confirmed\n");

        printf(
            "Shared registers "
            "not reinitialized\n");

        return false;
    }

    //
    // Core1 is now quiescent.
    //

    if (!normal) {

        printf(
            "Final Core1 TX=%" PRIu32
            " RX=%" PRIu32 "\n",
            cpm18_result.tx_count,
            cpm18_result.rx_count);

#if CPM18_FAULT_CASE != 0

        cpm18_k_result.core1_result_accessed = true;

#endif

        printf(
            "Final PUTCH: "
            "TRIGGER=%u TXREADY=%u DATA=%02X\n",
            (unsigned int)
                IO_VOLATILE(PUTCH_TRIGGER),
            (unsigned int)
                IO_VOLATILE(PUTCH_TXREADY),
            (unsigned int)
                IO_VOLATILE(PUTCH_DATA));

        printf(
            "Final GETCH: "
            "ACK=%u RXREADY=%u DATA=%02X\n",
            (unsigned int)
                IO_VOLATILE(GETCH_ACK),
            (unsigned int)
                IO_VOLATILE(GETCH_RXREADY),
            (unsigned int)
                IO_VOLATILE(GETCH_DATA));
    }

    io_shared_init();

#if CPM18_FAULT_CASE != 0

    cpm18_k_result.shared_reinitialized = true;

#endif

    return true;
}

#if CPM18_FAULT_CASE != 0

//
// Common Group K result verification.
//

static bool cpm18_k_check_result(void) {

    const cpm18_k_result_t *r =
        &cpm18_k_result;

    bool failure_ok =
        r->actual_failure ==
        r->expected_failure;

    bool stop_ok =
        r->actual_stopped ==
        r->expected_stopped;

    bool cleanup_ok;

    if (r->expected_stopped) {

        cleanup_ok =
            r->core1_result_accessed &&
            r->shared_reinitialized;

    } else {

        cleanup_ok =
            !r->core1_result_accessed &&
            !r->shared_reinitialized;
    }

    printf("\nK: Common result verification\n");

    printf(
        "   Fault injected: %s\n",
        r->injected ? "PASS" : "FAIL");

    printf(
        "   Expected failure: %s\n",
        cpm18_failure_name(
            r->expected_failure));

    printf(
        "   Actual failure: %s\n",
        cpm18_failure_name(
            r->actual_failure));

    printf(
        "   Failure reason: %s\n",
        failure_ok ? "PASS" : "FAIL");

    printf(
        "   ABORT observed: %s\n",
        r->abort_observed ? "PASS" : "FAIL");

    printf(
        "   Stop result: %s\n",
        stop_ok ? "PASS" : "FAIL");

    printf(
        "   Safe finalization: %s\n",
        cleanup_ok ? "PASS" : "FAIL");

    printf(
        "   Transfer elapsed=%" PRIu32 " us\n",
        r->transfer_elapsed_us);

    printf(
        "   Stop elapsed=%" PRIu32 " us\n",
        r->stop_elapsed_us);

    return r->injected &&
           failure_ok &&
           r->abort_observed &&
           stop_ok &&
           cleanup_ok;
}

#endif

#if CPM18_FAULT_CASE >= 1 && CPM18_FAULT_CASE <= 3

//
// Execute Group K-1 through K-3.
//
// Called by Core0 only.
//

static bool cpm18_test_k_progress(void) {

#if CPM18_FAULT_CASE == 1

    const char *name =
        "K-1: TX progress timeout";

    const cpm18_command_t command =
        CPM18_CMD_TEST_B;

    const uint32_t tx_target =
        CPM18_K_TRANSFER_SIZE;

    const uint32_t rx_target = 0u;

    const cpm18_failure_t expected_failure =
        CPM18_FAILURE_TX_TIMEOUT;

#elif CPM18_FAULT_CASE == 2

    const char *name =
        "K-2: RX progress timeout";

    const cpm18_command_t command =
        CPM18_CMD_TEST_C;

    const uint32_t tx_target = 0u;

    const uint32_t rx_target =
        CPM18_K_TRANSFER_SIZE;

    const cpm18_failure_t expected_failure =
        CPM18_FAILURE_RX_TIMEOUT;

#else

    const char *name =
        "K-3: Full-duplex partial stall";

    const cpm18_command_t command =
        CPM18_CMD_TEST_F;

    const uint32_t tx_target =
        CPM18_K_TRANSFER_SIZE;

    const uint32_t rx_target =
        CPM18_K_TRANSFER_SIZE;

    const cpm18_failure_t expected_failure =
        CPM18_FAILURE_TX_TIMEOUT;

#endif

    cpm18_k_result_init(
        expected_failure,
        true);

    // printf("\n%s\n", name);

    //
    // Reuse the normal transfer implementation.
    //

    bool completed =
        cpm18_test_transfer(
            name,
            command,
            tx_target,
            rx_target,
            CPM18_PATTERN_SEQUENTIAL,
            CPM18_PATTERN_SEQUENTIAL,
            0u);

    //
    // Normal completion is unexpected.
    //

    if (completed) {

        printf(
            "ERROR: Unexpected transfer completion\n");

        return false;
    }

    //
    // A failed transfer alone is not sufficient.
    // Verify the recorded failure reason.
    //

    return cpm18_k_result.injected &&
           cpm18_k_result.actual_failure ==
               expected_failure &&
           cpm18_k_result.abort_observed;
}

//
// Verify K-1 through K-3 specific conditions.
//
// Core1-owned results may be inspected only
// after STOPPED has been confirmed.
//

static bool cpm18_k_check_progress(void) {

    const cpm18_k_result_t *r =
        &cpm18_k_result;

    const cpm18_core0_transfer_t *s =
        &cpm18_core0_transfer;

    bool injection_ok;
    bool counts_ok;
    bool continuation_ok = true;

#if CPM18_FAULT_CASE == 1

    injection_ok =
        r->tx_at_injection == CPM18_K_STALL_COUNT &&
        r->rx_at_injection == 0u;

    counts_ok =
        s->tx_granted == CPM18_K_STALL_COUNT &&
        r->tx_at_failure == CPM18_K_STALL_COUNT &&
        s->rx_published == 0u &&
        r->rx_at_failure == 0u;

#elif CPM18_FAULT_CASE == 2

    injection_ok =
        r->tx_at_injection == 0u &&
        r->rx_at_injection == CPM18_K_STALL_COUNT;

    counts_ok =
        s->tx_granted == 0u &&
        r->tx_at_failure == 0u &&
        s->rx_published == CPM18_K_STALL_COUNT &&
        r->rx_at_failure == CPM18_K_STALL_COUNT;

#else

    injection_ok =
        r->tx_at_injection == CPM18_K_STALL_COUNT &&
        r->rx_at_injection <= CPM18_K_STALL_COUNT;

    counts_ok =
        s->tx_granted == CPM18_K_STALL_COUNT &&
        r->tx_at_failure == CPM18_K_STALL_COUNT &&
        s->rx_published == CPM18_K_TRANSFER_SIZE &&
        r->rx_at_failure == CPM18_K_TRANSFER_SIZE;

    continuation_ok =
        r->rx_at_failure > r->rx_at_injection;

#endif

    //
    // Verify actual stall duration.
    //

    uint32_t stall_us =
        r->transfer_elapsed_us -
        r->injection_elapsed_us;

    bool timing_ok =
        r->injected &&
        r->transfer_elapsed_us >=
            r->injection_elapsed_us &&
        stall_us >= CPM18_PROGRESS_TIMEOUT_US &&
        stall_us <= CPM18_PROGRESS_TIMEOUT_US +
                        CPM18_K_TIMEOUT_MARGIN_US;

    //
    // Core0-owned error counters.
    //

    bool protocol_ok =
        s->protocol_errors == 0u;

    bool data_ok = false;
    bool core1_counts_ok = false;

    //
    // Never read Core1-owned results
    // without confirmed STOPPED.
    //

    if (r->actual_stopped) {

        data_ok =
            s->tx_errors == 0u &&
            cpm18_result.tx_errors == 0u &&
            cpm18_result.rx_errors == 0u;

        core1_counts_ok =
            cpm18_result.tx_count ==
                r->tx_at_failure &&
            cpm18_result.rx_count ==
                r->rx_at_failure;
    }

    printf("\nK: Progress verification\n");

    printf(
        "   At injection: TX=%" PRIu32
        " RX=%" PRIu32 "\n",
        r->tx_at_injection,
        r->rx_at_injection);

    printf(
        "   At failure:   TX=%" PRIu32
        " RX=%" PRIu32 "\n",
        r->tx_at_failure,
        r->rx_at_failure);

    printf(
        "   Injection elapsed=%" PRIu32 " us\n",
        r->injection_elapsed_us);

    printf(
        "   Stall duration=%" PRIu32 " us\n",
        stall_us);

    printf(
        "   Injection point: %s\n",
        injection_ok ? "PASS" : "FAIL");

    printf(
        "   Transfer counts: %s\n",
        counts_ok ? "PASS" : "FAIL");

    printf(
        "   Timeout timing: %s\n",
        timing_ok ? "PASS" : "FAIL");

#if CPM18_FAULT_CASE == 3

    printf(
        "   RX continuation: %s\n",
        continuation_ok ? "PASS" : "FAIL");

#endif

    printf(
        "   Protocol errors: %s\n",
        protocol_ok ? "PASS" : "FAIL");

    printf(
        "   Data integrity: %s\n",
        data_ok ? "PASS" : "FAIL");

    printf(
        "   Core1 transfer counts: %s\n",
        core1_counts_ok ? "PASS" : "FAIL");

    return injection_ok &&
           counts_ok &&
           continuation_ok &&
           timing_ok &&
           protocol_ok &&
           data_ok &&
           core1_counts_ok;
}

#endif

#if CPM18_FAULT_CASE >= 4 && CPM18_FAULT_CASE <= 6

static bool cpm18_test_k_extended(void) {

#if CPM18_FAULT_CASE == 4

    const char *name =
        "K-4: Core1 completion timeout";

    const cpm18_failure_t expected_failure =
        CPM18_FAILURE_COMPLETION_TIMEOUT;

#elif CPM18_FAULT_CASE == 5

    const char *name =
        "K-5: Abort request";

    const cpm18_failure_t expected_failure =
        CPM18_FAILURE_ABORT;

#else

    const char *name =
        "K-6: Overall group timeout";

    const cpm18_failure_t expected_failure =
        CPM18_FAILURE_GROUP_TIMEOUT;

#endif

    cpm18_k_result_init(
        expected_failure,
        true);

    bool completed =
        cpm18_test_transfer(
            name,
            CPM18_CMD_TEST_B,
            CPM18_K_TRANSFER_SIZE,
            0u,
            CPM18_PATTERN_SEQUENTIAL,
            CPM18_PATTERN_SEQUENTIAL,
            0u);

    if (completed) {

        printf(
            "ERROR: Unexpected transfer completion\n");

        return false;
    }

    return cpm18_k_result.injected &&
           cpm18_k_result.actual_failure ==
               expected_failure &&
           cpm18_k_result.abort_observed;
}

#endif

#if CPM18_FAULT_CASE >= 4 && CPM18_FAULT_CASE <= 6

//
// Verify K-4 through K-6 specific conditions.
//
// Core1-owned results may be inspected only
// after STOPPED has been confirmed.
//

static bool cpm18_k_check_extended(void) {

    const cpm18_k_result_t *r =
        &cpm18_k_result;

    const cpm18_core0_transfer_t *s =
        &cpm18_core0_transfer;

    bool injection_ok = false;
    bool counts_ok = false;
    bool timing_ok = false;
    bool specific_ok = false;

    bool protocol_ok =
        s->protocol_errors == 0u;

    bool data_ok = false;
    bool core1_counts_ok = false;

    uint32_t duration_us = 0u;

    bool duration_valid =
        r->injected &&
        r->transfer_elapsed_us >=
            r->injection_elapsed_us;

    if (duration_valid) {

        duration_us =
            r->transfer_elapsed_us -
            r->injection_elapsed_us;
    }

    printf("\nK: Extended verification\n");

    printf(
        "   At injection: TX=%" PRIu32
        " RX=%" PRIu32 "\n",
        r->tx_at_injection,
        r->rx_at_injection);

    printf(
        "   At failure:   TX=%" PRIu32
        " RX=%" PRIu32 "\n",
        r->tx_at_failure,
        r->rx_at_failure);

    printf(
        "   Injection elapsed=%" PRIu32 " us\n",
        r->injection_elapsed_us);

#if CPM18_FAULT_CASE == 4

    injection_ok =
        r->injected &&
        r->tx_at_injection ==
            CPM18_K_TRANSFER_SIZE &&
        r->rx_at_injection == 0u;

    counts_ok =
        r->tx_at_failure ==
        CPM18_K_TRANSFER_SIZE;

    //
    // The injection observation may be slightly
    // later than the last TX progress timestamp.
    //

    timing_ok =
        duration_valid &&
        duration_us >=
            CPM18_PROGRESS_TIMEOUT_US -
                CPM18_K_TIMEOUT_MARGIN_US &&
        duration_us <=
            CPM18_PROGRESS_TIMEOUT_US +
                CPM18_K_TIMEOUT_MARGIN_US;

    //
    // Confirm that the current command was
    // never acknowledged.
    //

    specific_ok =
        r->completion_withheld &&
        atomic_load_explicit(
            &cpm18_ack,
            memory_order_acquire) !=
            atomic_load_explicit(
                &cpm18_request,
                memory_order_relaxed);

    printf(
        "   Completion wait=%" PRIu32 " us\n",
        duration_us);

    printf(
        "   Completion withheld: %s\n",
        specific_ok ? "PASS" : "FAIL");

#elif CPM18_FAULT_CASE == 5

    injection_ok =
        r->injected &&
        r->tx_at_injection ==
            CPM18_K_STALL_COUNT &&
        r->rx_at_injection == 0u;

    counts_ok =
        r->tx_at_failure ==
        CPM18_K_STALL_COUNT;

    timing_ok =
        duration_valid &&
        duration_us <=
            CPM18_K5_ABORT_MARGIN_US;

    specific_ok =
        r->tx_at_failure ==
            r->tx_at_injection &&
        r->rx_at_failure ==
            r->rx_at_injection;

    printf(
        "   Abort detection=%" PRIu32 " us\n",
        duration_us);

    printf(
        "   No additional transfer: %s\n",
        specific_ok ? "PASS" : "FAIL");

#else

    injection_ok =
        r->injected &&
        r->tx_at_injection == 0u &&
        r->rx_at_injection == 0u;

    counts_ok =
        r->tx_at_failure >= CPM18_K6_MIN_COUNT &&
        r->tx_at_failure <= CPM18_K6_MAX_COUNT;

    timing_ok =
        r->transfer_elapsed_us >=
            CPM18_GROUP_TIMEOUT_US &&
        r->transfer_elapsed_us <=
            CPM18_GROUP_TIMEOUT_US +
                CPM18_K_TIMEOUT_MARGIN_US;

    uint32_t final_gap_us =
        r->transfer_elapsed_us -
        r->last_tx_progress_elapsed_us;

    specific_ok =
        r->tx_at_failure != 0u &&
        r->max_tx_progress_gap_us != 0u &&
        r->max_tx_progress_gap_us <
            CPM18_PROGRESS_TIMEOUT_US &&
        final_gap_us <
            CPM18_PROGRESS_TIMEOUT_US;

    printf(
        "   Group elapsed=%" PRIu32 " us\n",
        r->transfer_elapsed_us);

    printf(
        "   Maximum TX progress gap=%" PRIu32
        " us\n",
        r->max_tx_progress_gap_us);

    printf(
        "   Final TX progress gap=%" PRIu32
        " us\n",
        final_gap_us);

    printf(
        "   Continuous TX progress: %s\n",
        specific_ok ? "PASS" : "FAIL");

#endif

    //
    // Common transfer count conditions.
    //

    counts_ok =
        counts_ok &&
        s->tx_granted == r->tx_at_failure &&
        s->tx_consumed == r->tx_at_failure &&
        s->rx_published == 0u &&
        s->rx_acked == 0u &&
        r->rx_at_failure == 0u;

    //
    // Never inspect Core1-owned results
    // without confirmed STOPPED.
    //

    if (r->actual_stopped) {

        data_ok =
            s->tx_errors == 0u &&
            cpm18_result.tx_errors == 0u &&
            cpm18_result.rx_errors == 0u;

        core1_counts_ok =
            cpm18_result.tx_count ==
                r->tx_at_failure &&
            cpm18_result.rx_count ==
                r->rx_at_failure;
    }

    printf(
        "   Injection point: %s\n",
        injection_ok ? "PASS" : "FAIL");

    printf(
        "   Transfer counts: %s\n",
        counts_ok ? "PASS" : "FAIL");

    printf(
        "   Detection timing: %s\n",
        timing_ok ? "PASS" : "FAIL");

    printf(
        "   Protocol errors: %s\n",
        protocol_ok ? "PASS" : "FAIL");

    printf(
        "   Data integrity: %s\n",
        data_ok ? "PASS" : "FAIL");

    printf(
        "   Core1 transfer counts: %s\n",
        core1_counts_ok ? "PASS" : "FAIL");

    return injection_ok &&
           counts_ok &&
           timing_ok &&
           specific_ok &&
           protocol_ok &&
           data_ok &&
           core1_counts_ok;
}

#endif

// ============================================================
// MODE 18 main
// ============================================================

int z80_test_main(void) {

    z80_gpio_init();

    stdio_init_all();
    cdc_wait_connected();

    printf("\n------ rp2350 start ------\n");

    printf(
        "CP/M Step 3-6: "
        "Dual-core virtual USART test\n");

    printf("Test mode: %u\n",
           (unsigned int)Z80_TEST_8_3_MODE);

#if CPM18_FAULT_CASE == 0

    printf("Development stage: 3-6-6\n");

#else

    printf("Development stage: 3-6-7-2\n");

    printf(
        "Fault case: K-%u\n",
        (unsigned int)CPM18_FAULT_CASE);

#endif

    //
    // Initialize before Core1 launch.
    //

    io_shared_init();

    if (!cpm18_control_init()) {

        printf("Atomic lock-free: FAIL\n");
        printf("MODE 18 Stage 6: FAIL\n");

        while (true) {
            tight_loop_contents();
        }
    }

    printf("Atomic lock-free: PASS\n");

    //
    // Launch test-specific Core1.
    //

    multicore_launch_core1(cpm18_core1_entry);

    bool pass = cpm18_wait_state(
        CPM18_STATE_IDLE,
        CPM18_START_TIMEOUT_US);

    printf(
        "Core1 startup: %s\n",
        pass ? "PASS" : "FAIL");

    //
    // Group A: Initial state.
    //

    if (pass) {
        pass = cpm18_test_a();
    }

#if CPM18_FAULT_CASE == 0

    //
    // Group J preparation:
    // Initialize retention sentinels
    // before groups B-I.
    //

    if (pass) {
        pass = cpm18_j_prepare();
    }

    //
    // Group B: Basic TX.
    //

    if (pass) {
        pass = cpm18_test_b();
    }

    //
    // Group C: Basic RX.
    //

    if (pass) {
        pass = cpm18_test_c();
    }

    //
    // Group D: Continuous TX.
    //

    if (pass) {
        pass = cpm18_test_d();
    }

    //
    // Group E: Continuous RX.
    //

    if (pass) {
        pass = cpm18_test_e();
    }

    //
    // Group F: Full-duplex transfer.
    //

    if (pass) {
        pass = cpm18_test_f();
    }

    //
    // Group G: Random delay tests.
    //

    if (pass) {
        pass = cpm18_test_g();
    }

    //
    // Group H: Long hold tests.
    //

    if (pass) {
        pass = cpm18_test_h();
    }

    //
    // Group I: Invalid access and
    // intermediate-state tests.
    //

    if (pass) {
        pass = cpm18_test_i();
    }

    //
    // Group J:
    // Non-interference and restart tests.
    //

    if (pass) {
        pass = cpm18_test_j();
    }

    //
    // Normal tests A-J:
    // Stop Core1 and perform finalization.
    //

    bool stopped =
        cpm18_finish_core1(pass);

    pass = pass && stopped;

    printf(
        "\nMODE 18 Stage 6: %s\n",
        pass ? "PASS" : "FAIL");

#else

    //
    // Group K-1 through K-3:
    // Execute one fault injection test per boot.
    //

    if (pass) {

#if CPM18_FAULT_CASE >= 1 && CPM18_FAULT_CASE <= 3

        pass = cpm18_test_k_progress();

#elif CPM18_FAULT_CASE >= 4 && CPM18_FAULT_CASE <= 6

        pass = cpm18_test_k_extended();

#endif
    }

    //
    // Always use the abort stop path,
    // regardless of the fault test result.
    //

    bool stopped =
        cpm18_finish_core1(false);

    //
    // Evaluate both result groups.
    // Do not skip diagnostics on failure.
    //

    bool common_ok =
        cpm18_k_check_result();

#if CPM18_FAULT_CASE >= 1 && CPM18_FAULT_CASE <= 3

    bool progress_ok =
        cpm18_k_check_progress();

#elif CPM18_FAULT_CASE >= 4 && CPM18_FAULT_CASE <= 6

    bool progress_ok =
        cpm18_k_check_extended();

#endif

    pass =
        pass &&
        stopped &&
        common_ok &&
        progress_ok;

    printf(
        "\nMODE 18 K-%u: %s\n",
        (unsigned int)CPM18_FAULT_CASE,
        pass ? "PASS" : "FAIL");

#endif

    while (true) {
        tud_task();
        tight_loop_contents();
    }
}

#else

int z80_test_main(void) {
    z80_gpio_init();

    stdio_init_all();

    //
    // Wait for CDC connection.
    //
    cdc_wait_connected();

    printf("\n------ rp2350 start ------\n");

    printf("Test 8-3 mode: %u\n",
           (unsigned)Z80_TEST_8_3_MODE);

    z80_pio_init();
    z80_mem_init();
    z80_test_code();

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
        tud_task();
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

    //
    // Keep USB CDC serviced after test completion.
    // Background USB IRQ processing is disabled.
    //

    while (true) {
        tud_task();
        tight_loop_contents();
    }
}

#endif

#endif // Z80_TEST_8_3_MODE <= 18
