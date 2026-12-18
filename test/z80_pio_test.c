
#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "pico/multicore.h"
#include "pico/stdlib.h"

#include "hardware/clocks.h"
#include "hardware/pio.h"
#include "hardware/sync.h"

#include "z80_clk.h"
#include "z80_rp2350a.pio.h"

#include "cdc_console.h"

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
// Initial Z80 clock frequency
//

#define Z80_INITIAL_CLK_HZ 100000u

//
// STEP 1 test configuration
//
// TEST pin:
// Toggle every 500 us.
// Output frequency = 1 kHz.
//

// #define Z80_TEST_INTERVAL_US  500u

//
// STEP 2 test configuration
//

#define Z80_TEST_INTERVAL_US 100u
#define Z80_HIZ_TEST_MASK 0x11u
#define RD_ASSERT() gpio_set_inover(PIN_RD, GPIO_OVERRIDE_LOW)
#define RD_NEGATE() gpio_set_inover(PIN_RD, GPIO_OVERRIDE_HIGH)
#define RD_RESTORE() gpio_set_inover(PIN_RD, GPIO_OVERRIDE_NORMAL)

//
// Z80 main memory
// 64KiB, 16-bit alignment
//

_Alignas(2) uint8_t mem[65536];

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

static bool z80_pio_initialized = false;

//
// Initial GPIO configuration
//
// PIOを起動する前の安全なGPIO状態を設定する。
//

static void z80_gpio_init(void) {
    //
    // RESET# assert
    // Core0による初期安全確保
    //
    gpio_init(PIN_RESET);
    gpio_put(PIN_RESET, 0);
    gpio_set_dir(PIN_RESET, GPIO_OUT);

    //
    // CLK: Low
    // 後でCore1がPWM機能に切り替える。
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
    // Address bus
    // Data bus
    // IORQ#, RD#, WR#
    //
    // GP0 - GP26
    //
    for (uint pin = 0; pin <= PIN_WR; pin++) {
        gpio_init(pin);
        gpio_set_dir(pin, GPIO_IN);
        gpio_disable_pulls(pin);
    }

    //
    // Control signal pull-ups
    // R14
    //
    gpio_pull_up(PIN_IORQ);
    gpio_pull_up(PIN_RD);
    gpio_pull_up(PIN_WR);

    //
    // TEST pin
    //
#if Z80_USE_TEST_PIN
    gpio_put(PIN_TEST, 0);
    gpio_set_dir(PIN_TEST, GPIO_OUT);
#endif
}

//
// Reset PIO state machines.
//
// Preconditions:
//   - Z80 RESET# asserted.
//   - Z80 CLK stopped.
//   - No concurrent access to the PIO state machines.
//
// PIO programs must already be loaded.
//
// R18:
// Reset SM execution state, FIFOs, PC,
// output values and output directions.
//

void z80_pio_reset(void) {
    if (!z80_pio_initialized) {
        panic("Z80 PIO not initialized");
    }

    PIO p0 = pio0;
    PIO p1 = pio1;
    //
    // Temporarily return data bus to SIO input.
    //
    // Ensure Hi-Z before stopping/reconfiguring
    // the PIO state machines.
    //

    for (uint pin = PIN_D0; pin < PIN_D0 + 8u; pin++) {
        gpio_set_dir(pin, GPIO_IN);
        gpio_set_function(pin, GPIO_FUNC_SIO);
    }

    //
    // Temporarily return WAIT# to SIO High.
    //
    gpio_put(PIN_WAIT, 1);
    gpio_set_dir(PIN_WAIT, GPIO_OUT);
    gpio_set_function(PIN_WAIT, GPIO_FUNC_SIO);

    //
    // Disable all Z80 state machines.
    //
    pio_set_sm_mask_enabled(p0, PIO0_SM_MASK, false);
    pio_set_sm_mask_enabled(p1, PIO1_SM_MASK, false);

    //
    // ==================================================
    // PIO0 SM0 / SM1
    //
    // set_pindirs
    //
    // SM0: GPIO16-19
    // SM1: GPIO20-23
    //
    // IN: RD#, count 1
    // SIDESET: PINDIRS, count 4
    // Initial PC = 1
    // ==================================================
    //

    for (uint sm = SM_DIR_LOW; sm <= SM_DIR_HIGH; sm++) {
        uint pin = PIN_D0 + sm * 4u;

        pio_sm_config c = set_pindirs_program_get_default_config(off_pindirs);
        sm_config_set_in_pins(&c, PIN_RD);
        sm_config_set_in_pin_count(&c, 1);
        sm_config_set_sideset_pins(&c, pin);
        sm_config_set_clkdiv(&c, 1.0f);
        //
        // Initial PC = 1:
        // mov pc, pins side 0x0
        //
        pio_sm_init(p0, sm, off_pindirs + 1u, &c);
        //
        // Initial direction = Hi-Z.
        //
        pio_sm_set_consecutive_pindirs(p0, sm, pin, 4, false);
    }

    //
    // ==================================================
    // PIO0 SM2
    //
    // data_out
    //
    // OUT: GPIO16-23, count 8
    // Shift right
    // Autopull enabled
    // Pull threshold = 8
    // ==================================================
    //
    {
        pio_sm_config c = data_out_program_get_default_config(off_data_out);
        sm_config_set_out_pins(&c, PIN_D0, 8);
        sm_config_set_out_shift(&c, 
            true, // Shift right
            true, // Autopull
            8);   // Pull threshold
        sm_config_set_clkdiv(&c, 1.0f);
        pio_sm_init(p0, SM_DATA_OUT, off_data_out, &c);
        //
        // Initial data output latch = 0.
        //
        // Do not modify PINDIRS here.
        // PINDIRS is controlled by SM0/SM1.
        //
        pio_sm_set_pins_with_mask(p0, SM_DATA_OUT, 0u, Z80_DATA_MASK);
    }

    //
    // ==================================================
    // PIO1 SM0
    //
    // cycle_detect
    //
    // IN: IORQ#, count 1
    // Shift left
    // Autopush enabled
    // Push threshold = 1
    // ==================================================
    //
    {
        pio_sm_config c = cycle_detect_program_get_default_config(off_cycle_detect);
        sm_config_set_in_pins(&c, PIN_IORQ);
        sm_config_set_in_pin_count(&c, 1);
        sm_config_set_in_shift(&c,
            false, // Shift left
            true,  // Autopush
            1);    // Push threshold
        sm_config_set_clkdiv(&c, 1.0f);
        pio_sm_init(p1, SM_CYCLE_DETECT, off_cycle_detect, &c);
    }

    //
    // ==================================================
    // PIO1 SM1
    //
    // waitgen
    //
    // IN: IORQ#, count 1
    // SET: WAIT#, count 1
    // ==================================================
    //

    {
        pio_sm_config c = waitgen_program_get_default_config(off_waitgen);
        sm_config_set_in_pins(&c, PIN_IORQ);
        sm_config_set_in_pin_count(&c, 1);
        sm_config_set_set_pins(&c, PIN_WAIT, 1);
        sm_config_set_clkdiv(&c, 1.0f);
        pio_sm_init(p1, SM_WAITGEN, off_waitgen, &c);

        //
        // Initial WAIT# output value = High.
        //
        // Set output value before enabling
        // the output direction.
        //
        pio_sm_exec(p1, SM_WAITGEN, pio_encode_set(pio_pins, 1));
        pio_sm_set_consecutive_pindirs(p1, SM_WAITGEN, PIN_WAIT, 1, true);
    }

    //
    // Explicitly clear all FIFOs.
    //
    // pio_sm_init() also clears FIFOs.
    // These calls make the reset requirement explicit.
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
    // Data bus : PIO0
    // WAIT#    : PIO1
    //
    // IORQ#, RD#, WR# remain SIO inputs.
    //

    for (uint pin = PIN_D0; pin < PIN_D0 + 8u; pin++) {
        pio_gpio_init(p0, pin);
    }
    pio_gpio_init(p1, PIN_WAIT);

    //
    // Start all state machines.
    //
    // Synchronize SMs within each PIO block.
    //
    pio_enable_sm_mask_in_sync(p0, PIO0_SM_MASK);
    pio_enable_sm_mask_in_sync(p1, PIO1_SM_MASK);
}

//
// PIO initialization
//
// Called only once during system initialization.
//
// Load programs and claim state machines.
// Then initialize all state machines.
//

void z80_pio_init(void) {
    if (z80_pio_initialized) {
        panic("Z80 PIO already initialized");
    }

    PIO p0 = pio0;
    PIO p1 = pio1;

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
    // set_pindirs must be loaded at address 0.
    //
    off_pindirs = pio_add_program(p0, &set_pindirs_program);
    off_data_out = pio_add_program(p0, &data_out_program);

    off_cycle_detect = pio_add_program(p1, &cycle_detect_program);
    off_waitgen = pio_add_program(p1, &waitgen_program);

    if (off_pindirs != 0u) {
        panic("Invalid set_pindirs offset");
    }

    z80_pio_initialized = true;

    //
    // Initialize all five state machines.
    //
    z80_pio_reset();

    //
    // Initialization information.
    //
    printf("PIO0 set_pindirs  : %u\n", off_pindirs);
    printf("PIO0 data_out     : %u\n", off_data_out);

    printf("PIO1 cycle_detect : %u\n", off_cycle_detect);
    printf("PIO1 waitgen      : %u\n", off_waitgen);

    printf("Z80 PIO initialized\n");
}

//
// STEP 2: Data bus access
//

static inline void test_data_out(uint8_t data) {
    pio_sm_put_blocking(pio0, SM_DATA_OUT, (uint32_t)data);
}

static inline uint8_t test_data_in(void) {
    return (uint8_t)(gpio_get_all() >> PIN_D0);
}

//
// STEP 2-1:
// Data bus direction control test
//
// D0 and D4:
// External 10k ohm pull-up to 3.3V.
//

static bool test_data_bus_hiz(void) {
    bool result = true;
    uint8_t actual;

    printf("\n");
    printf("STEP 2-1: Data bus Hi-Z test\n");

    //
    // RD High: Hi-Z
    // Output latch = 0x00
    //

    RD_NEGATE();
    test_data_out(0x00u);
    busy_wait_us_32(Z80_TEST_INTERVAL_US);
    actual = test_data_in();
    if ((actual & Z80_HIZ_TEST_MASK) != Z80_HIZ_TEST_MASK) {
        printf("Hi-Z initial: FAIL (%02X)\n", (unsigned)actual);
        result = false;
    } else {
        printf("Hi-Z initial: PASS (%02X)\n", (unsigned)actual);
    }

    //
    // RD Low: Output enabled
    //
    RD_ASSERT();
    busy_wait_us_32(Z80_TEST_INTERVAL_US);
    actual = test_data_in();
    if (actual != 0x00u) {
        printf("Output Low : FAIL (%02X)\n", (unsigned)actual);
        result = false;
    } else {
        printf("Output Low : PASS (%02X)\n", (unsigned)actual);
    }

    //
    // RD High: Return to Hi-Z
    //

    RD_NEGATE();
    busy_wait_us_32(Z80_TEST_INTERVAL_US);
    actual = test_data_in();
    if ((actual & Z80_HIZ_TEST_MASK) != Z80_HIZ_TEST_MASK) {
        printf("Hi-Z return : FAIL (%02X)\n", (unsigned)actual);
        result = false;
    } else {
        printf("Hi-Z return : PASS (%02X)\n", (unsigned)actual);
    }
    return result;
}

//
// STEP 2-2:
// Data bus output pattern test
//

static bool test_data_bus_patterns(void)
{
    static const uint8_t patterns[] = {
        0x00u,
        0xFFu,
        0x55u,
        0xAAu
    };

    bool result = true;
    printf("\n");
    printf("STEP 2-2: Data bus pattern test\n");
    //
    // Enable data bus output.
    //

    RD_ASSERT();
    busy_wait_us_32(Z80_TEST_INTERVAL_US);
    for (uint i = 0; i < sizeof(patterns); i++) {
        uint8_t expected = patterns[i];
        test_data_out(expected);
        busy_wait_us_32(Z80_TEST_INTERVAL_US);
        uint8_t actual = test_data_in();
        bool pass = (actual == expected);
        printf("OUT=%02X IN=%02X : %s\n", (unsigned)expected, (unsigned)actual, pass ? "PASS" : "FAIL");
        if (!pass) {
            result = false;
        }
    }

    //
    // Return to Hi-Z.
    //

    RD_NEGATE();
    busy_wait_us_32(Z80_TEST_INTERVAL_US);
    return result;
}

//
// STEP 2-3 / STEP 2-4:
// Repetitive data bus direction control test
//
// TEST High : RD asserted
// TEST Low  : RD negated
//
// Data output latch = 0x00
//
// This function does not return.
//

static void __time_critical_func(test_data_bus_timing)(void)
{
    //
    // Initial state: Hi-Z
    //
    RD_NEGATE();
    test_data_out(0x00u);
    TEST_CLR();
    busy_wait_us_32(Z80_TEST_INTERVAL_US);

    printf("\n");
    printf("STEP 2-3/4: Data bus timing test\n");
    printf("TEST period: approximately 200 us\n");
    printf("Core1 interrupts disabled\n");

    //
    // Disable Core1 interrupts.
    //

    (void)save_and_disable_interrupts();
    while (true) {
        //
        // Enable data bus output.
        //
        TEST_SET();
        RD_ASSERT();
        busy_wait_us_32(Z80_TEST_INTERVAL_US);
        //
        // Return data bus to Hi-Z.
        //
        TEST_CLR();
        RD_NEGATE();
        busy_wait_us_32(Z80_TEST_INTERVAL_US);
    }
}

//
// Core1 entry
//
// STEP 2:
// Data bus output / Hi-Z control test
//
// Z80 CPU must be removed from its socket.
//

__attribute__((noinline))
void __time_critical_func(z80_core1_entry)(void)
{
    //
    // Keep Z80 RESET# asserted.
    //

    gpio_put(PIN_RESET, 0);

    //
    // Initialize clock generator.
    // Do not start Z80 CLK.
    //

    z80_clk_init();

    //
    // Initial RD state: High
    //

    RD_NEGATE();

    TEST_CLR();

    printf("\n");
    printf("================================\n");
    printf("STEP 2: Data bus test\n");
    printf("================================\n");

    printf("Z80 RESET: asserted\n");
    printf("Z80 CLK  : stopped\n");

    //
    // STEP 2-1:
    // Hi-Z and output direction test
    //

    bool hiz_ok = test_data_bus_hiz();

    //
    // STEP 2-2:
    // Data output pattern test
    //

    bool pattern_ok = test_data_bus_patterns();

    //
    // Report automatic test results.
    //

    printf("\n");
    printf("STEP 2 automatic test results\n");

    printf("Hi-Z control : %s\n", hiz_ok ? "PASS" : "FAIL");
    printf("Data patterns: %s\n", pattern_ok ? "PASS" : "FAIL");
    //
    // Do not proceed to timing test
    // if any automatic test failed.
    //
    if (!hiz_ok || !pattern_ok) {
        RD_NEGATE();
        busy_wait_us_32(Z80_TEST_INTERVAL_US);
        RD_RESTORE();
        TEST_CLR();
        printf("STEP 2: FAILED\n");
        printf("Timing test skipped\n");

        while (true) {
            tight_loop_contents();
        }
    }

    //
    // STEP 2-3 / STEP 2-4:
    // Continuous timing measurement
    //
    // Does not return.
    //
    test_data_bus_timing();
}

//
// Core0 main
//

int main(void) {
    //
    // Initial safety configuration.
    //
    // Assert Z80 RESET# before stdio initialization.
    //

    z80_gpio_init();
    //
    // Standard I/O
    //
    stdio_init_all();
    cdc_wait_connected();
    printf("\n");
    printf("Z80 RP2350A project\n");
    printf("STEP 1: GPIO / PIO initialization test\n");
    printf("clk_sys: %" PRIu32 " Hz\n", clock_get_hz(clk_sys));

    //
    // Initialize all five PIO state machines.
    //
    z80_pio_init();
    //
    // Start Core1.
    //
    // RESET and CLK control are transferred to Core1.
    //
    multicore_launch_core1(z80_core1_entry);
    //
    // Core0 main loop.
    //
    // Future:
    //   tud_task()
    //   CDC polling
    //   QMI flash polling
    //   QMI floppy polling
    //
    while (true) {
        tight_loop_contents();
    }
}
