//
// cpm_system.c: CP/M system startup and Core0 services
//
// This module owns the CP/M system initialization sequence
// and the cooperative service loop running on Core0.
//
// The Z80 bus service and boot monitor run on Core1.
// Keeping system startup separate from the test framework
// allows production and regression builds to share exactly
// the same CP/M implementation.
//

#include "cpm_system.h"

#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>

#include "pico/multicore.h"
#include "pico/stdlib.h"

#include "tusb.h"

#include "cdc_console.h"
#include "flash_owner.h"
#include "flp_protocol.h"
#include "flp_service.h"
#include "io_shared.h"
#include "pt_qmi.h"
#include "pt_qmi_floppy.h"
#include "qmi_flash.h"
#include "raw_protocol.h"
#include "raw_service.h"
#include "z80_pio_internal.h"

//
// Core0 service polling.
//
// The same service loop supports both boot monitor operation
// and Z80 execution. Core1 may remain in the boot monitor
// indefinitely while waiting for terminal commands.
//
// Each service must remain non-blocking so that USB CDC,
// flash operations, and inter-core requests can all make
// progress without starving one another.
//
// Preserve the established polling order. In particular,
// the lower-level QMI services are polled before the
// higher-level floppy and RAW request services.
//

static void cpm_system_poll(void) {

    //
    // USB CDC service.
    //

    tud_task();

    cdc_send_poll();
    cdc_receive_poll();

    //
    // QMI flash and floppy services.
    //

    pt_qmi_flash_poll();
    pt_qmi_floppy_poll();

    flp_service_poll();

    //
    // RAW Flash service.
    //

    raw_service_poll();

    tight_loop_contents();
}

//
// CP/M system entry point.
//
// Complete all shared resource initialization before
// launching Core1. A failed startup check must prevent
// Core1 from accessing an incomplete system configuration.
//

int cpm_system_main(void) {

    //
    // Initialize GPIO.
    // Keep Z80 in RESET.
    //
    // Establish a safe hardware state before waiting
    // for USB CDC or initializing other services.
    //

    z80_gpio_init();

    //
    // Initialize USB CDC.
    // Wait for terminal connection.
    //

    stdio_init_all();

    cdc_wait_connected();

    printf("\n------ rp2350 start ------\n");
    printf("Z80 CP/M 2.2 System\n");
    printf("System initialization\n");

    //
    // Initialize PIO and Z80 main memory.
    //
    // PIO execution and the Z80 clock are started later
    // by Core1, after boot monitor operation.
    //

    z80_pio_init();

    z80_mem_init();

    //
    // Initialize shared I/O registers before Core1 can
    // access the virtual console or floppy interface.
    //

    io_shared_init();

    //
    // Initialize Core0 -> Core1 control flags.
    //
    // Core1 has not been launched yet, so these stores
    // establish the initial state without requiring
    // a separate inter-core publication handshake.
    //

    atomic_store_explicit(
        &z80_reset_request,
        false,
        memory_order_relaxed);

    atomic_store_explicit(
        &z80_restart_request,
        false,
        memory_order_relaxed);

    //
    // Initialize QMI before initializing the services
    // that depend on external flash access.
    //

    qmi_init();

    //
    // Initialize floppy service.
    //

    if (!flp_service_init()) {

        printf("Floppy service initialization: FAIL\n");

        //
        // Fatal startup error.
        // Keep Z80 in RESET.
        //
        // Continue USB polling so that the startup
        // diagnostic can reach the terminal.
        //

        while (true) {
            tud_task();
            tight_loop_contents();
        }
    }

    printf("Floppy service initialization: PASS\n");

    //
    // Confirm floppy geometry.
    //
    // Both drives must expose the expected 128-byte
    // logical sector geometry. Do not allow Core1
    // to boot CP/M with an incompatible configuration.
    //

    bool geometry_ok =
        drive_size[0] == 2047u &&
        drive_size[1] == 2047u &&
        sector_size[0] == 128u &&
        sector_size[1] == 128u;

    printf("Floppy geometry: %s\n",
           geometry_ok ? "PASS" : "FAIL");

    if (!geometry_ok) {

        //
        // Do not launch Core1 with invalid geometry.
        //

        while (true) {
            tud_task();
            tight_loop_contents();
        }
    }

    //
    // Confirm initial floppy service state.
    //
    // Core1 must not inherit an outstanding floppy
    // request when it starts the boot monitor.
    //

    if (!flp_service_is_idle()) {

        printf("Initial floppy service idle: FAIL\n");

        while (true) {
            tud_task();
            tight_loop_contents();
        }
    }

    printf("Initial floppy service idle: PASS\n");

    //
    // Initialize RAW Flash service.
    //
    // FLOPPY service must already be initialized.
    // Preserve this dependency so that both services
    // start from a consistent flash ownership state.
    //

    if (!raw_service_init()) {

        printf(
            "RAW service initialization: FAIL\n");

        //
        // Fatal startup error.
        // Keep Z80 in RESET.
        //

        while (true) {

            tud_task();

            tight_loop_contents();
        }
    }

    printf(
        "RAW service initialization: PASS\n");

    //
    // Confirm initial RAW / Flash ownership state.
    //
    // No RAW session, flash owner, or outstanding
    // shared request may exist before Core1 starts.
    //

    bool raw_idle =
        raw_service_is_idle() &&
        !raw_service_has_session() &&
        flash_owner_get() == FLASH_OWNER_NONE &&
        raw_flag_load(&raw_shared.trigger) == 0u &&
        raw_flag_load(&raw_shared.ack) == 0u &&
        raw_flag_load(&raw_shared.result) == 0u;

    printf(
        "Initial RAW service idle: %s\n",
        raw_idle ? "PASS" : "FAIL");

    if (!raw_idle) {

        while (true) {

            tud_task();

            tight_loop_contents();
        }
    }

    //
    // Launch Core1.
    //
    // Core1 enters boot_monitor_run() before
    // starting the Z80 clock.
    //
    // All shared resources must be ready before this
    // point because Core1 can access them immediately.
    //

    printf("Launching Core1 boot monitor...\n");

    multicore_launch_core1(z80_core1_entry);

    //
    // Core0 main service loop.
    //
    // Do not wait for Z80_STATE_RUNNING here.
    //
    // Core1 may remain in the boot monitor
    // indefinitely, waiting for terminal commands.
    //
    // Core0 must continue servicing USB and flash
    // requests throughout that period.
    //
    // Do not use printf after launching Core1.
    //

    while (true) {

        cpm_system_poll();
    }

    return 0;
}
