//
// z80_test2.c: Core0 test control and verification
//
// CP/M Step 4 and later.
// MODE 19 and later.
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

#include "cpm_io.h"
#include "flp_protocol.h"
#include "io_shared.h"
#include "vuart.h"
#include "z80_test.h"
#include "cdc_console.h"

#if Z80_TEST_8_3_MODE >= 19

//
// Common test service functions.
//
// Copy required macros and service functions
// from z80_test.c as needed.
//

//
// MODE 19:
// CP/M Step 4-4: Real Z80 CDC console echo test.
//

#if Z80_TEST_8_3_MODE == 19

int z80_test_main(void) {

    //
    // Initialize GPIO.
    // Keep Z80 in RESET.
    //
    z80_gpio_init();

    //
    // Initialize USB CDC.
    //
    stdio_init_all();

    //
    // Initialize PIO and Z80 memory.
    //
    z80_pio_init();
    z80_mem_init();

    //
    // Load Z80 echo program at 0000h.
    //
    z80_test_code();

    //
    // Initialize shared I/O registers
    // before starting Core1.
    //
    io_shared_init();

    //
    // Start real Z80 bus service on Core1.
    //
    multicore_launch_core1(z80_core1_entry);

    //
    // Core0 USB CDC service loop.
    //
    while (true) {

        tud_task();

        cdc_send_poll();
        cdc_receive_poll();

        tight_loop_contents();
    }

    return 0;
}

#endif // MODE 19

#endif
