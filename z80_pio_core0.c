#include <stdio.h>
#include <stdint.h>
#include <inttypes.h>

#include "pico/stdlib.h"
#include "pico/multicore.h"

#include "hardware/pio.h"
#include "hardware/clocks.h"

#include "z80_rp2350a.pio.h"
#include "z80_clk.h"

//
// PIO初期化
//

//
// Z80 GPIO assignment
//

#define PIN_D0      16u

#define PIN_IORQ    24u
#define PIN_RD      25u
#define PIN_WR      26u
#define PIN_WAIT    27u
#define PIN_RESET   28u

//
// Initial development configuration
//

#define Z80_USE_TEST_PIN    1

#if Z80_USE_TEST_PIN
#define PIN_TEST            15u
#define Z80_ADDRESS_MASK    0x7FFFu
#define TOGGLE()   gpio_xor_mask(1u<<PIN_TEST)
#define TEST_SET() gpio_set_mask(1u<<PIN_TEST) 
#define TEST_CLR() gpio_clr_mask(1u<<PIN_TEST) 
#else
#define Z80_ADDRESS_MASK    0xFFFFu
#define TOGGLE()   ((void)0)
#define TEST_SET() ((void)0)
#define TEST_CLR() ((void)0)
#endif

//
// Initial Z80 clock frequency
//

//
// STEP 0.5 test mode
//

#define Z80_CLK_TEST_CONTINUOUS    0
#define Z80_CLK_TEST_START_STOP    1

//
// Select test mode.
//

#define Z80_CLK_TEST_MODE \
    Z80_CLK_TEST_CONTINUOUS

//
// Initial clock frequency.
//

#define Z80_INITIAL_CLK_HZ         18750000u

//
// Start/stop test interval.
//

#define Z80_CLK_TEST_ON_US         100u
#define Z80_CLK_TEST_OFF_US        100u

#define Z80_CLK_TEST_MODE Z80_CLK_TEST_START_STOP


//
// Z80 main memory
// 64KiB, 16-bit alignment
//

_Alignas(2) uint8_t mem[65536];

//
// Initial GPIO configuration
//
// PIOを起動する前の安全なGPIO状態を設定する。
//

static void z80_gpio_init(void)
{
    //
    // RESET# assert
    // 最初にZ80をRESET状態にする。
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
    // TEST pin
    //

#if Z80_USE_TEST_PIN

    gpio_put(PIN_TEST, 0);
    gpio_set_dir(PIN_TEST, GPIO_OUT);

#endif
}

void z80_pio_init(void)
{
    PIO p0 = pio0;
    PIO p1 = pio1;

    uint off_pindirs;
    uint off_data_out;

    uint off_cycle_detect;
    uint off_waitgen;

    //
    // --------------------------------------------------
    // GPIO function select
    // --------------------------------------------------
    //

    for(int gpio=16; gpio<=27; gpio++) {
        pio_gpio_init(p0, gpio);
        pio_gpio_init(p1, gpio);
    }

    //
    // --------------------------------------------------
    // load programs
    // --------------------------------------------------
    //

    off_pindirs =      pio_add_program(p0, &set_pindirs_program);
    off_data_out =     pio_add_program(p0, &data_out_program);
    off_cycle_detect = pio_add_program(p1, &cycle_detect_program);
    off_waitgen =      pio_add_program(p1, &waitgen_program);

    //
    // ==================================================
    // PIO0 SM0
    // set_pindirs
    // IN: RD, count 1
    // GPIO16-19
    // ==================================================
    //

    for (int pin = 16; pin < 24; pin += 4) {
        // pin = 16 and 20
        pio_sm_config c = 
            set_pindirs_program_get_default_config(off_pindirs);
        sm_config_set_in_pins(&c, PIN_RD);
        sm_config_set_sideset_pins(&c, pin);
        pio_sm_set_consecutive_pindirs(p0, 0, pin, 4, true);
        pio_sm_init(p0, 0, off_pindirs, &c);
        pio_sm_set_enabled(p0, 0, true);
    }

    //
    // ==================================================
    // PIO0 SM1
    // set_pindirs
    // GPIO20-23
    // ==================================================
    //

    {
        pio_sm_config c =
            set_pindirs_program_get_default_config(off_pindirs);
        sm_config_set_in_pins(&c, PIN_RD);
        sm_config_set_sideset_pins(&c, 20);
        pio_sm_set_consecutive_pindirs(p0, 1, 20, 4, true);
        pio_sm_init(p0, 1, off_pindirs, &c);
        pio_sm_set_enabled(p0, 1, true);
    }

    //
    // ==================================================
    // PIO0 SM2
    // data_out
    // GPIO16-23
    // ==================================================
    //

    {
        pio_sm_config c =
            data_out_program_get_default_config(off_data_out);
        sm_config_set_out_pins(&c, PIN_D0, 8);
        sm_config_set_out_shift(&c, false, true, 8);        // autopull==true, 
                                                            //  so need not pull in PIO machine code
        pio_sm_set_consecutive_pindirs(p0, 2, PIN_D0, 8, true);
        pio_sm_init(p0, 2, off_data_out, &c);
        pio_sm_set_enabled(p0, 2, true);
    }

    //
    // ==================================================
    // PIO1 SM0
    // cycle_detect
    // GPIO24-26
    // ==================================================
    //

    {
        pio_sm_config c =
            cycle_detect_program_get_default_config(off_cycle_detect);
        sm_config_set_in_pins(&c, PIN_IORQ);
        sm_config_set_in_pin_count(&c, 3);
        sm_config_set_in_shift(&c, false, true, 3);
        pio_sm_init(p1, 0, off_cycle_detect, &c);
        pio_sm_set_enabled(p1, 0, true);
    }

    //
    // ==================================================
    // PIO1 SM1
    // waitgen
    // IN: IORQ, count: 1
    // SET: WAIT, count 1
    // ==================================================
    //

    {
        pio_sm_config c = 
            waitgen_program_get_default_config(off_waitgen);
        sm_config_set_in_pins(&c, PIN_IORQ);
        sm_config_set_in_pin_count(&c, 1);
        sm_config_set_set_pins(&c, PIN_WAIT, 1);
        pio_sm_set_consecutive_pindirs(p1, 1, PIN_WAIT, 1, true);
        pio_sm_init(p1, 1, off_waitgen, &c);
        pio_sm_set_enabled(p1, 1, true);
    }

    //
    // WAIT# idle = High
    //

    pio_sm_exec(p1, 1, pio_encode_set(pio_pins, 1));
}

//
// core1 のメインループ
// この関数からリターンしない。
//
// Core1 entry
//
// STEP 0.5: Z80 clock generator test
//
// この関数からリターンしない。
//

//
// Core1 entry
//
// STEP 0.5: Z80 clock generator test
//
// この関数からリターンしない。
//

__attribute__((noinline))
void __time_critical_func(z80_core1_entry)(void)
{
    //
    // Core1 takes over RESET control.
    //

    gpio_put(PIN_RESET, 0);

    //
    // Initialize Z80 clock generator.
    //

    z80_clk_init();

    printf("Z80 CLK initialized\n");

    printf("Z80 CLK requested: %" PRIu32 " Hz\n",
           (uint32_t)Z80_INITIAL_CLK_HZ);

    printf("Z80 RESET remains asserted\n");


#if Z80_CLK_TEST_MODE == Z80_CLK_TEST_CONTINUOUS

    //
    // STEP 0.5-1 / STEP 0.5-2
    //
    // Continuous clock generation test.
    //

    printf("CLK test mode: CONTINUOUS\n");

#if Z80_USE_TEST_PIN
    gpio_put(PIN_TEST, 1);
#endif

    uint32_t freq =
        z80_clk_start(Z80_INITIAL_CLK_HZ);

#if Z80_USE_TEST_PIN
    gpio_put(PIN_TEST, 0);
#endif

    if (freq == 0) {

        printf("ERROR: Z80 CLK start failed\n");

    } else {

        printf("Z80 CLK actual: %" PRIu32 " Hz\n",
               freq);

        printf("Z80 CLK running\n");
    }


#elif Z80_CLK_TEST_MODE == Z80_CLK_TEST_START_STOP

    //
    // STEP 0.5-3
    //
    // Glitchless start/stop test.
    //

    printf("CLK test mode: START/STOP\n");

    printf("ON interval : %u us\n",
           Z80_CLK_TEST_ON_US);

    printf("OFF interval: %u us\n",
           Z80_CLK_TEST_OFF_US);

    //
    // Check actual frequency once.
    //

    uint32_t freq =
        z80_clk_start(Z80_INITIAL_CLK_HZ);

    if (freq == 0) {

        printf("ERROR: Z80 CLK start failed\n");

        goto test_end;
    }

    if (!z80_clk_stop()) {

        printf("ERROR: Z80 CLK stop failed\n");

        goto test_end;
    }

    printf("Z80 CLK actual: %" PRIu32 " Hz\n",
           freq);

    printf("Start/stop test running\n");

    //
    // Repeat start/stop sequence.
    //
    // No printf during normal measurement.
    //

    while (true) {

        //
        // CLK start
        //

#if Z80_USE_TEST_PIN
        gpio_put(PIN_TEST, 1);
#endif

        freq = z80_clk_start(
            Z80_INITIAL_CLK_HZ);

#if Z80_USE_TEST_PIN
        gpio_put(PIN_TEST, 0);
#endif

        if (freq == 0) {

            printf("ERROR: Z80 CLK start failed\n");

            break;
        }

        //
        // Clock running interval.
        //

        busy_wait_us_32(Z80_CLK_TEST_ON_US);

        //
        // CLK stop
        //

#if Z80_USE_TEST_PIN
        gpio_put(PIN_TEST, 1);
#endif

        bool success = z80_clk_stop();

#if Z80_USE_TEST_PIN
        gpio_put(PIN_TEST, 0);
#endif

        if (!success) {

            printf("ERROR: Z80 CLK stop failed\n");

            break;
        }

        //
        // Clock stopped interval.
        //

        busy_wait_us_32(Z80_CLK_TEST_OFF_US);
    }

test_end:

#else

#error Invalid Z80_CLK_TEST_MODE

#endif

    //
    // Keep RESET asserted.
    //
    // Never return from Core1 entry.
    //

    while (true) {
        tight_loop_contents();
    }
}

//
// Core0 main
//

int main(void)
{
    //
    // Z80 GPIO initial configuration
    //

    z80_gpio_init();

    //
    // Standard I/O
    //

    stdio_init_all();

    sleep_ms(1000);

    printf("\n");
    printf("Z80 RP2350A project\n");
    printf("STEP 0.5: CLK generator test\n");

    printf("clk_sys: %" PRIu32 " Hz\n",
           clock_get_hz(clk_sys));

    //
    // PIO initialization
    //
    // STEP 1まで実行しない。
    //

    // z80_pio_init();

    //
    // Start Core1
    //

    multicore_launch_core1(z80_core1_entry);

    //
    // Core0 main loop
    //
    // 将来、この位置にCDC/QMIの
    // ポーリング処理を実装する。
    //

    while (true) {
        tight_loop_contents();
    }
}

