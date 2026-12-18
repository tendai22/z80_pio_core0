//
// z80_test2.c: Core0 test control and verification
//
// CP/M Step 4 and later.
// MODE 19-34.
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
#include "conf.h"
#include "cpm_io.h"
#include "crc16.h"
#include "crc32.h"
#include "disk_metadata.h"
#include "flash_owner.h"
#include "flp_protocol.h"
#include "flp_service.h"
#include "io_shared.h"
#include "parse_utils.h"
#include "pt_qmi.h"
#include "pt_qmi_floppy.h"
#include "qmi_flash.h"
#include "raw_client.h"
#include "raw_protocol.h"
#include "raw_service.h"
#include "raw_test.h"
#include "vuart.h"
#include "z80_test.h"

#if Z80_TEST_8_3_MODE >= 19 && Z80_TEST_8_3_MODE <= 34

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
    cdc_wait_connected();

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
#if Z80_TEST_8_3_MODE == 20

#define CPM20_SECTOR_SIZE 128u
#define CPM20_TIMEOUT_US 1000000u

static uint8_t read_buffer1[CPM20_SECTOR_SIZE];
static uint8_t read_buffer2[CPM20_SECTOR_SIZE];

//
// Core0 polling services.
//
static void cpm20_poll(void) {
    tud_task();
    pt_qmi_flash_poll();
    pt_qmi_floppy_poll();
    tight_loop_contents();
}

//
// Wait for terminal key input.
//
static void cpm20_wait_key(void) {
    while (true) {
        tud_task();

        if (tud_cdc_n_available(0)) {
            uint8_t ch;
            tud_cdc_n_read(0, &ch, 1);
            return;
        }

        tight_loop_contents();
    }
}

//
// Read JEDEC ID.
//
static bool cpm20_check_jedec(void) {
    uint8_t id[3] = {0};

    if (!qmi_direct_mode_start()) {
        printf("Direct Mode start: FAIL\n");
        return false;
    }

    bool read_ok = qmi_flash_read_register(
        CMD_READ_JEDEC_ID, id, sizeof(id));

    int read_error = qmi_error();

    bool stop_ok = qmi_direct_mode_stop();

    printf("JEDEC ID: %02X %02X %02X\n",
           id[0], id[1], id[2]);

    if (!read_ok || !stop_ok) {
        printf("JEDEC READ: FAIL, error=%d\n",
               read_error);
        return false;
    }

    // Capacity code 16h corresponds to 4 MiB
    // for the supported JEDEC capacity encoding.
    if (id[2] != 0x16u) {
        printf("FLASH capacity check: FAIL\n");
        return false;
    }

    printf("FLASH capacity check: PASS\n");
    return true;
}

//
// Read one logical sector.
//
static bool cpm20_read_sector(
    int drive, uint32_t lba, uint8_t *buffer) {
    if (!pt_floppy_issue_ready()) {
        printf("Floppy not ready\n");
        return false;
    }

    uint32_t start = time_us_32();

    if (!pt_issue_floppy_read(drive, lba, buffer)) {
        printf("Floppy READ issue: FAIL\n");
        return false;
    }

    while (!pt_floppy_is_done() ||
           !pt_floppy_issue_ready()) {

        cpm20_poll();

        if ((uint32_t)(time_us_32() - start) >= CPM20_TIMEOUT_US) {
            // Do not issue another request.
            return false;
        }
    }

    uint32_t elapsed = time_us_32() - start;
    int error = pt_floppy_error_code();

    printf("Drive %c LBA=%lu error=%d "
           "elapsed=%lu us %s\n",
           'A' + drive,
           (unsigned long)lba,
           error,
           (unsigned long)elapsed,
           error == 0 ? "PASS" : "FAIL");

    return error == 0;
}

//
// Dump one logical sector.
//
static void cpm20_dump(const uint8_t *buffer) {
    for (unsigned int i = 0;
         i < CPM20_SECTOR_SIZE; i++) {

        if ((i & 15u) == 0)
            printf("%04X:", i);

        printf(" %02X", buffer[i]);

        if ((i & 15u) == 15u)
            printf("\n");
    }
}

//
// Read twice and compare.
//
static bool cpm20_test_drive(int drive) {
    printf("\nDrive %c READ test\n", 'A' + drive);

    // Different initial patterns.
    memset(read_buffer1, 0xA5, sizeof(read_buffer1));
    memset(read_buffer2, 0x5A, sizeof(read_buffer2));

    if (!cpm20_read_sector(drive, 0, read_buffer1))
        return false;

    if (!cpm20_read_sector(drive, 0, read_buffer2))
        return false;

    bool ok = memcmp(
                  read_buffer1,
                  read_buffer2,
                  CPM20_SECTOR_SIZE) == 0;

    cpm20_dump(read_buffer1);

    printf("Drive %c compare: %s\n",
           'A' + drive, ok ? "PASS" : "FAIL");

    return ok;
}

//
// MODE20 main.
//
int z80_test_main(void) {
    // Keep Z80 in RESET.
    z80_gpio_init();

    stdio_init_all();

    // Wait for terminal connection and key input.
    cdc_wait_connected();

    printf("\n------ rp2350 start ------\n");
    printf("CP/M Step 6-3: Core0 floppy READ test\n");
    printf("Test mode: 20\n");

    qmi_init();

    bool ok = cpm20_check_jedec();

    if (ok) {
        sector_size[0] = CPM20_SECTOR_SIZE;
        sector_size[1] = CPM20_SECTOR_SIZE;

        ok = pt_qmi_floppy_init();

        printf("Floppy initialization: %s\n",
               ok ? "PASS" : "FAIL");
    }

    if (ok) {
        printf("Drive A: %lu sectors\n",
               (unsigned long)drive_size[0]);

        printf("Drive B: %lu sectors\n",
               (unsigned long)drive_size[1]);

        ok = cpm20_test_drive(0);
    }

    if (ok)
        ok = cpm20_test_drive(1);

    // Do not print through USB if an operation
    // has timed out and may still own QMI.
    if (pt_floppy_issue_ready()) {
        printf("\nStep 6-3: %s\n",
               ok ? "PASS" : "FAIL");
    }

    while (true) {
        cpm20_poll();
    }

    return 0;
}

#endif // MODE 20
#if Z80_TEST_8_3_MODE == 21

#define CPM21_SECTOR_SIZE 128u
#define CPM21_TIMEOUT_US 1000000u
#define CPM21_MEMORY_SIZE 65536u

static uint8_t expected[CPM21_SECTOR_SIZE];

//
// Core0 polling services.
//
static void cpm21_poll(void) {

    tud_task();

    pt_qmi_flash_poll();
    pt_qmi_floppy_poll();

    flp_service_poll();

    tight_loop_contents();
}

//
// Wait for terminal key input.
//
static void cpm21_wait_key(void) {

    while (true) {

        tud_task();

        if (tud_cdc_n_available(0)) {

            uint8_t ch;

            tud_cdc_n_read(0, &ch, 1);

            return;
        }

        tight_loop_contents();
    }
}

//
// Timeout check.
//
static bool cpm21_timeout(uint32_t start) {

    return (uint32_t)(time_us_32() - start) >= CPM21_TIMEOUT_US;
}

//
// Obtain reference data directly from the lower layer.
//
// No shared register request is issued here.
//
static bool cpm21_read_reference(
    uint8_t drive,
    uint32_t lba) {
    if (!flp_service_is_idle())
        return false;

    if (!pt_issue_floppy_read(
            drive, lba, expected))
        return false;

    uint32_t start = time_us_32();

    while (!pt_floppy_is_done() ||
           !pt_floppy_issue_ready()) {

        cpm21_poll();

        if (cpm21_timeout(start))
            return false;
    }

    return pt_floppy_error_code() == PT_FLOPPY_RESULT_OK;
}

//
// Publish a READ request.
//
// Emulate Core1.
//
static void cpm21_issue_read(
    uint8_t drive,
    uint8_t track,
    uint8_t sector,
    uint16_t dma) {
    IO_VOLATILE(FLP_COMMAND) = FLP_CMD_READ;
    IO_VOLATILE(FLP_DRIVE_NO) = drive;
    IO_VOLATILE(FLP_HEAD_NO) = 0u;
    IO_VOLATILE(FLP_TRACK_NO) = track;
    IO_VOLATILE(FLP_SECTOR_NO) = sector;

    IO_VOLATILE(FLP_BUFFER_L) =
        (uint8_t)(dma & 0xFFu);

    IO_VOLATILE(FLP_BUFFER_H) =
        (uint8_t)(dma >> 8);

    // Publish parameters and memory contents
    // before publishing TRIGGER.
    __dmb();

    IO_VOLATILE(FLP_TRIGGER) = 1u;
}

//
// Execute one shared register READ test.
//
static bool cpm21_test_read(
    char test_name,
    uint8_t drive,
    uint8_t track,
    uint8_t sector,
    uint16_t dma) {
    uint32_t lba =
        (uint32_t)track * 26u +
        (uint32_t)sector - 1u;

    uint32_t dma_end =
        (uint32_t)dma + CPM21_SECTOR_SIZE;

    printf("\n%c: Drive %c T=%u S=%u "
           "LBA=%lu DMA=%04X\n",
           test_name,
           'A' + drive,
           track,
           sector,
           (unsigned long)lba,
           dma);

    if (dma_end > CPM21_MEMORY_SIZE)
        return false;

    //
    // 1. Obtain reference data.
    //
    if (!cpm21_read_reference(drive, lba))
        return false;

    printf("   Reference READ: PASS\n");

    //
    // 2. Prepare DMA area.
    //
    // Use the inverse of the expected data.
    // This ensures that every byte must change.
    //
    memset(mem, 0xA5, CPM21_MEMORY_SIZE);

    for (unsigned int i = 0;
         i < CPM21_SECTOR_SIZE; i++) {

        mem[(uint32_t)dma + i] =
            (uint8_t)~expected[i];
    }

    //
    // 3. Verify initial state.
    //
    if (!flp_service_is_idle()) {

        printf("   Initial idle: FAIL\n");
        return false;
    }

    //
    // 4. Issue shared register request.
    //
    uint32_t start = time_us_32();

    cpm21_issue_read(
        drive, track, sector, dma);

    //
    // 5. Wait for ACK.
    //
    while (IO_VOLATILE(FLP_ACK) == 0u) {

        cpm21_poll();

        if (cpm21_timeout(start))
            return false;
    }

    __dmb();

    bool ack_ok =
        IO_VOLATILE(FLP_ACK) == 1u &&
        IO_VOLATILE(FLP_TRIGGER) == 1u;

    uint32_t ack_elapsed =
        time_us_32() - start;

    //
    // 6. Wait for RESULT.
    //
    while (IO_VOLATILE(FLP_RESULT) == 0u) {

        cpm21_poll();

        if (cpm21_timeout(start))
            return false;
    }

    __dmb();

    uint32_t result_elapsed =
        time_us_32() - start;

    uint8_t error =
        IO_VOLATILE(FLP_ERROR);

    bool result_ok =
        IO_VOLATILE(FLP_RESULT) == 1u &&
        IO_VOLATILE(FLP_ACK) == 1u &&
        IO_VOLATILE(FLP_TRIGGER) == 1u;

    //
    // 7. Verify DMA data before acknowledging
    //    the result.
    //
    bool data_ok =
        memcmp(
            &mem[dma],
            expected,
            CPM21_SECTOR_SIZE) == 0;

    //
    // 8. Acknowledge RESULT.
    //
    __dmb();

    IO_VOLATILE(FLP_RESULT) = 0u;

    //
    // 9. Wait for TRIGGER release.
    //
    while (IO_VOLATILE(FLP_TRIGGER) != 0u) {

        cpm21_poll();

        if (cpm21_timeout(start))
            return false;
    }

    __dmb();

    uint32_t total_elapsed =
        time_us_32() - start;

    bool release_ok =
        IO_VOLATILE(FLP_ACK) == 0u &&
        IO_VOLATILE(FLP_RESULT) == 0u &&
        IO_VOLATILE(FLP_TRIGGER) == 0u;

    //
    // 10. Verify memory outside DMA area.
    //
    uint32_t retention_errors = 0u;

    for (uint32_t i = 0;
         i < CPM21_MEMORY_SIZE; i++) {

        if (i >= dma && i < dma_end)
            continue;

        if (mem[i] != 0xA5u)
            retention_errors++;
    }

    bool retention_ok =
        retention_errors == 0u;

    bool idle_ok =
        flp_service_is_idle();

    //
    // 11. Report results.
    //
    // All lower-layer operations have completed.
    //
    printf("   ACK: %s (%lu us)\n",
           ack_ok ? "PASS" : "FAIL",
           (unsigned long)ack_elapsed);

    printf("   RESULT: %s (%lu us)\n",
           result_ok ? "PASS" : "FAIL",
           (unsigned long)result_elapsed);

    printf("   ERROR=%u: %s\n",
           error,
           error == FLP_ERR_OK
               ? "PASS"
               : "FAIL");

    printf("   DMA data: %s\n",
           data_ok ? "PASS" : "FAIL");

    printf("   Memory retention: %s "
           "(errors=%lu)\n",
           retention_ok ? "PASS" : "FAIL",
           (unsigned long)retention_errors);

    printf("   RELEASE: %s\n",
           release_ok ? "PASS" : "FAIL");

    printf("   Service idle: %s\n",
           idle_ok ? "PASS" : "FAIL");

    printf("   Total elapsed=%lu us\n",
           (unsigned long)total_elapsed);

    bool ok =
        ack_ok &&
        result_ok &&
        error == FLP_ERR_OK &&
        data_ok &&
        retention_ok &&
        release_ok &&
        idle_ok;

    printf("   %s\n", ok ? "PASS" : "FAIL");

    return ok;
}

//
// MODE21 main.
//
int z80_test_main(void) {

    // Keep Z80 in RESET.
    z80_gpio_init();

    stdio_init_all();

    cdc_wait_connected();

    // cpm21_wait_key();

    printf("\n------ rp2350 start ------\n");
    printf("CP/M Step 6-4: "
           "Floppy shared register test\n");
    printf("Test mode: 21\n");

    //
    // Initialize memory and shared registers.
    //
    z80_mem_init();
    io_shared_init();

    //
    // Initialize QMI and floppy service.
    //
    qmi_init();

    bool ok = flp_service_init();

    printf("Floppy service initialization: %s\n",
           ok ? "PASS" : "FAIL");

    if (ok) {

        ok = flp_service_is_idle();

        printf("Initial service idle: %s\n",
               ok ? "PASS" : "FAIL");
    }

    //
    // Normal READ tests.
    //
    if (ok)
        ok = cpm21_test_read(
            'A', 0, 0, 1, 0x0080u);

    if (ok)
        ok = cpm21_test_read(
            'B', 1, 0, 1, 0x4000u);

    if (ok)
        ok = cpm21_test_read(
            'C', 0, 1, 1, 0xE000u);

    if (ok)
        ok = cpm21_test_read(
            'D', 1, 76, 26, 0xFF80u);

    if (ok)
        ok = cpm21_test_read(
            'E', 0, 0, 1, 0x0080u);

    //
    // Report only after lower-layer completion.
    //
    if (pt_floppy_issue_ready()) {

        printf("\nStep 6-4: %s\n",
               ok ? "PASS" : "FAIL");
    }

    while (true) {

        cpm21_poll();
    }

    return 0;
}

#endif // MODE 21

#if Z80_TEST_8_3_MODE == 22

#define CPM22_SECTOR_SIZE 128u
#define CPM22_MEMORY_SIZE 65536u
#define CPM22_TIMEOUT_US 1000000u

#define CPM22_FDC_READ 0u

//
// Test request.
//
// Core0 writes before publishing request.
// Core1 reads after acquiring request.
//
typedef struct {

    uint8_t command;
    uint8_t drive;
    uint8_t track;
    uint8_t sector;
    uint16_t dma;

} cpm22_request_t;

//
// Test result.
//
// Core1 writes before publishing done.
// Core0 reads after acquiring done.
//
typedef struct {

    uint8_t status;
    uint8_t status_again;
    uint8_t error;
    uint32_t elapsed_us;

} cpm22_result_t;

static cpm22_request_t cpm22_request;
static cpm22_result_t cpm22_result;

static atomic_bool cpm22_ready;
static atomic_bool cpm22_start;
static atomic_bool cpm22_done;

static uint8_t cpm22_expected[CPM22_SECTOR_SIZE];

//
// Core0 polling services.
//
static void cpm22_poll(void) {

    tud_task();

    cdc_send_poll();
    cdc_receive_poll();

    pt_qmi_flash_poll();
    pt_qmi_floppy_poll();

    flp_service_poll();

    tight_loop_contents();
}

//
// Wait for terminal key.
//
static void cpm22_wait_key(void) {

    while (true) {

        tud_task();

        if (tud_cdc_n_available(0)) {

            uint8_t ch;

            tud_cdc_n_read(0, &ch, 1);

            return;
        }

        tight_loop_contents();
    }
}

static bool cpm22_timeout(uint32_t start) {

    return (uint32_t)(time_us_32() - start) >= CPM22_TIMEOUT_US;
}

// Core1: emulate Z80 I/O instructions.
static void cpm22_core1_entry(void) {
    (void)save_and_disable_interrupts();
    cpm_io_init();
    bool restart_pending = false;
    atomic_store_explicit(&cpm22_ready, true, memory_order_release);
    while (true) {
        while (!atomic_load_explicit(&cpm22_start, memory_order_acquire))
            tight_loop_contents();
        cpm22_request_t req = cpm22_request;
        // Test-only model of the real Core1 run state.
        atomic_store_explicit(&z80_state, Z80_STATE_RUNNING, memory_order_release);
        atomic_store_explicit(&cpm22_start, false, memory_order_release);
        if (restart_pending) {
            cpm_io_init();
            restart_pending = false;
        }
        cpm_io_write(FDCD, req.drive);
        cpm_io_write(FDCT, req.track);
        cpm_io_write(FDCS, req.sector);
        cpm_io_write(DMAL, (uint8_t)req.dma);
        cpm_io_write(DMAH, (uint8_t)(req.dma >> 8));
        uint32_t start = time_us_32();
        cpm_io_write(FDCOP, req.command);
        cpm22_result.elapsed_us = time_us_32() - start;
        cpm22_result.status = cpm_io_read(FDCST);
        cpm22_result.status_again = cpm_io_read(FDCST);
        cpm22_result.error = cpm_io_get_last_error();
        if (z80_reset_requested()) {
            restart_pending = true;
            // Mock stop: no further FDC access until next test request.
            atomic_store_explicit(&z80_state, Z80_STATE_STOPPED, memory_order_release);
        }
        atomic_store_explicit(&cpm22_done, true, memory_order_release);
    }
}

static bool cpm22_read_reference(uint8_t drive, uint32_t lba) {
    if (!flp_service_is_idle())
        return false;
    if (!pt_issue_floppy_read(drive, lba, cpm22_expected))
        return false;
    uint32_t start = time_us_32();
    while (!pt_floppy_is_done() || !pt_floppy_issue_ready()) {
        cpm22_poll();
        if (cpm22_timeout(start))
            return false;
    }
    return pt_floppy_error_code() == PT_FLOPPY_RESULT_OK;
}

static bool cpm22_execute(uint8_t command, uint8_t drive,
                          uint8_t track, uint8_t sector, uint16_t dma) {
    if (!flp_service_is_idle())
        return false;
    if (atomic_load_explicit(&cpm22_start, memory_order_acquire))
        return false;
    cpm22_request = (cpm22_request_t){command, drive, track, sector, dma};
    atomic_store_explicit(&cpm22_done, false, memory_order_relaxed);
    atomic_store_explicit(&cpm22_start, true, memory_order_release);
    uint32_t start = time_us_32();
    while (!atomic_load_explicit(&cpm22_done, memory_order_acquire)) {
        cpm22_poll();
        if (cpm22_timeout(start)) {
            // No further requests after timeout. Recovery is a separate test.
            return false;
        }
    }
    return true;
}

static bool cpm22_check(const char *name, bool ok) {
    printf("   %s: %s\n", name, ok ? "PASS" : "FAIL");
    return ok;
}

static bool cpm22_test_read(char name, uint8_t drive, uint8_t track,
                            uint8_t sector, uint16_t dma) {
    uint32_t lba = (uint32_t)track * 26u + sector - 1u;
    uint32_t end = (uint32_t)dma + CPM22_SECTOR_SIZE;
    printf("\n%c: Drive %c T=%u S=%u LBA=%lu DMA=%04X\n",
           name, 'A' + drive, track, sector, (unsigned long)lba, dma);
    if (end > CPM22_MEMORY_SIZE)
        return false;
    if (!cpm22_read_reference(drive, lba))
        return false;
    printf("   Reference READ: PASS\n");
    memset(mem, 0xA5, CPM22_MEMORY_SIZE);
    for (uint32_t i = 0; i < CPM22_SECTOR_SIZE; ++i)
        mem[(uint32_t)dma + i] = (uint8_t)~cpm22_expected[i];
    if (!cpm22_execute(CPM22_FDC_READ, drive, track, sector, dma))
        return false;
    bool ok = true;
    ok &= cpm22_check("Core1 completion", true);
    ok &= cpm22_check("FDCST=00", cpm22_result.status == 0u);
    ok &= cpm22_check("FDCST retention", cpm22_result.status_again == cpm22_result.status);
    ok &= cpm22_check("ERROR=0", cpm22_result.error == FLP_ERR_OK);
    ok &= cpm22_check("DMA data", memcmp(&mem[dma], cpm22_expected, CPM22_SECTOR_SIZE) == 0);
    uint32_t errors = 0;
    for (uint32_t i = 0; i < CPM22_MEMORY_SIZE; ++i)
        if ((i < dma || i >= end) && mem[i] != 0xA5u)
            ++errors;
    printf("   Memory retention: %s (errors=%lu)\n", errors ? "FAIL" : "PASS", (unsigned long)errors);
    ok &= errors == 0;
    ok &= cpm22_check("RELEASE", IO_VOLATILE(FLP_TRIGGER) == 0u && IO_VOLATILE(FLP_ACK) == 0u && IO_VOLATILE(FLP_RESULT) == 0u);
    ok &= cpm22_check("Service idle", flp_service_is_idle());
    printf("   FDCOP elapsed=%lu us\n   %s\n", (unsigned long)cpm22_result.elapsed_us, ok ? "PASS" : "FAIL");
    return ok;
}

static bool cpm22_test_invalid(char name, uint8_t command, uint8_t drive,
                               uint8_t track, uint8_t sector, uint16_t dma,
                               uint8_t expected_error) {
    printf("\n%c: Invalid parameter test\n   CMD=%02X D=%u T=%u S=%u DMA=%04X\n", name, command, drive, track, sector, dma);
    memset(mem, 0xA5, CPM22_MEMORY_SIZE);
    uint8_t before[11];
    for (uint32_t i = 0; i < 11u; ++i)
        before[i] = IO_VOLATILE(FLP_TRIGGER + i);
    if (!cpm22_execute(command, drive, track, sector, dma))
        return false;
    bool ok = cpm22_check("FDCST=01 (both reads)", cpm22_result.status == 1u && cpm22_result.status_again == 1u);
    bool error_ok = cpm22_result.error == expected_error;
    printf("   ERROR=%u expected=%u: %s\n", cpm22_result.error, expected_error, error_ok ? "PASS" : "FAIL");
    ok &= error_ok;
    bool shared_ok = true;
    for (uint32_t i = 0; i < 11u; ++i)
        if (before[i] != IO_VOLATILE(FLP_TRIGGER + i))
            shared_ok = false;
    ok &= cpm22_check("FDC shared retention", shared_ok);
    uint32_t errors = 0;
    for (uint32_t i = 0; i < CPM22_MEMORY_SIZE; ++i)
        if (mem[i] != 0xA5u)
            ++errors;
    printf("   Memory retention: %s (errors=%lu)\n", errors ? "FAIL" : "PASS", (unsigned long)errors);
    ok &= errors == 0;
    ok &= cpm22_check("Service idle", flp_service_is_idle());
    printf("   FDCOP elapsed=%lu us\n   %s\n", (unsigned long)cpm22_result.elapsed_us, ok ? "PASS" : "FAIL");
    return ok;
}

// M: deterministic interruption after ACK, before lower-layer polling resumes.
static bool cpm22_test_abort(void) {
    const uint16_t dma = 0x4000u;
    printf("\nM: Emergency exit and outstanding READ recovery\n");
    if (!cpm22_read_reference(0, 0))
        return false;
    memset(mem, 0xA5, CPM22_MEMORY_SIZE);
    for (uint32_t i = 0; i < CPM22_SECTOR_SIZE; ++i)
        mem[dma + i] = (uint8_t)~cpm22_expected[i];
    if (!flp_service_is_idle())
        return false;
    cpm22_request = (cpm22_request_t){CPM22_FDC_READ, 0, 0, 1, dma};
    atomic_store_explicit(&cpm22_done, false, memory_order_relaxed);
    atomic_store_explicit(&cpm22_start, true, memory_order_release);
    uint32_t start = time_us_32();
    while (IO_VOLATILE(FLP_ACK) == 0u) {
        cpm22_poll();
        if (cpm22_timeout(start))
            return false;
    }
    __dmb();
    bool accepted = IO_VOLATILE(FLP_TRIGGER) == 1u &&
                    IO_VOLATILE(FLP_RESULT) == 0u &&
                    !pt_floppy_issue_ready();
    // Freeze service polling at this boundary; do not abort FLASH.
    atomic_store_explicit(&z80_reset_request, true, memory_order_release);
    start = time_us_32();
    while (!atomic_load_explicit(&cpm22_done, memory_order_acquire)) {
        if (cpm22_timeout(start))
            return false;
        tight_loop_contents();
    }
    bool stopped = z80_get_state() == Z80_STATE_STOPPED;
    bool pending = IO_VOLATILE(FLP_TRIGGER) == 1u &&
                   IO_VOLATILE(FLP_ACK) == 1u &&
                   IO_VOLATILE(FLP_RESULT) == 0u;
    if (!stopped)
        return false;
    // Resume lower layers, observe the outstanding RESULT before recovery.
    start = time_us_32();
    while (IO_VOLATILE(FLP_RESULT) == 0u) {
        cpm22_poll();
        if (cpm22_timeout(start))
            return false;
    }
    __dmb();
    bool result_ok = IO_VOLATILE(FLP_ERROR) == FLP_ERR_OK;
    bool data_ok = memcmp(&mem[dma], cpm22_expected, CPM22_SECTOR_SIZE) == 0;
    uint32_t errors = 0;
    for (uint32_t i = 0; i < CPM22_MEMORY_SIZE; ++i)
        if ((i < dma || i >= (uint32_t)dma + CPM22_SECTOR_SIZE) && mem[i] != 0xA5u)
            ++errors;
    start = time_us_32();
    while (!flp_service_recover_poll()) {
        cpm22_poll();
        if (cpm22_timeout(start))
            return false;
    }
    bool idle = flp_service_is_idle();
    bool ok = true;
    ok &= cpm22_check("Accepted READ before reset", accepted);
    ok &= cpm22_check("Core1 mock stop", stopped);
    ok &= cpm22_check("Outstanding request retained", pending);
    ok &= cpm22_check("Outstanding READ completed", result_ok);
    ok &= cpm22_check("DMA data", data_ok);
    ok &= cpm22_check("Memory retention", errors == 0u);
    ok &= cpm22_check("Recovery / service idle", idle);
    if (ok)
        atomic_store_explicit(&z80_reset_request, false, memory_order_release);
    printf("   %s\n", ok ? "PASS" : "FAIL");
    return ok;
}

int z80_test_main(void) {
    z80_gpio_init();
    stdio_init_all();
    cdc_wait_connected();
    printf("\n------ rp2350 start ------\nCP/M Step 6-5: Dual-core FDC service test\nTest mode: 22\n");
    atomic_init(&cpm22_ready, false);
    atomic_init(&cpm22_start, false);
    atomic_init(&cpm22_done, false);
    atomic_store_explicit(&z80_reset_request, false, memory_order_relaxed);
    z80_mem_init();
    io_shared_init();
    qmi_init();
    bool ok = cpm22_check("Floppy service initialization", flp_service_init());
    if (ok) {
        multicore_launch_core1(cpm22_core1_entry);
        uint32_t start = time_us_32();
        while (!atomic_load_explicit(&cpm22_ready, memory_order_acquire)) {
            cpm22_poll();
            if (cpm22_timeout(start)) {
                ok = false;
                break;
            }
        }
        cpm22_check("Core1 startup", ok);
    }
    if (ok)
        ok = cpm22_test_read('A', 0, 0, 1, 0x0080u);
    if (ok)
        ok = cpm22_test_read('B', 1, 0, 1, 0x4000u);
    if (ok)
        ok = cpm22_test_read('C', 0, 1, 1, 0xE000u);
    if (ok)
        ok = cpm22_test_read('D', 1, 76, 26, 0xFF80u);
    if (ok)
        ok = cpm22_test_read('E', 0, 0, 1, 0x0080u);
    if (ok)
        ok = cpm22_test_invalid('F', 2, 0, 0, 1, 0x0080u, FLP_ERR_COMMAND);
    if (ok)
        ok = cpm22_test_invalid('G', 0, 2, 0, 1, 0x0080u, FLP_ERR_DRIVE);
    if (ok)
        ok = cpm22_test_invalid('H', 0, 0, 77, 1, 0x0080u, FLP_ERR_CHS);
    if (ok)
        ok = cpm22_test_invalid('I', 0, 0, 0, 0, 0x0080u, FLP_ERR_CHS);
    if (ok)
        ok = cpm22_test_invalid('J', 0, 0, 0, 27, 0x0080u, FLP_ERR_CHS);
    if (ok)
        ok = cpm22_test_invalid('K', 0, 0, 0, 1, 0xFF81u, FLP_ERR_BUFFER);
    if (ok)
        ok = cpm22_test_read('L', 0, 0, 1, 0x0080u);
    if (pt_floppy_issue_ready())
        printf("\nStep 6-5-2: %s\n", ok ? "PASS" : "FAIL");
    if (ok)
        ok = cpm22_test_abort();
    if (ok)
        ok = cpm22_test_read('N', 0, 0, 1, 0x0080u);
    if (pt_floppy_issue_ready())
        printf("\nStep 6-5-3: %s\n", ok ? "PASS" : "FAIL");
    while (true)
        cpm22_poll();
    return 0;
}

#endif // MODE 22

#if Z80_TEST_8_3_MODE == 23

#define CPM23_TIMEOUT_US 5000000u
#define CPM23_RESULT 0x3000u
#define CPM23_PROGRESS 0x3001u
#define CPM23_REFERENCE 0x2000u
#define CPM23_SIZE 128u

static const struct {
    uint8_t drive, track, sector;
    uint16_t dma;
} cpm23_cases[] = {
    {0, 0, 1, 0x4000u},
    {1, 0, 1, 0x4080u},
    {0, 1, 1, 0xE000u},
    {1, 76, 26, 0xFF80u},
    {0, 0, 1, 0x4100u},
};
#define CPM23_COUNT (sizeof(cpm23_cases) / sizeof(cpm23_cases[0]))
static uint8_t cpm23_expected[CPM23_COUNT][CPM23_SIZE];
static const uint8_t cpm23_program[] = {
    0xF3, // 0000: DI
    0x3E,
    0x00, // 0001: LD A,00h
    0xD3,
    0x0A, // 0003: OUT (0Ah),A
    0x3E,
    0x00, // 0005: LD A,00h
    0xD3,
    0x0B, // 0007: OUT (0Bh),A
    0x3E,
    0x01, // 0009: LD A,01h
    0xD3,
    0x0C, // 000B: OUT (0Ch),A
    0x3E,
    0x00, // 000D: LD A,00h
    0xD3,
    0x0F, // 000F: OUT (0Fh),A
    0x3E,
    0x40, // 0011: LD A,40h
    0xD3,
    0x10, // 0013: OUT (10h),A
    0x3E,
    0x00, // 0015: LD A,00h
    0xD3,
    0x0D, // 0017: OUT (0Dh),A
    0xDB,
    0x0E, // 0019: IN A,(0Eh)
    0xB7, // 001B: OR A
    0xC2,
    0x0D,
    0x01, // 001C: JP NZ, status_fail
    0x21,
    0x00,
    0x40, // 001F: LD HL,4000h
    0x11,
    0x00,
    0x20, // 0022: LD DE,2000h
    0x06,
    0x80, // 0025: LD B,80h
    0x1A, // 0027: LD A,(DE)
    0xBE, // 0028: CP (HL)
    0xC2,
    0x15,
    0x01, // 0029: JP NZ, data_fail
    0x13, // 002C: INC DE
    0x23, // 002D: INC HL
    0x10,
    0xF7, // 002E: DJNZ compare
    0x3E,
    0x01, // 0030: LD A,01h
    0x32,
    0x01,
    0x30, // 0032: LD (3001h),A
    0x3E,
    0x01, // 0035: LD A,01h
    0xD3,
    0x0A, // 0037: OUT (0Ah),A
    0x3E,
    0x00, // 0039: LD A,00h
    0xD3,
    0x0B, // 003B: OUT (0Bh),A
    0x3E,
    0x01, // 003D: LD A,01h
    0xD3,
    0x0C, // 003F: OUT (0Ch),A
    0x3E,
    0x80, // 0041: LD A,80h
    0xD3,
    0x0F, // 0043: OUT (0Fh),A
    0x3E,
    0x40, // 0045: LD A,40h
    0xD3,
    0x10, // 0047: OUT (10h),A
    0x3E,
    0x00, // 0049: LD A,00h
    0xD3,
    0x0D, // 004B: OUT (0Dh),A
    0xDB,
    0x0E, // 004D: IN A,(0Eh)
    0xB7, // 004F: OR A
    0xC2,
    0x0D,
    0x01, // 0050: JP NZ, status_fail
    0x21,
    0x80,
    0x40, // 0053: LD HL,4080h
    0x11,
    0x80,
    0x20, // 0056: LD DE,2080h
    0x06,
    0x80, // 0059: LD B,80h
    0x1A, // 005B: LD A,(DE)
    0xBE, // 005C: CP (HL)
    0xC2,
    0x15,
    0x01, // 005D: JP NZ, data_fail
    0x13, // 0060: INC DE
    0x23, // 0061: INC HL
    0x10,
    0xF7, // 0062: DJNZ compare
    0x3E,
    0x02, // 0064: LD A,02h
    0x32,
    0x01,
    0x30, // 0066: LD (3001h),A
    0x3E,
    0x00, // 0069: LD A,00h
    0xD3,
    0x0A, // 006B: OUT (0Ah),A
    0x3E,
    0x01, // 006D: LD A,01h
    0xD3,
    0x0B, // 006F: OUT (0Bh),A
    0x3E,
    0x01, // 0071: LD A,01h
    0xD3,
    0x0C, // 0073: OUT (0Ch),A
    0x3E,
    0x00, // 0075: LD A,00h
    0xD3,
    0x0F, // 0077: OUT (0Fh),A
    0x3E,
    0xE0, // 0079: LD A,E0h
    0xD3,
    0x10, // 007B: OUT (10h),A
    0x3E,
    0x00, // 007D: LD A,00h
    0xD3,
    0x0D, // 007F: OUT (0Dh),A
    0xDB,
    0x0E, // 0081: IN A,(0Eh)
    0xB7, // 0083: OR A
    0xC2,
    0x0D,
    0x01, // 0084: JP NZ, status_fail
    0x21,
    0x00,
    0xE0, // 0087: LD HL,E000h
    0x11,
    0x00,
    0x21, // 008A: LD DE,2100h
    0x06,
    0x80, // 008D: LD B,80h
    0x1A, // 008F: LD A,(DE)
    0xBE, // 0090: CP (HL)
    0xC2,
    0x15,
    0x01, // 0091: JP NZ, data_fail
    0x13, // 0094: INC DE
    0x23, // 0095: INC HL
    0x10,
    0xF7, // 0096: DJNZ compare
    0x3E,
    0x03, // 0098: LD A,03h
    0x32,
    0x01,
    0x30, // 009A: LD (3001h),A
    0x3E,
    0x01, // 009D: LD A,01h
    0xD3,
    0x0A, // 009F: OUT (0Ah),A
    0x3E,
    0x4C, // 00A1: LD A,4Ch
    0xD3,
    0x0B, // 00A3: OUT (0Bh),A
    0x3E,
    0x1A, // 00A5: LD A,1Ah
    0xD3,
    0x0C, // 00A7: OUT (0Ch),A
    0x3E,
    0x80, // 00A9: LD A,80h
    0xD3,
    0x0F, // 00AB: OUT (0Fh),A
    0x3E,
    0xFF, // 00AD: LD A,FFh
    0xD3,
    0x10, // 00AF: OUT (10h),A
    0x3E,
    0x00, // 00B1: LD A,00h
    0xD3,
    0x0D, // 00B3: OUT (0Dh),A
    0xDB,
    0x0E, // 00B5: IN A,(0Eh)
    0xB7, // 00B7: OR A
    0xC2,
    0x0D,
    0x01, // 00B8: JP NZ, status_fail
    0x21,
    0x80,
    0xFF, // 00BB: LD HL,FF80h
    0x11,
    0x80,
    0x21, // 00BE: LD DE,2180h
    0x06,
    0x80, // 00C1: LD B,80h
    0x1A, // 00C3: LD A,(DE)
    0xBE, // 00C4: CP (HL)
    0xC2,
    0x15,
    0x01, // 00C5: JP NZ, data_fail
    0x13, // 00C8: INC DE
    0x23, // 00C9: INC HL
    0x10,
    0xF7, // 00CA: DJNZ compare
    0x3E,
    0x04, // 00CC: LD A,04h
    0x32,
    0x01,
    0x30, // 00CE: LD (3001h),A
    0x3E,
    0x00, // 00D1: LD A,00h
    0xD3,
    0x0A, // 00D3: OUT (0Ah),A
    0x3E,
    0x00, // 00D5: LD A,00h
    0xD3,
    0x0B, // 00D7: OUT (0Bh),A
    0x3E,
    0x01, // 00D9: LD A,01h
    0xD3,
    0x0C, // 00DB: OUT (0Ch),A
    0x3E,
    0x00, // 00DD: LD A,00h
    0xD3,
    0x0F, // 00DF: OUT (0Fh),A
    0x3E,
    0x41, // 00E1: LD A,41h
    0xD3,
    0x10, // 00E3: OUT (10h),A
    0x3E,
    0x00, // 00E5: LD A,00h
    0xD3,
    0x0D, // 00E7: OUT (0Dh),A
    0xDB,
    0x0E, // 00E9: IN A,(0Eh)
    0xB7, // 00EB: OR A
    0xC2,
    0x0D,
    0x01, // 00EC: JP NZ, status_fail
    0x21,
    0x00,
    0x41, // 00EF: LD HL,4100h
    0x11,
    0x00,
    0x22, // 00F2: LD DE,2200h
    0x06,
    0x80, // 00F5: LD B,80h
    0x1A, // 00F7: LD A,(DE)
    0xBE, // 00F8: CP (HL)
    0xC2,
    0x15,
    0x01, // 00F9: JP NZ, data_fail
    0x13, // 00FC: INC DE
    0x23, // 00FD: INC HL
    0x10,
    0xF7, // 00FE: DJNZ compare
    0x3E,
    0x05, // 0100: LD A,05h
    0x32,
    0x01,
    0x30, // 0102: LD (3001h),A
    0x3E,
    0xA5, // 0105: LD A,A5h
    0x32,
    0x00,
    0x30, // 0107: LD (3000h),A
    0xC3,
    0x0A,
    0x01, // 010A: JP $
    0x3E,
    0xE1, // 010D: LD A,E1h
    0x32,
    0x00,
    0x30, // 010F: LD (3000h),A
    0xC3,
    0x12,
    0x01, // 0112: JP $
    0x3E,
    0xE2, // 0115: LD A,E2h
    0x32,
    0x00,
    0x30, // 0117: LD (3000h),A
    0xC3,
    0x1A,
    0x01, // 011A: JP $
};
_Static_assert(sizeof(cpm23_program) < CPM23_REFERENCE, "Program overlap");

static void cpm23_poll(void) {
    tud_task();
    cdc_send_poll();
    cdc_receive_poll();
    pt_qmi_flash_poll();
    pt_qmi_floppy_poll();
    flp_service_poll();
    tight_loop_contents();
}

static bool cpm23_prepare(void) {
    memset(mem, 0xA5, sizeof(mem));
    memcpy(mem, cpm23_program, sizeof(cpm23_program));
    mem[CPM23_RESULT] = 0;
    mem[CPM23_PROGRESS] = 0;
    for (unsigned i = 0; i < CPM23_COUNT; ++i) {
        uint32_t lba = (uint32_t)cpm23_cases[i].track * 26u + cpm23_cases[i].sector - 1u;
        if (!flp_service_is_idle() || !pt_issue_floppy_read(cpm23_cases[i].drive, lba, cpm23_expected[i]))
            return false;
        uint32_t start = time_us_32();
        while (!pt_floppy_is_done() || !pt_floppy_issue_ready()) {
            cpm23_poll();
            if ((uint32_t)(time_us_32() - start) >= CPM23_TIMEOUT_US)
                return false;
        }
        if (pt_floppy_error_code() != PT_FLOPPY_RESULT_OK)
            return false;
        memcpy(&mem[CPM23_REFERENCE + i * CPM23_SIZE], cpm23_expected[i], CPM23_SIZE);
        for (unsigned j = 0; j < CPM23_SIZE; ++j)
            mem[(uint32_t)cpm23_cases[i].dma + j] = (uint8_t)~cpm23_expected[i][j];
    }
    return true;
}

int z80_test_main(void) {
    z80_gpio_init();
    stdio_init_all();
    cdc_wait_connected();
#if 0
    while (!tud_cdc_n_available(0)) {
        tud_task();
        tight_loop_contents();
    }
    uint8_t ch;
    tud_cdc_n_read(0, &ch, 1);
#endif
    printf("\n------ rp2350 start ------\nCP/M Step 6-6: Real Z80 FDC READ test\nTest mode: 23\n");
    z80_pio_init();
    z80_mem_init();
    io_shared_init();
    qmi_init();
    bool ok = flp_service_init();
    if (ok)
        ok = cpm23_prepare();
    if (pt_floppy_issue_ready())
        printf("Preparation: %s\n", ok ? "PASS" : "FAIL");
    if (!ok) {
        while (true)
            cpm23_poll();
    }
    printf("Starting Z80; no printf until stopped.\n");
    multicore_launch_core1(z80_core1_entry);
    uint32_t start = time_us_32();
    bool running = false;
    uint8_t result = 0;
    while ((uint32_t)(time_us_32() - start) < CPM23_TIMEOUT_US) {
        cpm23_poll();
        z80_state_t state = z80_get_state();
        if (state == Z80_STATE_RUNNING)
            running = true;
        if (state == Z80_STATE_ERROR || (running && state == Z80_STATE_STOPPED))
            break;
        result = *(volatile uint8_t *)&mem[CPM23_RESULT];
        if (result != 0u)
            break;
    }
    uint32_t elapsed = time_us_32() - start;
    // Stop without reinitializing shared memory. Continue servicing Core0.
    atomic_store_explicit(&z80_reset_request, true, memory_order_release);
    start = time_us_32();
    while (z80_get_state() != Z80_STATE_STOPPED && z80_get_state() != Z80_STATE_ERROR &&
           (uint32_t)(time_us_32() - start) < CPM23_TIMEOUT_US)
        cpm23_poll();
    bool stopped = z80_get_state() == Z80_STATE_STOPPED;
    bool idle = false;
    if (stopped) {
        start = time_us_32();
        do {
            cpm23_poll();
            idle = flp_service_recover_poll();
        } while (!idle && (uint32_t)(time_us_32() - start) < CPM23_TIMEOUT_US);
    }
    // Do not inspect memory or print while Core1 or FLASH may still be active.
    if (!stopped || !idle) {
        while (true)
            cpm23_poll();
    }
    printf("Core1 running: %s\n", running ? "PASS" : "FAIL");
    printf("Z80 result=%02X progress=%u elapsed=%lu us\n", result, mem[CPM23_PROGRESS], (unsigned long)elapsed);
    ok = running && result == 0xA5u && mem[CPM23_PROGRESS] == CPM23_COUNT;
    for (unsigned i = 0; i < CPM23_COUNT; ++i) {
        bool data = memcmp(&mem[cpm23_cases[i].dma], cpm23_expected[i], CPM23_SIZE) == 0;
        printf("%c: DMA=%04X data: %s\n", 'A' + i, cpm23_cases[i].dma, data ? "PASS" : "FAIL");
        ok &= data;
    }
    uint32_t errors = 0;
    for (uint32_t a = 0; a < sizeof(mem); ++a) {
        if (a == CPM23_RESULT || a == CPM23_PROGRESS)
            continue;
        uint8_t expected = 0xA5;
        if (a < sizeof(cpm23_program))
            expected = cpm23_program[a];
        if (a >= CPM23_REFERENCE && a < CPM23_REFERENCE + CPM23_COUNT * CPM23_SIZE)
            expected = cpm23_expected[(a - CPM23_REFERENCE) / CPM23_SIZE][(a - CPM23_REFERENCE) % CPM23_SIZE];
        bool dma = false;
        for (unsigned i = 0; i < CPM23_COUNT; ++i)
            if (a >= cpm23_cases[i].dma && a < (uint32_t)cpm23_cases[i].dma + CPM23_SIZE)
                dma = true;
        if (!dma && mem[a] != expected)
            ++errors;
    }
    printf("Memory retention: %s (errors=%lu)\n", errors ? "FAIL" : "PASS", (unsigned long)errors);
    printf("Z80 stopped / service idle: PASS\n");
    printf("Step 6-6: %s\n", ok && !errors ? "PASS" : "FAIL");
    while (true)
        cpm23_poll();
    return 0;
}
#endif // MODE 23

#if Z80_TEST_8_3_MODE == 24
#include "conf.h"
#define M24_LBA 2001u
#define M24_BLOCK 0x3FE000u
#define M24_OFFSET 0x880u
#define M24_TIMEOUT 5000000u
_Static_assert(FLASH_SIZE == 0x400000u && DRIVE_B_SIZE == 0x40000u && DRIVE_A_SIZE == 0x40000u && SECTOR_SIZE == 4096u, "Unexpected FLASH layout");
static const uint8_t m24_program[] = {
    0xF3,
    0x21,
    0x00,
    0x40,
    0x06,
    0x80,
    0x3E,
    0x35,
    0x77,
    0x23,
    0xC6,
    0x3D,
    0x10,
    0xFA,
    0x3E,
    0x01,
    0xD3,
    0x0A,
    0x3E,
    0x4C,
    0xD3,
    0x0B,
    0x3E,
    0x1A,
    0xD3,
    0x0C,
    0x3E,
    0x00,
    0xD3,
    0x0F,
    0x3E,
    0x40,
    0xD3,
    0x10,
    0x3E,
    0x01,
    0xD3,
    0x0D,
    0xDB,
    0x0E,
    0xB7,
    0xC2,
    0x62,
    0x00,
    0x3E,
    0x01,
    0x32,
    0x01,
    0x30,
    0x3E,
    0x41,
    0xD3,
    0x10,
    0x3E,
    0x00,
    0xD3,
    0x0D,
    0xDB,
    0x0E,
    0xB7,
    0xC2,
    0x62,
    0x00,
    0x3E,
    0x02,
    0x32,
    0x01,
    0x30,
    0x21,
    0x00,
    0x40,
    0x11,
    0x00,
    0x41,
    0x06,
    0x80,
    0x1A,
    0xBE,
    0xC2,
    0x6A,
    0x00,
    0x13,
    0x23,
    0x10,
    0xF7,
    0x3E,
    0x03,
    0x32,
    0x01,
    0x30,
    0x3E,
    0xA5,
    0x32,
    0x00,
    0x30,
    0xC3,
    0x5F,
    0x00,
    0x3E,
    0xE1,
    0x32,
    0x00,
    0x30,
    0xC3,
    0x67,
    0x00,
    0x3E,
    0xE2,
    0x32,
    0x00,
    0x30,
    0xC3,
    0x6F,
    0x00,
};

static uint8_t m24_before[4096], m24_after[4096];
static void m24_poll(void) {
    tud_task();
    cdc_send_poll();
    cdc_receive_poll();
    pt_qmi_flash_poll();
    pt_qmi_floppy_poll();
    flp_service_poll();
    tight_loop_contents();
}
static bool m24_block_read(uint8_t *buf) {
    if (!pt_issue_ready() || !pt_issue_read(M24_BLOCK, buf, 4096u))
        return false;
    uint32_t t = time_us_32();
    while (!pt_is_done() || !pt_issue_ready()) {
        m24_poll();
        if (time_us_32() - t >= M24_TIMEOUT)
            return false;
    }
    return pt_error_code() == 0;
}
static uint8_t m24_pattern(unsigned i) { return (uint8_t)(0x35u + 0x3du * i); }
int z80_test_main(void) {
    z80_gpio_init();
    stdio_init_all();
    cdc_wait_connected();
#if 0
    while (!tud_cdc_n_available(0)) {
        tud_task();
        tight_loop_contents();
    }
    uint8_t ch;
    tud_cdc_n_read(0, &ch, 1);
#endif
    printf("\nMODE24: Real Z80 WRITE / READback\n");
    z80_pio_init();
    z80_mem_init();
    io_shared_init();
    qmi_init();
    uint8_t id[3] = {0};
    bool ok = qmi_direct_mode_start();
    if (ok) {
        bool r = qmi_flash_read_register(CMD_READ_JEDEC_ID, id, 3);
        bool stop = qmi_direct_mode_stop();
        ok = r && stop && id[2] == 0x16u;
    }
    ok = ok && flp_service_init() && drive_size[1] == 2047u && sector_size[1] == 128u;
    ok = ok && m24_block_read(m24_before);
    if (!ok) {
        if (pt_issue_ready())
            printf("Preparation: FAIL\n");
        while (true)
            m24_poll();
    }
    // Refuse to erase a block containing any pre-existing data.
    for (unsigned i = 0; i < 4096u; ++i)
        if (m24_before[i] != 0xffu)
            ok = false;
    printf("Blank target block: %s\n", ok ? "PASS" : "FAIL");
    if (!ok)
        while (true)
            m24_poll();
    memset(mem, 0xa5, sizeof(mem));
    memcpy(mem, m24_program, sizeof(m24_program));
    mem[0x3000] = mem[0x3001] = 0;
    printf("Starting Z80; no printf until stopped.\n");
    multicore_launch_core1(z80_core1_entry);
    uint32_t t = time_us_32();
    bool running = false;
    uint8_t result = 0;
    while (time_us_32() - t < M24_TIMEOUT) {
        m24_poll();
        z80_state_t st = z80_get_state();
        if (st == Z80_STATE_RUNNING)
            running = true;
        if (st == Z80_STATE_ERROR || (running && st == Z80_STATE_STOPPED))
            break;
        result = *(volatile uint8_t *)&mem[0x3000];
        if (result)
            break;
    }
    uint32_t elapsed = time_us_32() - t;
    atomic_store_explicit(&z80_reset_request, true, memory_order_release);
    t = time_us_32();
    while (z80_get_state() != Z80_STATE_STOPPED && z80_get_state() != Z80_STATE_ERROR && time_us_32() - t < M24_TIMEOUT)
        m24_poll();
    if (z80_get_state() != Z80_STATE_STOPPED)
        while (true)
            m24_poll();
    t = time_us_32();
    while (!flp_service_recover_poll()) {
        m24_poll();
        if (time_us_32() - t >= M24_TIMEOUT)
            while (true)
                m24_poll();
    }
    ok = running && result == 0xa5 && mem[0x3001] == 3;
    printf("Z80 result=%02X progress=%u elapsed=%lu us\n", result, mem[0x3001], (unsigned long)elapsed);
    bool dma = true;
    for (unsigned i = 0; i < 128u; ++i)
        if (mem[0x4000 + i] != m24_pattern(i) || mem[0x4100 + i] != m24_pattern(i))
            dma = false;
    printf("DMA pattern: %s\n", dma ? "PASS" : "FAIL");
    ok &= dma;
    unsigned errors = 0;
    for (uint32_t i = 0; i < 65536u; ++i) {
        if (i == 0x3000 || i == 0x3001 || (i >= 0x4000 && i < 0x4080) || (i >= 0x4100 && i < 0x4180))
            continue;
        if (mem[i] != (i < sizeof(m24_program) ? m24_program[i] : 0xa5))
            ++errors;
    }
    printf("Memory retention: %s (%u)\n", errors ? "FAIL" : "PASS", errors);
    ok &= errors == 0;
    bool read = m24_block_read(m24_after);
    if (!read)
        while (true)
            m24_poll();
    bool target = true, neighbors = true;
    for (unsigned i = 0; i < 4096u; ++i) {
        if (i >= M24_OFFSET && i < M24_OFFSET + 128u) {
            if (m24_after[i] != m24_pattern(i - M24_OFFSET))
                target = false;
        } else if (m24_after[i] != m24_before[i])
            neighbors = false;
    }
    printf("Physical target: %s\nAdjacent bytes: %s\n", target ? "PASS" : "FAIL", neighbors ? "PASS" : "FAIL");
    ok &= target && neighbors;
    // Restore only after successful verification; never erase blindly on failure.
    if (ok) {
        if (!pt_issue_floppy_write(1, M24_LBA, &m24_before[M24_OFFSET]))
            ok = false;
        else {
            t = time_us_32();
            while (!pt_floppy_is_done() || !pt_floppy_issue_ready()) {
                m24_poll();
                if (time_us_32() - t >= M24_TIMEOUT)
                    while (true)
                        m24_poll();
            }
            ok = pt_floppy_error_code() == PT_FLOPPY_RESULT_OK;
        }
        if (ok) {
            if (!m24_block_read(m24_after))
                while (true)
                    m24_poll();
            ok = memcmp(m24_before, m24_after, 4096u) == 0;
        }
        printf("Original block restored: %s\n", ok ? "PASS" : "FAIL");
    }
    printf("Step 6-7: %s\n", ok ? "PASS" : "FAIL");
    while (true)
        m24_poll();
    return 0;
}
#endif // MODE 24

#if Z80_TEST_8_3_MODE == 25
#define M25_COUNT 50u
#define M25_SIZE 128u
#define M25_BYTES (M25_COUNT * M25_SIZE)
#define M25_REF 0x1000u
#define M25_DMA 0x4000u
#define M25_RESULT 0x3000u
#define M25_PROGRESS 0x3001u
#define M25_TIMEOUT 5000000u
static uint8_t m25_expected[M25_BYTES];
// DI; select A; D=track, E=sector, C=remaining, HL=DMA.
// Read loop advances CHS and DMA; compare all bytes with reference.
static const uint8_t m25_program[] = {
    0xF3,
    0xAF,
    0xD3,
    0x0A,
    0x16,
    0x00,
    0x1E,
    0x01,
    0x0E,
    0x32,
    0x21,
    0x00,
    0x40,
    0x7A,
    0xD3,
    0x0B,
    0x7B,
    0xD3,
    0x0C,
    0x7D,
    0xD3,
    0x0F,
    0x7C,
    0xD3,
    0x10,
    0xAF,
    0xD3,
    0x0D,
    0xDB,
    0x0E,
    0xB7,
    0xC2,
    0x5A,
    0x00,
    0x3A,
    0x01,
    0x30,
    0x3C,
    0x32,
    0x01,
    0x30,
    0x7D,
    0xC6,
    0x80,
    0x6F,
    0x7C,
    0xCE,
    0x00,
    0x67,
    0x1C,
    0x7B,
    0xFE,
    0x1B,
    0xC2,
    0x3B,
    0x00,
    0x1E,
    0x01,
    0x14,
    0x0D,
    0xC2,
    0x0D,
    0x00,
    0x21,
    0x00,
    0x40,
    0x11,
    0x00,
    0x10,
    0x01,
    0x00,
    0x19,
    0x1A,
    0xBE,
    0xC2,
    0x5F,
    0x00,
    0x13,
    0x23,
    0x0B,
    0x78,
    0xB1,
    0xC2,
    0x48,
    0x00,
    0x3E,
    0xA5,
    0xC3,
    0x61,
    0x00,
    0x3E,
    0xE1,
    0xC3,
    0x61,
    0x00,
    0x3E,
    0xE2,
    0x32,
    0x00,
    0x30,
    0xC3,
    0x64,
    0x00,
};

//    DI

//    XOR  A
//    OUT  (0AH),A     ; Drive A

//    LD   D,0         ; Track
//    LD   E,1         ; Sector
//    LD   C,50        ; Sector count
//    LD   HL,4000H    ; DMA address

// READ_LOOP:

//    LD   A,D
//    OUT  (0BH),A     ; FDCT

//    LD   A,E
//    OUT  (0CH),A     ; FDCS

//    LD   A,L
//    OUT  (0FH),A     ; DMAL

//    LD   A,H
//    OUT  (10H),A     ; DMAH

//    XOR  A
//    OUT  (0DH),A     ; FDCOP READ

//    IN   A,(0EH)     ; FDCST
//    OR   A
//    JP   NZ,STATUS_FAIL

//    ; Update progress

//    LD   A,(3001H)
//    INC  A
//    LD   (3001H),A

//    ; DMA address += 128

//    LD   A,L
//    ADD  A,80H
//    LD   L,A
//    LD   A,H
//    ADC  A,0
//    LD   H,A

//    ; Advance CHS

//    INC  E
//    LD   A,E
//    CP   27
//    JP   NZ,NEXT

//    LD   E,1
//    INC  D

// NEXT:
//     DEC  C
//     JP   NZ,READ_LOOP

_Static_assert(sizeof(m25_program) < M25_REF, "program overlap");
_Static_assert(M25_REF + M25_BYTES <= M25_RESULT, "reference overlap");
_Static_assert(M25_DMA + M25_BYTES <= 65536u, "DMA overflow");
static void m25_poll(void) {
    tud_task();
    cdc_send_poll();
    cdc_receive_poll();
    pt_qmi_flash_poll();
    pt_qmi_floppy_poll();
    flp_service_poll();
    tight_loop_contents();
}
static bool m25_prepare(void) {
    memset(mem, 0xA5, sizeof(mem));
    memcpy(mem, m25_program, sizeof(m25_program));
    mem[M25_RESULT] = mem[M25_PROGRESS] = 0;
    for (unsigned i = 0; i < M25_COUNT; ++i) {
        if (!flp_service_is_idle() || !pt_issue_floppy_read(0, i, &m25_expected[i * M25_SIZE]))
            return false;
        uint32_t start = time_us_32();
        while (!pt_floppy_is_done() || !pt_floppy_issue_ready()) {
            m25_poll();
            if ((uint32_t)(time_us_32() - start) >= M25_TIMEOUT)
                return false;
        }
        if (pt_floppy_error_code() != PT_FLOPPY_RESULT_OK)
            return false;
    }
    memcpy(&mem[M25_REF], m25_expected, M25_BYTES);
    for (unsigned i = 0; i < M25_BYTES; ++i)
        mem[M25_DMA + i] = (uint8_t)~m25_expected[i];
    return true;
}
int z80_test_main(void) {
    z80_gpio_init();
    stdio_init_all();
    //
    // Wait until USB CDC is connected and ready to transmit.
    //
    cdc_wait_connected();
#if 0
    while (!tud_cdc_n_connected(0) ||
           tud_cdc_n_write_available(0) == 0u) {

        tud_task();
        tight_loop_contents();
    }
#endif
    printf("\n---- rp2350b start -----");
    printf("\nCP/M Step 6-8: MODE25 sequential READ\n");
    z80_pio_init();
    z80_mem_init();
    io_shared_init();
    qmi_init();
    bool ok = flp_service_init() && m25_prepare();
    if (pt_floppy_issue_ready())
        printf("Preparation: %s\n", ok ? "PASS" : "FAIL");
    if (!ok) {
        while (true)
            m25_poll();
    }
    printf("Starting Z80; no printf until stopped.\n");
    multicore_launch_core1(z80_core1_entry);
    uint32_t start = time_us_32();
    bool running = false;
    uint8_t result = 0;
    while ((uint32_t)(time_us_32() - start) < M25_TIMEOUT) {
        m25_poll();
        z80_state_t state = z80_get_state();
        if (state == Z80_STATE_RUNNING)
            running = true;
        if (state == Z80_STATE_ERROR || (running && state == Z80_STATE_STOPPED))
            break;
        result = *(volatile uint8_t *)&mem[M25_RESULT];
        if (result)
            break;
    }
    uint32_t elapsed = time_us_32() - start;
    atomic_store_explicit(&z80_reset_request, true, memory_order_release);
    start = time_us_32();
    while (z80_get_state() != Z80_STATE_STOPPED && z80_get_state() != Z80_STATE_ERROR && (uint32_t)(time_us_32() - start) < M25_TIMEOUT)
        m25_poll();
    bool stopped = z80_get_state() == Z80_STATE_STOPPED, idle = false;
    if (stopped) {
        start = time_us_32();
        do {
            m25_poll();
            idle = flp_service_recover_poll();
        } while (!idle && (uint32_t)(time_us_32() - start) < M25_TIMEOUT);
    }
    if (!stopped || !idle) {
        while (true)
            m25_poll();
    }
    printf("Core1 running: %s\n", running ? "PASS" : "FAIL");
    printf("Z80 result=%02X progress=%u elapsed=%lu us\n", result, mem[M25_PROGRESS], (unsigned long)elapsed);
    unsigned bad = 0;
    for (unsigned i = 0; i < M25_COUNT; ++i)
        if (memcmp(&mem[M25_DMA + i * M25_SIZE], &m25_expected[i * M25_SIZE], M25_SIZE)) {
            ++bad;
            printf("LBA %u: FAIL\n", i);
        }
    uint32_t errors = 0;
    for (uint32_t a = 0; a < sizeof(mem); ++a) {
        if (a == M25_RESULT || a == M25_PROGRESS || (a >= M25_DMA && a < M25_DMA + M25_BYTES))
            continue;
        uint8_t expected = 0xA5;
        if (a < sizeof(m25_program))
            expected = m25_program[a];
        if (a >= M25_REF && a < M25_REF + M25_BYTES)
            expected = m25_expected[a - M25_REF];
        if (mem[a] != expected)
            ++errors;
    }
    printf("DMA 6400 bytes: %s (bad sectors=%u)\n", bad ? "FAIL" : "PASS", bad);
    printf("Memory retention: %s (errors=%lu)\n", errors ? "FAIL" : "PASS", (unsigned long)errors);
    printf("Z80 stopped / service idle: PASS\n");
    printf("Step 6-8: %s\n", running && result == 0xA5 && mem[M25_PROGRESS] == M25_COUNT && !bad && !errors ? "PASS" : "FAIL");
    while (true)
        m25_poll();
    return 0;
}
#endif // MODE 25
//
// MODE 26:
// CP/M Step 7-1: Boot monitor and cold boot.
//

#if Z80_TEST_8_3_MODE == 26

//
// Core0 service polling.
//
// Used both during boot monitor operation
// and during Z80 execution.
//
// Do not block.
//

static void m26_poll(void) {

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
// MODE 26 main.
//

int z80_test_main(void) {

    //
    // Initialize GPIO.
    // Keep Z80 in RESET.
    //

    z80_gpio_init();

    //
    // Initialize USB CDC.
    // Wait for terminal connection.
    //

    stdio_init_all();

    cdc_wait_connected();

    printf("\n------ rp2350 start ------\n");
    printf("CP/M Step 7-1: Boot monitor\n");
    printf("Test mode: 26\n");

    //
    // Initialize PIO and Z80 main memory.
    //

    z80_pio_init();

    z80_mem_init();

    //
    // Initialize shared I/O registers.
    //

    io_shared_init();

    //
    // Initialize Core0 -> Core1 control flags.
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
    // Initialize QMI.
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

        while (true) {
            tud_task();
            tight_loop_contents();
        }
    }

    printf("Floppy service initialization: PASS\n");

    //
    // Confirm floppy geometry.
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
    // Do not use printf after launching Core1.
    //

    while (true) {

        m26_poll();
    }

    return 0;
}

#endif // MODE 26
//
// MODE 27:
// CP/M Step 7-5-2: Flash ownership test.
//
// Core0 only.
// Keep Z80 in RESET.
// Do not launch Core1.
//
// No destructive flash operation is permitted.
//

#if Z80_TEST_8_3_MODE == 27

#define M27_TIMEOUT_US 1000000u
#define M27_REPEAT_COUNT 100u

#define M27_DRIVE 0
#define M27_LBA 0u
#define M27_DMA_ADDRESS 0x4000u
#define M27_FLOPPY_SIZE 128u

#define M27_RAW_ADDRESS \
    (FLASH_SIZE - DRIVE_A_SIZE - DRIVE_B_SIZE)

//
// Test buffers.
//

static uint8_t m27_reference[M27_FLOPPY_SIZE];
static uint8_t m27_sector[M27_FLOPPY_SIZE];
static uint8_t m27_raw[SECTOR_SIZE];
static uint8_t m27_dma_before[M27_FLOPPY_SIZE];

static unsigned int m27_checks;
static unsigned int m27_errors;

//
// Common check.
//

static bool m27_check(const char *label, bool ok) {
    ++m27_checks;

    if (!ok)
        ++m27_errors;

    printf("   %s: %s\n",
           label,
           ok ? "PASS" : "FAIL");

    return ok;
}

//
// Group result.
//

static bool m27_group_result(bool ok) {
    printf("   %s\n\n", ok ? "PASS" : "FAIL");

    return ok;
}

//
// USB polling only.
//
// Used when no flash operation is permitted.
//

static void m27_usb_poll(void) {
    tud_task();
    tight_loop_contents();
}

//
// Normal service polling.
//
// Never call this function after an unexpected
// acceptance of a destructive request.
//

static void m27_poll(void) {
    tud_task();

    cdc_send_poll();
    cdc_receive_poll();

    pt_qmi_flash_poll();
    pt_qmi_floppy_poll();

    flp_service_poll();

    tight_loop_contents();
}

//
// Timeout check.
//

static bool m27_timeout(uint32_t start) {
    return (uint32_t)(time_us_32() - start) >= M27_TIMEOUT_US;
}

//
// Check completely idle state.
//

static bool m27_all_idle(void) {
    return flash_owner_get() == FLASH_OWNER_NONE &&
           pt_issue_ready() &&
           pt_floppy_issue_ready() &&
           flp_service_is_idle();
}

//
// Wait for floppy completion.
//
// Used only for permitted READ operations.
//

static bool m27_wait_floppy(void) {
    uint32_t start = time_us_32();

    while (!pt_floppy_is_done() ||
           !pt_floppy_issue_ready()) {

        if (m27_timeout(start))
            return false;

        m27_poll();
    }

    return pt_floppy_error_code() == PT_FLOPPY_RESULT_OK;
}

//
// Wait for lower flash completion.
//
// Used only for permitted RAW READ operations.
//

static bool m27_wait_flash(void) {
    uint32_t start = time_us_32();

    while (!pt_is_done() ||
           !pt_issue_ready()) {

        if (m27_timeout(start))
            return false;

        m27_poll();
    }

    return pt_error_code() == 0;
}

//
// Acquire RAW ownership.
//
// Core0 only.
// Same acquisition sequence as the future RAW service.
//

static bool m27_raw_acquire(void) {
    if (!flp_service_is_idle())
        return false;

    if (!pt_issue_ready())
        return false;

    if (!flash_owner_try_acquire(FLASH_OWNER_RAW))
        return false;

    //
    // Recheck after ownership acquisition.
    //

    if (!flp_service_is_idle() ||
        !pt_issue_ready()) {

        if (!flash_owner_release(FLASH_OWNER_RAW))
            panic("MODE27: RAW rollback failed");

        return false;
    }

    return true;
}

//
// Release RAW ownership.
//

static bool m27_raw_release(void) {
    if (!pt_issue_ready())
        return false;

    if (!flp_service_is_idle())
        return false;

    return flash_owner_release(FLASH_OWNER_RAW);
}

// ============================================================
// A: Basic FLOPPY ownership.
// ============================================================

static bool m27_test_a(void) {
    bool ok = true;

    printf("A: Basic FLOPPY ownership\n");

    ok &= m27_check(
        "Initial owner NONE",
        flash_owner_get() == FLASH_OWNER_NONE);

    ok &= m27_check(
        "Acquire FLOPPY",
        flash_owner_try_acquire(FLASH_OWNER_FLOPPY));

    ok &= m27_check(
        "Owner FLOPPY",
        flash_owner_get() == FLASH_OWNER_FLOPPY);

    ok &= m27_check(
        "Duplicate acquire rejection",
        !flash_owner_try_acquire(FLASH_OWNER_FLOPPY));

    ok &= m27_check(
        "RAW acquire rejection",
        !flash_owner_try_acquire(FLASH_OWNER_RAW));

    ok &= m27_check(
        "Wrong owner release rejection",
        !flash_owner_release(FLASH_OWNER_RAW));

    ok &= m27_check(
        "Owner retained",
        flash_owner_get() == FLASH_OWNER_FLOPPY);

    ok &= m27_check(
        "Release FLOPPY",
        flash_owner_release(FLASH_OWNER_FLOPPY));

    ok &= m27_check(
        "Owner NONE",
        flash_owner_get() == FLASH_OWNER_NONE);

    ok &= m27_check(
        "Duplicate release rejection",
        !flash_owner_release(FLASH_OWNER_FLOPPY));

    return m27_group_result(ok);
}

// ============================================================
// B: Basic RAW ownership.
// ============================================================

static bool m27_test_b(void) {
    bool ok = true;

    printf("B: Basic RAW ownership\n");

    ok &= m27_check(
        "Acquire RAW",
        m27_raw_acquire());

    ok &= m27_check(
        "Owner RAW",
        flash_owner_get() == FLASH_OWNER_RAW);

    ok &= m27_check(
        "Duplicate acquire rejection",
        !flash_owner_try_acquire(FLASH_OWNER_RAW));

    ok &= m27_check(
        "FLOPPY acquire rejection",
        !flash_owner_try_acquire(FLASH_OWNER_FLOPPY));

    ok &= m27_check(
        "Wrong owner release rejection",
        !flash_owner_release(FLASH_OWNER_FLOPPY));

    ok &= m27_check(
        "Owner retained",
        flash_owner_get() == FLASH_OWNER_RAW);

    ok &= m27_check(
        "Release RAW",
        m27_raw_release());

    ok &= m27_check(
        "Acquire NONE rejection",
        !flash_owner_try_acquire(FLASH_OWNER_NONE));

    ok &= m27_check(
        "Release NONE rejection",
        !flash_owner_release(FLASH_OWNER_NONE));

    ok &= m27_check(
        "All idle",
        m27_all_idle());

    return m27_group_result(ok);
}

// ============================================================
// C: Real floppy READ ownership.
// ============================================================

static bool m27_test_c(void) {
    bool ok = true;

    printf("C: Real floppy READ ownership\n");

    memset(m27_reference, 0xA5, sizeof(m27_reference));

    if (!m27_check(
            "Issue READ",
            pt_issue_floppy_read(
                M27_DRIVE,
                M27_LBA,
                m27_reference))) {

        return m27_group_result(false);
    }

    ok &= m27_check(
        "Owner FLOPPY",
        flash_owner_get() == FLASH_OWNER_FLOPPY);

    ok &= m27_check(
        "Floppy busy",
        !pt_floppy_issue_ready());

    ok &= m27_check(
        "RAW acquire rejection",
        !m27_raw_acquire());

    //
    // Test ownership primitive independently
    // of the service idle check.
    //

    ok &= m27_check(
        "Direct RAW acquire rejection",
        !flash_owner_try_acquire(FLASH_OWNER_RAW));

    if (!ok)
        return m27_group_result(false);

    //
    // Start actual lower-layer READ.
    //

    m27_poll();

    ok &= m27_check(
        "Owner FLOPPY during execution",
        flash_owner_get() == FLASH_OWNER_FLOPPY);

    ok &= m27_check(
        "RAW acquire rejection during execution",
        !m27_raw_acquire());

    if (!ok)
        return m27_group_result(false);

    if (!m27_check(
            "READ completion",
            m27_wait_floppy())) {

        return m27_group_result(false);
    }

    ok &= m27_check(
        "Owner NONE after completion",
        flash_owner_get() == FLASH_OWNER_NONE);

    ok &= m27_check(
        "All idle",
        m27_all_idle());

    return m27_group_result(ok);
}

// ============================================================
// D: Direct floppy API rejection during RAW ownership.
// ============================================================

static bool m27_test_d(void) {
    bool ok = true;

    printf("D: Direct floppy API rejection\n");

    if (!m27_check(
            "Acquire RAW",
            m27_raw_acquire())) {

        return m27_group_result(false);
    }

    memset(m27_sector, 0x5A, sizeof(m27_sector));

    //
    // READ must be rejected.
    //

    if (!m27_check(
            "READ rejected",
            !pt_issue_floppy_read(
                M27_DRIVE,
                M27_LBA,
                m27_sector))) {

        return m27_group_result(false);
    }

    //
    // WRITE must be rejected.
    //
    // SAFETY:
    // If unexpectedly accepted, stop immediately.
    // Never poll the floppy or flash layer.
    //

    if (!m27_check(
            "WRITE rejected",
            !pt_issue_floppy_write(
                M27_DRIVE,
                M27_LBA,
                m27_sector))) {

        return m27_group_result(false);
    }

    ok &= m27_check(
        "Floppy idle",
        pt_floppy_issue_ready());

    ok &= m27_check(
        "Lower flash idle",
        pt_issue_ready());

    ok &= m27_check(
        "Owner RAW retained",
        flash_owner_get() == FLASH_OWNER_RAW);

    bool buffer_ok = true;

    for (unsigned int i = 0;
         i < sizeof(m27_sector);
         ++i) {

        if (m27_sector[i] != 0x5Au) {
            buffer_ok = false;
            break;
        }
    }

    ok &= m27_check(
        "Buffer retention",
        buffer_ok);

    if (!ok)
        return m27_group_result(false);

    ok &= m27_check(
        "Release RAW",
        m27_raw_release());

    ok &= m27_check(
        "All idle",
        m27_all_idle());

    return m27_group_result(ok);
}

// ============================================================
// E: Shared floppy service rejection.
// ============================================================

//
// Emulate a Core1 floppy request.
//
// IMPORTANT:
// Poll flp_service only.
// Do not poll pt_qmi_floppy or pt_qmi_flash.
//
// Even if the ownership guard is defective,
// no physical WRITE operation may be executed.
//

static bool m27_rejected_shared_request(uint8_t command) {
    bool ok = true;

    if (!m27_check(
            "Initial service idle",
            flp_service_is_idle())) {

        return false;
    }

    //
    // Prepare DMA retention pattern.
    //

    for (unsigned int i = 0;
         i < M27_FLOPPY_SIZE;
         ++i) {

        m27_dma_before[i] =
            (uint8_t)(i ^ 0xA5u);
    }

    memcpy(
        &mem[M27_DMA_ADDRESS],
        m27_dma_before,
        M27_FLOPPY_SIZE);

    //
    // Publish a valid floppy request.
    //

    IO_VOLATILE(FLP_COMMAND) = command;
    IO_VOLATILE(FLP_DRIVE_NO) = M27_DRIVE;
    IO_VOLATILE(FLP_HEAD_NO) = 0u;
    IO_VOLATILE(FLP_TRACK_NO) = 0u;
    IO_VOLATILE(FLP_SECTOR_NO) = 1u;

    IO_VOLATILE(FLP_BUFFER_L) =
        (uint8_t)(M27_DMA_ADDRESS & 0xFFu);

    IO_VOLATILE(FLP_BUFFER_H) =
        (uint8_t)(M27_DMA_ADDRESS >> 8);

    __dmb();

    IO_VOLATILE(FLP_TRIGGER) = 1u;

    //
    // Wait for RESULT.
    //

    uint32_t start = time_us_32();

    while (IO_VOLATILE(FLP_RESULT) == 0u) {

        //
        // SAFETY:
        // Poll shared service only.
        //

        flp_service_poll();

        //
        // Unexpected lower-layer request:
        // Stop without executing it.
        //

        if (!pt_floppy_issue_ready() ||
            !pt_issue_ready()) {

            m27_check(
                "No lower-layer request",
                false);

            return false;
        }

        if (m27_timeout(start)) {

            m27_check("RESULT timeout", false);

            return false;
        }

        m27_usb_poll();
    }

    __dmb();

    ok &= m27_check(
        "ACK",
        IO_VOLATILE(FLP_ACK) == 1u);

    ok &= m27_check(
        "TRIGGER retained",
        IO_VOLATILE(FLP_TRIGGER) == 1u);

    printf("   ERROR=%u\n",
           (unsigned int)IO_VOLATILE(FLP_ERROR));

    ok &= m27_check(
        "BUSY error",
        IO_VOLATILE(FLP_ERROR) == FLP_ERR_BUSY);

    ok &= m27_check(
        "DMA retention",
        memcmp(
            &mem[M27_DMA_ADDRESS],
            m27_dma_before,
            M27_FLOPPY_SIZE) == 0);

    ok &= m27_check(
        "No lower-layer request",
        pt_floppy_issue_ready() &&
            pt_issue_ready());

    ok &= m27_check(
        "Owner RAW retained",
        flash_owner_get() == FLASH_OWNER_RAW);

    if (!ok)
        return false;

    //
    // Emulate Core1 consuming RESULT.
    //

    __dmb();

    IO_VOLATILE(FLP_RESULT) = 0u;

    //
    // Wait for normal handshake retirement.
    //

    start = time_us_32();

    while (IO_VOLATILE(FLP_TRIGGER) != 0u) {

        flp_service_poll();

        if (!pt_floppy_issue_ready() ||
            !pt_issue_ready()) {

            m27_check(
                "Unexpected lower-layer request",
                false);

            return false;
        }

        if (m27_timeout(start)) {

            m27_check("RELEASE timeout", false);

            return false;
        }

        m27_usb_poll();
    }

    __dmb();

    ok &= m27_check(
        "ACK cleared",
        IO_VOLATILE(FLP_ACK) == 0u);

    ok &= m27_check(
        "RESULT cleared",
        IO_VOLATILE(FLP_RESULT) == 0u);

    ok &= m27_check(
        "Service idle",
        flp_service_is_idle());

    ok &= m27_check(
        "Owner RAW retained after RELEASE",
        flash_owner_get() == FLASH_OWNER_RAW);

    return ok;
}

static bool m27_test_e(void) {
    bool ok = true;

    printf("E: Shared floppy service rejection\n");

    if (!m27_check(
            "Acquire RAW",
            m27_raw_acquire())) {

        return m27_group_result(false);
    }

    printf("   E-1: Shared READ request\n");

    if (!m27_rejected_shared_request(FLP_CMD_READ))
        return m27_group_result(false);

    printf("   E-2: Shared WRITE request\n");

    if (!m27_rejected_shared_request(FLP_CMD_WRITE))
        return m27_group_result(false);

    ok &= m27_check(
        "Release RAW",
        m27_raw_release());

    ok &= m27_check(
        "All idle",
        m27_all_idle());

    return m27_group_result(ok);
}

// ============================================================
// F: RAW lower-layer READ.
// ============================================================

static bool m27_test_f(void) {
    bool ok = true;

    printf("F: RAW lower-layer READ\n");

    if (!m27_check(
            "Acquire RAW",
            m27_raw_acquire())) {

        return m27_group_result(false);
    }

    memset(m27_raw, 0xCC, sizeof(m27_raw));

    printf("   Address=%08" PRIX32 "\n",
           (uint32_t)M27_RAW_ADDRESS);

    printf("   Length=%u\n",
           (unsigned int)sizeof(m27_raw));

    if (!m27_check(
            "Issue lower READ",
            pt_issue_read(
                M27_RAW_ADDRESS,
                m27_raw,
                sizeof(m27_raw)))) {

        return m27_group_result(false);
    }

    ok &= m27_check(
        "Lower flash busy",
        !pt_issue_ready());

    ok &= m27_check(
        "Owner RAW",
        flash_owner_get() == FLASH_OWNER_RAW);

    //
    // Release must be rejected while flash is busy.
    //

    ok &= m27_check(
        "Release while busy rejected",
        !m27_raw_release());

    ok &= m27_check(
        "Owner RAW retained",
        flash_owner_get() == FLASH_OWNER_RAW);

    if (!ok)
        return m27_group_result(false);

    uint32_t start = time_us_32();

    if (!m27_check(
            "Lower READ completion",
            m27_wait_flash())) {

        return m27_group_result(false);
    }

    printf("   READ elapsed=%" PRIu32 " us\n",
           (uint32_t)(time_us_32() - start));

    ok &= m27_check(
        "Owner RAW retained after READ",
        flash_owner_get() == FLASH_OWNER_RAW);

    //
    // Compare RAW data with reference floppy READ.
    //

    ok &= m27_check(
        "RAW/floppy data comparison",
        memcmp(
            m27_raw,
            m27_reference,
            M27_FLOPPY_SIZE) == 0);

    ok &= m27_check(
        "Lower flash idle",
        pt_issue_ready());

    if (!ok)
        return m27_group_result(false);

    ok &= m27_check(
        "Release RAW",
        m27_raw_release());

    ok &= m27_check(
        "All idle",
        m27_all_idle());

    return m27_group_result(ok);
}

// ============================================================
// G: Floppy recovery after RAW release.
// ============================================================

static bool m27_test_g(void) {
    bool ok = true;

    printf("G: Floppy recovery\n");

    memset(m27_sector, 0xCC, sizeof(m27_sector));

    if (!m27_check(
            "Issue floppy READ",
            pt_issue_floppy_read(
                M27_DRIVE,
                M27_LBA,
                m27_sector))) {

        return m27_group_result(false);
    }

    ok &= m27_check(
        "Owner FLOPPY",
        flash_owner_get() == FLASH_OWNER_FLOPPY);

    if (!ok)
        return m27_group_result(false);

    if (!m27_check(
            "READ completion",
            m27_wait_floppy())) {

        return m27_group_result(false);
    }

    ok &= m27_check(
        "Data comparison",
        memcmp(
            m27_sector,
            m27_reference,
            M27_FLOPPY_SIZE) == 0);

    ok &= m27_check(
        "All idle",
        m27_all_idle());

    return m27_group_result(ok);
}

// ============================================================
// H: Repeated ownership acquisition and release.
// ============================================================

static bool m27_test_h(void) {
    bool ok = true;

    unsigned int completed = 0;

    printf("H: Repeated ownership test\n");

    uint32_t start = time_us_32();

    for (unsigned int i = 0;
         i < M27_REPEAT_COUNT;
         ++i) {

        //
        // NONE -> FLOPPY -> NONE
        //

        if (!flash_owner_try_acquire(
                FLASH_OWNER_FLOPPY) ||

            flash_owner_get() != FLASH_OWNER_FLOPPY ||

            flash_owner_try_acquire(
                FLASH_OWNER_RAW) ||

            !flash_owner_release(
                FLASH_OWNER_FLOPPY) ||

            flash_owner_get() != FLASH_OWNER_NONE) {

            ok = false;
            break;
        }

        //
        // NONE -> RAW -> NONE
        //

        if (!m27_raw_acquire() ||

            flash_owner_get() != FLASH_OWNER_RAW ||

            flash_owner_try_acquire(
                FLASH_OWNER_FLOPPY) ||

            !m27_raw_release() ||

            !m27_all_idle()) {

            ok = false;
            break;
        }

        ++completed;

        m27_usb_poll();
    }

    printf("   Repeat=%u/%u\n",
           completed,
           M27_REPEAT_COUNT);

    printf("   Elapsed=%" PRIu32 " us\n",
           (uint32_t)(time_us_32() - start));

    ok &= m27_check(
        "Repeated ownership",
        completed == M27_REPEAT_COUNT);

    ok &= m27_check(
        "All idle",
        m27_all_idle());

    return m27_group_result(ok);
}

// ============================================================
// MODE 27 main.
// ============================================================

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

    cdc_wait_connected();

    printf("\n------ rp2350 start ------\n");
    printf("CP/M Step 7-5-2: Flash ownership test\n");
    printf("Test mode: 27\n\n");

    //
    // Initialize PIO, memory and shared registers.
    //

    z80_pio_init();
    z80_mem_init();
    io_shared_init();

    atomic_store_explicit(
        &z80_reset_request,
        false,
        memory_order_relaxed);

    atomic_store_explicit(
        &z80_restart_request,
        false,
        memory_order_relaxed);

    //
    // Initialize test counters.
    //

    m27_checks = 0;
    m27_errors = 0;

    //
    // Initialization checks.
    //

    bool ok = true;

    atomic_int atomic_probe = 0;

    ok &= m27_check(
        "Atomic lock-free",
        atomic_is_lock_free(&atomic_probe));

    ok &= m27_check(
        "Initial owner NONE",
        flash_owner_get() == FLASH_OWNER_NONE);

    if (ok) {

        qmi_init();

        ok = m27_check(
            "Floppy service initialization",
            flp_service_init());
    }

    if (ok) {

        ok &= m27_check(
            "Floppy geometry",
            sector_size[0] == M27_FLOPPY_SIZE &&
                sector_size[1] == M27_FLOPPY_SIZE &&
                drive_size[0] ==
                    (DRIVE_A_SIZE - DISK_METADATA_SIZE) / M27_FLOPPY_SIZE &&
                drive_size[1] ==
                    (DRIVE_B_SIZE - DISK_METADATA_SIZE) / M27_FLOPPY_SIZE);
        ok &= m27_check(
            "Initial service idle",
            m27_all_idle());
    }

    printf("\n");

    //
    // Do not launch Core1.
    // Stop on the first failed test group.
    //

    if (ok)
        ok = m27_test_a();
    if (ok)
        ok = m27_test_b();
    if (ok)
        ok = m27_test_c();
    if (ok)
        ok = m27_test_d();
    if (ok)
        ok = m27_test_e();
    if (ok)
        ok = m27_test_f();
    if (ok)
        ok = m27_test_g();
    if (ok)
        ok = m27_test_h();

    if (ok) {

        ok = m27_check(
            "Final service idle",
            m27_all_idle());
    }

    //
    // Final report.
    //

    printf("\n");
    printf("Checks=%u errors=%u\n",
           m27_checks,
           m27_errors);

    printf("Step 7-5-2: %s\n",
           ok ? "ALL PASS" : "FAIL");

    //
    // SAFETY:
    //
    // Do not poll any flash/floppy service here.
    //
    // A failed test may have left an unexpected
    // WRITE request pending.
    //
    // Keep USB alive for the final report.
    // Recovery requires hardware reset.
    //

    while (true) {

        m27_usb_poll();
    }

    return 0;
}

#endif // MODE 27

//
// MODE 28:
// CP/M Step 7-5-3-2: RAW Flash service READ test.
//
// Core0 only.
// Keep Z80 in RESET.
// No destructive Flash operation.
//

#if Z80_TEST_8_3_MODE == 28

#define M28_TIMEOUT_US 1000000u
#define M28_REPEAT_COUNT 100u
#define M28_SENTINEL 0xA5u

static uint8_t m28_reference[RAW_BLOCK_SIZE];
static uint8_t m28_sector[128u];

static unsigned int m28_checks;
static unsigned int m28_errors;

//
// Common check.
//
static bool m28_check(const char *label, bool ok) {
    ++m28_checks;

    if (!ok)
        ++m28_errors;

    printf("   %s: %s\n",
           label,
           ok ? "PASS" : "FAIL");

    return ok;
}

static void m28_usb_poll(void) {
    tud_task();
    tight_loop_contents();
}

static void m28_poll(void) {
    tud_task();

    cdc_send_poll();
    cdc_receive_poll();

    pt_qmi_flash_poll();
    pt_qmi_floppy_poll();

    flp_service_poll();
    raw_service_poll();

    tight_loop_contents();
}

static bool m28_timeout(uint32_t start) {
    return (uint32_t)(time_us_32() - start) >= M28_TIMEOUT_US;
}

//
// Completely idle state.
//
static bool m28_all_idle(void) {
    return raw_service_is_idle() &&
           !raw_service_has_session() &&
           flash_owner_get() == FLASH_OWNER_NONE &&
           pt_issue_ready() &&
           pt_floppy_issue_ready() &&
           flp_service_is_idle();
}

//
// RAW session idle.
//
static bool m28_session_idle(void) {
    return raw_service_is_idle() &&
           raw_service_has_session() &&
           flash_owner_get() == FLASH_OWNER_RAW &&
           pt_issue_ready() &&
           pt_floppy_issue_ready() &&
           flp_service_is_idle();
}

//
// Request / response handshake.
//
// Emulate Core1 on Core0.
//
// allow_flash:
//   true  : valid READ may issue lower operation.
//   false : no lower operation is permitted.
//
// When false, do not poll lower Flash at all.
//
static bool m28_request(
    uint32_t command,
    uint32_t drive,
    uint32_t offset,
    uint32_t length,
    uint32_t expected_error,
    bool allow_flash) {
    if (!raw_service_is_idle())
        return false;

    raw_shared.command = command;
    raw_shared.drive = drive;
    raw_shared.offset = offset;
    raw_shared.length = length;

    raw_flag_store(&raw_shared.trigger, 1u);

    uint32_t start = time_us_32();

    //
    // Wait ACK and RESULT.
    //
    while (raw_flag_load(&raw_shared.result) == 0u) {

        if (m28_timeout(start))
            return false;

        if (allow_flash) {

            m28_poll();

        } else {

            //
            // Safety guard:
            // Never execute an unexpected lower request.
            //
            raw_service_poll();

            if (!pt_issue_ready())
                return false;

            m28_usb_poll();
        }
    }

    if (raw_flag_load(&raw_shared.ack) != 1u ||
        raw_flag_load(&raw_shared.trigger) != 1u)
        return false;

    uint32_t error = raw_shared.error;
    uint32_t detail = raw_shared.detail;

    raw_flag_store(&raw_shared.result, 0u);

    //
    // Wait handshake release.
    //
    while (raw_flag_load(&raw_shared.trigger) != 0u) {

        if (m28_timeout(start))
            return false;

        raw_service_poll();

        if (!pt_issue_ready())
            return false;

        m28_usb_poll();
    }

    if (raw_flag_load(&raw_shared.ack) != 0u ||
        raw_flag_load(&raw_shared.result) != 0u ||
        !raw_service_is_idle())
        return false;

    if (error != expected_error || detail != 0u) {

        printf("   Expected error=%lu"
               " actual=%lu detail=%lu\n",
               (unsigned long)expected_error,
               (unsigned long)error,
               (unsigned long)detail);

        return false;
    }

    return true;
}

//
// Reference READ.
//
// Obtain RAW ownership directly for reference acquisition.
// Do not access lower Flash without ownership.
//
static bool m28_reference_read(
    uint32_t address,
    uint32_t length) {
    if (!m28_all_idle())
        return false;

    if (!flash_owner_try_acquire(FLASH_OWNER_RAW))
        return false;

    if (!pt_issue_read(
            address,
            m28_reference,
            length)) {

        if (pt_issue_ready())
            flash_owner_release(FLASH_OWNER_RAW);

        return false;
    }

    uint32_t start = time_us_32();

    while (!pt_is_done() ||
           !pt_issue_ready()) {

        if (m28_timeout(start))
            return false;

        m28_poll();
    }

    int error = pt_error_code();

    if (!flash_owner_release(FLASH_OWNER_RAW))
        return false;

    return error == 0 && m28_all_idle();
}

//
// Request helpers.
//
static bool m28_acquire(uint32_t drive) {
    return m28_request(
        RAW_CMD_ACQUIRE,
        drive, 0u, 0u,
        RAW_ERR_OK, false);
}

static bool m28_release(void) {
    return m28_request(
        RAW_CMD_RELEASE,
        0u, 0u, 0u,
        RAW_ERR_OK, false);
}

//
// Memory retention sentinels.
//
static void m28_prepare_memory(void) {
    for (uint32_t i = 0; i < 65536u; ++i) {

        mem[i] = (uint8_t)(i ^ (i >> 8) ^ 0xA5u);
    }
}

static bool m28_memory_retained(void) {
    for (uint32_t i = 0; i < 65536u; ++i) {

        uint8_t expected = (uint8_t)(i ^ (i >> 8) ^ 0xA5u);

        if (mem[i] != expected)
            return false;
    }

    return true;
}

//
// Check READ buffer tail.
//
static bool m28_tail_retained(uint32_t length) {
    for (uint32_t i = length;
         i < RAW_BLOCK_SIZE;
         ++i) {

        if (raw_buffer[i] != M28_SENTINEL)
            return false;
    }

    return true;
}

//
// A: Initial state.
//
static bool m28_test_a(void) {
    printf("A: Initial state\n");

    return m28_check(
        "All idle",
        m28_all_idle());
}

//
// B: ACQUIRE / duplicate ACQUIRE.
//
static bool m28_test_b(void) {
    printf("B: ACQUIRE / duplicate ACQUIRE\n");

    if (!m28_check(
            "Acquire Drive A",
            m28_acquire(0u)))
        return false;

    if (!m28_check(
            "RAW session idle",
            m28_session_idle()))
        return false;

    if (!m28_check(
            "Duplicate ACQUIRE rejected",
            m28_request(
                RAW_CMD_ACQUIRE,
                1u, 0u, 0u,
                RAW_ERR_BUSY, false)))
        return false;

    if (!m28_check(
            "Session retained",
            m28_session_idle()))
        return false;

    return m28_check(
        "Release",
        m28_release() && m28_all_idle());
}

//
// C: READ data comparison.
//
// Full and partial READ.
//
static bool m28_read_case(
    uint32_t drive,
    uint32_t offset,
    uint32_t length) {
    uint32_t base =
        drive == 0u
            ? FLASH_SIZE - DRIVE_A_SIZE - DRIVE_B_SIZE
            : FLASH_SIZE - DRIVE_B_SIZE;

    printf("   Drive=%c offset=%08lX length=%lu\n",
           drive == 0u ? 'A' : 'B',
           (unsigned long)offset,
           (unsigned long)length);

    if (!m28_check(
            "Reference READ",
            m28_reference_read(
                base + offset,
                RAW_BLOCK_SIZE)))
        return false;

    if (!m28_check(
            "ACQUIRE",
            m28_acquire(drive)))
        return false;

    memset(raw_buffer,
           M28_SENTINEL,
           RAW_BLOCK_SIZE);

    uint32_t start = time_us_32();

    bool ok = m28_request(
        RAW_CMD_READ,
        drive, offset, length,
        RAW_ERR_OK, true);

    uint32_t elapsed =
        (uint32_t)(time_us_32() - start);

    if (!m28_check("READ handshake", ok))
        return false;

    printf("   READ elapsed=%lu us\n",
           (unsigned long)elapsed);

    if (!m28_check(
            "Data comparison",
            memcmp(raw_buffer,
                   m28_reference,
                   length) == 0))
        return false;

    if (!m28_check(
            "Buffer tail retention",
            m28_tail_retained(length)))
        return false;

    if (!m28_check(
            "Session retained",
            m28_session_idle()))
        return false;
    //
    // Backup dump of Drive B last physical block.
    //
    if (drive == 1u &&
        offset == DRIVE_B_SIZE - RAW_BLOCK_SIZE &&
        length == RAW_BLOCK_SIZE) {

        printf("\n");
        printf("----- DRIVE B BACKUP BEGIN -----\n");

        for (uint32_t i = 0;
             i < RAW_BLOCK_SIZE;
             i += 16u) {

            printf("%08lX:",
                   (unsigned long)(base + offset + i));

            for (uint32_t j = 0; j < 16u; ++j) {

                printf(" %02X",
                       (unsigned int)raw_buffer[i + j]);
            }

            printf("\n");
        }

        printf("CRC32=%08lX\n",
               (unsigned long)crc32_compute(
                   raw_buffer,
                   RAW_BLOCK_SIZE));

        printf("----- DRIVE B BACKUP END -----\n\n");
    }

    return m28_check(
        "RELEASE",
        m28_release() && m28_all_idle());
}

static bool m28_test_c(void) {
    printf("C: Full / partial READ\n");

    return m28_read_case(0u, 0u, 4096u) &&
           m28_read_case(0u, 0u, 2304u) &&
           m28_read_case(0u, 0u, 128u) &&
           m28_read_case(0u, 0u, 257u) &&
           m28_read_case(0u, 0u, 1u);
}

//
// D: Partition boundary READ.
//
static bool m28_test_d(void) {
    printf("D: Partition boundaries\n");

    return m28_read_case(
               0u,
               DRIVE_A_SIZE - RAW_BLOCK_SIZE,
               RAW_BLOCK_SIZE) &&

           m28_read_case(
               1u, 0u, RAW_BLOCK_SIZE) &&

           m28_read_case(
               1u,
               DRIVE_B_SIZE - RAW_BLOCK_SIZE,
               RAW_BLOCK_SIZE);
}

//
// E: Invalid requests.
//
static bool m28_test_e(void) {
    printf("E: Invalid requests\n");

    if (!m28_check(
            "Invalid ACQUIRE drive",
            m28_request(
                RAW_CMD_ACQUIRE,
                NUM_DRIVE, 0u, 0u,
                RAW_ERR_DRIVE, false)))
        return false;

    if (!m28_check(
            "READ without owner",
            m28_request(
                RAW_CMD_READ,
                0u, 0u, 4096u,
                RAW_ERR_OWNER, false)))
        return false;

    if (!m28_check(
            "RELEASE without owner",
            m28_request(
                RAW_CMD_RELEASE,
                0u, 0u, 0u,
                RAW_ERR_OWNER, false)))
        return false;

    if (!m28_check(
            "ACQUIRE",
            m28_acquire(0u)))
        return false;

    memset(raw_buffer,
           M28_SENTINEL,
           RAW_BLOCK_SIZE);

    const struct {
        const char *label;
        uint32_t command;
        uint32_t drive;
        uint32_t offset;
        uint32_t length;
        uint32_t error;
    } cases[] = {

        {"Invalid command",
         0xFFFFFFFFu, 0u, 0u, 0u,
         RAW_ERR_COMMAND},
        {"Invalid drive",
         RAW_CMD_READ, NUM_DRIVE, 0u, 4096u,
         RAW_ERR_DRIVE},
        {"Wrong session drive",
         RAW_CMD_READ, 1u, 0u, 4096u,
         RAW_ERR_DRIVE},
        {"Unaligned OFFSET",
         RAW_CMD_READ, 0u, 1u, 4096u,
         RAW_ERR_ALIGNMENT},
        {"Zero LENGTH",
         RAW_CMD_READ, 0u, 0u, 0u,
         RAW_ERR_LENGTH},
        {"Excessive LENGTH",
         RAW_CMD_READ, 0u, 0u, 4097u,
         RAW_ERR_LENGTH},
        {"Outside partition",
         RAW_CMD_READ, 0u,
         DRIVE_A_SIZE, 4096u,
         RAW_ERR_RANGE},
        {"Overflow OFFSET",
         RAW_CMD_READ, 0u,
         0xFFFFF000u, 4096u,
         RAW_ERR_RANGE},
        {"WRITE disabled",
         RAW_CMD_WRITE, 0u, 0u, 4096u,
         RAW_ERR_COMMAND}};

    for (unsigned int i = 0;
         i < sizeof(cases) / sizeof(cases[0]);
         ++i) {

        if (!m28_check(
                cases[i].label,
                m28_request(
                    cases[i].command,
                    cases[i].drive,
                    cases[i].offset,
                    cases[i].length,
                    cases[i].error,
                    false)))
            return false;

        if (!m28_check(
                "Session / buffer retained",
                m28_session_idle() &&
                    m28_tail_retained(0u)))
            return false;
    }

    return m28_check(
        "RELEASE",
        m28_release() && m28_all_idle());
}

//
// F: FLOPPY exclusion.
//
static bool m28_test_f(void) {
    printf("F: FLOPPY exclusion\n");

    if (!m28_check(
            "Acquire FLOPPY owner",
            flash_owner_try_acquire(
                FLASH_OWNER_FLOPPY)))
        return false;

    if (!m28_check(
            "RAW ACQUIRE rejected",
            m28_request(
                RAW_CMD_ACQUIRE,
                0u, 0u, 0u,
                RAW_ERR_BUSY, false)))
        return false;

    if (!m28_check(
            "FLOPPY owner retained",
            flash_owner_get() ==
                    FLASH_OWNER_FLOPPY &&
                !raw_service_has_session()))
        return false;

    if (!m28_check(
            "Release FLOPPY owner",
            flash_owner_release(
                FLASH_OWNER_FLOPPY)))
        return false;

    if (!m28_check(
            "ACQUIRE RAW",
            m28_acquire(0u)))
        return false;

    if (!m28_check(
            "Floppy READ rejected",
            !pt_issue_floppy_read(
                0, 0u, m28_sector)))
        return false;

    //
    // Never poll after unexpected WRITE acceptance.
    //
    if (!m28_check(
            "Floppy WRITE rejected",
            !pt_issue_floppy_write(
                0, 0u, m28_sector)))
        return false;

    if (!m28_check(
            "RAW session retained",
            m28_session_idle()))
        return false;

    return m28_check(
        "RELEASE",
        m28_release() && m28_all_idle());
}

//
// G: Repeated handshake.
//
static bool m28_test_g(void) {
    printf("G: Repeated ACQUIRE / RELEASE\n");

    uint32_t start = time_us_32();

    for (uint32_t i = 0;
         i < M28_REPEAT_COUNT;
         ++i) {

        uint32_t drive = i & 1u;

        if (!m28_acquire(drive) ||
            !m28_session_idle() ||
            !m28_release() ||
            !m28_all_idle()) {

            printf("   Failed at cycle %lu\n",
                   (unsigned long)i);

            return m28_check(
                "Repeated handshake", false);
        }
    }

    printf("   Cycles=%lu elapsed=%lu us\n",
           (unsigned long)M28_REPEAT_COUNT,
           (unsigned long)(time_us_32() - start));

    return m28_check(
        "Repeated handshake", true);
}

//
// H: Memory retention.
//
static bool m28_test_h(void) {
    printf("H: Memory retention\n");

    return m28_check(
        "64 KiB main memory",
        m28_memory_retained());
}

//
// MODE 28 entry.
//
int z80_test_main(void) {
    z80_gpio_init();

    stdio_init_all();
    cdc_wait_connected();

    printf("\n------ rp2350 start ------\n");
    printf("CP/M Step 7-5-3-2: RAW Flash service test\n");
    printf("Test mode: 28\n");

    z80_pio_init();
    z80_mem_init();
    io_shared_init();

    atomic_store(&z80_reset_request, false);
    atomic_store(&z80_restart_request, false);

    qmi_init();

    bool ok = m28_check(
        "Floppy service initialization",
        flp_service_init());

    if (ok) {

        ok = m28_check(
            "RAW service initialization",
            raw_service_init());
    }

    if (ok) {

        m28_prepare_memory();

        ok = m28_test_a() &&
             m28_test_b() &&
             m28_test_c() &&
             m28_test_d() &&
             m28_test_e() &&
             m28_test_f() &&
             m28_test_g() &&
             m28_test_h();
    }

    if (ok) {

        ok = m28_check(
            "Final all idle",
            m28_all_idle());
    }

    printf("\nChecks=%u errors=%u\n",
           m28_checks,
           m28_errors);

    printf("MODE 28: %s\n",
           ok && m28_errors == 0u
               ? "ALL PASS"
               : "FAIL");

    //
    // Safety:
    // USB polling only after tests.
    // Never execute an unexpected pending request.
    //
    while (true) {

        m28_usb_poll();
    }

    return 0;
}

#endif // MODE 28
//
// MODE 29:
// CP/M Step 7-5-3-3:
// RAW Flash WRITE / CRC32 Verify test.
//
// Core0 only.
// Keep Z80 in RESET.
//
// Destructive test is restricted to:
// Drive B, offset 0x3F000,
// physical address 0x3FF000.
//

#if Z80_TEST_8_3_MODE == 29

#define M29_TIMEOUT_US 30000000u

#define M29_DRIVE 1u
#define M29_OFFSET 0x0003F000u
#define M29_ADDRESS 0x003FF000u

#define M29_METADATA_SIZE 32u

#define M29_DATA_SIZE \
    (RAW_BLOCK_SIZE - M29_METADATA_SIZE)

//
// Test-only buffers.
//
// backup:
//   Original physical block.
//
// expected:
//   Expected block after each WRITE.
//
static uint8_t m29_backup[RAW_BLOCK_SIZE];
static uint8_t m29_expected[RAW_BLOCK_SIZE];

static unsigned int m29_checks;
static unsigned int m29_errors;

static bool m29_backup_valid;
static bool m29_write_attempted;

//
// Request status.
//
// Distinguish completed error responses from
// incomplete or invalid handshakes.
//
typedef struct {
    bool completed;
    uint32_t error;
    uint32_t detail;
    uint32_t elapsed;
} m29_result_t;

//
// Common check.
//
static bool m29_check(
    const char *label,
    bool ok) {
    ++m29_checks;

    if (!ok)
        ++m29_errors;

    printf("   %s: %s\n",
           label,
           ok ? "PASS" : "FAIL");

    return ok;
}

static void m29_usb_poll(void) {
    tud_task();
    tight_loop_contents();
}

static void m29_poll(void) {
    tud_task();

    cdc_send_poll();
    cdc_receive_poll();

    pt_qmi_flash_poll();
    pt_qmi_floppy_poll();

    flp_service_poll();
    raw_service_poll();

    tight_loop_contents();
}

static bool m29_timeout(uint32_t start) {
    return (uint32_t)(time_us_32() - start) >= M29_TIMEOUT_US;
}

//
// Idle with an active RAW session.
//
static bool m29_session_idle(void) {
    return raw_service_is_idle() &&
           raw_service_has_session() &&
           flash_owner_get() == FLASH_OWNER_RAW &&
           pt_issue_ready() &&
           pt_floppy_issue_ready() &&
           flp_service_is_idle();
}

//
// Completely idle.
//
static bool m29_all_idle(void) {
    return raw_service_is_idle() &&
           !raw_service_has_session() &&
           flash_owner_get() == FLASH_OWNER_NONE &&
           pt_issue_ready() &&
           pt_floppy_issue_ready() &&
           flp_service_is_idle();
}

//
// RAW request handshake.
//
// allow_flash == false:
//   No lower operation may be issued.
//
// Never force-clear flags on timeout.
//
static m29_result_t m29_request(
    uint32_t command,
    uint32_t drive,
    uint32_t offset,
    uint32_t length,
    bool allow_flash) {
    m29_result_t result = {0};

    if (!raw_service_is_idle())
        return result;

    raw_shared.command = command;
    raw_shared.drive = drive;
    raw_shared.offset = offset;
    raw_shared.length = length;

    uint32_t start = time_us_32();

    raw_flag_store(
        &raw_shared.trigger, 1u);

    //
    // Wait for completion.
    //
    while (raw_flag_load(
               &raw_shared.result) == 0u) {

        if (m29_timeout(start))
            return result;

        if (allow_flash) {

            m29_poll();

        } else {

            raw_service_poll();

            //
            // Stop before polling any
            // unexpected lower operation.
            //
            if (!pt_issue_ready())
                return result;

            m29_usb_poll();
        }
    }

    if (raw_flag_load(
            &raw_shared.ack) != 1u ||
        raw_flag_load(
            &raw_shared.trigger) != 1u)
        return result;

    result.error = raw_shared.error;
    result.detail = raw_shared.detail;

    raw_flag_store(
        &raw_shared.result, 0u);

    //
    // Wait until buffer ownership is returned.
    //
    while (raw_flag_load(
               &raw_shared.trigger) != 0u) {

        if (m29_timeout(start))
            return result;

        raw_service_poll();

        if (!pt_issue_ready())
            return result;

        m29_usb_poll();
    }

    if (!raw_service_is_idle() ||
        raw_flag_load(&raw_shared.ack) != 0u ||
        raw_flag_load(&raw_shared.result) != 0u)
        return result;

    result.elapsed =
        (uint32_t)(time_us_32() - start);

    result.completed = true;

    return result;
}

//
// Check request result.
//
static bool m29_result_ok(
    const char *label,
    m29_result_t result,
    uint32_t expected_error) {
    if (!result.completed) {

        printf("   Handshake incomplete\n");

        return m29_check(label, false);
    }

    printf("   error=%lu detail=%lu"
           " elapsed=%lu us\n",
           (unsigned long)result.error,
           (unsigned long)result.detail,
           (unsigned long)result.elapsed);

    return m29_check(
        label,
        result.error == expected_error &&
            result.detail == 0u);
}

//
// Acquire / release helpers.
//
static bool m29_acquire(uint32_t drive) {
    return m29_result_ok(
        "ACQUIRE",
        m29_request(
            RAW_CMD_ACQUIRE,
            drive, 0u, 0u, false),
        RAW_ERR_OK);
}

static bool m29_release(void) {
    return m29_result_ok(
        "RELEASE",
        m29_request(
            RAW_CMD_RELEASE,
            0u, 0u, 0u, false),
        RAW_ERR_OK);
}

//
// Read complete test block.
//
static bool m29_read_block(void) {
    return m29_result_ok(
        "Independent READ",
        m29_request(
            RAW_CMD_READ,
            M29_DRIVE,
            M29_OFFSET,
            RAW_BLOCK_SIZE,
            true),
        RAW_ERR_OK);
}

//
// Write test block.
//
// Only the approved physical block is used.
//
static bool m29_write_block(uint32_t length) {
    if (!m29_backup_valid ||
        !m29_session_idle())
        return false;

    if (length == 0u ||
        length > RAW_BLOCK_SIZE)
        return false;

    //
    // Mark before issuing the request.
    // An incomplete response may still have
    // modified the physical block.
    //
    m29_write_attempted = true;

    return m29_result_ok(
        "WRITE / internal Verify",
        m29_request(
            RAW_CMD_WRITE,
            M29_DRIVE,
            M29_OFFSET,
            length,
            true),
        RAW_ERR_OK);
}

//
// Memory retention sentinels.
//
static void m29_prepare_memory(void) {
    for (uint32_t i = 0;
         i < 65536u;
         ++i) {

        mem[i] = (uint8_t)(i ^ (i >> 8) ^ 0x5Au);
    }
}

static bool m29_memory_retained(void) {
    for (uint32_t i = 0;
         i < 65536u;
         ++i) {

        uint8_t expected = (uint8_t)(i ^ (i >> 8) ^ 0x5Au);

        if (mem[i] != expected)
            return false;
    }

    return true;
}

//
// Test A: CRC32 known-answer tests.
//
static bool m29_test_a(void) {
    static const char text[] = "123456789";

    printf("A: CRC32 known-answer test\n");

    uint32_t crc = crc32_compute(
        text, sizeof(text) - 1u);

    printf("   CRC32=%08lX\n",
           (unsigned long)crc);

    if (!m29_check(
            "Known answer CBF43926",
            crc == 0xCBF43926u))
        return false;

    if (!m29_check(
            "Empty data",
            crc32_compute(text, 0u) == 0u))
        return false;

    crc = crc32_init();

    crc = crc32_update(crc, text, 3u);
    crc = crc32_update(crc, text + 3u, 2u);
    crc = crc32_update(crc, text + 5u, 4u);

    crc = crc32_finish(crc);

    return m29_check(
        "Incremental calculation",
        crc == 0xCBF43926u);
}

//
// Test B: Initial state / backup.
//
static bool m29_test_b(void) {
    printf("B: Initial state / original backup\n");

    if (!m29_check(
            "All idle",
            m29_all_idle()))
        return false;

    if (!m29_check(
            "Physical test geometry",
            FLASH_SIZE == 0x00400000u &&
                DRIVE_B_SIZE == 0x00040000u &&
                FLASH_SIZE - DRIVE_B_SIZE +
                        M29_OFFSET ==
                    M29_ADDRESS))
        return false;

    if (!m29_acquire(M29_DRIVE))
        return false;

    if (!m29_read_block())
        return false;

    memcpy(m29_backup,
           raw_buffer,
           RAW_BLOCK_SIZE);

    //
    // Read again and verify the backup.
    //
    if (!m29_read_block())
        return false;

    if (!m29_check(
            "Backup comparison",
            memcmp(m29_backup,
                   raw_buffer,
                   RAW_BLOCK_SIZE) == 0))
        return false;

    memcpy(m29_expected,
           m29_backup,
           RAW_BLOCK_SIZE);

    m29_backup_valid = true;

    printf("   Original CRC32=%08lX\n",
           (unsigned long)crc32_compute(
               m29_backup,
               RAW_BLOCK_SIZE));

    printf("   Original metadata:");

    for (uint32_t i = M29_DATA_SIZE;
         i < RAW_BLOCK_SIZE;
         ++i) {

        printf(" %02X",
               (unsigned int)m29_backup[i]);
    }

    printf("\n");

    return m29_check(
        "Backup valid",
        m29_backup_valid &&
            m29_session_idle());
}

//
// Test C: Destructive test guard.
//
// Do not poll lower Flash during these tests.
//
static bool m29_test_c(void) {
    printf("C: Destructive test guard\n");

    if (!m29_result_ok(
            "Drive B first block rejected",
            m29_request(
                RAW_CMD_WRITE,
                1u, 0u,
                RAW_BLOCK_SIZE,
                false),
            RAW_ERR_RANGE))
        return false;

    if (!m29_result_ok(
            "Wrong session drive rejected",
            m29_request(
                RAW_CMD_WRITE,
                0u, M29_OFFSET,
                RAW_BLOCK_SIZE,
                false),
            RAW_ERR_DRIVE))
        return false;

    if (!m29_release())
        return false;

    if (!m29_acquire(0u))
        return false;

    if (!m29_result_ok(
            "Drive A last block rejected",
            m29_request(
                RAW_CMD_WRITE,
                0u,
                DRIVE_A_SIZE - RAW_BLOCK_SIZE,
                RAW_BLOCK_SIZE,
                false),
            RAW_ERR_RANGE))
        return false;

    if (!m29_release())
        return false;

    if (!m29_acquire(M29_DRIVE))
        return false;

    return m29_check(
        "RAW session idle",
        m29_session_idle());
}

//
// Generate a deterministic changed byte.
//
// XOR mask is always nonzero, ensuring
// that the target byte differs from its
// previous expected value.
//
static uint8_t m29_changed_byte(
    uint8_t previous,
    uint32_t index,
    uint8_t seed) {
    uint8_t mask = (uint8_t)((index * 29u) ^
                             (index >> 3) ^
                             seed);

    if (mask == 0u)
        mask = 0xA5u;

    return previous ^ mask;
}

//
// Full or partial WRITE test.
//
// Expected block is maintained independently
// of raw_buffer.
//
// After WRITE, perform another explicit READ
// and compare all 4096 bytes.
//
static bool m29_write_case(
    const char *label,
    uint32_t length,
    uint8_t seed) {
    printf("%s\n", label);

    printf("   LENGTH=%lu\n",
           (unsigned long)length);

    if (!m29_session_idle())
        return m29_check(
            "Session ready", false);

    //
    // Generate changed data.
    //
    uint32_t changed_length =
        length == RAW_BLOCK_SIZE
            ? M29_DATA_SIZE
            : length;

    for (uint32_t i = 0;
         i < changed_length;
         ++i) {

        m29_expected[i] =
            m29_changed_byte(
                m29_expected[i],
                i,
                seed);
    }

    //
    // Preserve the original metadata even
    // during the full-block WRITE test.
    //
    memcpy(
        &m29_expected[M29_DATA_SIZE],
        &m29_backup[M29_DATA_SIZE],
        M29_METADATA_SIZE);

    //
    // Fill unused buffer tail with a
    // deliberately incorrect pattern.
    //
    memset(raw_buffer,
           0xCC,
           RAW_BLOCK_SIZE);

    //
    // Only the requested LENGTH is supplied.
    //
    memcpy(raw_buffer,
           m29_expected,
           length);

    uint32_t expected_crc =
        crc32_compute(
            m29_expected,
            RAW_BLOCK_SIZE);

    printf("   Expected CRC32=%08lX\n",
           (unsigned long)expected_crc);

    if (!m29_write_block(length))
        return false;

    if (!m29_check(
            "Session retained",
            m29_session_idle()))
        return false;

    //
    // WRITE Verify has read back the block
    // into raw_buffer.
    //
    if (!m29_check(
            "Verify buffer comparison",
            memcmp(raw_buffer,
                   m29_expected,
                   RAW_BLOCK_SIZE) == 0))
        return false;

    //
    // Destroy the RAM copy before issuing
    // an independent physical READ.
    //
    memset(raw_buffer,
           0x5A,
           RAW_BLOCK_SIZE);

    if (!m29_read_block())
        return false;

    if (!m29_check(
            "Written data comparison",
            memcmp(raw_buffer,
                   m29_expected,
                   length) == 0))
        return false;

    if (!m29_check(
            "Unmodified tail retention",
            memcmp(
                &raw_buffer[length],
                &m29_expected[length],
                RAW_BLOCK_SIZE - length) == 0))
        return false;

    if (!m29_check(
            "Metadata retention",
            memcmp(
                &raw_buffer[M29_DATA_SIZE],
                &m29_backup[M29_DATA_SIZE],
                M29_METADATA_SIZE) == 0))
        return false;

    if (!m29_check(
            "Full block comparison",
            memcmp(raw_buffer,
                   m29_expected,
                   RAW_BLOCK_SIZE) == 0))
        return false;

    return m29_check(
        "Read-back CRC32",
        crc32_compute(
            raw_buffer,
            RAW_BLOCK_SIZE) == expected_crc);
}

//
// Test J: Restore original physical block.
//
// This function may also be called after a
// completed WRITE error, provided all
// services are safely idle.
//
static bool m29_restore(void) {
    printf("J: Restore original block\n");

    if (!m29_backup_valid ||
        !m29_session_idle()) {

        printf("   Restore not safe\n");

        return m29_check(
            "Restore precondition", false);
    }

    memcpy(raw_buffer,
           m29_backup,
           RAW_BLOCK_SIZE);

    if (!m29_write_block(RAW_BLOCK_SIZE))
        return false;

    if (!m29_read_block())
        return false;

    if (!m29_check(
            "Original block comparison",
            memcmp(raw_buffer,
                   m29_backup,
                   RAW_BLOCK_SIZE) == 0))
        return false;

    if (!m29_check(
            "Original CRC32 restored",
            crc32_compute(
                raw_buffer,
                RAW_BLOCK_SIZE) ==
                crc32_compute(
                    m29_backup,
                    RAW_BLOCK_SIZE)))
        return false;

    m29_write_attempted = false;

    return true;
}

//
// Test K: Final retention / release.
//
static bool m29_test_k(void) {
    printf("K: Final retention / release\n");

    if (!m29_check(
            "64 KiB main memory",
            m29_memory_retained()))
        return false;

    if (!m29_release())
        return false;

    return m29_check(
        "Final all idle",
        m29_all_idle());
}

//
// MODE29 entry.
//
int z80_test_main(void) {
    z80_gpio_init();

    stdio_init_all();
    cdc_wait_connected();

    printf("\n------ rp2350 start ------\n");
    printf("CP/M Step 7-5-3-3:"
           " RAW WRITE / CRC32 Verify test\n");

    printf("Test mode: 29\n");

    printf("Test address: %08lX\n",
           (unsigned long)M29_ADDRESS);

    z80_pio_init();
    z80_mem_init();
    io_shared_init();

    //
    // Same control flag initialization
    // as MODE26 / corrected MODE28.
    //
    atomic_store_explicit(
        &z80_reset_request,
        false,
        memory_order_relaxed);

    atomic_store_explicit(
        &z80_restart_request,
        false,
        memory_order_relaxed);

    qmi_init();

    bool ok = m29_check(
        "Floppy service initialization",
        flp_service_init());

    if (ok) {

        ok = m29_check(
            "RAW service initialization",
            raw_service_init());
    }

    if (ok) {

        m29_prepare_memory();

        ok = m29_test_a() &&
             m29_test_b() &&
             m29_test_c();
    }

    if (ok) {

        ok =
            m29_write_case(
                "D: Full block WRITE",
                4096u, 0x31u) &&

            m29_write_case(
                "E: Metadata retention WRITE",
                4064u, 0x62u) &&

            m29_write_case(
                "F: Partial WRITE 2304",
                2304u, 0x93u) &&

            m29_write_case(
                "G: Partial WRITE 257",
                257u, 0xC4u) &&

            m29_write_case(
                "H: Partial WRITE 128",
                128u, 0xF5u) &&

            m29_write_case(
                "I: Partial WRITE 1",
                1u, 0x17u);
    }

    //
    // Restore after successful tests or
    // completed WRITE errors.
    //
    // Never attempt recovery while a request
    // is incomplete or lower Flash is busy.
    //
    if (m29_write_attempted) {

        if (m29_session_idle() &&
            m29_backup_valid) {

            bool restored = m29_restore();

            ok = ok && restored;

        } else {

            printf("\nWARNING:"
                   " Automatic restore unsafe\n");

            ok = false;
        }
    }

    if (ok) {

        ok = m29_test_k();
    }

    printf("\nChecks=%u errors=%u\n",
           m29_checks,
           m29_errors);

    if (m29_write_attempted) {

        printf("WARNING:"
               " Original block restoration"
               " not confirmed\n");

    } else if (m29_backup_valid) {

        printf("Original block:"
               " restoration not required"
               " or confirmed\n");
    }

    printf("MODE 29: %s\n",
           ok && m29_errors == 0u &&
                   !m29_write_attempted
               ? "ALL PASS"
               : "FAIL");

    //
    // USB polling only.
    //
    // Do not execute pending Flash operations
    // after a failed test.
    //
    while (true) {

        m29_usb_poll();
    }

    return 0;
}

#endif // MODE 29
#if Z80_TEST_8_3_MODE == 30

#define M30_DRIVE 1u
#define M30_OFFSET 0x0003F000u
#define M30_ADDRESS 0x003FF000u
#define M30_METADATA_SIZE 32u
#define M30_DATA_SIZE (RAW_BLOCK_SIZE - M30_METADATA_SIZE)
#define M30_TIMEOUT_US 30000000u
#define M30_REPEAT 100u
#define M30_LOG_MAX 128u

_Static_assert(FLASH_SIZE == 0x00400000u,
               "MODE30 requires 4 MiB Flash");

_Static_assert(DRIVE_B_SIZE == 0x00040000u,
               "MODE30 requires 256 KiB Drive B");

_Static_assert(
    FLASH_SIZE - DRIVE_B_SIZE + M30_OFFSET == M30_ADDRESS,
    "Invalid MODE30 test address");

//
// Test-only buffers.
// Production raw_client does not require these.
//
static uint8_t m30_backup[RAW_BLOCK_SIZE];
static uint8_t m30_expected[RAW_BLOCK_SIZE];

//
// Core1 -> Core0 test result log.
//
typedef struct {
    const char *label;
    bool pass;
    bool api_result;

    uint32_t error;
    uint32_t detail;
    uint32_t elapsed;

} m30_log_t;

static m30_log_t m30_log[M30_LOG_MAX];

static uint32_t m30_checks;
static uint32_t m30_errors;

static atomic_bool m30_started;
static atomic_bool m30_done;

//
// Core1 private test state.
// Core0 reads these only after DONE.
//
static bool m30_session;
static bool m30_backup_valid;
static bool m30_write_attempted;

static uint32_t m30_original_crc;
static uint32_t m30_restored_crc;
static uint32_t m30_repeat_elapsed;

//
// Core1 test result recording.
// No printf here.
//
static bool m30_record(
    const char *label,
    bool pass,
    bool api_result,
    uint32_t error,
    uint32_t detail,
    uint32_t elapsed) {
    if (m30_checks >= M30_LOG_MAX) {
        ++m30_errors;
        return false;
    }

    m30_log_t *p = &m30_log[m30_checks++];

    p->label = label;
    p->pass = pass;
    p->api_result = api_result;

    p->error = error;
    p->detail = detail;
    p->elapsed = elapsed;

    if (!pass)
        ++m30_errors;

    return pass;
}

static bool m30_check(
    const char *label,
    bool pass) {
    return m30_record(
        label, pass, false,
        0u, 0u, 0u);
}

//
// Shared handshake idle.
// Safe to inspect from Core1.
//
static bool m30_flags_idle(void) {
    return raw_flag_load(&raw_shared.trigger) == 0u &&
           raw_flag_load(&raw_shared.ack) == 0u &&
           raw_flag_load(&raw_shared.result) == 0u;
}

//
// Check API result immediately after return.
//
static bool m30_api_result(
    const char *label,
    uint32_t error,
    uint32_t expected_error,
    uint32_t start) {
    uint32_t elapsed =
        (uint32_t)(time_us_32() - start);

    uint32_t detail = raw_get_detail();

    bool pass =
        error == expected_error &&
        detail == 0u &&
        m30_flags_idle();

    return m30_record(
        label, pass, true,
        error, detail, elapsed);
}

//
// API test wrappers.
//
static bool m30_acquire(
    const char *label,
    uint32_t drive,
    uint32_t expected_error) {
    uint32_t start = time_us_32();

    uint32_t error = raw_acquire(drive);

    if (error == RAW_ERR_OK)
        m30_session = true;

    return m30_api_result(
        label, error,
        expected_error, start);
}

static bool m30_release(
    const char *label,
    uint32_t expected_error) {
    uint32_t start = time_us_32();

    uint32_t error = raw_release();

    if (error == RAW_ERR_OK)
        m30_session = false;

    return m30_api_result(
        label, error,
        expected_error, start);
}

static bool m30_read(
    const char *label,
    uint32_t offset,
    uint32_t length,
    uint32_t expected_error) {
    uint32_t start = time_us_32();

    uint32_t error =
        raw_read(offset, length);

    return m30_api_result(
        label, error,
        expected_error, start);
}

static bool m30_write(
    const char *label,
    uint32_t offset,
    uint32_t length,
    uint32_t expected_error) {
    uint32_t start = time_us_32();

    uint32_t error =
        raw_write(offset, length);

    return m30_api_result(
        label, error,
        expected_error, start);
}

//
// A: Core1 initial state.
//
static bool m30_test_a(void) {
    return m30_check(
        "A: Core1 initial state",
        m30_flags_idle() &&
            raw_get_detail() == 0u &&
            flash_owner_get() == FLASH_OWNER_NONE);
}

//
// B: API calls without session.
//
static bool m30_test_b(void) {
    if (!m30_read(
            "B: READ without session",
            0u, 128u,
            RAW_ERR_OWNER))
        return false;

    if (!m30_write(
            "B: WRITE without session",
            M30_OFFSET, 128u,
            RAW_ERR_OWNER))
        return false;

    return m30_release(
        "B: RELEASE without session",
        RAW_ERR_OWNER);
}

//
// C: Acquire Drive A.
//
static bool m30_test_c(void) {
    if (!m30_acquire(
            "C: Invalid drive rejected",
            2u, RAW_ERR_DRIVE))
        return false;

    if (!m30_acquire(
            "C: ACQUIRE Drive A",
            0u, RAW_ERR_OK))
        return false;

    if (!m30_acquire(
            "C: Duplicate ACQUIRE rejected",
            1u, RAW_ERR_BUSY))
        return false;

    return m30_check(
        "C: RAW owner retained",
        flash_owner_get() == FLASH_OWNER_RAW);
}

//
// D: Full / partial READ.
//
// Full READ provides the reference data.
// Partial READ must not modify the buffer tail.
//
static bool m30_test_d(void) {
    static const uint32_t lengths[] = {
        2304u, 257u, 128u, 1u};

    if (!m30_read(
            "D: Drive A full READ",
            0u, RAW_BLOCK_SIZE,
            RAW_ERR_OK))
        return false;

    memcpy(
        m30_expected,
        raw_buffer,
        RAW_BLOCK_SIZE);

    //
    // Confirm another full READ.
    //
    memset(raw_buffer, 0xA5, RAW_BLOCK_SIZE);

    if (!m30_read(
            "D: Repeated full READ",
            0u, RAW_BLOCK_SIZE,
            RAW_ERR_OK))
        return false;

    if (!m30_check(
            "D: Full READ comparison",
            memcmp(
                raw_buffer,
                m30_expected,
                RAW_BLOCK_SIZE) == 0))
        return false;

    for (uint32_t n = 0;
         n < sizeof(lengths) / sizeof(lengths[0]);
         ++n) {

        uint32_t length = lengths[n];

        //
        // Every byte differs from reference.
        //
        for (uint32_t i = 0;
             i < RAW_BLOCK_SIZE;
             ++i) {

            raw_buffer[i] =
                m30_expected[i] ^ 0xFFu;
        }

        if (!m30_read(
                "D: Partial READ",
                0u, length,
                RAW_ERR_OK))
            return false;

        if (!m30_check(
                "D: Partial data comparison",
                memcmp(
                    raw_buffer,
                    m30_expected,
                    length) == 0))
            return false;

        bool tail_ok = true;

        for (uint32_t i = length;
             i < RAW_BLOCK_SIZE;
             ++i) {

            uint8_t expected =
                m30_expected[i] ^ 0xFFu;

            if (raw_buffer[i] != expected) {
                tail_ok = false;
                break;
            }
        }

        if (!m30_check(
                "D: Buffer tail retained",
                tail_ok))
            return false;
    }

    return true;
}

//
// E: Switch to Drive B.
//
static bool m30_test_e(void) {
    if (!m30_release(
            "E: RELEASE Drive A",
            RAW_ERR_OK))
        return false;

    if (!m30_check(
            "E: Owner NONE",
            flash_owner_get() == FLASH_OWNER_NONE))
        return false;

    return m30_acquire(
        "E: ACQUIRE Drive B",
        M30_DRIVE, RAW_ERR_OK);
}

//
// F: Backup original test block.
//
static bool m30_test_f(void) {
    if (!m30_read(
            "F: Original block READ",
            M30_OFFSET, RAW_BLOCK_SIZE,
            RAW_ERR_OK))
        return false;

    memcpy(
        m30_backup,
        raw_buffer,
        RAW_BLOCK_SIZE);

    m30_original_crc =
        crc32_compute(
            m30_backup,
            RAW_BLOCK_SIZE);

    memset(raw_buffer, 0x5A, RAW_BLOCK_SIZE);

    if (!m30_read(
            "F: Backup confirmation READ",
            M30_OFFSET, RAW_BLOCK_SIZE,
            RAW_ERR_OK))
        return false;

    if (!m30_check(
            "F: Backup comparison",
            memcmp(
                raw_buffer,
                m30_backup,
                RAW_BLOCK_SIZE) == 0))
        return false;

    memcpy(
        m30_expected,
        m30_backup,
        RAW_BLOCK_SIZE);

    m30_backup_valid = true;

    return m30_check(
        "F: Backup valid",
        m30_backup_valid);
}

//
// G/H: WRITE and independent READ.
//
// Preserve original metadata.
// Compare all 4096 bytes after WRITE.
//
static bool m30_write_case(
    uint32_t length,
    uint8_t mask) {
    if (!m30_backup_valid ||
        !m30_session ||
        !m30_flags_idle()) {

        return m30_check(
            "WRITE precondition", false);
    }

    uint32_t changed_length =
        length == RAW_BLOCK_SIZE
            ? M30_DATA_SIZE
            : length;

    for (uint32_t i = 0;
         i < changed_length;
         ++i) {

        m30_expected[i] ^= mask;
    }

    //
    // Incorrect data in unused buffer tail.
    //
    for (uint32_t i = 0;
         i < RAW_BLOCK_SIZE;
         ++i) {

        raw_buffer[i] =
            m30_expected[i] ^ 0xFFu;
    }

    memcpy(
        raw_buffer,
        m30_expected,
        length);

    //
    // Set before issuing WRITE.
    //
    m30_write_attempted = true;

    if (!m30_write(
            length == RAW_BLOCK_SIZE
                ? "G: Full WRITE 4096"
                : "H: Partial WRITE 2304",
            M30_OFFSET, length,
            RAW_ERR_OK))
        return false;

    if (!m30_check(
            "WRITE Verify buffer comparison",
            memcmp(
                raw_buffer,
                m30_expected,
                RAW_BLOCK_SIZE) == 0))
        return false;

    //
    // Destroy RAM copy before independent READ.
    //
    for (uint32_t i = 0;
         i < RAW_BLOCK_SIZE;
         ++i) {

        raw_buffer[i] =
            m30_expected[i] ^ 0xFFu;
    }

    if (!m30_read(
            "WRITE independent READ",
            M30_OFFSET, RAW_BLOCK_SIZE,
            RAW_ERR_OK))
        return false;

    if (!m30_check(
            "Written data comparison",
            memcmp(
                raw_buffer,
                m30_expected,
                length) == 0))
        return false;

    if (!m30_check(
            "Unmodified tail retention",
            memcmp(
                raw_buffer + length,
                m30_expected + length,
                RAW_BLOCK_SIZE - length) == 0))
        return false;

    if (!m30_check(
            "Metadata retention",
            memcmp(
                raw_buffer + M30_DATA_SIZE,
                m30_backup + M30_DATA_SIZE,
                M30_METADATA_SIZE) == 0))
        return false;

    if (!m30_check(
            "Full block comparison",
            memcmp(
                raw_buffer,
                m30_expected,
                RAW_BLOCK_SIZE) == 0))
        return false;

    return m30_check(
        "RAW session retained",
        flash_owner_get() == FLASH_OWNER_RAW);
}

//
// I: Restore original block.
//
static bool m30_restore(void) {
    if (!m30_backup_valid ||
        !m30_session ||
        !m30_flags_idle() ||
        flash_owner_get() != FLASH_OWNER_RAW) {

        return m30_check(
            "I: Restore precondition", false);
    }

    memcpy(
        raw_buffer,
        m30_backup,
        RAW_BLOCK_SIZE);

    if (!m30_write(
            "I: Restore original block",
            M30_OFFSET, RAW_BLOCK_SIZE,
            RAW_ERR_OK))
        return false;

    memset(raw_buffer, 0xA5, RAW_BLOCK_SIZE);

    if (!m30_read(
            "I: Restore confirmation READ",
            M30_OFFSET, RAW_BLOCK_SIZE,
            RAW_ERR_OK))
        return false;

    if (!m30_check(
            "I: Original block comparison",
            memcmp(
                raw_buffer,
                m30_backup,
                RAW_BLOCK_SIZE) == 0))
        return false;

    m30_restored_crc =
        crc32_compute(
            raw_buffer,
            RAW_BLOCK_SIZE);

    if (!m30_check(
            "I: Original CRC32 restored",
            m30_restored_crc ==
                m30_original_crc))
        return false;

    m30_write_attempted = false;

    return true;
}

//
// J: Repeated ACQUIRE / RELEASE.
//
// Do not record every successful transaction.
// Record only the overall result.
//
static bool m30_test_j(void) {
    uint32_t start = time_us_32();

    for (uint32_t i = 0;
         i < M30_REPEAT;
         ++i) {

        uint32_t drive = i & 1u;

        uint32_t error = raw_acquire(drive);

        if (error == RAW_ERR_OK)
            m30_session = true;

        if (error != RAW_ERR_OK ||
            raw_get_detail() != 0u ||
            !m30_flags_idle() ||
            flash_owner_get() != FLASH_OWNER_RAW) {

            return m30_check(
                "J: Repeated ACQUIRE", false);
        }

        error = raw_release();

        if (error == RAW_ERR_OK)
            m30_session = false;

        if (error != RAW_ERR_OK ||
            raw_get_detail() != 0u ||
            !m30_flags_idle() ||
            flash_owner_get() != FLASH_OWNER_NONE) {

            return m30_check(
                "J: Repeated RELEASE", false);
        }
    }

    m30_repeat_elapsed =
        (uint32_t)(time_us_32() - start);

    return m30_check(
        "J: 100 ACQUIRE / RELEASE cycles",
        true);
}

//
// Core1 test entry.
//
// Never call printf or Core0 service functions.
//
static void m30_core1_entry(void) {
    atomic_store_explicit(
        &m30_started,
        true,
        memory_order_release);

    bool ok =
        m30_test_a() &&
        m30_test_b() &&
        m30_test_c() &&
        m30_test_d() &&
        m30_test_e() &&
        m30_test_f();

    if (ok) {
        ok =
            m30_write_case(
                RAW_BLOCK_SIZE, 0x5Au) &&
            m30_write_case(
                2304u, 0xA5u);
    }

    //
    // Attempt restoration even after a
    // completed WRITE/comparison failure.
    //
    if (m30_write_attempted) {

        bool restored = m30_restore();

        ok = ok && restored;
    }

    //
    // Release only after restoration.
    //
    if (m30_session &&
        !m30_write_attempted &&
        m30_flags_idle()) {

        bool released = m30_release(
            "I: RELEASE session",
            RAW_ERR_OK);

        ok = ok && released;
    }

    if (ok)
        ok = m30_test_j();

    m30_check(
        "Core1 test completion",
        ok && !m30_session &&
            !m30_write_attempted);

    //
    // Publish all test results.
    //
    atomic_store_explicit(
        &m30_done,
        true,
        memory_order_release);

    //
    // Do not access shared test data anymore.
    //
    while (true)
        tight_loop_contents();
}

//
// Core0 service poll.
//
static void m30_poll(void) {
    tud_task();

    cdc_send_poll();
    cdc_receive_poll();

    pt_qmi_flash_poll();
    pt_qmi_floppy_poll();

    flp_service_poll();
    raw_service_poll();

    tight_loop_contents();
}

//
// Core0-only final idle check.
//
static bool m30_all_idle(void) {
    return raw_service_is_idle() &&
           !raw_service_has_session() &&
           flash_owner_get() == FLASH_OWNER_NONE &&
           pt_issue_ready() &&
           pt_floppy_issue_ready() &&
           flp_service_is_idle();
}

//
// Main memory retention.
//
static void m30_prepare_memory(void) {
    for (uint32_t i = 0;
         i < 65536u;
         ++i) {

        mem[i] =
            (uint8_t)(i ^ (i >> 8) ^ 0x3Cu);
    }
}

static bool m30_memory_retained(void) {
    for (uint32_t i = 0;
         i < 65536u;
         ++i) {

        uint8_t expected =
            (uint8_t)(i ^ (i >> 8) ^ 0x3Cu);

        if (mem[i] != expected)
            return false;
    }

    return true;
}

//
// Print only after acquiring DONE.
//
static void m30_print_results(void) {
    for (uint32_t i = 0;
         i < m30_checks;
         ++i) {

        const m30_log_t *p = &m30_log[i];

        if (p->api_result) {

            printf(
                "   error=%lu detail=%lu"
                " elapsed=%lu us\n",
                (unsigned long)p->error,
                (unsigned long)p->detail,
                (unsigned long)p->elapsed);
        }

        printf(
            "   %s: %s\n",
            p->label,
            p->pass ? "PASS" : "FAIL");
    }

    if (m30_backup_valid) {

        printf(
            "Original CRC32=%08lX\n",
            (unsigned long)m30_original_crc);

        printf(
            "Restored CRC32=%08lX\n",
            (unsigned long)m30_restored_crc);
    }

    printf(
        "Repeated handshake elapsed=%lu us\n",
        (unsigned long)m30_repeat_elapsed);

    printf(
        "\nChecks=%lu errors=%lu\n",
        (unsigned long)m30_checks,
        (unsigned long)m30_errors);

    if (m30_write_attempted) {

        printf(
            "WARNING: Original block restoration"
            " not confirmed\n");
    }

    printf(
        "MODE 30: %s\n",
        m30_errors == 0u &&
                !m30_write_attempted
            ? "ALL PASS"
            : "FAIL");
}

//
// MODE30 main: Core0.
//
int z80_test_main(void) {
    z80_gpio_init();

    stdio_init_all();
    cdc_wait_connected();

    printf(
        "\n------ rp2350 start ------\n"
        "CP/M Step 7-5-3-4:"
        " RAW Core1 Client test\n"
        "Test mode: 30\n"
        "Test address: %08lX\n",
        (unsigned long)M30_ADDRESS);

    z80_pio_init();
    z80_mem_init();
    io_shared_init();

    atomic_store_explicit(
        &z80_reset_request,
        false,
        memory_order_relaxed);

    atomic_store_explicit(
        &z80_restart_request,
        false,
        memory_order_relaxed);

    qmi_init();

    bool flp_ok = flp_service_init();

    printf(
        "Floppy service initialization: %s\n",
        flp_ok ? "PASS" : "FAIL");

    bool raw_ok =
        flp_ok && raw_service_init();

    printf(
        "RAW service initialization: %s\n",
        raw_ok ? "PASS" : "FAIL");

    if (!raw_ok || !m30_all_idle()) {

        printf("MODE 30: Initialization FAIL\n");

        while (true) {
            tud_task();
            tight_loop_contents();
        }
    }

    m30_prepare_memory();

    atomic_store_explicit(
        &m30_started,
        false,
        memory_order_relaxed);

    atomic_store_explicit(
        &m30_done,
        false,
        memory_order_relaxed);

    printf("Launching Core1 test...\n");

    uint32_t start = time_us_32();

    multicore_launch_core1(
        m30_core1_entry);

    //
    // No printf during active test.
    //
    bool timeout = false;

    while (!atomic_load_explicit(
        &m30_done,
        memory_order_acquire)) {

        m30_poll();

        if ((uint32_t)(time_us_32() - start) >= M30_TIMEOUT_US) {

            timeout = true;
            break;
        }
    }

    if (timeout) {

        //
        // Do not clear shared flags.
        // Do not reset Core1.
        // Do not release Flash ownership.
        //
        // Continue service polling.
        // Report timeout only after lower
        // Flash operation becomes idle.
        //
        while (!pt_issue_ready() ||
               !pt_floppy_issue_ready()) {

            m30_poll();
        }

        printf("MODE 30: TIMEOUT\n");

        printf(
            "Core1 started=%u\n",
            (unsigned int)atomic_load_explicit(
                &m30_started,
                memory_order_acquire));

        //
        // Keep Core0 services alive.
        //
        while (true)
            m30_poll();
    }

    uint32_t elapsed =
        (uint32_t)(time_us_32() - start);

    //
    // Core1 is finished.
    // Core0 can now append final checks.
    //
    m30_check(
        "K: Core1 startup",
        atomic_load_explicit(
            &m30_started,
            memory_order_acquire));

    m30_check(
        "K: 64 KiB main memory retention",
        m30_memory_retained());

    m30_check(
        "K: Final all idle",
        m30_all_idle());

    m30_print_results();

    printf(
        "Total elapsed=%lu us\n",
        (unsigned long)elapsed);

    //
    // Keep USB connection alive.
    //
    while (true) {
        tud_task();
        tight_loop_contents();
    }
}

#endif // MODE 30
#if Z80_TEST_8_3_MODE == 31 && RAW31_SUBTEST == 1

#define M31_TIMEOUT_US 30000000u
#define M31_REPEAT 1000u
#define M31_LOG_MAX 256u
#define M31_DMA 0x4000u

static uint8_t m31_reference[RAW_BLOCK_SIZE];
static uint8_t m31_sector[128];

typedef struct {
    const char *label;
    bool pass;
    uint32_t actual;
    uint32_t expected;
} m31_log_t;

static m31_log_t m31_log[M31_LOG_MAX];

static uint32_t m31_checks;
static uint32_t m31_errors;

static atomic_bool m31_done;
static atomic_bool m31_floppy_started;
static atomic_bool m31_race_ready;

static atomic_uint m31_race_start;
static atomic_uint m31_race_done;
static atomic_uint m31_race_release;
static atomic_uint m31_race_retired;

//
// Core1 publishes these through race_done
// and race_retired.
//
static bool m31_core1_won;
static bool m31_core1_release_ok;

//
// Core0 private race results.
//
static uint32_t m31_core0_wins;
static uint32_t m31_core1_wins;
static uint32_t m31_race_errors;
static uint32_t m31_race_elapsed;

static bool m31_check_value(
    const char *label,
    uint32_t actual,
    uint32_t expected) {
    bool pass = actual == expected;

    if (m31_checks >= M31_LOG_MAX) {
        ++m31_errors;
        return false;
    }

    m31_log_t *p = &m31_log[m31_checks++];

    p->label = label;
    p->pass = pass;
    p->actual = actual;
    p->expected = expected;

    if (!pass)
        ++m31_errors;

    return pass;
}

static bool m31_check(
    const char *label,
    bool pass) {
    return m31_check_value(
        label, pass ? 1u : 0u, 1u);
}

static bool m31_flags_idle(void) {
    return raw_flag_load(&raw_shared.trigger) == 0u &&
           raw_flag_load(&raw_shared.ack) == 0u &&
           raw_flag_load(&raw_shared.result) == 0u;
}

static bool m31_raw_result(
    const char *label,
    uint32_t error,
    uint32_t expected) {
    bool ok = m31_check_value(
        label, error, expected);

    ok = m31_check(
             "RAW detail zero",
             raw_get_detail() == 0u) &&
         ok;

    ok = m31_check(
             "RAW handshake idle",
             m31_flags_idle()) &&
         ok;

    return ok;
}

static bool m31_buffer_retained(void) {
    return memcmp(
               raw_buffer,
               m31_reference,
               RAW_BLOCK_SIZE) == 0;
}

//
// Check a rejected READ or WRITE request.
//
static bool m31_rejected(
    const char *label,
    bool write,
    uint32_t offset,
    uint32_t length,
    uint32_t expected) {
    memcpy(
        m31_reference,
        raw_buffer,
        RAW_BLOCK_SIZE);

    uint32_t error =
        write
            ? raw_write(offset, length)
            : raw_read(offset, length);

    bool ok = m31_raw_result(
        label, error, expected);

    ok = m31_check(
             "RAW buffer retained",
             m31_buffer_retained()) &&
         ok;

    ok = m31_check(
             "RAW owner retained",
             flash_owner_get() == FLASH_OWNER_RAW) &&
         ok;

    return ok;
}

static uint8_t m31_memory_pattern(uint32_t i) {
    return (uint8_t)(i ^ (i >> 8) ^ 0x69u);
}

static bool m31_test_a(void) {
    if (!m31_raw_result(
            "A: ACQUIRE Drive A",
            raw_acquire(0u),
            RAW_ERR_OK))
        return false;

    if (!m31_raw_result(
            "A: Reference READ",
            raw_read(0u, RAW_BLOCK_SIZE),
            RAW_ERR_OK))
        return false;

    //
    // READ parameter validation.
    //
    if (!m31_rejected(
            "A1: Unaligned READ",
            false, 1u, 128u,
            RAW_ERR_ALIGNMENT))
        return false;

    if (!m31_rejected(
            "A2: Zero-length READ",
            false, 0u, 0u,
            RAW_ERR_LENGTH))
        return false;

    if (!m31_rejected(
            "A3: Oversized READ",
            false, 0u, RAW_BLOCK_SIZE + 1u,
            RAW_ERR_LENGTH))
        return false;

    if (!m31_rejected(
            "A4: Outside partition READ",
            false, DRIVE_A_SIZE, 128u,
            RAW_ERR_RANGE))
        return false;

    if (!m31_rejected(
            "A5: Overflow offset READ",
            false, 0xFFFFF000u, 128u,
            RAW_ERR_RANGE))
        return false;

    //
    // WRITE parameter validation.
    //
    if (!m31_rejected(
            "A: Unaligned WRITE",
            true, 1u, 128u,
            RAW_ERR_ALIGNMENT))
        return false;

    if (!m31_rejected(
            "A: Zero-length WRITE",
            true, 0u, 0u,
            RAW_ERR_LENGTH))
        return false;

    if (!m31_rejected(
            "A: Oversized WRITE",
            true, 0u, RAW_BLOCK_SIZE + 1u,
            RAW_ERR_LENGTH))
        return false;

    if (!m31_rejected(
            "A: Outside partition WRITE",
            true, DRIVE_A_SIZE, 128u,
            RAW_ERR_RANGE))
        return false;

    if (!m31_rejected(
            "A: Overflow offset WRITE",
            true, 0xFFFFF000u, 128u,
            RAW_ERR_RANGE))
        return false;

    //
    // Destructive test guard.
    //
    if (!m31_rejected(
            "A6: Drive A WRITE rejected",
            true, 0u, RAW_BLOCK_SIZE,
            RAW_ERR_RANGE))
        return false;

    //
    // Recovery after invalid requests.
    //
    if (!m31_raw_result(
            "A8: Recovery READ",
            raw_read(0u, RAW_BLOCK_SIZE),
            RAW_ERR_OK))
        return false;

    if (!m31_check(
            "A: Recovery data comparison",
            m31_buffer_retained()))
        return false;

    if (!m31_raw_result(
            "A: RELEASE Drive A",
            raw_release(),
            RAW_ERR_OK))
        return false;

    if (!m31_raw_result(
            "A: ACQUIRE Drive B",
            raw_acquire(1u),
            RAW_ERR_OK))
        return false;

    if (!m31_rejected(
            "A7: Drive B first block WRITE",
            true, 0u, RAW_BLOCK_SIZE,
            RAW_ERR_RANGE))
        return false;

    return m31_raw_result(
        "A: RELEASE Drive B",
        raw_release(),
        RAW_ERR_OK);
}

static bool m31_test_b(void) {
    atomic_store_explicit(
        &m31_floppy_started,
        false,
        memory_order_relaxed);

    memset(
        m31_sector, 0xA5,
        sizeof(m31_sector));

    if (!m31_check(
            "B: Issue actual floppy READ",
            pt_issue_floppy_read(
                0, 0u, m31_sector)))
        return false;

    //
    // Wait until Core0 observes an active
    // lower Flash operation.
    //
    while (!atomic_load_explicit(
        &m31_floppy_started,
        memory_order_acquire)) {

        tight_loop_contents();
    }

    if (!m31_check(
            "B: FLOPPY owner active",
            flash_owner_get() ==
                FLASH_OWNER_FLOPPY))
        return false;

    if (!m31_raw_result(
            "B1: RAW ACQUIRE while FLOPPY active",
            raw_acquire(0u),
            RAW_ERR_BUSY))
        return false;

    if (!m31_check(
            "B: FLOPPY owner retained",
            flash_owner_get() ==
                FLASH_OWNER_FLOPPY))
        return false;

    //
    // Wait for complete command retirement.
    //
    while (!pt_floppy_is_done() ||
           !pt_floppy_issue_ready()) {

        tight_loop_contents();
    }

    if (!m31_check_value(
            "B2: FLOPPY completion error",
            (uint32_t)pt_floppy_error_code(),
            PT_FLOPPY_RESULT_OK))
        return false;

    if (!m31_check(
            "B: FLOPPY owner released",
            flash_owner_get() ==
                FLASH_OWNER_NONE))
        return false;

    if (!m31_raw_result(
            "B3: RAW ACQUIRE after FLOPPY",
            raw_acquire(0u),
            RAW_ERR_OK))
        return false;

    if (!m31_raw_result(
            "B: RAW READ after FLOPPY",
            raw_read(0u, 128u),
            RAW_ERR_OK))
        return false;

    if (!m31_check(
            "B: FLOPPY / RAW data comparison",
            memcmp(
                m31_sector,
                raw_buffer,
                128u) == 0))
        return false;

    return m31_raw_result(
        "B: RELEASE",
        raw_release(),
        RAW_ERR_OK);
}

static uint32_t m31_fdc_request(
    uint8_t command) {
    if (IO_VOLATILE(FLP_TRIGGER) != 0u ||
        IO_VOLATILE(FLP_ACK) != 0u ||
        IO_VOLATILE(FLP_RESULT) != 0u) {

        return FLP_ERR_INTERNAL;
    }

    IO_VOLATILE(FLP_COMMAND) = command;
    IO_VOLATILE(FLP_DRIVE_NO) = 0u;
    IO_VOLATILE(FLP_HEAD_NO) = 0u;
    IO_VOLATILE(FLP_TRACK_NO) = 0u;
    IO_VOLATILE(FLP_SECTOR_NO) = 1u;

    IO_VOLATILE(FLP_BUFFER_L) =
        (uint8_t)M31_DMA;

    IO_VOLATILE(FLP_BUFFER_H) =
        (uint8_t)(M31_DMA >> 8);

    __dmb();

    IO_VOLATILE(FLP_TRIGGER) = 1u;

    while (IO_VOLATILE(FLP_ACK) == 0u)
        tight_loop_contents();

    while (IO_VOLATILE(FLP_RESULT) == 0u)
        tight_loop_contents();

    __dmb();

    uint32_t error =
        IO_VOLATILE(FLP_ERROR);

    IO_VOLATILE(FLP_RESULT) = 0u;

    while (IO_VOLATILE(FLP_TRIGGER) != 0u)
        tight_loop_contents();

    __dmb();

    if (IO_VOLATILE(FLP_ACK) != 0u ||
        IO_VOLATILE(FLP_RESULT) != 0u) {

        return FLP_ERR_INTERNAL;
    }

    return error;
}

static bool m31_dma_retained(void) {
    for (uint32_t i = 0; i < 128u; ++i) {

        if (mem[M31_DMA + i] !=
            m31_memory_pattern(M31_DMA + i))
            return false;
    }

    return true;
}

static bool m31_test_c(void) {
    if (!m31_raw_result(
            "C: ACQUIRE Drive A",
            raw_acquire(0u),
            RAW_ERR_OK))
        return false;

    if (!m31_raw_result(
            "C: Reference RAW READ",
            raw_read(0u, RAW_BLOCK_SIZE),
            RAW_ERR_OK))
        return false;

    memcpy(
        m31_reference,
        raw_buffer,
        RAW_BLOCK_SIZE);

    memset(
        m31_sector, 0x5A,
        sizeof(m31_sector));

    //
    // Direct lower floppy requests.
    //
    if (!m31_check(
            "C1: Direct floppy READ rejected",
            !pt_issue_floppy_read(
                0, 0u, m31_sector)))
        return false;

    if (!m31_check(
            "C2: Direct floppy WRITE rejected",
            !pt_issue_floppy_write(
                0, 0u, m31_sector)))
        return false;

    if (!m31_check(
            "C: Direct floppy requests idle",
            pt_floppy_issue_ready()))
        return false;

    bool sector_retained = true;

    for (uint32_t i = 0;
         i < sizeof(m31_sector);
         ++i) {

        if (m31_sector[i] != 0x5Au) {
            sector_retained = false;
            break;
        }
    }

    if (!m31_check(
            "C: Direct floppy buffer retained",
            sector_retained))
        return false;

    //
    // Shared-register FDC requests.
    //
    if (!m31_check_value(
            "C3: Shared FDC READ rejected",
            m31_fdc_request(FLP_CMD_READ),
            FLP_ERR_BUSY))
        return false;

    if (!m31_check(
            "C: DMA retained after READ",
            m31_dma_retained()))
        return false;

    if (!m31_check_value(
            "C4: Shared FDC WRITE rejected",
            m31_fdc_request(FLP_CMD_WRITE),
            FLP_ERR_BUSY))
        return false;

    if (!m31_check(
            "C: DMA retained after WRITE",
            m31_dma_retained()))
        return false;

    if (!m31_check(
            "C: RAW buffer retained",
            m31_buffer_retained()))
        return false;

    if (!m31_check(
            "C: RAW owner retained",
            flash_owner_get() ==
                FLASH_OWNER_RAW))
        return false;

    if (!m31_raw_result(
            "C: Recovery RAW READ",
            raw_read(0u, RAW_BLOCK_SIZE),
            RAW_ERR_OK))
        return false;

    if (!m31_check(
            "C: Recovery data comparison",
            m31_buffer_retained()))
        return false;

    if (!m31_raw_result(
            "C: RAW RELEASE",
            raw_release(),
            RAW_ERR_OK))
        return false;

    //
    // Normal FDC operation after RAW release.
    //
    if (!m31_check_value(
            "C5: FDC READ after RAW RELEASE",
            m31_fdc_request(FLP_CMD_READ),
            FLP_ERR_OK))
        return false;

    if (!m31_check(
            "C: FDC READ data comparison",
            memcmp(
                &mem[M31_DMA],
                m31_reference,
                128u) == 0))
        return false;

    //
    // Restore DMA sentinel for final
    // whole-memory retention check.
    //
    for (uint32_t i = 0; i < 128u; ++i) {

        mem[M31_DMA + i] =
            m31_memory_pattern(M31_DMA + i);
    }

    return m31_check(
        "C: Owner NONE",
        flash_owner_get() == FLASH_OWNER_NONE);
}

static void m31_race_core1(void) {
    atomic_store_explicit(
        &m31_race_ready,
        true,
        memory_order_release);

    for (uint32_t n = 1u;
         n <= M31_REPEAT;
         ++n) {

        //
        // Wait for the current round.
        //
        while (atomic_load_explicit(
                   &m31_race_start,
                   memory_order_acquire) != n) {

            tight_loop_contents();
        }

        m31_core1_won =
            flash_owner_try_acquire(
                FLASH_OWNER_FLOPPY);

        //
        // Publish acquisition result.
        //
        atomic_store_explicit(
            &m31_race_done,
            n,
            memory_order_release);

        //
        // Do not release before Core0 has
        // examined both acquisition results.
        //
        while (atomic_load_explicit(
                   &m31_race_release,
                   memory_order_acquire) != n) {

            tight_loop_contents();
        }

        m31_core1_release_ok = true;

        if (m31_core1_won) {

            m31_core1_release_ok =
                flash_owner_release(
                    FLASH_OWNER_FLOPPY);
        }

        atomic_store_explicit(
            &m31_race_retired,
            n,
            memory_order_release);
    }
}

static bool m31_race_wait(
    atomic_uint *flag,
    uint32_t expected) {
    uint32_t start = time_us_32();

    while (atomic_load_explicit(
               flag,
               memory_order_acquire) != expected) {

        tud_task();

        tight_loop_contents();

        if ((uint32_t)(time_us_32() - start) >= M31_TIMEOUT_US)
            return false;
    }

    return true;
}

static bool m31_race_core0(void) {
    uint32_t start = time_us_32();

    for (uint32_t n = 1u;
         n <= M31_REPEAT;
         ++n) {

        if (flash_owner_get() !=
            FLASH_OWNER_NONE) {

            ++m31_race_errors;
        }

        atomic_store_explicit(
            &m31_race_start,
            n,
            memory_order_release);

        //
        // Alternate acquisition timing
        // to avoid always favoring Core0.
        //
        if ((n & 1u) != 0u) {

            for (uint32_t i = 0;
                 i < 16u;
                 ++i) {

                __asm volatile("nop");
            }
        }

        bool core0_won =
            flash_owner_try_acquire(
                FLASH_OWNER_RAW);

        if (!m31_race_wait(
                &m31_race_done, n))
            return false;

        bool core1_won = m31_core1_won;

        if (core0_won)
            ++m31_core0_wins;

        if (core1_won)
            ++m31_core1_wins;

        uint32_t winners =
            (uint32_t)core0_won +
            (uint32_t)core1_won;

        if (winners != 1u)
            ++m31_race_errors;

        if (winners == 1u) {

            flash_owner_t expected =
                core0_won
                    ? FLASH_OWNER_RAW
                    : FLASH_OWNER_FLOPPY;

            if (flash_owner_get() != expected)
                ++m31_race_errors;
        }

        //
        // Both acquisition attempts have
        // now completed.
        //
        if (core0_won) {

            if (!flash_owner_release(
                    FLASH_OWNER_RAW)) {

                ++m31_race_errors;
            }
        }

        atomic_store_explicit(
            &m31_race_release,
            n,
            memory_order_release);

        if (!m31_race_wait(
                &m31_race_retired, n))
            return false;

        if (!m31_core1_release_ok)
            ++m31_race_errors;

        if (flash_owner_get() !=
            FLASH_OWNER_NONE) {

            ++m31_race_errors;
        }

        tud_task();
    }

    m31_race_elapsed =
        (uint32_t)(time_us_32() - start);

    return true;
}

static void m31_core1_entry(void) {
    bool ok =
        m31_test_a() &&
        m31_test_b() &&
        m31_test_c();

    //
    // CAS-only phase.
    // No RAW or FLOPPY service requests.
    //
    if (ok) {

        m31_race_core1();
    }

    m31_check(
        "Core1 test completion",
        ok);

    atomic_store_explicit(
        &m31_done,
        true,
        memory_order_release);

    while (true)
        tight_loop_contents();
}

static void m31_poll(void) {
    tud_task();

    cdc_send_poll();
    cdc_receive_poll();

    pt_qmi_flash_poll();
    pt_qmi_floppy_poll();

    //
    // Notify Core1 that the actual lower
    // floppy Flash operation has started.
    //
    if (flash_owner_get() ==
            FLASH_OWNER_FLOPPY &&
        !pt_issue_ready() &&
        !pt_floppy_issue_ready()) {

        atomic_store_explicit(
            &m31_floppy_started,
            true,
            memory_order_release);
    }

    flp_service_poll();
    raw_service_poll();

    tight_loop_contents();
}

static bool m31_all_idle(void) {
    return raw_service_is_idle() &&
           !raw_service_has_session() &&
           flash_owner_get() == FLASH_OWNER_NONE &&
           pt_issue_ready() &&
           pt_floppy_issue_ready() &&
           flp_service_is_idle();
}

static void m31_prepare_memory(void) {
    for (uint32_t i = 0;
         i < 65536u;
         ++i) {

        mem[i] = m31_memory_pattern(i);
    }
}

static bool m31_memory_retained(void) {
    for (uint32_t i = 0;
         i < 65536u;
         ++i) {

        if (mem[i] != m31_memory_pattern(i))
            return false;
    }

    return true;
}

static void m31_print_results(void) {
    for (uint32_t i = 0;
         i < m31_checks;
         ++i) {

        const m31_log_t *p = &m31_log[i];

        printf(
            "   %s: %s"
            " (actual=%lu expected=%lu)\n",
            p->label,
            p->pass ? "PASS" : "FAIL",
            (unsigned long)p->actual,
            (unsigned long)p->expected);
    }

    printf(
        "\nCAS competition:\n"
        "   Core0 wins=%lu\n"
        "   Core1 wins=%lu\n"
        "   Race errors=%lu\n"
        "   Elapsed=%lu us\n",
        (unsigned long)m31_core0_wins,
        (unsigned long)m31_core1_wins,
        (unsigned long)m31_race_errors,
        (unsigned long)m31_race_elapsed);

    printf(
        "\nChecks=%lu errors=%lu\n",
        (unsigned long)m31_checks,
        (unsigned long)m31_errors);

    printf(
        "MODE 31 SUBTEST 1: %s\n",
        m31_errors == 0u
            ? "ALL PASS"
            : "FAIL");
}

int z80_test_main(void) {
    z80_gpio_init();

    stdio_init_all();
    cdc_wait_connected();

    printf(
        "\n------ rp2350 start ------\n"
        "CP/M Step 7-5-3-5-1:\n"
        "RAW abnormal / exclusion test\n"
        "Test mode: 31\n"
        "Subtest: 1\n"
        "Non-destructive test\n");

    z80_pio_init();
    z80_mem_init();
    io_shared_init();

    atomic_store_explicit(
        &z80_reset_request,
        false,
        memory_order_relaxed);

    atomic_store_explicit(
        &z80_restart_request,
        false,
        memory_order_relaxed);

    qmi_init();

    bool flp_ok = flp_service_init();

    printf(
        "Floppy service initialization: %s\n",
        flp_ok ? "PASS" : "FAIL");

    bool raw_ok =
        flp_ok && raw_service_init();

    printf(
        "RAW service initialization: %s\n",
        raw_ok ? "PASS" : "FAIL");

    if (!raw_ok || !m31_all_idle()) {

        printf("MODE 31: Initialization FAIL\n");

        while (true) {
            tud_task();
            tight_loop_contents();
        }
    }

    m31_prepare_memory();

    atomic_store(&m31_done, false);
    atomic_store(&m31_floppy_started, false);
    atomic_store(&m31_race_ready, false);

    atomic_store(&m31_race_start, 0u);
    atomic_store(&m31_race_done, 0u);
    atomic_store(&m31_race_release, 0u);
    atomic_store(&m31_race_retired, 0u);

    printf("Launching Core1 test...\n");

    uint32_t start = time_us_32();

    multicore_launch_core1(
        m31_core1_entry);

    bool timeout = false;
    bool race_executed = false;
    bool race_ok = false;

    while (!atomic_load_explicit(
        &m31_done,
        memory_order_acquire)) {

        m31_poll();

        //
        // Enter CAS-only test phase.
        //
        if (!race_executed &&
            atomic_load_explicit(
                &m31_race_ready,
                memory_order_acquire)) {

            race_executed = true;

            //
            // Do not run Flash services
            // during the CAS-only phase.
            //
            if (!m31_all_idle()) {

                timeout = true;
                break;
            }

            race_ok = m31_race_core0();

            if (!race_ok) {

                timeout = true;
                break;
            }
        }

        if ((uint32_t)(time_us_32() - start) >= M31_TIMEOUT_US) {

            timeout = true;
            break;
        }
    }

    if (timeout) {

        //
        // Never forcibly clear shared flags
        // or release Flash ownership.
        //
        if (!race_executed) {

            while (!pt_issue_ready() ||
                   !pt_floppy_issue_ready()) {

                m31_poll();
            }
        }

        printf("MODE 31 SUBTEST 1: ABORT / TIMEOUT\n");

        while (true) {

            if (race_executed) {

                //
                // Preserve CAS failure state.
                //
                tud_task();
                tight_loop_contents();

            } else {

                m31_poll();
            }
        }
    }

    uint32_t elapsed =
        (uint32_t)(time_us_32() - start);

    //
    // Core1 has finished.
    // It no longer accesses test results.
    //
    m31_check(
        "D: CAS competition executed",
        race_executed && race_ok);

    m31_check_value(
        "D: CAS total winners",
        m31_core0_wins + m31_core1_wins,
        M31_REPEAT);

    m31_check_value(
        "D: CAS race errors",
        m31_race_errors,
        0u);

    m31_check(
        "D: Core0 acquisition covered",
        m31_core0_wins != 0u);

    m31_check(
        "D: Core1 acquisition covered",
        m31_core1_wins != 0u);

    m31_check(
        "E1: 64 KiB main memory retention",
        m31_memory_retained());

    m31_check(
        "E2: Final all idle",
        m31_all_idle());

    m31_print_results();

    printf(
        "Total elapsed=%lu us\n",
        (unsigned long)elapsed);

    while (true) {

        tud_task();

        tight_loop_contents();
    }
}

#endif // MODE 31 SUBTEST 1
#if Z80_TEST_8_3_MODE == 31 && RAW31_SUBTEST == 2

#define M312_TIMEOUT_US 30000000u
#define M312_LOG_MAX 256u

#define M312_DRIVE 1u
#define M312_OFFSET 0x0003F000u
#define M312_ADDRESS 0x003FF000u
#define M312_LENGTH 2304u

_Static_assert(
    FLASH_SIZE == 0x00400000u,
    "MODE31 requires 4 MiB Flash");

_Static_assert(
    DRIVE_B_SIZE == 0x00040000u,
    "MODE31 requires 256 KiB Drive B");

_Static_assert(
    M312_OFFSET == DRIVE_B_SIZE - RAW_BLOCK_SIZE,
    "Invalid test offset");

_Static_assert(
    FLASH_SIZE - DRIVE_B_SIZE + M312_OFFSET == M312_ADDRESS,
    "Invalid test address");

static uint8_t m312_original[RAW_BLOCK_SIZE];

typedef struct {
    const char *label;
    bool pass;
    uint32_t actual;
    uint32_t expected;
} m312_log_t;

static m312_log_t m312_log[M312_LOG_MAX];

static uint32_t m312_checks;
static uint32_t m312_errors;

static atomic_bool m312_done;

static uint32_t m312_original_crc;
static uint32_t m312_final_crc;

static raw_test_stats_t m312_final_stats;

//
// Logging: Core1 during test,
// Core0 after completion.
//
static bool m312_check_value(
    const char *label,
    uint32_t actual,
    uint32_t expected) {
    bool pass = actual == expected;

    if (m312_checks >= M312_LOG_MAX) {

        ++m312_errors;
        return false;
    }

    m312_log_t *p =
        &m312_log[m312_checks++];

    p->label = label;
    p->pass = pass;
    p->actual = actual;
    p->expected = expected;

    if (!pass)
        ++m312_errors;

    return pass;
}

static bool m312_check(
    const char *label,
    bool pass) {
    return m312_check_value(
        label, pass ? 1u : 0u, 1u);
}

static bool m312_flags_idle(void) {
    return raw_flag_load(&raw_shared.trigger) == 0u &&
           raw_flag_load(&raw_shared.ack) == 0u &&
           raw_flag_load(&raw_shared.result) == 0u;
}

static bool m312_result(
    const char *label,
    uint32_t error,
    uint32_t expected_error,
    uint32_t expected_detail) {
    bool ok = m312_check_value(
        label,
        error,
        expected_error);

    ok = m312_check_value(
             "RAW detail",
             raw_get_detail(),
             expected_detail) &&
         ok;

    ok = m312_check(
             "RAW handshake idle",
             m312_flags_idle()) &&
         ok;

    return ok;
}

static bool m312_owner_raw(void) {
    return m312_check(
        "RAW owner retained",
        flash_owner_get() == FLASH_OWNER_RAW);
}

static bool m312_compare_original(void) {
    return memcmp(
               raw_buffer,
               m312_original,
               RAW_BLOCK_SIZE) == 0;
}

//
// Compare counter deltas.
//
// Each call records eight checks.
//
static bool m312_check_delta(
    const raw_test_stats_t *before,
    const raw_test_stats_t *after,
    uint32_t expected_hits,
    uint32_t expected_reads,
    uint32_t expected_tail_reads) {
    bool ok = m312_check_value(
        "Fault pending",
        after->fault_pending,
        RAW_TEST_FAULT_NONE);

    ok = m312_check_value(
             "Fault hit delta",
             after->fault_hit_count -
                 before->fault_hit_count,
             expected_hits) &&
         ok;

    ok = m312_check_value(
             "READ issue delta",
             after->read_issue_count -
                 before->read_issue_count,
             expected_reads) &&
         ok;

    ok = m312_check_value(
             "Tail READ issue delta",
             after->tail_read_issue_count -
                 before->tail_read_issue_count,
             expected_tail_reads) &&
         ok;

    ok = m312_check_value(
             "ERASE state entry delta",
             after->erase_enter_count -
                 before->erase_enter_count,
             0u) &&
         ok;

    ok = m312_check_value(
             "ERASE issue delta",
             after->erase_issue_count -
                 before->erase_issue_count,
             0u) &&
         ok;

    ok = m312_check_value(
             "PROGRAM issue delta",
             after->program_issue_count -
                 before->program_issue_count,
             0u) &&
         ok;

    ok = m312_check_value(
             "Verify READ issue delta",
             after->verify_read_issue_count -
                 before->verify_read_issue_count,
             0u) &&
         ok;

    return ok;
}

//
// Initial reference.
//
static bool m312_prepare(void) {
    if (!m312_result(
            "A: ACQUIRE Drive B",
            raw_acquire(M312_DRIVE),
            RAW_ERR_OK, 0u))
        return false;

    if (!m312_result(
            "A: Original block READ",
            raw_read(
                M312_OFFSET,
                RAW_BLOCK_SIZE),
            RAW_ERR_OK, 0u))
        return false;

    memcpy(
        m312_original,
        raw_buffer,
        RAW_BLOCK_SIZE);

    m312_original_crc =
        crc32_compute(
            m312_original,
            RAW_BLOCK_SIZE);

    memset(
        raw_buffer, 0xA5,
        RAW_BLOCK_SIZE);

    if (!m312_result(
            "A: Reference confirmation READ",
            raw_read(
                M312_OFFSET,
                RAW_BLOCK_SIZE),
            RAW_ERR_OK, 0u))
        return false;

    return m312_check(
        "A: Original block comparison",
        m312_compare_original());
}

//
// F1: Inject normal READ error.
//
static bool m312_test_f1(void) {
    raw_test_stats_t before;
    raw_test_stats_t after;

    raw_test_get_stats(&before);

    memset(
        raw_buffer, 0x5A,
        RAW_BLOCK_SIZE);

    if (!m312_check(
            "F1: Arm READ fault",
            raw_test_arm(
                RAW_TEST_FAULT_READ)))
        return false;

    //
    // A pending fault cannot be overwritten.
    //
    if (!m312_check(
            "F1: Duplicate arm rejected",
            !raw_test_arm(
                RAW_TEST_FAULT_TAIL_READ)))
        return false;

    bool ok = m312_result(
        "F1: Injected READ error",
        raw_read(
            M312_OFFSET,
            RAW_BLOCK_SIZE),
        RAW_ERR_READ,
        2u);

    raw_test_get_stats(&after);

    ok = m312_check_delta(
             &before, &after,
             1u, 1u, 0u) &&
         ok;

    ok = m312_owner_raw() && ok;

    return ok;
}

//
// F2: Inject partial WRITE tail READ error.
//
static bool m312_test_f2(void) {
    raw_test_stats_t before;
    raw_test_stats_t after;

    //
    // Deliberately different data.
    //
    for (uint32_t i = 0;
         i < RAW_BLOCK_SIZE;
         ++i) {

        raw_buffer[i] =
            m312_original[i] ^ 0xA5u;
    }

    raw_test_get_stats(&before);

    if (!m312_check(
            "F2: Arm tail READ fault",
            raw_test_arm(
                RAW_TEST_FAULT_TAIL_READ)))
        return false;

    bool ok = m312_result(
        "F2: Injected tail READ error",
        raw_write(
            M312_OFFSET,
            M312_LENGTH),
        RAW_ERR_READ,
        2u);

    raw_test_get_stats(&after);

    ok = m312_check_delta(
             &before, &after,
             1u, 0u, 1u) &&
         ok;

    ok = m312_owner_raw() && ok;

    return ok;
}

//
// F3: Recovery READ.
//
// Confirm one-shot disarm and unchanged Flash.
//
static bool m312_test_f3(void) {
    raw_test_stats_t before;
    raw_test_stats_t after;

    raw_test_get_stats(&before);

    memset(
        raw_buffer, 0x69,
        RAW_BLOCK_SIZE);

    bool ok = m312_result(
        "F3: Recovery READ",
        raw_read(
            M312_OFFSET,
            RAW_BLOCK_SIZE),
        RAW_ERR_OK,
        0u);

    raw_test_get_stats(&after);

    ok = m312_check_delta(
             &before, &after,
             0u, 1u, 0u) &&
         ok;

    ok = m312_check(
             "F3: Flash original data retained",
             m312_compare_original()) &&
         ok;

    ok = m312_owner_raw() && ok;

    return ok;
}

//
// F4: Release immediately after an injected
// READ error, without a recovery READ.
//
static bool m312_test_f4(void) {
    raw_test_stats_t before;
    raw_test_stats_t after;

    raw_test_get_stats(&before);

    if (!m312_check(
            "F4: Arm READ fault",
            raw_test_arm(
                RAW_TEST_FAULT_READ)))
        return false;

    bool ok = m312_result(
        "F4: Injected READ error",
        raw_read(
            M312_OFFSET,
            128u),
        RAW_ERR_READ,
        2u);

    raw_test_get_stats(&after);

    ok = m312_check_delta(
             &before, &after,
             1u, 1u, 0u) &&
         ok;

    ok = m312_owner_raw() && ok;

    if (!ok)
        return false;

    if (!m312_result(
            "F4: RELEASE after error",
            raw_release(),
            RAW_ERR_OK, 0u))
        return false;

    return m312_check(
        "F4: Owner NONE",
        flash_owner_get() == FLASH_OWNER_NONE);
}

//
// F5: Reacquire and verify original data.
//
static bool m312_test_f5(void) {
    if (!m312_result(
            "F5: Re-ACQUIRE Drive B",
            raw_acquire(M312_DRIVE),
            RAW_ERR_OK, 0u))
        return false;

    memset(
        raw_buffer, 0x3C,
        RAW_BLOCK_SIZE);

    if (!m312_result(
            "F5: Final READ",
            raw_read(
                M312_OFFSET,
                RAW_BLOCK_SIZE),
            RAW_ERR_OK, 0u))
        return false;

    if (!m312_check(
            "F5: Original block retained",
            m312_compare_original()))
        return false;

    m312_final_crc =
        crc32_compute(
            raw_buffer,
            RAW_BLOCK_SIZE);

    if (!m312_check_value(
            "F5: Original CRC32 retained",
            m312_final_crc,
            m312_original_crc))
        return false;

    return m312_result(
        "F5: Final RELEASE",
        raw_release(),
        RAW_ERR_OK, 0u);
}

//
// Core1 test entry.
//
static void m312_core1_entry(void) {
    bool ok =
        m312_prepare() &&
        m312_test_f1() &&
        m312_test_f2() &&
        m312_test_f3() &&
        m312_test_f4() &&
        m312_test_f5();

    raw_test_get_stats(
        &m312_final_stats);

    m312_check(
        "Core1 test completion",
        ok);

    atomic_store_explicit(
        &m312_done,
        true,
        memory_order_release);

    while (true)
        tight_loop_contents();
}

//
// Core0 service polling.
//
static void m312_poll(void) {
    tud_task();

    cdc_send_poll();
    cdc_receive_poll();

    pt_qmi_flash_poll();
    pt_qmi_floppy_poll();

    flp_service_poll();
    raw_service_poll();

    tight_loop_contents();
}

static bool m312_all_idle(void) {
    return raw_service_is_idle() &&
           !raw_service_has_session() &&
           flash_owner_get() == FLASH_OWNER_NONE &&
           pt_issue_ready() &&
           pt_floppy_issue_ready() &&
           flp_service_is_idle();
}

static uint8_t m312_memory_pattern(
    uint32_t i) {
    return (uint8_t)(i ^ (i >> 8) ^ 0x96u);
}

static void m312_prepare_memory(void) {
    for (uint32_t i = 0;
         i < 65536u;
         ++i) {

        mem[i] =
            m312_memory_pattern(i);
    }
}

static bool m312_memory_retained(void) {
    for (uint32_t i = 0;
         i < 65536u;
         ++i) {

        if (mem[i] !=
            m312_memory_pattern(i))
            return false;
    }

    return true;
}

//
// Core0 final checks.
//
static void m312_final_checks(void) {
    const raw_test_stats_t *p =
        &m312_final_stats;

    m312_check_value(
        "G: Total fault hits",
        p->fault_hit_count, 3u);

    m312_check_value(
        "G: Total normal READ issues",
        p->read_issue_count, 6u);

    m312_check_value(
        "G: Total tail READ issues",
        p->tail_read_issue_count, 1u);

    m312_check_value(
        "G: Total ERASE state entries",
        p->erase_enter_count, 0u);

    m312_check_value(
        "G: Total ERASE issues",
        p->erase_issue_count, 0u);

    m312_check_value(
        "G: Total PROGRAM issues",
        p->program_issue_count, 0u);

    m312_check_value(
        "G: Total Verify READ issues",
        p->verify_read_issue_count, 0u);

    m312_check_value(
        "G: Final fault pending",
        p->fault_pending,
        RAW_TEST_FAULT_NONE);

    m312_check(
        "G: 64 KiB main memory retention",
        m312_memory_retained());

    m312_check(
        "G: Final all idle",
        m312_all_idle());
}

static void m312_print_results(void) {
    for (uint32_t i = 0;
         i < m312_checks;
         ++i) {

        const m312_log_t *p =
            &m312_log[i];

        printf(
            "   %s: %s"
            " (actual=%lu expected=%lu)\n",
            p->label,
            p->pass ? "PASS" : "FAIL",
            (unsigned long)p->actual,
            (unsigned long)p->expected);
    }

    const raw_test_stats_t *s =
        &m312_final_stats;

    printf(
        "\nFault injection statistics:\n"
        "   Fault hits=%lu\n"
        "   Fault pending=%lu\n"
        "   Normal READ issues=%lu\n"
        "   Tail READ issues=%lu\n"
        "   ERASE state entries=%lu\n"
        "   ERASE issues=%lu\n"
        "   PROGRAM issues=%lu\n"
        "   Verify READ issues=%lu\n",
        (unsigned long)s->fault_hit_count,
        (unsigned long)s->fault_pending,
        (unsigned long)s->read_issue_count,
        (unsigned long)s->tail_read_issue_count,
        (unsigned long)s->erase_enter_count,
        (unsigned long)s->erase_issue_count,
        (unsigned long)s->program_issue_count,
        (unsigned long)s->verify_read_issue_count);

    printf(
        "\nOriginal CRC32=%08lX\n"
        "Final CRC32=%08lX\n",
        (unsigned long)m312_original_crc,
        (unsigned long)m312_final_crc);

    printf(
        "\nChecks=%lu errors=%lu\n",
        (unsigned long)m312_checks,
        (unsigned long)m312_errors);

    printf(
        "MODE 31 SUBTEST 2: %s\n",
        m312_errors == 0u
            ? "ALL PASS"
            : "FAIL");
}

//
// Core0 main.
//
int z80_test_main(void) {
    z80_gpio_init();

    stdio_init_all();
    cdc_wait_connected();

    printf(
        "\n------ rp2350 start ------\n"
        "CP/M Step 7-5-3-5-2:\n"
        "RAW non-destructive fault injection\n"
        "Test mode: 31\n"
        "Subtest: 2\n"
        "Test address: %08lX\n",
        (unsigned long)M312_ADDRESS);

    z80_pio_init();
    z80_mem_init();
    io_shared_init();

    atomic_store_explicit(
        &z80_reset_request,
        false,
        memory_order_relaxed);

    atomic_store_explicit(
        &z80_restart_request,
        false,
        memory_order_relaxed);

    qmi_init();

    bool flp_ok = flp_service_init();

    printf(
        "Floppy service initialization: %s\n",
        flp_ok ? "PASS" : "FAIL");

    bool raw_ok =
        flp_ok && raw_service_init();

    printf(
        "RAW service initialization: %s\n",
        raw_ok ? "PASS" : "FAIL");

    if (!raw_ok || !m312_all_idle()) {

        printf("MODE 31: Initialization FAIL\n");

        while (true) {

            tud_task();
            tight_loop_contents();
        }
    }

    m312_prepare_memory();

    atomic_store_explicit(
        &m312_done,
        false,
        memory_order_relaxed);

    printf("Launching Core1 test...\n");

    uint32_t start = time_us_32();

    multicore_launch_core1(
        m312_core1_entry);

    bool timeout = false;

    while (!atomic_load_explicit(
        &m312_done,
        memory_order_acquire)) {

        m312_poll();

        if ((uint32_t)(time_us_32() - start) >= M312_TIMEOUT_US) {

            timeout = true;
            break;
        }
    }

    if (timeout) {

        //
        // Do not reset Core1.
        // Do not clear flags or ownership.
        // Keep services running.
        //
        while (!atomic_load_explicit(
            &m312_done,
            memory_order_acquire)) {

            m312_poll();
        }

        m312_check(
            "Overall test timeout",
            false);
    }

    uint32_t elapsed =
        (uint32_t)(time_us_32() - start);

    m312_final_checks();

    m312_print_results();

    printf(
        "Total elapsed=%lu us\n",
        (unsigned long)elapsed);

    while (true) {

        tud_task();
        tight_loop_contents();
    }
}

#endif // MODE 31 SUBTEST 2
#if Z80_TEST_8_3_MODE == 31 && RAW31_SUBTEST == 3

#define M313_TIMEOUT_US 30000000u
#define M313_LOG_MAX 256u

#define M313_DRIVE 1u
#define M313_OFFSET 0x0003F000u
#define M313_ADDRESS 0x003FF000u

#define M313_NUM_PAGES 16u
#define M313_ORIGINAL_CRC 0x8DA151AFu

_Static_assert(
    FLASH_SIZE == 0x00400000u,
    "MODE31 requires 4 MiB Flash");

_Static_assert(
    DRIVE_B_SIZE == 0x00040000u,
    "MODE31 requires 256 KiB Drive B");

_Static_assert(
    M313_OFFSET == DRIVE_B_SIZE - RAW_BLOCK_SIZE,
    "Invalid test offset");

_Static_assert(
    FLASH_SIZE - DRIVE_B_SIZE + M313_OFFSET == M313_ADDRESS,
    "Invalid test address");

_Static_assert(
    PAGE_SIZE == 256u &&
        RAW_BLOCK_SIZE == PAGE_SIZE * M313_NUM_PAGES,
    "Invalid page geometry");

static uint8_t m313_original[RAW_BLOCK_SIZE];
static uint8_t m313_expected[RAW_BLOCK_SIZE];

typedef struct {
    const char *label;
    bool pass;
    uint32_t actual;
    uint32_t expected;
} m313_log_t;

static m313_log_t m313_log[M313_LOG_MAX];

static uint32_t m313_checks;
static uint32_t m313_errors;

static atomic_bool m313_done;

static bool m313_session;
static bool m313_backup_valid;
static bool m313_write_attempted;

static uint32_t m313_original_crc;
static uint32_t m313_restored_crc;

static raw_test_stats_t m313_final_stats;

static bool m313_check_value(
    const char *label,
    uint32_t actual,
    uint32_t expected) {
    bool pass = actual == expected;

    if (m313_checks >= M313_LOG_MAX) {

        ++m313_errors;
        return false;
    }

    m313_log_t *p =
        &m313_log[m313_checks++];

    p->label = label;
    p->pass = pass;
    p->actual = actual;
    p->expected = expected;

    if (!pass)
        ++m313_errors;

    return pass;
}

static bool m313_check(
    const char *label,
    bool pass) {
    return m313_check_value(
        label, pass ? 1u : 0u, 1u);
}

static bool m313_flags_idle(void) {
    return raw_flag_load(&raw_shared.trigger) == 0u &&
           raw_flag_load(&raw_shared.ack) == 0u &&
           raw_flag_load(&raw_shared.result) == 0u;
}

static bool m313_result(
    const char *label,
    uint32_t error,
    uint32_t expected_error,
    uint32_t expected_detail) {
    bool ok = m313_check_value(
        label,
        error,
        expected_error);

    ok = m313_check_value(
             "RAW detail",
             raw_get_detail(),
             expected_detail) &&
         ok;

    ok = m313_check(
             "RAW handshake idle",
             m313_flags_idle()) &&
         ok;

    return ok;
}

static bool m313_owner_raw(void) {
    return m313_check(
        "RAW owner retained",
        flash_owner_get() == FLASH_OWNER_RAW);
}

static bool m313_read(
    const char *label) {
    return m313_result(
        label,
        raw_read(
            M313_OFFSET,
            RAW_BLOCK_SIZE),
        RAW_ERR_OK,
        0u);
}

static bool m313_prepare(void) {
    uint32_t error =
        raw_acquire(M313_DRIVE);

    if (error == RAW_ERR_OK)
        m313_session = true;

    if (!m313_result(
            "A: ACQUIRE Drive B",
            error,
            RAW_ERR_OK, 0u))
        return false;

    if (!m313_read(
            "A: Original block READ"))
        return false;

    memcpy(
        m313_original,
        raw_buffer,
        RAW_BLOCK_SIZE);

    m313_original_crc =
        crc32_compute(
            m313_original,
            RAW_BLOCK_SIZE);

    if (!m313_check_value(
            "A: Known original CRC32",
            m313_original_crc,
            M313_ORIGINAL_CRC))
        return false;

    memset(
        raw_buffer,
        0xA5,
        RAW_BLOCK_SIZE);

    if (!m313_read(
            "A: Backup confirmation READ"))
        return false;

    if (!m313_check(
            "A: Backup data comparison",
            memcmp(
                raw_buffer,
                m313_original,
                RAW_BLOCK_SIZE) == 0))
        return false;

    m313_backup_valid = true;

    return m313_check(
        "A: Backup valid",
        m313_backup_valid);
}

static bool m313_check_delta(
    const raw_test_stats_t *before,
    const raw_test_stats_t *after,
    uint32_t hits,
    uint32_t erases,
    uint32_t programs,
    uint32_t verify_reads) {
    bool ok = m313_check_value(
        "Fault pending",
        after->fault_pending,
        RAW_TEST_FAULT_NONE);

    ok = m313_check_value(
             "Fault hit delta",
             after->fault_hit_count -
                 before->fault_hit_count,
             hits) &&
         ok;

    ok = m313_check_value(
             "Normal READ issue delta",
             after->read_issue_count -
                 before->read_issue_count,
             0u) &&
         ok;

    ok = m313_check_value(
             "Tail READ issue delta",
             after->tail_read_issue_count -
                 before->tail_read_issue_count,
             0u) &&
         ok;

    ok = m313_check_value(
             "ERASE state entry delta",
             after->erase_enter_count -
                 before->erase_enter_count,
             erases) &&
         ok;

    ok = m313_check_value(
             "ERASE issue delta",
             after->erase_issue_count -
                 before->erase_issue_count,
             erases) &&
         ok;

    ok = m313_check_value(
             "PROGRAM issue delta",
             after->program_issue_count -
                 before->program_issue_count,
             programs) &&
         ok;

    ok = m313_check_value(
             "Verify READ issue delta",
             after->verify_read_issue_count -
                 before->verify_read_issue_count,
             verify_reads) &&
         ok;

    return ok;
}

typedef struct {
    const char *label;

    raw_test_fault_t fault;

    uint32_t fault_page;

    uint32_t expected_error;
    uint32_t expected_detail;

    uint32_t expected_programs;
    uint32_t expected_verify_reads;

    uint8_t seed;

} m313_case_t;

static const m313_case_t m313_cases[] = {

    {"G1: ERASE completion fault",
     RAW_TEST_FAULT_ERASE,
     0u,
     RAW_ERR_ERASE, 2u,
     0u, 0u,
     0x11u},

    {"G2: PROGRAM page 1 fault",
     RAW_TEST_FAULT_PROGRAM,
     1u,
     RAW_ERR_PROGRAM, 2u,
     1u, 0u,
     0x22u},

    {"G3: PROGRAM page 8 fault",
     RAW_TEST_FAULT_PROGRAM,
     8u,
     RAW_ERR_PROGRAM, 2u,
     8u, 0u,
     0x33u},

    {"G4: Verify READ fault",
     RAW_TEST_FAULT_VERIFY_READ,
     0u,
     RAW_ERR_READ, 2u,
     16u, 1u,
     0x44u},

    {"G5: Verify CRC fault",
     RAW_TEST_FAULT_VERIFY_CRC,
     0u,
     RAW_ERR_VERIFY, 0u,
     16u, 1u,
     0x55u}};

#define M313_NUM_CASES \
    (sizeof(m313_cases) / sizeof(m313_cases[0]))

static uint8_t m313_pattern(
    uint32_t i,
    uint8_t seed) {
    uint8_t value =
        (uint8_t)(i * 29u ^
                  (i >> 8) ^
                  seed);

    //
    // Avoid 0xFF so that a programmed byte
    // is distinguishable from erased Flash.
    //
    if (value == 0xFFu)
        value = 0x7Fu;

    return value;
}

static bool m313_test_case(
    const m313_case_t *test) {
    if (!m313_backup_valid ||
        !m313_session ||
        !m313_flags_idle() ||
        flash_owner_get() != FLASH_OWNER_RAW) {

        return m313_check(
            "WRITE precondition",
            false);
    }

    raw_test_stats_t before;
    raw_test_stats_t after;

    //
    // Prepare full-block WRITE data.
    //
    for (uint32_t i = 0;
         i < RAW_BLOCK_SIZE;
         ++i) {

        m313_expected[i] =
            m313_pattern(i, test->seed);
    }

    memcpy(
        raw_buffer,
        m313_expected,
        RAW_BLOCK_SIZE);

    raw_test_get_stats(&before);

    bool armed;

    if (test->fault ==
        RAW_TEST_FAULT_PROGRAM) {

        armed = raw_test_arm_program(
            test->fault_page);

    } else {

        armed = raw_test_arm(
            test->fault);
    }

    if (!m313_check(
            "Arm fault",
            armed))
        return false;

    //
    // From this point, restoration is required
    // even if the WRITE reports an error.
    //
    m313_write_attempted = true;

    uint32_t error =
        raw_write(
            M313_OFFSET,
            RAW_BLOCK_SIZE);

    bool ok = m313_result(
        test->label,
        error,
        test->expected_error,
        test->expected_detail);

    raw_test_get_stats(&after);

    ok = m313_check_delta(
             &before,
             &after,
             1u,
             1u,
             test->expected_programs,
             test->expected_verify_reads) &&
         ok;

    ok = m313_owner_raw() && ok;

    if (!ok)
        return false;

    //
    // G5: Check that only the injected bit
    // differs in the SRAM verify buffer.
    //
    if (test->fault ==
        RAW_TEST_FAULT_VERIFY_CRC) {

        bool flipped =
            raw_buffer[0] ==
            (uint8_t)(m313_expected[0] ^ 0x01u);

        bool remainder_ok =
            memcmp(
                &raw_buffer[1],
                &m313_expected[1],
                RAW_BLOCK_SIZE - 1u) == 0;

        if (!m313_check(
                "G5: Injected bit flipped",
                flipped))
            return false;

        if (!m313_check(
                "G5: Remaining verify data",
                remainder_ok))
            return false;
    }

    //
    // Independently read physical Flash.
    //
    memset(
        raw_buffer,
        0xA5,
        RAW_BLOCK_SIZE);

    if (!m313_read(
            "Post-fault physical READ"))
        return false;

    uint32_t programmed_length =
        test->expected_programs * PAGE_SIZE;

    //
    // Verify all successfully programmed pages.
    //
    ok = m313_check(
        "Programmed prefix comparison",
        memcmp(
            raw_buffer,
            m313_expected,
            programmed_length) == 0);

    //
    // Verify all remaining pages are erased.
    //
    bool erased = true;

    for (uint32_t i = programmed_length;
         i < RAW_BLOCK_SIZE;
         ++i) {

        if (raw_buffer[i] != 0xFFu) {

            erased = false;
            break;
        }
    }

    ok = m313_check(
             "Unprogrammed tail erased",
             erased) &&
         ok;

    //
    // Whole-block comparison, including
    // both programmed and erased areas.
    //
    memset(
        &m313_expected[programmed_length],
        0xFF,
        RAW_BLOCK_SIZE - programmed_length);

    ok = m313_check(
             "Post-fault whole block comparison",
             memcmp(
                 raw_buffer,
                 m313_expected,
                 RAW_BLOCK_SIZE) == 0) &&
         ok;

    ok = m313_owner_raw() && ok;

    return ok;
}

static bool m313_restore(void) {
    if (!m313_backup_valid ||
        !m313_session ||
        !m313_flags_idle() ||
        flash_owner_get() != FLASH_OWNER_RAW) {

        return m313_check(
            "G6: Restore precondition",
            false);
    }

    //
    // Cancel any unconsumed test fault.
    //
    if (!m313_check(
            "G6: Disarm pending fault",
            raw_test_disarm()))
        return false;

    //
    // Check backup integrity before restoration.
    //
    if (!m313_check_value(
            "G6: Backup CRC32",
            crc32_compute(
                m313_original,
                RAW_BLOCK_SIZE),
            m313_original_crc))
        return false;

    raw_test_stats_t before;
    raw_test_stats_t after;

    raw_test_get_stats(&before);

    memcpy(
        raw_buffer,
        m313_original,
        RAW_BLOCK_SIZE);

    bool ok = m313_result(
        "G6: Restore WRITE",
        raw_write(
            M313_OFFSET,
            RAW_BLOCK_SIZE),
        RAW_ERR_OK,
        0u);

    raw_test_get_stats(&after);

    ok = m313_check_delta(
             &before,
             &after,
             0u, 1u, 16u, 1u) &&
         ok;

    if (!ok)
        return false;

    if (!m313_check(
            "G6: Internal verify comparison",
            memcmp(
                raw_buffer,
                m313_original,
                RAW_BLOCK_SIZE) == 0))
        return false;

    memset(
        raw_buffer,
        0x5A,
        RAW_BLOCK_SIZE);

    if (!m313_read(
            "G6: Restore confirmation READ"))
        return false;

    if (!m313_check(
            "G6: Original block restored",
            memcmp(
                raw_buffer,
                m313_original,
                RAW_BLOCK_SIZE) == 0))
        return false;

    m313_restored_crc =
        crc32_compute(
            raw_buffer,
            RAW_BLOCK_SIZE);

    if (!m313_check_value(
            "G6: Restored CRC32",
            m313_restored_crc,
            m313_original_crc))
        return false;

    //
    // Restoration is confirmed.
    //
    m313_write_attempted = false;

    return true;
}

static void m313_core1_entry(void) {
    bool ok = m313_prepare();

    //
    // Validate fault configuration API.
    //
    if (ok) {

        ok = m313_check(
            "A: PROGRAM page 0 rejected",
            !raw_test_arm_program(0u));
    }

    if (ok) {

        ok = m313_check(
            "A: PROGRAM page 17 rejected",
            !raw_test_arm_program(17u));
    }

    if (ok) {

        ok = m313_check(
            "A: PROGRAM without page rejected",
            !raw_test_arm(
                RAW_TEST_FAULT_PROGRAM));
    }

    //
    // Execute destructive fault cases.
    //
    if (ok) {

        for (uint32_t i = 0;
             i < M313_NUM_CASES;
             ++i) {

            if (!m313_test_case(
                    &m313_cases[i])) {

                ok = false;
                break;
            }
        }
    }

    //
    // Always attempt restoration after
    // destructive access, even on test failure.
    //
    if (m313_write_attempted) {

        bool restored =
            m313_restore();

        ok = restored && ok;
    }

    //
    // Release only when no restoration
    // is outstanding.
    //
    if (m313_session &&
        !m313_write_attempted &&
        m313_flags_idle()) {

        bool disarmed =
            raw_test_disarm();

        ok = m313_check(
                 "Final fault disarm",
                 disarmed) &&
             ok;

        if (disarmed) {

            uint32_t error =
                raw_release();

            if (error == RAW_ERR_OK)
                m313_session = false;

            ok = m313_result(
                     "Final RELEASE",
                     error,
                     RAW_ERR_OK,
                     0u) &&
                 ok;
        }
    }

    raw_test_get_stats(
        &m313_final_stats);

    m313_check(
        "Core1 test completion",
        ok &&
            !m313_session &&
            !m313_write_attempted);

    atomic_store_explicit(
        &m313_done,
        true,
        memory_order_release);

    while (true)
        tight_loop_contents();
}

static void m313_poll(void) {
    tud_task();

    cdc_send_poll();
    cdc_receive_poll();

    pt_qmi_flash_poll();
    pt_qmi_floppy_poll();

    flp_service_poll();
    raw_service_poll();

    tight_loop_contents();
}

static bool m313_all_idle(void) {
    return raw_service_is_idle() &&
           !raw_service_has_session() &&
           flash_owner_get() == FLASH_OWNER_NONE &&
           pt_issue_ready() &&
           pt_floppy_issue_ready() &&
           flp_service_is_idle();
}

static uint8_t m313_memory_pattern(
    uint32_t i) {
    return (uint8_t)(i ^ (i >> 8) ^ 0xC3u);
}

static void m313_prepare_memory(void) {
    for (uint32_t i = 0;
         i < 65536u;
         ++i) {

        mem[i] =
            m313_memory_pattern(i);
    }
}

static bool m313_memory_retained(void) {
    for (uint32_t i = 0;
         i < 65536u;
         ++i) {

        if (mem[i] !=
            m313_memory_pattern(i))
            return false;
    }

    return true;
}

static void m313_final_checks(void) {
    const raw_test_stats_t *s =
        &m313_final_stats;

    m313_check_value(
        "H: Total fault hits",
        s->fault_hit_count,
        5u);

    m313_check_value(
        "H: Total normal READ issues",
        s->read_issue_count,
        8u);

    m313_check_value(
        "H: Total tail READ issues",
        s->tail_read_issue_count,
        0u);

    m313_check_value(
        "H: Total ERASE state entries",
        s->erase_enter_count,
        6u);

    m313_check_value(
        "H: Total ERASE issues",
        s->erase_issue_count,
        6u);

    m313_check_value(
        "H: Total PROGRAM issues",
        s->program_issue_count,
        57u);

    m313_check_value(
        "H: Total Verify READ issues",
        s->verify_read_issue_count,
        3u);

    m313_check_value(
        "H: Final fault pending",
        s->fault_pending,
        RAW_TEST_FAULT_NONE);

    m313_check(
        "H: Backup valid",
        m313_backup_valid);

    m313_check(
        "H: Restoration confirmed",
        m313_backup_valid &&
            !m313_write_attempted &&
            m313_restored_crc ==
                m313_original_crc);

    m313_check(
        "H: 64 KiB main memory retention",
        m313_memory_retained());

    m313_check(
        "H: Final all idle",
        m313_all_idle());
}

static void m313_print_results(void) {
    for (uint32_t i = 0;
         i < m313_checks;
         ++i) {

        const m313_log_t *p =
            &m313_log[i];

        printf(
            "   %s: %s"
            " (actual=%lu expected=%lu)\n",
            p->label,
            p->pass ? "PASS" : "FAIL",
            (unsigned long)p->actual,
            (unsigned long)p->expected);
    }

    const raw_test_stats_t *s =
        &m313_final_stats;

    printf(
        "\nFault injection statistics:\n"
        "   Fault hits=%lu\n"
        "   Fault pending=%lu\n"
        "   Normal READ issues=%lu\n"
        "   Tail READ issues=%lu\n"
        "   ERASE state entries=%lu\n"
        "   ERASE issues=%lu\n"
        "   PROGRAM issues=%lu\n"
        "   Verify READ issues=%lu\n",
        (unsigned long)s->fault_hit_count,
        (unsigned long)s->fault_pending,
        (unsigned long)s->read_issue_count,
        (unsigned long)s->tail_read_issue_count,
        (unsigned long)s->erase_enter_count,
        (unsigned long)s->erase_issue_count,
        (unsigned long)s->program_issue_count,
        (unsigned long)s->verify_read_issue_count);

    printf(
        "\nOriginal CRC32=%08lX\n"
        "Restored CRC32=%08lX\n",
        (unsigned long)m313_original_crc,
        (unsigned long)m313_restored_crc);

    if (m313_write_attempted) {

        printf(
            "\n"
            "WARNING: FLASH RESTORATION "
            "NOT CONFIRMED!\n"
            "Original backup remains in SRAM.\n"
            "DO NOT RESET OR POWER OFF.\n");
    }

    printf(
        "\nChecks=%lu errors=%lu\n",
        (unsigned long)m313_checks,
        (unsigned long)m313_errors);

    printf(
        "MODE 31 SUBTEST 3: %s\n",
        m313_errors == 0u &&
                !m313_write_attempted
            ? "ALL PASS"
            : "FAIL");
}

int z80_test_main(void) {
    z80_gpio_init();

    stdio_init_all();
    cdc_wait_connected();

    printf(
        "\n------ rp2350 start ------\n"
        "CP/M Step 7-5-3-5-3:\n"
        "RAW destructive fault injection\n"
        "Test mode: 31\n"
        "Subtest: 3\n"
        "Test address: %08lX\n"
        "DO NOT RESET OR POWER OFF "
        "DURING TEST\n",
        (unsigned long)M313_ADDRESS);

    z80_pio_init();
    z80_mem_init();
    io_shared_init();

    atomic_store_explicit(
        &z80_reset_request,
        false,
        memory_order_relaxed);

    atomic_store_explicit(
        &z80_restart_request,
        false,
        memory_order_relaxed);

    qmi_init();

    bool flp_ok = flp_service_init();

    printf(
        "Floppy service initialization: %s\n",
        flp_ok ? "PASS" : "FAIL");

    bool raw_ok =
        flp_ok && raw_service_init();

    printf(
        "RAW service initialization: %s\n",
        raw_ok ? "PASS" : "FAIL");

    if (!raw_ok || !m313_all_idle()) {

        printf("MODE 31: Initialization FAIL\n");

        while (true) {

            tud_task();
            tight_loop_contents();
        }
    }

    m313_prepare_memory();

    atomic_store_explicit(
        &m313_done,
        false,
        memory_order_relaxed);

    printf("Launching Core1 test...\n");

    uint32_t start = time_us_32();

    multicore_launch_core1(
        m313_core1_entry);

    bool timeout = false;

    while (!atomic_load_explicit(
        &m313_done,
        memory_order_acquire)) {

        m313_poll();

        if ((uint32_t)(time_us_32() - start) >= M313_TIMEOUT_US) {

            timeout = true;
            break;
        }
    }

    if (timeout) {

        //
        // Preserve the original backup.
        // Do not reset Core1 or clear ownership.
        //
        while (!atomic_load_explicit(
            &m313_done,
            memory_order_acquire)) {

            m313_poll();
        }

        m313_check(
            "Overall test timeout",
            false);
    }

    uint32_t elapsed =
        (uint32_t)(time_us_32() - start);

    m313_final_checks();

    m313_print_results();

    printf(
        "Total elapsed=%lu us\n",
        (unsigned long)elapsed);

    while (true) {

        tud_task();

        tight_loop_contents();
    }
}

#endif // MODE 31 SUBTEST 3
//
// MODE 32:
// CP/M Step 7-5-4-2:
// CRC16 / decimal parsing test.
//

#if Z80_TEST_8_3_MODE == 32

#define M32_SENTINEL 0xA5A55A5Au
#define M32_BUFFER_SIZE 1024u

static uint32_t m32_checks;
static uint32_t m32_errors;

//
// One extra byte at each end for unaligned
// access and buffer retention tests.
//
_Alignas(4) static uint8_t
    m32_buffer[M32_BUFFER_SIZE + 2u];

static uint8_t
    m32_backup[sizeof(m32_buffer)];

//
// Common check functions.
//
static void m32_check(
    const char *name,
    bool ok) {
    ++m32_checks;

    if (!ok) {

        ++m32_errors;
        printf("   FAIL: %s\n", name);
    }
}

static void m32_check_crc(
    const char *name,
    uint16_t actual,
    uint16_t expected) {
    m32_check(name, actual == expected);

    if (actual != expected) {

        printf(
            "         actual=%04X expected=%04X\n",
            (unsigned int)actual,
            (unsigned int)expected);
    }
}

static void m32_group_result(
    uint32_t checks_before,
    uint32_t errors_before) {
    uint32_t checks =
        m32_checks - checks_before;

    uint32_t errors =
        m32_errors - errors_before;

    printf(
        "   Checks=%lu errors=%lu %s\n",
        (unsigned long)checks,
        (unsigned long)errors,
        errors == 0u ? "PASS" : "FAIL");
}

//
// A: CRC16 basic API.
//
static void m32_test_a(void) {
    printf("\nA: CRC16 basic API\n");

    uint32_t checks = m32_checks;
    uint32_t errors = m32_errors;

    static const char text[] = "123456789";

    m32_check_crc(
        "Initial value",
        crc16_init(),
        0x0000u);

    m32_check_crc(
        "Finish identity",
        crc16_finish(0xA55Au),
        0xA55Au);

    m32_check_crc(
        "Empty NULL buffer",
        crc16_compute(NULL, 0u),
        0x0000u);

    m32_check_crc(
        "Empty non-NULL buffer",
        crc16_compute(text, 0u),
        0x0000u);

    m32_check_crc(
        "Zero-length update",
        crc16_update(0xA55Au, NULL, 0u),
        0xA55Au);

    m32_check_crc(
        "Standard check value",
        crc16_compute(text, sizeof(text) - 1u),
        0x31C3u);

    uint16_t crc = crc16_init();

    crc = crc16_update(
        crc, text, sizeof(text) - 1u);

    crc = crc16_finish(crc);

    m32_check_crc(
        "Init/update/finish",
        crc,
        0x31C3u);

    m32_group_result(checks, errors);
}

//
// B: Independent CRC16 test vectors.
//
// Expected values generated by Python:
// binascii.crc_hqx(data, 0)
//
static void m32_test_b(void) {
    printf("\nB: Independent CRC16 vectors\n");

    uint32_t checks = m32_checks;
    uint32_t errors = m32_errors;

    memset(m32_buffer, 0x00, M32_BUFFER_SIZE);

    m32_check_crc(
        "128 bytes 00",
        crc16_compute(m32_buffer, 128u),
        0x0000u);

    m32_check_crc(
        "1024 bytes 00",
        crc16_compute(m32_buffer, 1024u),
        0x0000u);

    memset(m32_buffer, 0xFF, M32_BUFFER_SIZE);

    m32_check_crc(
        "128 bytes FF",
        crc16_compute(m32_buffer, 128u),
        0xEDA9u);

    m32_check_crc(
        "1024 bytes FF",
        crc16_compute(m32_buffer, 1024u),
        0xC084u);

    for (size_t i = 0;
         i < M32_BUFFER_SIZE;
         ++i) {

        m32_buffer[i] = (uint8_t)i;
    }

    m32_check_crc(
        "128 bytes increment",
        crc16_compute(m32_buffer, 128u),
        0xE80Au);

    m32_check_crc(
        "1024 bytes increment",
        crc16_compute(m32_buffer, 1024u),
        0xC2E0u);

    m32_group_result(checks, errors);
}

//
// C: Split / byte-by-byte CRC16.
//
static void m32_test_c(void) {
    printf("\nC: CRC16 incremental update\n");

    uint32_t checks = m32_checks;
    uint32_t errors = m32_errors;

    for (size_t i = 0;
         i < M32_BUFFER_SIZE;
         ++i) {

        m32_buffer[i] = (uint8_t)i;
    }

    //
    // Every possible two-part split
    // of a 128-byte packet.
    //
    for (size_t split = 0;
         split <= 128u;
         ++split) {

        uint16_t crc = crc16_init();

        crc = crc16_update(
            crc,
            m32_buffer,
            split);

        crc = crc16_update(
            crc,
            &m32_buffer[split],
            128u - split);

        crc = crc16_finish(crc);

        m32_check_crc(
            "128-byte split",
            crc,
            0xE80Au);

        if (crc != 0xE80Au) {

            printf(
                "         split=%lu\n",
                (unsigned long)split);
        }
    }

    //
    // Selected boundaries of a 1K packet.
    //
    static const size_t splits[] = {
        0u, 1u,
        127u, 128u, 129u,
        255u, 256u, 257u,
        511u, 512u, 513u,
        1023u, 1024u};

    for (size_t i = 0;
         i < sizeof(splits) / sizeof(splits[0]);
         ++i) {

        size_t split = splits[i];

        uint16_t crc = crc16_init();

        crc = crc16_update(
            crc,
            m32_buffer,
            split);

        crc = crc16_update(
            crc,
            &m32_buffer[split],
            1024u - split);

        crc = crc16_finish(crc);

        m32_check_crc(
            "1024-byte split",
            crc,
            0xC2E0u);

        if (crc != 0xC2E0u) {

            printf(
                "         split=%lu\n",
                (unsigned long)split);
        }
    }

    //
    // One-byte updates.
    //
    uint16_t crc = crc16_init();

    for (size_t i = 0; i < 128u; ++i) {

        crc = crc16_update(
            crc, &m32_buffer[i], 1u);
    }

    m32_check_crc(
        "128-byte one-byte updates",
        crc16_finish(crc),
        0xE80Au);

    crc = crc16_init();

    for (size_t i = 0; i < 1024u; ++i) {

        crc = crc16_update(
            crc, &m32_buffer[i], 1u);
    }

    m32_check_crc(
        "1024-byte one-byte updates",
        crc16_finish(crc),
        0xC2E0u);

    m32_group_result(checks, errors);
}

//
// D: Unaligned input / input retention.
//
static void m32_test_d(void) {
    printf("\nD: CRC16 unaligned / retention\n");

    uint32_t checks = m32_checks;
    uint32_t errors = m32_errors;

    uint8_t *data = &m32_buffer[1];

    m32_buffer[0] = 0xA5u;
    m32_buffer[M32_BUFFER_SIZE + 1u] = 0x5Au;

    for (size_t i = 0;
         i < M32_BUFFER_SIZE;
         ++i) {

        data[i] = (uint8_t)i;
    }

    memcpy(
        m32_backup,
        m32_buffer,
        sizeof(m32_buffer));

    m32_check(
        "Unaligned test address",
        ((uintptr_t)data & 3u) != 0u);

    m32_check_crc(
        "Unaligned 128 bytes",
        crc16_compute(data, 128u),
        0xE80Au);

    m32_check(
        "128-byte input retention",
        memcmp(
            m32_buffer,
            m32_backup,
            sizeof(m32_buffer)) == 0);

    m32_check_crc(
        "Unaligned 1024 bytes",
        crc16_compute(data, 1024u),
        0xC2E0u);

    m32_check(
        "1024-byte input retention",
        memcmp(
            m32_buffer,
            m32_backup,
            sizeof(m32_buffer)) == 0);

    uint16_t crc = crc16_init();

    crc = crc16_update(crc, data, 127u);
    crc = crc16_update(crc, data + 127u, 897u);

    m32_check_crc(
        "Unaligned incremental update",
        crc16_finish(crc),
        0xC2E0u);

    m32_check(
        "Incremental input retention",
        memcmp(
            m32_buffer,
            m32_backup,
            sizeof(m32_buffer)) == 0);

    m32_check(
        "Leading guard",
        m32_buffer[0] == 0xA5u);

    m32_check(
        "Trailing guard",
        m32_buffer[M32_BUFFER_SIZE + 1u] == 0x5Au);

    m32_group_result(checks, errors);
}

//
// Decimal parsing test helpers.
//
static void m32_parse_ok(
    const char *name,
    const char *text,
    size_t length,
    uint32_t expected) {
    uint32_t value = M32_SENTINEL;

    bool ok = parse_decimal_u32(
        text, length, &value);

    m32_check(name, ok);

    m32_check(
        "Parsed value",
        value == expected);

    if (!ok || value != expected) {

        printf(
            "         %s: value=%lu expected=%lu\n",
            name,
            (unsigned long)value,
            (unsigned long)expected);
    }
}

static void m32_parse_fail(
    const char *name,
    const char *text,
    size_t length) {
    uint32_t value = M32_SENTINEL;

    bool ok = parse_decimal_u32(
        text, length, &value);

    m32_check(name, !ok);

    m32_check(
        "Output retention on failure",
        value == M32_SENTINEL);
}

#define M32_PARSE_OK(text, expected) \
    m32_parse_ok(                    \
        #text,                       \
        text,                        \
        sizeof(text) - 1u,           \
        expected)

#define M32_PARSE_FAIL(text) \
    m32_parse_fail(          \
        #text,               \
        text,                \
        sizeof(text) - 1u)

//
// E: Normal decimal parsing.
//
static void m32_test_e(void) {
    printf("\nE: Decimal parsing normal cases\n");

    uint32_t checks = m32_checks;
    uint32_t errors = m32_errors;

    M32_PARSE_OK("0", 0u);
    M32_PARSE_OK("1", 1u);
    M32_PARSE_OK("9", 9u);
    M32_PARSE_OK("10", 10u);
    M32_PARSE_OK("128", 128u);
    M32_PARSE_OK("129", 129u);
    M32_PARSE_OK("256", 256u);
    M32_PARSE_OK("1024", 1024u);
    M32_PARSE_OK("128000", 128000u);
    M32_PARSE_OK("256256", 256256u);
    M32_PARSE_OK("262016", 262016u);
    M32_PARSE_OK("262144", 262144u);

    M32_PARSE_OK("0000", 0u);
    M32_PARSE_OK("000128", 128u);

    //
    // Explicit-length input without NUL.
    //
    char raw[] = {'1', '2', '8'};

    m32_parse_ok(
        "Non-NUL-terminated input",
        raw,
        sizeof(raw),
        128u);

    m32_check(
        "Non-NUL input retention",
        memcmp(raw, "128", sizeof(raw)) == 0);

    //
    // Parse a substring of metadata.
    //
    char metadata[] = "FD1:256256,test.dsk";

    m32_parse_ok(
        "Metadata substring",
        &metadata[4],
        6u,
        256256u);

    m32_check(
        "Metadata input retention",
        strcmp(
            metadata,
            "FD1:256256,test.dsk") == 0);

    m32_group_result(checks, errors);
}

//
// F: Decimal parsing boundaries.
//
static void m32_test_f(void) {
    printf("\nF: Decimal parsing boundaries\n");

    uint32_t checks = m32_checks;
    uint32_t errors = m32_errors;

    M32_PARSE_OK("2147483647", 2147483647u);
    M32_PARSE_OK("2147483648", 2147483648u);

    M32_PARSE_OK("4294967294", UINT32_MAX - 1u);
    M32_PARSE_OK("4294967295", UINT32_MAX);

    M32_PARSE_OK("0004294967295", UINT32_MAX);

    M32_PARSE_OK(
        "00000000000000000000000000000000",
        0u);

    M32_PARSE_FAIL("4294967296");
    M32_PARSE_FAIL("4294967299");
    M32_PARSE_FAIL("42949672950");
    M32_PARSE_FAIL("9999999999");
    M32_PARSE_FAIL("18446744073709551615");
    M32_PARSE_FAIL("0004294967296");

    m32_group_result(checks, errors);
}

//
// G: Invalid input / NULL / retention.
//
static void m32_test_g(void) {
    printf("\nG: Decimal parsing invalid cases\n");

    uint32_t checks = m32_checks;
    uint32_t errors = m32_errors;

    M32_PARSE_FAIL("");
    M32_PARSE_FAIL(" ");
    M32_PARSE_FAIL(" 128");
    M32_PARSE_FAIL("128 ");
    M32_PARSE_FAIL("12 8");
    M32_PARSE_FAIL("+128");
    M32_PARSE_FAIL("-128");
    M32_PARSE_FAIL("0x80");
    M32_PARSE_FAIL("12.8");
    M32_PARSE_FAIL("128,");
    M32_PARSE_FAIL("abc");
    M32_PARSE_FAIL("12a8");
    M32_PARSE_FAIL("128\r");
    M32_PARSE_FAIL("128\n");
    M32_PARSE_FAIL("\t128");

    m32_parse_fail(
        "NULL text / nonzero length",
        NULL,
        3u);

    m32_parse_fail(
        "NULL text / zero length",
        NULL,
        0u);

    m32_parse_fail(
        "Non-NULL text / zero length",
        "128",
        0u);

    m32_check(
        "NULL output",
        !parse_decimal_u32("128", 3u, NULL));

    m32_check(
        "NULL text and output",
        !parse_decimal_u32(NULL, 0u, NULL));

    //
    // Embedded NUL is not a decimal digit.
    //
    char embedded_nul[] = {
        '1', '2', '\0', '8'};

    m32_parse_fail(
        "Embedded NUL",
        embedded_nul,
        sizeof(embedded_nul));

    //
    // Non-ASCII input.
    //
    char non_ascii[] = {
        '1', (char)0xFFu, '8'};

    m32_parse_fail(
        "Non-ASCII FF",
        non_ascii,
        sizeof(non_ascii));

    //
    // Invalid input must remain unchanged.
    //
    char invalid[] = "12a8";

    m32_parse_fail(
        "Invalid writable input",
        invalid,
        sizeof(invalid) - 1u);

    m32_check(
        "Invalid input retention",
        strcmp(invalid, "12a8") == 0);

    m32_group_result(checks, errors);
}

//
// H: CRC16 execution time.
//
// Timing is informational.
// No fixed performance threshold.
//
static void m32_test_h(void) {
    printf("\nH: CRC16 execution time\n");

    uint32_t checks = m32_checks;
    uint32_t errors = m32_errors;

    for (size_t i = 0;
         i < M32_BUFFER_SIZE;
         ++i) {

        m32_buffer[i] = (uint8_t)i;
    }

    static const size_t lengths[] = {
        128u, 1024u};

    static const uint16_t expected[] = {
        0xE80Au, 0xC2E0u};

    const uint32_t repeat = 100u;

    for (size_t i = 0;
         i < sizeof(lengths) / sizeof(lengths[0]);
         ++i) {

        uint32_t bad = 0u;

        uint32_t start = time_us_32();

        for (uint32_t n = 0;
             n < repeat;
             ++n) {

            uint16_t crc = crc16_compute(
                m32_buffer, lengths[i]);

            if (crc != expected[i]) {

                ++bad;
            }
        }

        uint32_t elapsed =
            (uint32_t)(time_us_32() - start);

        m32_check(
            "Repeated CRC16 calculation",
            bad == 0u);

        uint64_t throughput = 0u;

        if (elapsed != 0u) {

            throughput =
                (uint64_t)lengths[i] *
                repeat *
                1000000u / elapsed;
        }

        printf(
            "   Length=%lu B repeat=%lu\n"
            "   Total=%lu us average=%lu.%02lu us\n"
            "   Throughput=%" PRIu64 " B/s\n",
            (unsigned long)lengths[i],
            (unsigned long)repeat,
            (unsigned long)elapsed,
            (unsigned long)(elapsed / repeat),
            (unsigned long)(elapsed % repeat),
            throughput);

        tud_task();
    }

    m32_group_result(checks, errors);
}

//
// MODE 32 main.
//
int z80_test_main(void) {
    //
    // Keep external Z80 in RESET.
    //
    z80_gpio_init();

    //
    // USB CDC only.
    //
    stdio_init_all();
    cdc_wait_connected();

    printf(
        "\n------ rp2350 start ------\n"
        "CP/M Step 7-5-4-2:\n"
        "CRC16 / decimal parsing test\n"
        "Test mode: 32\n");

    m32_checks = 0u;
    m32_errors = 0u;

    uint32_t start = time_us_32();

    m32_test_a();
    tud_task();

    m32_test_b();
    tud_task();

    m32_test_c();
    tud_task();

    m32_test_d();
    tud_task();

    m32_test_e();
    tud_task();

    m32_test_f();
    tud_task();

    m32_test_g();
    tud_task();

    m32_test_h();
    tud_task();

    uint32_t elapsed =
        (uint32_t)(time_us_32() - start);

    printf(
        "\nChecks=%lu errors=%lu\n"
        "Total elapsed=%lu us\n"
        "MODE 32: %s\n",
        (unsigned long)m32_checks,
        (unsigned long)m32_errors,
        (unsigned long)elapsed,
        m32_errors == 0u ? "ALL PASS" : "FAIL");

    while (true) {

        tud_task();
        tight_loop_contents();
    }
}

#undef M32_PARSE_OK
#undef M32_PARSE_FAIL
#undef M32_SENTINEL
#undef M32_BUFFER_SIZE

#endif // MODE 32
//
// MODE 33:
// CP/M Step 7-5-4-3:
// Disk metadata pure function test.
//

#if Z80_TEST_8_3_MODE == 33

#define M33_GUARD 0xA5u
#define M33_SENTINEL 0x5Au

#define M33_MAX_SIZE(capacity)           \
    (((capacity) - DISK_METADATA_SIZE) / \
     DISK_IMAGE_SIZE_UNIT * DISK_IMAGE_SIZE_UNIT)

//
// These independent test vectors assume
// the current 256 KiB drive configuration.
//
_Static_assert(
    DRIVE_A_SIZE == 262144u &&
        DRIVE_B_SIZE == 262144u,
    "MODE 33 vectors require 256 KiB drives");

static uint32_t m33_checks;
static uint32_t m33_errors;

//
// Independent expected record.
//
typedef struct {

    uint32_t size;
    const char *filename;
    const char *record;

} m33_vector_t;

static const m33_vector_t m33_vectors[] = {

    {128u,
     "",
     "FD1:128,,D217"},

    {256256u,
     "drive-a.dsk",
     "FD1:256256,drive-a.dsk,7947"},

    {262016u,
     "cpm20261212.dsk",
     "FD1:262016,cpm20261212.dsk,D0F3"},

    {256256u,
     "",
     "FD1:256256,,930E"}};

//
// Common check functions.
//
static void m33_check(
    const char *name,
    bool ok) {
    ++m33_checks;

    if (!ok) {

        ++m33_errors;

        printf("   FAIL: %s\n", name);
    }
}

static void m33_check_result(
    const char *name,
    disk_metadata_result_t actual,
    disk_metadata_result_t expected) {
    m33_check(name, actual == expected);

    if (actual != expected) {

        printf(
            "         actual=%u expected=%u\n",
            (unsigned int)actual,
            (unsigned int)expected);
    }
}

static void m33_group_result(
    uint32_t checks_before,
    uint32_t errors_before) {
    uint32_t checks =
        m33_checks - checks_before;

    uint32_t errors =
        m33_errors - errors_before;

    printf(
        "   Checks=%lu errors=%lu %s\n",
        (unsigned long)checks,
        (unsigned long)errors,
        errors == 0u ? "PASS" : "FAIL");
}

//
// Check whether all bytes have the given value.
//
static bool m33_all_bytes(
    const void *buffer,
    size_t length,
    uint8_t value) {
    const uint8_t *p = buffer;

    for (size_t i = 0; i < length; ++i) {

        if (p[i] != value) {

            return false;
        }
    }

    return true;
}

//
// Construct logical metadata for testing.
//
// The caller supplies a filename of at most
// DISK_METADATA_FILENAME_MAX characters.
//
static void m33_make_metadata(
    disk_metadata_t *metadata,
    uint32_t size,
    const char *filename) {
    memset(metadata, 0, sizeof(*metadata));

    metadata->size = size;

    memcpy(
        metadata->filename,
        filename,
        strlen(filename) + 1u);
}

//
// Construct a raw record from a fixed,
// independently generated ASCII string.
//
// No production Encode or CRC16 function
// is used here.
//
static void m33_make_record(
    uint8_t buffer[DISK_METADATA_SIZE],
    const char *record) {
    size_t length = strlen(record) + 1u;

    memset(buffer, 0xFF, DISK_METADATA_SIZE);

    if (length > DISK_METADATA_SIZE) {

        panic("MODE 33 test record too long");
    }

    memcpy(buffer, record, length);
}

//
// Compare logical metadata.
//
// Do not depend on structure padding.
//
static bool m33_metadata_matches(
    const disk_metadata_t *metadata,
    uint32_t size,
    const char *filename) {
    size_t length = strlen(filename);

    return metadata->size == size &&
           length <= DISK_METADATA_FILENAME_MAX &&
           memcmp(
               metadata->filename,
               filename,
               length + 1u) == 0;
}

//
// Validate and check input retention.
//
static void m33_validate_case(
    const char *name,
    uint32_t drive,
    const disk_metadata_t *metadata,
    disk_metadata_result_t expected) {
    uint8_t backup[sizeof(*metadata)];

    memcpy(backup, metadata, sizeof(backup));

    m33_check_result(
        name,
        disk_metadata_validate(drive, metadata),
        expected);

    m33_check(
        "Validate input retention",
        memcmp(
            backup,
            metadata,
            sizeof(backup)) == 0);
}

//
// Decode and check input retention.
//
// Output must remain unchanged on failure.
//
static void m33_decode_case(
    const char *name,
    uint32_t drive,
    const uint8_t buffer[DISK_METADATA_SIZE],
    disk_metadata_result_t expected,
    uint32_t size,
    const char *filename) {
    uint8_t backup[DISK_METADATA_SIZE];

    memcpy(backup, buffer, sizeof(backup));

    disk_metadata_t metadata;

    memset(
        &metadata,
        M33_SENTINEL,
        sizeof(metadata));

    disk_metadata_result_t result =
        disk_metadata_decode(
            drive, buffer, &metadata);

    m33_check_result(name, result, expected);

    m33_check(
        "Decode input retention",
        memcmp(
            buffer,
            backup,
            sizeof(backup)) == 0);

    if (expected == DISK_METADATA_OK) {

        m33_check(
            "Decoded metadata",
            result == DISK_METADATA_OK &&
                m33_metadata_matches(
                    &metadata, size, filename));

    } else {

        m33_check(
            "Decode failure output retention",
            m33_all_bytes(
                &metadata,
                sizeof(metadata),
                M33_SENTINEL));
    }
}

//
// Encode and check output retention on failure.
//
static void m33_encode_fail(
    const char *name,
    uint32_t drive,
    const disk_metadata_t *metadata,
    disk_metadata_result_t expected) {
    uint8_t buffer[DISK_METADATA_SIZE];

    memset(buffer, M33_SENTINEL, sizeof(buffer));

    m33_check_result(
        name,
        disk_metadata_encode(
            drive, metadata, buffer),
        expected);

    m33_check(
        "Encode failure output retention",
        m33_all_bytes(
            buffer,
            sizeof(buffer),
            M33_SENTINEL));
}

//
// A: Validate SIZE.
//
static void m33_test_a(void) {
    printf("\nA: Validate SIZE\n");

    uint32_t checks = m33_checks;
    uint32_t errors = m33_errors;

    static const uint32_t valid_sizes[] = {
        128u,
        256u,
        1024u,
        128000u,
        256256u,
        262016u};

    static const uint32_t invalid_sizes[] = {
        0u,
        1u,
        127u,
        129u,
        255u,
        262017u,
        262112u,
        262144u,
        UINT32_MAX};

    disk_metadata_t metadata;

    for (uint32_t drive = 0;
         drive < NUM_DRIVE;
         ++drive) {

        for (size_t i = 0;
             i < sizeof(valid_sizes) /
                     sizeof(valid_sizes[0]);
             ++i) {

            m33_make_metadata(
                &metadata,
                valid_sizes[i],
                "test.dsk");

            m33_validate_case(
                "Valid SIZE",
                drive,
                &metadata,
                DISK_METADATA_OK);
        }

        for (size_t i = 0;
             i < sizeof(invalid_sizes) /
                     sizeof(invalid_sizes[0]);
             ++i) {

            m33_make_metadata(
                &metadata,
                invalid_sizes[i],
                "test.dsk");

            m33_validate_case(
                "Invalid SIZE",
                drive,
                &metadata,
                DISK_METADATA_INVALID);
        }
    }

    m33_group_result(checks, errors);
}

//
// B: Validate FILENAME.
//
// Check every permitted ASCII character.
//
static void m33_test_b(void) {
    printf("\nB: Validate FILENAME\n");

    uint32_t checks = m33_checks;
    uint32_t errors = m33_errors;

    static const char allowed[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZ"
        "abcdefghijklmnopqrstuvwxyz"
        "0123456789"
        ".-_";

    static const char *const names[] = {
        "",
        "a",
        "test.dsk",
        "DRIVE-A.DSK",
        "12345",
        ".",
        "-",
        "_",
        "cpm20261212.dsk"};

    disk_metadata_t metadata;

    for (uint32_t drive = 0;
         drive < NUM_DRIVE;
         ++drive) {

        for (size_t i = 0;
             i < sizeof(names) / sizeof(names[0]);
             ++i) {

            m33_make_metadata(
                &metadata,
                256256u,
                names[i]);

            m33_validate_case(
                "Valid filename",
                drive,
                &metadata,
                DISK_METADATA_OK);
        }

        for (size_t i = 0;
             i < sizeof(allowed) - 1u;
             ++i) {

            char filename[2] = {
                allowed[i], '\0'};

            m33_make_metadata(
                &metadata,
                128u,
                filename);

            m33_validate_case(
                "Allowed ASCII character",
                drive,
                &metadata,
                DISK_METADATA_OK);
        }
    }

    m33_group_result(checks, errors);
}

//
// C: Invalid FILENAME / parameters.
//
static void m33_test_c(void) {
    printf("\nC: Invalid FILENAME / parameters\n");

    uint32_t checks = m33_checks;
    uint32_t errors = m33_errors;

    static const uint8_t forbidden[] = {
        ' ', ',', '/', '\\',
        ':', '*', '?', '"',
        '<', '>', '|', '+',
        '=', '\t', '\r', '\n',
        0x01u, 0x7Fu, 0x80u, 0xFFu};

    disk_metadata_t metadata;

    for (uint32_t drive = 0;
         drive < NUM_DRIVE;
         ++drive) {

        for (size_t i = 0;
             i < sizeof(forbidden);
             ++i) {

            m33_make_metadata(
                &metadata,
                128u,
                "abc");

            metadata.filename[1] =
                (char)forbidden[i];

            m33_validate_case(
                "Forbidden filename character",
                drive,
                &metadata,
                DISK_METADATA_INVALID);
        }

        //
        // All 16 bytes are non-NUL.
        //
        m33_make_metadata(
            &metadata, 128u, "");

        memset(
            metadata.filename,
            'A',
            sizeof(metadata.filename));

        m33_validate_case(
            "Filename without NUL",
            drive,
            &metadata,
            DISK_METADATA_INVALID);

        m33_check_result(
            "NULL metadata",
            disk_metadata_validate(
                drive, NULL),
            DISK_METADATA_ERR_PARAM);
    }

    m33_make_metadata(
        &metadata, 128u, "test.dsk");

    m33_validate_case(
        "Invalid drive NUM_DRIVE",
        NUM_DRIVE,
        &metadata,
        DISK_METADATA_ERR_PARAM);

    m33_validate_case(
        "Invalid drive UINT32_MAX",
        UINT32_MAX,
        &metadata,
        DISK_METADATA_ERR_PARAM);

    m33_group_result(checks, errors);
}

//
// D: Encode / independent expected records.
//
static void m33_test_d(void) {
    printf("\nD: Encode independent vectors\n");

    uint32_t checks = m33_checks;
    uint32_t errors = m33_errors;

    for (uint32_t drive = 0;
         drive < NUM_DRIVE;
         ++drive) {

        for (size_t i = 0;
             i < sizeof(m33_vectors) /
                     sizeof(m33_vectors[0]);
             ++i) {

            const m33_vector_t *v =
                &m33_vectors[i];

            disk_metadata_t metadata;

            m33_make_metadata(
                &metadata,
                v->size,
                v->filename);

            uint8_t backup[sizeof(metadata)];
            uint8_t actual[DISK_METADATA_SIZE];
            uint8_t expected[DISK_METADATA_SIZE];

            memcpy(
                backup,
                &metadata,
                sizeof(backup));

            memset(
                actual,
                M33_SENTINEL,
                sizeof(actual));

            m33_make_record(
                expected,
                v->record);

            m33_check_result(
                "Encode result",
                disk_metadata_encode(
                    drive,
                    &metadata,
                    actual),
                DISK_METADATA_OK);

            bool same =
                memcmp(
                    actual,
                    expected,
                    sizeof(actual)) == 0;

            m33_check(
                "Independent 32-byte comparison",
                same);

            if (!same) {

                printf(
                    "         Drive=%lu vector=%lu\n",
                    (unsigned long)drive,
                    (unsigned long)i);

                for (size_t j = 0;
                     j < sizeof(actual);
                     ++j) {

                    if (actual[j] != expected[j]) {

                        printf(
                            "         [%02lu] "
                            "actual=%02X expected=%02X\n",
                            (unsigned long)j,
                            (unsigned int)actual[j],
                            (unsigned int)expected[j]);
                    }
                }
            }

            m33_check(
                "Encode input retention",
                memcmp(
                    backup,
                    &metadata,
                    sizeof(backup)) == 0);
        }
    }

    m33_group_result(checks, errors);
}

//
// E: Decode independent normal records.
//
static void m33_test_e(void) {
    printf("\nE: Decode independent vectors\n");

    uint32_t checks = m33_checks;
    uint32_t errors = m33_errors;

    uint8_t buffer[DISK_METADATA_SIZE];

    for (uint32_t drive = 0;
         drive < NUM_DRIVE;
         ++drive) {

        for (size_t i = 0;
             i < sizeof(m33_vectors) /
                     sizeof(m33_vectors[0]);
             ++i) {

            const m33_vector_t *v =
                &m33_vectors[i];

            m33_make_record(
                buffer,
                v->record);

            m33_decode_case(
                "Independent valid record",
                drive,
                buffer,
                DISK_METADATA_OK,
                v->size,
                v->filename);
        }
    }

    m33_group_result(checks, errors);
}

//
// F: Decode noncanonical records.
//
static void m33_test_f(void) {
    printf("\nF: Noncanonical records\n");

    uint32_t checks = m33_checks;
    uint32_t errors = m33_errors;

    static const m33_vector_t vectors[] = {

        {128u,
         "test.dsk",
         "FD1:000128,test.dsk,5330"},

        {128u,
         "",
         "FD1:128,,d217"},

        {256256u,
         "",
         "FD1:256256,,930e"},

        {262016u,
         "cpm20261212.dsk",
         "FD1:262016,cpm20261212.dsk,d0F3"}};

    uint8_t buffer[DISK_METADATA_SIZE];

    for (uint32_t drive = 0;
         drive < NUM_DRIVE;
         ++drive) {

        for (size_t i = 0;
             i < sizeof(vectors) /
                     sizeof(vectors[0]);
             ++i) {

            m33_make_record(
                buffer,
                vectors[i].record);

            m33_decode_case(
                "Noncanonical valid record",
                drive,
                buffer,
                DISK_METADATA_OK,
                vectors[i].size,
                vectors[i].filename);
        }
    }

    m33_group_result(checks, errors);
}

//
// G: EMPTY / malformed records.
//
static void m33_test_g(void) {
    printf("\nG: EMPTY / invalid records\n");

    uint32_t checks = m33_checks;
    uint32_t errors = m33_errors;

    //
    // Invalid logical content with correct CRC,
    // followed by malformed record syntax.
    //
    static const char *const invalid[] = {

        "FD1:0,,C7DD",
        "FD1:129,,E126",
        "FD1:262144,,1E66",
        "FD1:128,bad name,D9B2",
        "FD1:128,1234567890123456,3972",
        "FD1:4294967296,,D975",
        "FD1:128,*.dsk,2589",
        "FD1:,,85A5",
        "FD2:128,,1CF7",
        "FD1:+128,,C88F",
        "FD1:128,a,b,3224",

        // Malformed syntax / CRC.
        "",
        "FD1:",
        "FD1:128",
        "FD1:128,",
        "FD1:128,,",
        "FD1:128,,D21",
        "FD1:128,,D2170",
        "FD1:128,,D21G",
        "FD1:128,,D218",
        "FD1:128,D217",
        "FD1:128,,,D217"};

    uint8_t buffer[DISK_METADATA_SIZE];

    for (uint32_t drive = 0;
         drive < NUM_DRIVE;
         ++drive) {

        memset(buffer, 0xFF, sizeof(buffer));

        m33_decode_case(
            "Entirely erased record",
            drive,
            buffer,
            DISK_METADATA_EMPTY,
            0u,
            "");

        for (size_t i = 0;
             i < sizeof(invalid) /
                     sizeof(invalid[0]);
             ++i) {

            m33_make_record(
                buffer,
                invalid[i]);

            m33_decode_case(
                invalid[i],
                drive,
                buffer,
                DISK_METADATA_INVALID,
                0u,
                "");
        }

        //
        // All zero is INVALID, not EMPTY.
        //
        memset(buffer, 0x00, sizeof(buffer));

        m33_decode_case(
            "All zero",
            drive,
            buffer,
            DISK_METADATA_INVALID,
            0u,
            "");

        //
        // No NUL anywhere in the record.
        //
        memset(buffer, 'A', sizeof(buffer));

        m33_decode_case(
            "Missing NUL",
            drive,
            buffer,
            DISK_METADATA_INVALID,
            0u,
            "");

        //
        // One non-FF byte in an erased record.
        //
        memset(buffer, 0xFF, sizeof(buffer));

        buffer[31] = 0xFEu;

        m33_decode_case(
            "Partially erased record",
            drive,
            buffer,
            DISK_METADATA_INVALID,
            0u,
            "");

        //
        // Valid ASCII record, invalid padding.
        //
        m33_make_record(
            buffer,
            "FD1:128,,D217");

        buffer[31] = 0x00u;

        m33_decode_case(
            "Invalid FF padding",
            drive,
            buffer,
            DISK_METADATA_INVALID,
            0u,
            "");

        //
        // Premature NUL.
        //
        m33_make_record(
            buffer,
            "FD1:128,,D217");

        buffer[5] = '\0';

        m33_decode_case(
            "Premature NUL",
            drive,
            buffer,
            DISK_METADATA_INVALID,
            0u,
            "");

        //
        // Change SIZE without updating CRC.
        //
        m33_make_record(
            buffer,
            "FD1:128,,D217");

        memcpy(&buffer[4], "256", 3u);

        m33_decode_case(
            "SIZE changed without CRC update",
            drive,
            buffer,
            DISK_METADATA_INVALID,
            0u,
            "");

        //
        // Change filename without updating CRC.
        //
        m33_make_record(
            buffer,
            "FD1:256256,drive-a.dsk,7947");

        buffer[11] = 'D';

        m33_decode_case(
            "Filename changed without CRC update",
            drive,
            buffer,
            DISK_METADATA_INVALID,
            0u,
            "");
    }

    m33_group_result(checks, errors);
}

//
// H: Parameter errors / buffer boundaries.
//
static void m33_test_h(void) {
    printf("\nH: Parameters / buffer guards\n");

    uint32_t checks = m33_checks;
    uint32_t errors = m33_errors;

    disk_metadata_t metadata;

    m33_make_metadata(
        &metadata, 128u, "");

    m33_encode_fail(
        "Encode invalid drive",
        NUM_DRIVE,
        &metadata,
        DISK_METADATA_ERR_PARAM);

    m33_encode_fail(
        "Encode NULL metadata",
        0u,
        NULL,
        DISK_METADATA_ERR_PARAM);

    m33_check_result(
        "Encode NULL buffer",
        disk_metadata_encode(
            0u, &metadata, NULL),
        DISK_METADATA_ERR_PARAM);

    metadata.size = 129u;

    m33_encode_fail(
        "Encode invalid SIZE",
        0u,
        &metadata,
        DISK_METADATA_INVALID);

    m33_make_metadata(
        &metadata, 128u, "bad name");

    m33_encode_fail(
        "Encode invalid filename",
        0u,
        &metadata,
        DISK_METADATA_INVALID);

    m33_make_metadata(
        &metadata, 128u, "");

    memset(
        metadata.filename,
        'A',
        sizeof(metadata.filename));

    m33_encode_fail(
        "Encode unterminated filename",
        0u,
        &metadata,
        DISK_METADATA_INVALID);

    uint8_t buffer[DISK_METADATA_SIZE];

    m33_make_record(
        buffer,
        "FD1:128,,D217");

    m33_decode_case(
        "Decode invalid drive",
        NUM_DRIVE,
        buffer,
        DISK_METADATA_ERR_PARAM,
        0u,
        "");

    memset(
        &metadata,
        M33_SENTINEL,
        sizeof(metadata));

    m33_check_result(
        "Decode NULL buffer",
        disk_metadata_decode(
            0u, NULL, &metadata),
        DISK_METADATA_ERR_PARAM);

    m33_check(
        "NULL buffer output retention",
        m33_all_bytes(
            &metadata,
            sizeof(metadata),
            M33_SENTINEL));

    uint8_t backup[DISK_METADATA_SIZE];

    memcpy(backup, buffer, sizeof(backup));

    m33_check_result(
        "Decode NULL metadata",
        disk_metadata_decode(
            0u, buffer, NULL),
        DISK_METADATA_ERR_PARAM);

    m33_check(
        "NULL metadata input retention",
        memcmp(
            buffer,
            backup,
            sizeof(backup)) == 0);

    //
    // Guard bytes around a 32-byte record.
    // Also deliberately use an unaligned address.
    //
    _Alignas(4) uint8_t guarded[DISK_METADATA_SIZE + 2u];

    memset(
        guarded,
        M33_GUARD,
        sizeof(guarded));

    m33_make_metadata(
        &metadata,
        262016u,
        "cpm20261212.dsk");

    m33_check_result(
        "Encode guarded maximum record",
        disk_metadata_encode(
            0u, &metadata, &guarded[1]),
        DISK_METADATA_OK);

    m33_check(
        "Encode leading guard",
        guarded[0] == M33_GUARD);

    m33_check(
        "Encode trailing guard",
        guarded[DISK_METADATA_SIZE + 1u] == M33_GUARD);

    m33_make_record(
        buffer,
        "FD1:262016,cpm20261212.dsk,D0F3");

    m33_check(
        "Guarded record comparison",
        memcmp(
            &guarded[1],
            buffer,
            sizeof(buffer)) == 0);

    //
    // Guard the Decode output structure.
    //
    struct {

        uint32_t before;
        disk_metadata_t metadata;
        uint32_t after;

    } output;

    memset(&output, 0, sizeof(output));

    output.before = 0xA5A55A5Au;
    output.after = 0x5A5AA5A5u;

    disk_metadata_result_t result =
        disk_metadata_decode(
            0u,
            &guarded[1],
            &output.metadata);

    m33_check_result(
        "Decode guarded record",
        result,
        DISK_METADATA_OK);

    m33_check(
        "Decode guarded metadata",
        result == DISK_METADATA_OK &&
            m33_metadata_matches(
                &output.metadata,
                262016u,
                "cpm20261212.dsk"));

    m33_check(
        "Decode output leading guard",
        output.before == 0xA5A55A5Au);

    m33_check(
        "Decode output trailing guard",
        output.after == 0x5A5AA5A5u);

    m33_check(
        "Decode record leading guard",
        guarded[0] == M33_GUARD);

    m33_check(
        "Decode record trailing guard",
        guarded[DISK_METADATA_SIZE + 1u] == M33_GUARD);

    m33_check(
        "Decode guarded record retention",
        memcmp(
            &guarded[1],
            buffer,
            sizeof(buffer)) == 0);

    m33_group_result(checks, errors);
}

//
// I: Round-trip and canonicalization.
//
static void m33_test_i(void) {
    printf("\nI: Round-trip / canonicalization\n");

    uint32_t checks = m33_checks;
    uint32_t errors = m33_errors;

    static const uint32_t sizes[] = {
        128u,
        256u,
        128000u,
        256256u,
        262016u};

    static const char *const names[] = {
        "",
        "test.dsk",
        "DRIVE-A.DSK",
        "12345",
        "cpm20261212.dsk"};

    for (uint32_t drive = 0;
         drive < NUM_DRIVE;
         ++drive) {

        for (size_t i = 0;
             i < sizeof(sizes) / sizeof(sizes[0]);
             ++i) {

            for (size_t j = 0;
                 j < sizeof(names) /
                         sizeof(names[0]);
                 ++j) {

                disk_metadata_t original;
                disk_metadata_t decoded = {0};

                uint8_t buffer[DISK_METADATA_SIZE];
                uint8_t reencoded[DISK_METADATA_SIZE];

                memset(buffer, 0, sizeof(buffer));
                memset(reencoded, 0, sizeof(reencoded));

                m33_make_metadata(
                    &original,
                    sizes[i],
                    names[j]);

                disk_metadata_result_t enc =
                    disk_metadata_encode(
                        drive,
                        &original,
                        buffer);

                m33_check_result(
                    "Round-trip Encode",
                    enc,
                    DISK_METADATA_OK);

                disk_metadata_result_t dec =
                    disk_metadata_decode(
                        drive,
                        buffer,
                        &decoded);

                m33_check_result(
                    "Round-trip Decode",
                    dec,
                    DISK_METADATA_OK);

                m33_check(
                    "Round-trip metadata",
                    dec == DISK_METADATA_OK &&
                        m33_metadata_matches(
                            &decoded,
                            sizes[i],
                            names[j]));

                m33_check_result(
                    "Round-trip re-Encode",
                    disk_metadata_encode(
                        drive,
                        &decoded,
                        reencoded),
                    DISK_METADATA_OK);

                m33_check(
                    "Round-trip record equality",
                    memcmp(
                        buffer,
                        reencoded,
                        sizeof(buffer)) == 0);
            }
        }

        //
        // Decode lowercase CRC and re-encode
        // into the canonical uppercase form.
        //
        uint8_t buffer[DISK_METADATA_SIZE];
        uint8_t expected[DISK_METADATA_SIZE];

        disk_metadata_t metadata = {0};

        m33_make_record(
            buffer,
            "FD1:128,,d217");

        m33_check_result(
            "Canonicalization Decode",
            disk_metadata_decode(
                drive, buffer, &metadata),
            DISK_METADATA_OK);

        m33_check_result(
            "Canonicalization Encode",
            disk_metadata_encode(
                drive, &metadata, buffer),
            DISK_METADATA_OK);

        m33_make_record(
            expected,
            "FD1:128,,D217");

        m33_check(
            "Canonical record equality",
            memcmp(
                buffer,
                expected,
                sizeof(buffer)) == 0);
    }

    m33_group_result(checks, errors);
}

//
// MODE 33 main.
//
int z80_test_main(void) {
    //
    // Keep external Z80 in RESET.
    //
    z80_gpio_init();

    stdio_init_all();
    cdc_wait_connected();

    printf(
        "\n------ rp2350 start ------\n"
        "CP/M Step 7-5-4-3:\n"
        "Disk metadata pure function test\n"
        "Test mode: 33\n"
        "Metadata size=%lu B\n"
        "Drive A max image=%lu B\n"
        "Drive B max image=%lu B\n",
        (unsigned long)DISK_METADATA_SIZE,
        (unsigned long)M33_MAX_SIZE(DRIVE_A_SIZE),
        (unsigned long)M33_MAX_SIZE(DRIVE_B_SIZE));

    m33_checks = 0u;
    m33_errors = 0u;

    uint32_t start = time_us_32();

    m33_test_a();
    tud_task();

    m33_test_b();
    tud_task();

    m33_test_c();
    tud_task();

    m33_test_d();
    tud_task();

    m33_test_e();
    tud_task();

    m33_test_f();
    tud_task();

    m33_test_g();
    tud_task();

    m33_test_h();
    tud_task();

    m33_test_i();
    tud_task();

    uint32_t elapsed =
        (uint32_t)(time_us_32() - start);

    printf(
        "\nChecks=%lu errors=%lu\n"
        "Total elapsed=%lu us\n"
        "MODE 33: %s\n",
        (unsigned long)m33_checks,
        (unsigned long)m33_errors,
        (unsigned long)elapsed,
        m33_errors == 0u ? "ALL PASS" : "FAIL");

    while (true) {

        tud_task();
        tight_loop_contents();
    }
}

#undef M33_MAX_SIZE
#undef M33_SENTINEL
#undef M33_GUARD

#endif // MODE 33
//
// MODE 34 SUBTEST 1:
// Disk metadata Flash non-destructive test.
//
#if Z80_TEST_8_3_MODE == 34 && RAW34_SUBTEST == 1

#define M341_TIMEOUT_US 30000000u
#define M341_LOG_MAX 512u

#define M341_OFFSET 0x0003F000u
#define M341_META_POS 4064u

_Static_assert(NUM_DRIVE == 2u,
               "MODE34 requires two drives");

_Static_assert(FLASH_SIZE == 0x00400000u,
               "MODE34 requires 4 MiB Flash");

_Static_assert(DRIVE_A_SIZE == 0x00040000u,
               "MODE34 requires 256 KiB Drive A");

_Static_assert(DRIVE_B_SIZE == 0x00040000u,
               "MODE34 requires 256 KiB Drive B");

_Static_assert(RAW_BLOCK_SIZE == 4096u,
               "MODE34 requires 4 KiB RAW blocks");

_Static_assert(DISK_METADATA_SIZE == 32u,
               "MODE34 requires 32-byte metadata");

typedef struct {
    const char *label;
    uint32_t actual;
    uint32_t expected;
} m341_log_t;

static m341_log_t m341_log[M341_LOG_MAX];

static uint32_t m341_checks;
static uint32_t m341_errors;

static atomic_bool m341_done;

//
// Test-only backup buffers.
//
_Alignas(4) static uint8_t m341_backup[NUM_DRIVE][RAW_BLOCK_SIZE];

_Alignas(4) static uint8_t m341_saved_buffer[RAW_BLOCK_SIZE];

_Alignas(4) static uint8_t m341_floppy_buffer[256];

static uint32_t m341_original_crc[NUM_DRIVE];
static uint32_t m341_final_crc[NUM_DRIVE];

static disk_metadata_result_t m341_status[NUM_DRIVE];

static disk_metadata_t m341_metadata[NUM_DRIVE];

static raw_test_stats_t m341_final_stats;

//
// Record a test result in RAM.
//
static bool m341_check_value(
    const char *label,
    uint32_t actual,
    uint32_t expected) {
    bool pass = actual == expected;

    if (m341_checks >= M341_LOG_MAX) {

        ++m341_errors;
        return false;
    }

    m341_log[m341_checks].label = label;
    m341_log[m341_checks].actual = actual;
    m341_log[m341_checks].expected = expected;

    ++m341_checks;

    if (!pass)
        ++m341_errors;

    return pass;
}

static bool m341_check(
    const char *label,
    bool pass) {
    return m341_check_value(
        label,
        pass ? 1u : 0u,
        1u);
}

static bool m341_flags_idle(void) {
    return raw_flag_load(&raw_shared.trigger) == 0u &&
           raw_flag_load(&raw_shared.ack) == 0u &&
           raw_flag_load(&raw_shared.result) == 0u;
}

static bool m341_check_raw(
    const char *label,
    uint32_t actual,
    uint32_t expected) {
    bool ok = m341_check_value(
        label, actual, expected);

    ok &= m341_check_value(
        "RAW detail",
        raw_get_detail(), 0u);

    ok &= m341_check(
        "RAW handshake idle",
        m341_flags_idle());

    return ok;
}

static bool m341_check_metadata_error(
    const disk_metadata_error_t *error) {
    bool ok = m341_check_value(
        "Metadata raw_error",
        error->raw_error, 0u);

    ok &= m341_check_value(
        "Metadata raw_detail",
        error->raw_detail, 0u);

    return ok;
}

static bool m341_check_session(uint32_t drive) {
    bool ok = m341_check(
        "Expected session retained",
        raw_session_matches(drive));

    ok &= m341_check(
        "Other session absent",
        !raw_session_matches(drive ^ 1u));

    ok &= m341_check(
        "RAW owner retained",
        flash_owner_get() == FLASH_OWNER_RAW);

    ok &= m341_check(
        "RAW handshake idle",
        m341_flags_idle());

    return ok;
}

static bool m341_check_no_session(void) {
    bool ok = m341_check(
        "Drive A session absent",
        !raw_session_matches(0u));

    ok &= m341_check(
        "Drive B session absent",
        !raw_session_matches(1u));

    ok &= m341_check(
        "Invalid drive session absent",
        !raw_session_matches(UINT32_MAX));

    ok &= m341_check(
        "Owner NONE",
        flash_owner_get() == FLASH_OWNER_NONE);

    ok &= m341_check(
        "RAW handshake idle",
        m341_flags_idle());

    return ok;
}

static bool m341_check_stats_delta(
    const raw_test_stats_t *before,
    uint32_t expected_reads) {
    raw_test_stats_t after;

    raw_test_get_stats(&after);

    bool ok = m341_check_value(
        "Normal READ issue delta",
        after.read_issue_count -
            before->read_issue_count,
        expected_reads);

    ok &= m341_check_value(
        "Tail READ issue delta",
        after.tail_read_issue_count -
            before->tail_read_issue_count,
        0u);

    ok &= m341_check_value(
        "ERASE state entry delta",
        after.erase_enter_count -
            before->erase_enter_count,
        0u);

    ok &= m341_check_value(
        "ERASE issue delta",
        after.erase_issue_count -
            before->erase_issue_count,
        0u);

    ok &= m341_check_value(
        "PROGRAM issue delta",
        after.program_issue_count -
            before->program_issue_count,
        0u);

    ok &= m341_check_value(
        "Verify READ issue delta",
        after.verify_read_issue_count -
            before->verify_read_issue_count,
        0u);

    ok &= m341_check_value(
        "Fault pending",
        after.fault_pending, 0u);

    ok &= m341_check_value(
        "Fault hits",
        after.fault_hit_count, 0u);

    return ok;
}

static void m341_save_raw_buffer(void) {
    memcpy(
        m341_saved_buffer,
        raw_buffer,
        RAW_BLOCK_SIZE);
}

static bool m341_check_raw_buffer(void) {
    return m341_check(
        "RAW buffer retained",
        memcmp(
            raw_buffer,
            m341_saved_buffer,
            RAW_BLOCK_SIZE) == 0);
}

static disk_metadata_t m341_make_metadata(void) {
    disk_metadata_t metadata;

    memset(&metadata, 0, sizeof(metadata));

    metadata.size = 256256u;

    memcpy(
        metadata.filename,
        "test.dsk",
        sizeof("test.dsk"));

    return metadata;
}

static bool m341_test_ab(void) {
    bool ok = m341_check_no_session();

    raw_test_stats_t before;
    raw_test_get_stats(&before);

    m341_save_raw_buffer();

    for (uint32_t drive = 0u;
         drive < NUM_DRIVE;
         ++drive) {

        disk_metadata_t input =
            m341_make_metadata();

        disk_metadata_t output;
        disk_metadata_t saved;

        memset(&output, 0xA5, sizeof(output));
        memcpy(&saved, &output, sizeof(saved));

        disk_metadata_error_t error = {
            UINT32_MAX,
            UINT32_MAX};

        ok &= m341_check_value(
            "B: READ without session",
            disk_metadata_read(
                drive, &output, &error),
            DISK_METADATA_ERR_SESSION);

        ok &= m341_check_metadata_error(&error);

        ok &= m341_check(
            "READ output retained",
            memcmp(
                &output,
                &saved,
                sizeof(output)) == 0);

        error.raw_error = UINT32_MAX;
        error.raw_detail = UINT32_MAX;

        ok &= m341_check_value(
            "B: WRITE without session",
            disk_metadata_write(
                drive, &input, &error),
            DISK_METADATA_ERR_SESSION);

        ok &= m341_check_metadata_error(&error);

        error.raw_error = UINT32_MAX;
        error.raw_detail = UINT32_MAX;

        ok &= m341_check_value(
            "B: INVALIDATE without session",
            disk_metadata_invalidate(
                drive, &error),
            DISK_METADATA_ERR_SESSION);

        ok &= m341_check_metadata_error(&error);

        //
        // Optional error pointer.
        //
        ok &= m341_check_value(
            "B: READ without error pointer",
            disk_metadata_read(
                drive, &output, NULL),
            DISK_METADATA_ERR_SESSION);
    }

    ok &= m341_check_raw_buffer();

    ok &= m341_check_stats_delta(
        &before, 0u);

    ok &= m341_check_no_session();

    return ok;
}

static bool m341_test_c(void) {
    raw_test_stats_t before;
    raw_test_get_stats(&before);

    m341_save_raw_buffer();

    disk_metadata_t metadata =
        m341_make_metadata();

    disk_metadata_t output;
    disk_metadata_t saved;

    memset(&output, 0x5A, sizeof(output));
    memcpy(&saved, &output, sizeof(saved));

    disk_metadata_error_t error;

    bool ok = true;

    const uint32_t invalid_drives[] = {
        NUM_DRIVE,
        UINT32_MAX};

    for (uint32_t i = 0u;
         i < sizeof(invalid_drives) /
                 sizeof(invalid_drives[0]);
         ++i) {

        uint32_t drive = invalid_drives[i];

        error.raw_error = UINT32_MAX;
        error.raw_detail = UINT32_MAX;

        ok &= m341_check_value(
            "C: Invalid READ drive",
            disk_metadata_read(
                drive, &output, &error),
            DISK_METADATA_ERR_PARAM);

        ok &= m341_check_metadata_error(&error);

        error.raw_error = UINT32_MAX;
        error.raw_detail = UINT32_MAX;

        ok &= m341_check_value(
            "C: Invalid WRITE drive",
            disk_metadata_write(
                drive, &metadata, &error),
            DISK_METADATA_ERR_PARAM);

        ok &= m341_check_metadata_error(&error);

        error.raw_error = UINT32_MAX;
        error.raw_detail = UINT32_MAX;

        ok &= m341_check_value(
            "C: Invalid INVALIDATE drive",
            disk_metadata_invalidate(
                drive, &error),
            DISK_METADATA_ERR_PARAM);

        ok &= m341_check_metadata_error(&error);
    }

    error.raw_error = UINT32_MAX;
    error.raw_detail = UINT32_MAX;

    ok &= m341_check_value(
        "C: NULL READ output",
        disk_metadata_read(
            0u, NULL, &error),
        DISK_METADATA_ERR_PARAM);

    ok &= m341_check_metadata_error(&error);

    error.raw_error = UINT32_MAX;
    error.raw_detail = UINT32_MAX;

    ok &= m341_check_value(
        "C: NULL WRITE input",
        disk_metadata_write(
            0u, NULL, &error),
        DISK_METADATA_ERR_PARAM);

    ok &= m341_check_metadata_error(&error);

    ok &= m341_check(
        "Metadata output retained",
        memcmp(
            &output,
            &saved,
            sizeof(output)) == 0);

    ok &= m341_check_raw_buffer();

    ok &= m341_check_stats_delta(
        &before, 0u);

    ok &= m341_check_no_session();

    return ok;
}

static bool m341_test_f(uint32_t drive) {
    uint32_t other = drive ^ 1u;

    raw_test_stats_t before;
    raw_test_get_stats(&before);

    m341_save_raw_buffer();

    disk_metadata_t input =
        m341_make_metadata();

    disk_metadata_t output;
    disk_metadata_t saved;

    memset(&output, 0xA5, sizeof(output));
    memcpy(&saved, &output, sizeof(saved));

    disk_metadata_error_t error;

    bool ok = true;

    error.raw_error = UINT32_MAX;
    error.raw_detail = UINT32_MAX;

    ok &= m341_check_value(
        "F: Wrong session READ",
        disk_metadata_read(
            other, &output, &error),
        DISK_METADATA_ERR_SESSION);

    ok &= m341_check_metadata_error(&error);

    error.raw_error = UINT32_MAX;
    error.raw_detail = UINT32_MAX;

    ok &= m341_check_value(
        "F: Wrong session WRITE",
        disk_metadata_write(
            other, &input, &error),
        DISK_METADATA_ERR_SESSION);

    ok &= m341_check_metadata_error(&error);

    error.raw_error = UINT32_MAX;
    error.raw_detail = UINT32_MAX;

    ok &= m341_check_value(
        "F: Wrong session INVALIDATE",
        disk_metadata_invalidate(
            other, &error),
        DISK_METADATA_ERR_SESSION);

    ok &= m341_check_metadata_error(&error);

    ok &= m341_check(
        "F: READ output retained",
        memcmp(
            &output,
            &saved,
            sizeof(output)) == 0);

    //
    // Invalid SIZE.
    //
    input.size = 129u;

    error.raw_error = UINT32_MAX;
    error.raw_detail = UINT32_MAX;

    ok &= m341_check_value(
        "F: Invalid SIZE WRITE",
        disk_metadata_write(
            drive, &input, &error),
        DISK_METADATA_INVALID);

    ok &= m341_check_metadata_error(&error);

    //
    // Invalid FILENAME.
    //
    input = m341_make_metadata();
    input.filename[0] = '/';

    error.raw_error = UINT32_MAX;
    error.raw_detail = UINT32_MAX;

    ok &= m341_check_value(
        "F: Invalid FILENAME WRITE",
        disk_metadata_write(
            drive, &input, &error),
        DISK_METADATA_INVALID);

    ok &= m341_check_metadata_error(&error);

    //
    // Unterminated FILENAME.
    //
    memset(
        input.filename,
        'A',
        sizeof(input.filename));

    error.raw_error = UINT32_MAX;
    error.raw_detail = UINT32_MAX;

    ok &= m341_check_value(
        "F: Unterminated FILENAME",
        disk_metadata_write(
            drive, &input, &error),
        DISK_METADATA_INVALID);

    ok &= m341_check_metadata_error(&error);

    ok &= m341_check_raw_buffer();

    ok &= m341_check_stats_delta(
        &before, 0u);

    ok &= m341_check_session(drive);

    return ok;
}

static bool m341_test_g(uint32_t drive) {
    raw_test_stats_t before;
    raw_test_get_stats(&before);

    m341_save_raw_buffer();

    bool ok = m341_check_raw(
        "G: First block WRITE rejected",
        raw_write(0u, RAW_BLOCK_SIZE),
        RAW_ERR_RANGE);

    ok &= m341_check_raw_buffer();

    ok &= m341_check_raw(
        "G: Last block WRITE rejected",
        raw_write(M341_OFFSET, RAW_BLOCK_SIZE),
        RAW_ERR_RANGE);

    ok &= m341_check_raw_buffer();

    ok &= m341_check_raw(
        "G: Partial WRITE rejected",
        raw_write(M341_OFFSET, 128u),
        RAW_ERR_RANGE);

    ok &= m341_check_raw_buffer();

    ok &= m341_check_stats_delta(
        &before, 0u);

    ok &= m341_check_session(drive);

    return ok;
}

static bool m341_test_drive(uint32_t drive) {
    bool ok = m341_check_raw(
        drive == 0u ? "D: ACQUIRE Drive A" : "E: ACQUIRE Drive B",
        raw_acquire(drive),
        RAW_ERR_OK);

    if (!ok)
        return false;

    ok &= m341_check_session(drive);

    //
    // Obtain the reference block.
    //
    bool read_ok = m341_check_raw(
        "Reference block READ",
        raw_read(M341_OFFSET, RAW_BLOCK_SIZE),
        RAW_ERR_OK);

    ok &= read_ok;

    if (!read_ok)
        goto release;

    memcpy(
        m341_backup[drive],
        raw_buffer,
        RAW_BLOCK_SIZE);

    m341_original_crc[drive] =
        crc32_compute(
            m341_backup[drive],
            RAW_BLOCK_SIZE);

    //
    // Reference decode using the previously
    // verified pure metadata decoder.
    //
    disk_metadata_t expected;
    disk_metadata_t actual;
    disk_metadata_t saved;

    memset(&expected, 0xA5, sizeof(expected));
    memset(&actual, 0xA5, sizeof(actual));

    memcpy(&saved, &actual, sizeof(saved));

    disk_metadata_result_t expected_result =
        disk_metadata_decode(
            drive,
            &m341_backup[drive][M341_META_POS],
            &expected);

    ok &= m341_check(
        "Reference metadata status",
        expected_result == DISK_METADATA_OK ||
            expected_result == DISK_METADATA_EMPTY ||
            expected_result == DISK_METADATA_INVALID);

    //
    // Force the metadata API to obtain
    // the data from Flash again.
    //
    memset(raw_buffer, 0x5A, RAW_BLOCK_SIZE);

    raw_test_stats_t before;
    raw_test_get_stats(&before);

    disk_metadata_error_t error = {
        UINT32_MAX,
        UINT32_MAX};

    disk_metadata_result_t result =
        disk_metadata_read(
            drive, &actual, &error);

    m341_status[drive] = result;

    ok &= m341_check_value(
        "Metadata READ result",
        result, expected_result);

    ok &= m341_check_metadata_error(&error);

    if (result == DISK_METADATA_OK &&
        expected_result == DISK_METADATA_OK) {

        ok &= m341_check_value(
            "Metadata SIZE",
            actual.size, expected.size);

        ok &= m341_check(
            "Metadata FILENAME",
            memcmp(
                actual.filename,
                expected.filename,
                sizeof(actual.filename)) == 0);

        m341_metadata[drive] = actual;

    } else if (result != DISK_METADATA_OK) {

        ok &= m341_check(
            "Metadata output retained",
            memcmp(
                &actual,
                &saved,
                sizeof(actual)) == 0);
    }

    ok &= m341_check(
        "Full RAW buffer comparison",
        memcmp(
            raw_buffer,
            m341_backup[drive],
            RAW_BLOCK_SIZE) == 0);

    ok &= m341_check_stats_delta(
        &before, 1u);

    ok &= m341_check_session(drive);

    //
    // Repeat READ with optional error=NULL.
    //
    raw_test_get_stats(&before);

    memset(&actual, 0xA5, sizeof(actual));

    ok &= m341_check_value(
        "Metadata READ error=NULL",
        disk_metadata_read(
            drive, &actual, NULL),
        expected_result);

    if (expected_result == DISK_METADATA_OK) {

        ok &= m341_check_value(
            "Repeated SIZE",
            actual.size, expected.size);

        ok &= m341_check(
            "Repeated FILENAME",
            memcmp(
                actual.filename,
                expected.filename,
                sizeof(actual.filename)) == 0);

    } else {

        ok &= m341_check(
            "Repeated output retained",
            memcmp(
                &actual,
                &saved,
                sizeof(actual)) == 0);
    }

    ok &= m341_check_stats_delta(
        &before, 1u);

    ok &= m341_check(
        "Repeated RAW buffer comparison",
        memcmp(
            raw_buffer,
            m341_backup[drive],
            RAW_BLOCK_SIZE) == 0);

    //
    // Invalid metadata requests and
    // destructive operation guards.
    //
    if (ok)
        ok = m341_test_f(drive);

    if (ok)
        ok = m341_test_g(drive);

release:

    ok &= m341_check_raw(
        "RELEASE",
        raw_release(),
        RAW_ERR_OK);

    ok &= m341_check_no_session();

    return ok;
}

static bool m341_test_h(void) {
    bool ok = m341_check_no_session();

    memset(
        m341_floppy_buffer,
        0x96,
        sizeof(m341_floppy_buffer));

    for (uint32_t drive = 0u;
         drive < NUM_DRIVE;
         ++drive) {

        const uint32_t lbas[] = {
            0u,
            2046u};

        for (uint32_t i = 0u;
             i < sizeof(lbas) / sizeof(lbas[0]);
             ++i) {

            bool issued = pt_issue_floppy_write(
                (int)drive,
                lbas[i],
                m341_floppy_buffer);

            ok &= m341_check(
                "H: FLOPPY WRITE rejected",
                !issued);

            if (issued) {

                //
                // Unexpected acceptance.
                // Wait for completion without
                // releasing or resetting services.
                //
                while (!pt_floppy_is_done())
                    tight_loop_contents();

                (void)pt_floppy_error_code();

                return false;
            }

            ok &= m341_check(
                "H: FLOPPY issue ready",
                pt_floppy_issue_ready());

            ok &= m341_check(
                "H: Owner NONE",
                flash_owner_get() ==
                    FLASH_OWNER_NONE);
        }
    }

    bool retained = true;

    for (uint32_t i = 0u;
         i < sizeof(m341_floppy_buffer);
         ++i) {

        if (m341_floppy_buffer[i] != 0x96u) {
            retained = false;
            break;
        }
    }

    ok &= m341_check(
        "H: FLOPPY buffer retained",
        retained);

    return ok;
}

static bool m341_test_i(void) {
    bool ok = true;

    for (uint32_t drive = 0u;
         drive < NUM_DRIVE;
         ++drive) {

        bool acquired = m341_check_raw(
            "I: Final ACQUIRE",
            raw_acquire(drive),
            RAW_ERR_OK);

        ok &= acquired;

        if (!acquired)
            return false;

        bool read_ok = m341_check_raw(
            "I: Final block READ",
            raw_read(M341_OFFSET, RAW_BLOCK_SIZE),
            RAW_ERR_OK);

        ok &= read_ok;

        if (read_ok) {

            m341_final_crc[drive] =
                crc32_compute(
                    raw_buffer,
                    RAW_BLOCK_SIZE);

            ok &= m341_check(
                "I: Original block retained",
                memcmp(
                    raw_buffer,
                    m341_backup[drive],
                    RAW_BLOCK_SIZE) == 0);

            ok &= m341_check_value(
                "I: Original CRC32 retained",
                m341_final_crc[drive],
                m341_original_crc[drive]);
        }

        ok &= m341_check_raw(
            "I: Final RELEASE",
            raw_release(),
            RAW_ERR_OK);

        ok &= m341_check_no_session();
    }

    return ok;
}

static void m341_poll(void) {
    tud_task();

    cdc_send_poll();
    cdc_receive_poll();

    pt_qmi_flash_poll();
    pt_qmi_floppy_poll();

    flp_service_poll();
    raw_service_poll();

    tight_loop_contents();
}

static bool m341_all_idle(void) {
    return raw_service_is_idle() &&
           !raw_service_has_session() &&
           flash_owner_get() == FLASH_OWNER_NONE &&
           pt_issue_ready() &&
           pt_floppy_issue_ready() &&
           flp_service_is_idle() &&
           m341_flags_idle();
}

static uint8_t m341_memory_pattern(
    uint32_t address) {
    return (uint8_t)(address ^
                     (address >> 8) ^
                     0x96u);
}

static void m341_prepare_memory(void) {
    for (uint32_t i = 0u;
         i < 65536u;
         ++i) {

        mem[i] =
            m341_memory_pattern(i);
    }
}

static bool m341_memory_retained(void) {
    for (uint32_t i = 0u;
         i < 65536u;
         ++i) {

        if (mem[i] !=
            m341_memory_pattern(i))
            return false;
    }

    return true;
}

static void m341_final_checks(void) {
    const raw_test_stats_t *s =
        &m341_final_stats;

    m341_check_value(
        "I: Total normal READ issues",
        s->read_issue_count, 8u);

    m341_check_value(
        "I: Total tail READ issues",
        s->tail_read_issue_count, 0u);

    m341_check_value(
        "I: Total ERASE state entries",
        s->erase_enter_count, 0u);

    m341_check_value(
        "I: Total ERASE issues",
        s->erase_issue_count, 0u);

    m341_check_value(
        "I: Total PROGRAM issues",
        s->program_issue_count, 0u);

    m341_check_value(
        "I: Total Verify READ issues",
        s->verify_read_issue_count, 0u);

    m341_check_value(
        "I: Total fault hits",
        s->fault_hit_count, 0u);

    m341_check_value(
        "I: Final fault pending",
        s->fault_pending, 0u);

    m341_check(
        "I: 64 KiB main memory retention",
        m341_memory_retained());

    m341_check(
        "I: Final all idle",
        m341_all_idle());
}

static const char *m341_status_name(
    disk_metadata_result_t status) {
    switch (status) {

    case DISK_METADATA_OK:
        return "VALID";

    case DISK_METADATA_EMPTY:
        return "EMPTY";

    case DISK_METADATA_INVALID:
        return "INVALID";

    default:
        return "ERROR";
    }
}

static void m341_print_results(void) {
    for (uint32_t i = 0u;
         i < m341_checks;
         ++i) {

        const m341_log_t *p =
            &m341_log[i];

        printf(
            "   %s: %s"
            " (actual=%lu expected=%lu)\n",
            p->label,
            p->actual == p->expected ? "PASS" : "FAIL",
            (unsigned long)p->actual,
            (unsigned long)p->expected);

        tud_task();
    }

    printf("\nMetadata status:\n");

    for (uint32_t drive = 0u;
         drive < NUM_DRIVE;
         ++drive) {

        printf(
            "Drive %c: %s\n",
            (int)('A' + drive),
            m341_status_name(
                m341_status[drive]));

        if (m341_status[drive] ==
            DISK_METADATA_OK) {

            printf(
                "   SIZE=%lu\n"
                "   FILENAME=%s\n",
                (unsigned long)
                    m341_metadata[drive]
                        .size,
                m341_metadata[drive].filename);
        }

        printf("   Metadata bytes:");

        for (uint32_t i = 0u;
             i < DISK_METADATA_SIZE;
             ++i) {

            printf(
                " %02X",
                (unsigned int)
                    m341_backup[drive]
                               [M341_META_POS + i]);
        }

        printf(
            "\n"
            "   Original CRC32=%08lX\n"
            "   Final CRC32=%08lX\n",
            (unsigned long)
                m341_original_crc[drive],
            (unsigned long)
                m341_final_crc[drive]);
    }

    const raw_test_stats_t *s =
        &m341_final_stats;

    printf(
        "\nRAW statistics:\n"
        "   Normal READ issues=%lu\n"
        "   Tail READ issues=%lu\n"
        "   ERASE state entries=%lu\n"
        "   ERASE issues=%lu\n"
        "   PROGRAM issues=%lu\n"
        "   Verify READ issues=%lu\n"
        "   Fault hits=%lu\n"
        "   Fault pending=%lu\n",
        (unsigned long)s->read_issue_count,
        (unsigned long)s->tail_read_issue_count,
        (unsigned long)s->erase_enter_count,
        (unsigned long)s->erase_issue_count,
        (unsigned long)s->program_issue_count,
        (unsigned long)s->verify_read_issue_count,
        (unsigned long)s->fault_hit_count,
        (unsigned long)s->fault_pending);

    printf(
        "\nChecks=%lu errors=%lu\n"
        "MODE 34 SUBTEST 1: %s\n",
        (unsigned long)m341_checks,
        (unsigned long)m341_errors,
        m341_errors == 0u ? "ALL PASS" : "FAIL");
}

static void m341_core1_entry(void) {
    bool ok =
        m341_test_ab() &&
        m341_test_c() &&
        m341_test_drive(0u) &&
        m341_test_drive(1u) &&
        m341_test_h() &&
        m341_test_i();

    raw_test_get_stats(
        &m341_final_stats);

    m341_check(
        "Core1 test completion",
        ok);

    atomic_store_explicit(
        &m341_done,
        true,
        memory_order_release);

    while (true)
        tight_loop_contents();
}

int z80_test_main(void) {
    //
    // Keep external Z80 in RESET.
    //
    z80_gpio_init();

    stdio_init_all();
    cdc_wait_connected();

    printf(
        "\n------ rp2350 start ------\n"
        "CP/M Step 7-5-4-4:\n"
        "Disk metadata Flash test\n"
        "Test mode: 34\n"
        "Subtest: 1\n"
        "Non-destructive test\n");

    z80_pio_init();
    z80_mem_init();
    io_shared_init();

    atomic_store_explicit(
        &z80_reset_request,
        false,
        memory_order_relaxed);

    atomic_store_explicit(
        &z80_restart_request,
        false,
        memory_order_relaxed);

    qmi_init();

    bool flp_ok = flp_service_init();

    printf(
        "Floppy service initialization: %s\n",
        flp_ok ? "PASS" : "FAIL");

    bool raw_ok =
        flp_ok && raw_service_init();

    printf(
        "RAW service initialization: %s\n",
        raw_ok ? "PASS" : "FAIL");

    bool geometry_ok =
        sector_size[0] == 128u &&
        sector_size[1] == 128u &&
        drive_size[0] == 2047u &&
        drive_size[1] == 2047u;

    printf(
        "Floppy geometry: %s\n",
        geometry_ok ? "PASS" : "FAIL");

    if (!raw_ok ||
        !geometry_ok ||
        !m341_all_idle()) {

        printf(
            "MODE 34: Initialization FAIL\n");

        while (true) {

            tud_task();
            tight_loop_contents();
        }
    }

    m341_checks = 0u;
    m341_errors = 0u;

    //
    // Mark untested drives as ERROR.
    //
    for (uint32_t drive = 0u;
         drive < NUM_DRIVE;
         ++drive) {

        m341_status[drive] =
            DISK_METADATA_ERR_READ;
    }

    m341_prepare_memory();

    atomic_store_explicit(
        &m341_done,
        false,
        memory_order_relaxed);

    printf("Launching Core1 test...\n");

    uint32_t start = time_us_32();

    multicore_launch_core1(
        m341_core1_entry);

    bool timeout = false;

    while (!atomic_load_explicit(
        &m341_done,
        memory_order_acquire)) {

        m341_poll();

        if ((uint32_t)(time_us_32() - start) >=
            M341_TIMEOUT_US) {

            timeout = true;
            break;
        }
    }

    if (timeout) {

        printf(
            "Overall test timeout: FAIL\n"
            "Keeping services active...\n");

        //
        // Do not reset Core1.
        // Do not clear shared flags.
        // Do not force ownership release.
        //
        while (!atomic_load_explicit(
            &m341_done,
            memory_order_acquire)) {

            m341_poll();
        }

        m341_check(
            "Overall test timeout",
            false);
    }

    uint32_t elapsed =
        (uint32_t)(time_us_32() - start);

    m341_final_checks();

    m341_print_results();

    printf(
        "Total elapsed=%lu us\n",
        (unsigned long)elapsed);

    while (true) {

        tud_task();
        tight_loop_contents();
    }
}

#undef M341_TIMEOUT_US
#undef M341_LOG_MAX
#undef M341_OFFSET
#undef M341_META_POS

#endif // MODE 34 SUBTEST 1
//
// MODE 34 SUBTEST 2:
// Metadata WRITE / INVALIDATE / write skip.
//
#if Z80_TEST_8_3_MODE == 34 && RAW34_SUBTEST == 2

#define M342_DRIVE 1u
#define M342_OFFSET 0x0003F000u
#define M342_ADDRESS 0x003FF000u
#define M342_META_POS 4064u
#define M342_PAGE_COUNT 16u

#define M342_TIMEOUT_US 30000000u
#define M342_LOG_MAX 1024u

_Static_assert(NUM_DRIVE == 2u,
               "MODE34 requires two drives");

_Static_assert(FLASH_SIZE == 0x00400000u,
               "MODE34 requires 4 MiB Flash");

_Static_assert(DRIVE_A_SIZE == 0x00040000u,
               "MODE34 requires 256 KiB Drive A");

_Static_assert(DRIVE_B_SIZE == 0x00040000u,
               "MODE34 requires 256 KiB Drive B");

_Static_assert(RAW_BLOCK_SIZE == 4096u,
               "MODE34 requires 4 KiB blocks");

_Static_assert(DISK_METADATA_SIZE == 32u,
               "MODE34 requires 32-byte metadata");

_Static_assert(
    M342_META_POS ==
        RAW_BLOCK_SIZE - DISK_METADATA_SIZE,
    "Invalid metadata position");

_Static_assert(
    M342_OFFSET ==
        DRIVE_B_SIZE - RAW_BLOCK_SIZE,
    "Invalid test offset");

_Static_assert(
    M342_ADDRESS ==
        FLASH_SIZE - DRIVE_B_SIZE + M342_OFFSET,
    "Invalid physical test address");

typedef struct {
    const char *label;
    uint32_t actual;
    uint32_t expected;
} m342_log_t;

static m342_log_t m342_log[M342_LOG_MAX];

static uint32_t m342_checks;
static uint32_t m342_errors;

static atomic_bool m342_done;

static uint32_t m342_log_count;
static uint32_t m342_log_dropped;

//
// Original block must remain unchanged
// until restoration has been confirmed.
//
_Alignas(4) static uint8_t m342_backup[RAW_BLOCK_SIZE];

_Alignas(4) static uint8_t m342_expected[RAW_BLOCK_SIZE];

static uint32_t m342_original_crc;
static uint32_t m342_restored_crc;

static bool m342_backup_valid;
static bool m342_restore_required;
static bool m342_restore_confirmed;

static raw_test_stats_t m342_final_stats;

static uint32_t m342_write_elapsed;
static uint32_t m342_skip_elapsed;

static uint32_t m342_invalidate_elapsed;
static uint32_t m342_invalidate_skip_elapsed;

static bool m342_check_value(
    const char *label,
    uint32_t actual,
    uint32_t expected) {
    bool pass = actual == expected;

    //
    // Test judgment is independent
    // of log storage availability.
    //
    ++m342_checks;

    if (!pass)
        ++m342_errors;

    //
    // Store the log if space is available.
    //
    if (m342_log_count < M342_LOG_MAX) {

        m342_log_t *p =
            &m342_log[m342_log_count++];

        p->label = label;
        p->actual = actual;
        p->expected = expected;

    } else {

        ++m342_log_dropped;
    }

    return pass;
}

static bool m342_check(
    const char *label,
    bool pass) {
    return m342_check_value(
        label, pass ? 1u : 0u, 1u);
}

static bool m342_flags_idle(void) {
    return raw_flag_load(&raw_shared.trigger) == 0u &&
           raw_flag_load(&raw_shared.ack) == 0u &&
           raw_flag_load(&raw_shared.result) == 0u;
}

static bool m342_check_raw(
    const char *label,
    uint32_t actual,
    uint32_t expected) {
    bool ok = m342_check_value(
        label, actual, expected);

    ok &= m342_check_value(
        "RAW detail",
        raw_get_detail(), 0u);

    ok &= m342_check(
        "RAW handshake idle",
        m342_flags_idle());

    return ok;
}

static bool m342_check_session(void) {
    bool ok = m342_check(
        "Drive B session retained",
        raw_session_matches(M342_DRIVE));

    ok &= m342_check(
        "Drive A session absent",
        !raw_session_matches(0u));

    ok &= m342_check(
        "RAW owner retained",
        flash_owner_get() == FLASH_OWNER_RAW);

    ok &= m342_check(
        "RAW handshake idle",
        m342_flags_idle());

    return ok;
}

static bool m342_check_metadata_error(
    const disk_metadata_error_t *error) {
    bool ok = m342_check_value(
        "Metadata raw_error",
        error->raw_error, 0u);

    ok &= m342_check_value(
        "Metadata raw_detail",
        error->raw_detail, 0u);

    return ok;
}

static bool m342_check_stats_delta(
    const raw_test_stats_t *before,
    uint32_t reads,
    uint32_t writes) {
    raw_test_stats_t after;

    raw_test_get_stats(&after);

    bool ok = m342_check_value(
        "Normal READ issue delta",
        after.read_issue_count -
            before->read_issue_count,
        reads);

    ok &= m342_check_value(
        "Tail READ issue delta",
        after.tail_read_issue_count -
            before->tail_read_issue_count,
        0u);

    ok &= m342_check_value(
        "ERASE state entry delta",
        after.erase_enter_count -
            before->erase_enter_count,
        writes);

    ok &= m342_check_value(
        "ERASE issue delta",
        after.erase_issue_count -
            before->erase_issue_count,
        writes);

    ok &= m342_check_value(
        "PROGRAM issue delta",
        after.program_issue_count -
            before->program_issue_count,
        writes * M342_PAGE_COUNT);

    ok &= m342_check_value(
        "Verify READ issue delta",
        after.verify_read_issue_count -
            before->verify_read_issue_count,
        writes);

    ok &= m342_check_value(
        "Fault pending",
        after.fault_pending, 0u);

    ok &= m342_check_value(
        "Fault hits",
        after.fault_hit_count, 0u);

    return ok;
}

static const char m342_record_c[] =
    "FD1:256256,test.dsk,0290";

static const char m342_record_e[] =
    "FD1:262016,test.dsk,DD33";

static const char m342_record_f[] =
    "FD1:262016,other.dsk,2E48";

static const char m342_record_g_noncanonical[] =
    "FD1:000128,test.dsk,5330";

static const char m342_record_g_canonical[] =
    "FD1:128,test.dsk,AF24";

static const char m342_record_j[] =
    "FD1:262016,,E540";

static disk_metadata_t m342_make_metadata(
    uint32_t size,
    const char *filename) {
    disk_metadata_t metadata;

    memset(&metadata, 0, sizeof(metadata));

    metadata.size = size;

    size_t length = strlen(filename);

    if (length > DISK_METADATA_FILENAME_MAX)
        panic("MODE34 test filename too long");

    memcpy(
        metadata.filename,
        filename,
        length + 1u);

    return metadata;
}

//
// Build an independent expected record.
//
// record == NULL means EMPTY.
//
static void m342_make_record(
    uint8_t buffer[DISK_METADATA_SIZE],
    const char *record) {
    memset(
        buffer,
        0xFF,
        DISK_METADATA_SIZE);

    if (record == NULL)
        return;

    size_t length = strlen(record) + 1u;

    if (length > DISK_METADATA_SIZE)
        panic("MODE34 test record too long");

    memcpy(buffer, record, length);
}

static void m342_prepare_expected(
    const char *record) {
    memcpy(
        m342_expected,
        m342_backup,
        RAW_BLOCK_SIZE);

    m342_make_record(
        &m342_expected[M342_META_POS],
        record);
}

static bool m342_check_block(void) {
    bool ok = m342_check(
        "Non-metadata 4064 B retained",
        memcmp(
            raw_buffer,
            m342_backup,
            M342_META_POS) == 0);

    ok &= m342_check(
        "Metadata 32 B comparison",
        memcmp(
            &raw_buffer[M342_META_POS],
            &m342_expected[M342_META_POS],
            DISK_METADATA_SIZE) == 0);

    ok &= m342_check(
        "Full 4096 B comparison",
        memcmp(
            raw_buffer,
            m342_expected,
            RAW_BLOCK_SIZE) == 0);

    return ok;
}

static bool m342_independent_read(void) {
    raw_test_stats_t before;

    raw_test_get_stats(&before);

    //
    // Destroy the previous RAM image so that
    // stale data cannot satisfy the comparison.
    //
    memset(raw_buffer, 0x5A, RAW_BLOCK_SIZE);

    bool ok = m342_check_raw(
        "Independent block READ",
        raw_read(M342_OFFSET, RAW_BLOCK_SIZE),
        RAW_ERR_OK);

    ok &= m342_check_stats_delta(
        &before, 1u, 0u);

    if (!ok)
        return false;

    ok &= m342_check_block();

    ok &= m342_check_value(
        "Independent CRC32 comparison",
        crc32_compute(raw_buffer, RAW_BLOCK_SIZE),
        crc32_compute(
            m342_expected, RAW_BLOCK_SIZE));

    ok &= m342_check_session();

    return ok;
}

static bool m342_read_metadata(
    disk_metadata_result_t expected_result,
    const disk_metadata_t *expected) {
    disk_metadata_t actual;
    disk_metadata_t saved;

    memset(&actual, 0xA5, sizeof(actual));
    memcpy(&saved, &actual, sizeof(saved));

    disk_metadata_error_t error = {
        UINT32_MAX,
        UINT32_MAX};

    raw_test_stats_t before;

    raw_test_get_stats(&before);

    memset(raw_buffer, 0x96, RAW_BLOCK_SIZE);

    disk_metadata_result_t result =
        disk_metadata_read(
            M342_DRIVE,
            &actual,
            &error);

    bool ok = m342_check_value(
        "Metadata READ status",
        result,
        expected_result);

    ok &= m342_check_metadata_error(&error);

    ok &= m342_check_stats_delta(
        &before, 1u, 0u);

    if (expected_result == DISK_METADATA_OK &&
        result == DISK_METADATA_OK) {

        ok &= m342_check_value(
            "Metadata SIZE",
            actual.size,
            expected->size);

        ok &= m342_check(
            "Metadata FILENAME",
            memcmp(
                actual.filename,
                expected->filename,
                sizeof(actual.filename)) == 0);

    } else if (result != DISK_METADATA_OK) {

        ok &= m342_check(
            "Metadata output retained",
            memcmp(
                &actual,
                &saved,
                sizeof(actual)) == 0);
    }

    ok &= m342_check_block();

    ok &= m342_check_session();

    return ok;
}

static bool m342_metadata_write_test(
    const char *label,
    const disk_metadata_t *metadata,
    const char *expected_record,
    bool expect_write,
    uint32_t *elapsed) {
    disk_metadata_t saved;

    memcpy(&saved, metadata, sizeof(saved));

    m342_prepare_expected(expected_record);

    disk_metadata_error_t error = {
        UINT32_MAX,
        UINT32_MAX};

    raw_test_stats_t before;

    raw_test_get_stats(&before);

    //
    // Mark restoration as required BEFORE
    // issuing a potentially destructive API.
    //
    m342_restore_required = true;

    uint32_t start = time_us_32();

    disk_metadata_result_t result =
        disk_metadata_write(
            M342_DRIVE,
            metadata,
            &error);

    uint32_t duration =
        (uint32_t)(time_us_32() - start);

    if (elapsed != NULL)
        *elapsed = duration;

    bool ok = m342_check_value(
        label,
        result,
        DISK_METADATA_OK);

    ok &= m342_check_metadata_error(&error);

    ok &= m342_check_stats_delta(
        &before,
        1u,
        expect_write ? 1u : 0u);

    ok &= m342_check(
        "Metadata input retained",
        memcmp(
            metadata,
            &saved,
            sizeof(saved)) == 0);

    ok &= m342_check_session();

    if (!ok)
        return false;

    ok &= m342_check_block();

    if (!ok)
        return false;

    ok &= m342_independent_read();

    if (!ok)
        return false;

    ok &= m342_read_metadata(
        DISK_METADATA_OK,
        metadata);

    return ok;
}

static bool m342_invalidate_test(
    const char *label,
    bool expect_write,
    uint32_t *elapsed) {
    m342_prepare_expected(NULL);

    disk_metadata_error_t error = {
        UINT32_MAX,
        UINT32_MAX};

    raw_test_stats_t before;

    raw_test_get_stats(&before);

    m342_restore_required = true;

    uint32_t start = time_us_32();

    disk_metadata_result_t result =
        disk_metadata_invalidate(
            M342_DRIVE,
            &error);

    uint32_t duration =
        (uint32_t)(time_us_32() - start);

    if (elapsed != NULL)
        *elapsed = duration;

    bool ok = m342_check_value(
        label,
        result,
        DISK_METADATA_OK);

    ok &= m342_check_metadata_error(&error);

    ok &= m342_check_stats_delta(
        &before,
        1u,
        expect_write ? 1u : 0u);

    ok &= m342_check_session();

    if (!ok)
        return false;

    ok &= m342_check_block();

    if (!ok)
        return false;

    ok &= m342_independent_read();

    if (!ok)
        return false;

    ok &= m342_read_metadata(
        DISK_METADATA_EMPTY,
        NULL);

    return ok;
}

static bool m342_test_a(void) {
    bool ok = m342_check_raw(
        "A: ACQUIRE Drive B",
        raw_acquire(M342_DRIVE),
        RAW_ERR_OK);

    if (!ok)
        return false;

    ok &= m342_check_session();

    if (!ok)
        return false;

    ok &= m342_check_raw(
        "A: Original block READ",
        raw_read(M342_OFFSET, RAW_BLOCK_SIZE),
        RAW_ERR_OK);

    if (!ok)
        return false;

    memcpy(
        m342_backup,
        raw_buffer,
        RAW_BLOCK_SIZE);

    m342_original_crc =
        crc32_compute(
            m342_backup,
            RAW_BLOCK_SIZE);

    memcpy(
        m342_expected,
        m342_backup,
        RAW_BLOCK_SIZE);

    //
    // Verify the backup using a second
    // independent Flash READ.
    //
    ok &= m342_independent_read();

    if (!ok)
        return false;

    m342_backup_valid = true;

    ok &= m342_check(
        "A: Backup valid",
        m342_backup_valid);

    return ok;
}

static bool m342_test_b(void) {
    raw_test_stats_t before;

    raw_test_get_stats(&before);

    bool ok = m342_check_raw(
        "B: First block WRITE rejected",
        raw_write(0u, RAW_BLOCK_SIZE),
        RAW_ERR_RANGE);

    ok &= m342_check_block();

    ok &= m342_check_stats_delta(
        &before, 0u, 0u);

    ok &= m342_check_session();

    return ok;
}

//
// Install a test record directly using RAW.
//
// Used for INVALID and noncanonical records
// that cannot be generated by normal WRITE.
//
static bool m342_install_record(
    const char *label,
    const uint8_t record[DISK_METADATA_SIZE]) {
    memcpy(
        m342_expected,
        m342_backup,
        RAW_BLOCK_SIZE);

    memcpy(
        &m342_expected[M342_META_POS],
        record,
        DISK_METADATA_SIZE);

    memcpy(
        raw_buffer,
        m342_expected,
        RAW_BLOCK_SIZE);

    raw_test_stats_t before;

    raw_test_get_stats(&before);

    m342_restore_required = true;

    bool ok = m342_check_raw(
        label,
        raw_write(M342_OFFSET, RAW_BLOCK_SIZE),
        RAW_ERR_OK);

    ok &= m342_check_stats_delta(
        &before, 0u, 1u);

    ok &= m342_check_session();

    if (!ok)
        return false;

    ok &= m342_check_block();

    if (!ok)
        return false;

    return m342_independent_read();
}

static bool m342_test_c(void) {
    uint8_t invalid[DISK_METADATA_SIZE];

    memset(invalid, 0xEF, sizeof(invalid));

    //
    // Establish a deterministic INVALID state.
    //
    if (memcmp(
            &m342_backup[M342_META_POS],
            invalid,
            DISK_METADATA_SIZE) != 0) {

        if (!m342_install_record(
                "C: Install INVALID record",
                invalid))
            return false;
    }

    if (!m342_read_metadata(
            DISK_METADATA_INVALID,
            NULL))
        return false;

    disk_metadata_t metadata =
        m342_make_metadata(
            256256u, "test.dsk");

    return m342_metadata_write_test(
        "C: INVALID to VALID",
        &metadata,
        m342_record_c,
        true,
        &m342_write_elapsed);
}

static bool m342_test_d(void) {
    disk_metadata_t metadata =
        m342_make_metadata(
            256256u, "test.dsk");

    return m342_metadata_write_test(
        "D: Identical WRITE skipped",
        &metadata,
        m342_record_c,
        false,
        &m342_skip_elapsed);
}

static bool m342_test_e(void) {
    disk_metadata_t metadata =
        m342_make_metadata(
            262016u, "test.dsk");

    return m342_metadata_write_test(
        "E: Change SIZE",
        &metadata,
        m342_record_e,
        true,
        NULL);
}

static bool m342_test_f(void) {
    disk_metadata_t metadata =
        m342_make_metadata(
            262016u, "other.dsk");

    return m342_metadata_write_test(
        "F: Change FILENAME",
        &metadata,
        m342_record_f,
        true,
        NULL);
}

static bool m342_test_g(void) {
    uint8_t record[DISK_METADATA_SIZE];

    m342_make_record(
        record,
        m342_record_g_noncanonical);

    if (!m342_install_record(
            "G: Install noncanonical record",
            record))
        return false;

    disk_metadata_t metadata =
        m342_make_metadata(
            128u, "test.dsk");

    //
    // The noncanonical record must decode
    // successfully to the same logical metadata.
    //
    if (!m342_read_metadata(
            DISK_METADATA_OK,
            &metadata))
        return false;

    //
    // Logical values are identical,
    // but serialized bytes are different.
    //
    return m342_metadata_write_test(
        "G: Canonicalization WRITE",
        &metadata,
        m342_record_g_canonical,
        true,
        NULL);
}

static bool m342_test_h(void) {
    return m342_invalidate_test(
        "H: VALID to EMPTY",
        true,
        &m342_invalidate_elapsed);
}

static bool m342_test_i(void) {
    return m342_invalidate_test(
        "I: EMPTY invalidate skipped",
        false,
        &m342_invalidate_skip_elapsed);
}

static bool m342_test_j(void) {
    disk_metadata_t metadata =
        m342_make_metadata(
            262016u, "");

    return m342_metadata_write_test(
        "J: EMPTY to VALID",
        &metadata,
        m342_record_j,
        true,
        NULL);
}

static bool m342_restore(void) {
    if (!m342_restore_required)
        return true;

    bool ok = m342_check(
        "K: Backup available",
        m342_backup_valid);

    ok &= m342_check_session();

    ok &= m342_check_value(
        "K: Backup CRC32 retained",
        crc32_compute(
            m342_backup,
            RAW_BLOCK_SIZE),
        m342_original_crc);

    if (!ok)
        return false;

    memcpy(
        m342_expected,
        m342_backup,
        RAW_BLOCK_SIZE);

    memcpy(
        raw_buffer,
        m342_backup,
        RAW_BLOCK_SIZE);

    raw_test_stats_t before;

    raw_test_get_stats(&before);

    ok &= m342_check_raw(
        "K: Restore original block",
        raw_write(M342_OFFSET, RAW_BLOCK_SIZE),
        RAW_ERR_OK);

    ok &= m342_check_stats_delta(
        &before, 0u, 1u);

    if (!ok)
        return false;

    ok &= m342_check_block();

    if (!ok)
        return false;

    ok &= m342_independent_read();

    if (!ok)
        return false;

    m342_restored_crc =
        crc32_compute(
            raw_buffer,
            RAW_BLOCK_SIZE);

    ok &= m342_check(
        "K: Original 4096 B restored",
        memcmp(
            raw_buffer,
            m342_backup,
            RAW_BLOCK_SIZE) == 0);

    ok &= m342_check_value(
        "K: Original CRC32 restored",
        m342_restored_crc,
        m342_original_crc);

    if (ok) {

        m342_restore_confirmed = true;
        m342_restore_required = false;
    }

    return ok;
}

#if M342_RECOVERY_ONLY

//
// Check the exact expected block pattern.
//
// restored == false:
//   3840 bytes FF + 224 bytes EF + 32 bytes FF
//
// restored == true:
//   3840 bytes FF + 256 bytes EF
//
static bool m342_recovery_pattern(
    const uint8_t *buffer,
    bool restored) {
    for (uint32_t i = 0u;
         i < RAW_BLOCK_SIZE;
         ++i) {

        uint8_t expected;

        if (i < 3840u) {
            expected = 0xFFu;
        } else if (i < M342_META_POS) {
            expected = 0xEFu;
        } else {
            expected = restored ? 0xEFu : 0xFFu;
        }

        if (buffer[i] != expected)
            return false;
    }

    return true;
}

static bool m342_recovery(void) {
    //
    // R1: Acquire Drive B only.
    //
    bool ok = m342_check_raw(
        "R1: ACQUIRE Drive B",
        raw_acquire(M342_DRIVE),
        RAW_ERR_OK);

    if (!ok)
        return false;

    if (!m342_check_session())
        return false;

    //
    // R2: Read the current physical block.
    //
    raw_test_stats_t before;

    raw_test_get_stats(&before);

    ok = m342_check_raw(
        "R2: Current block READ",
        raw_read(M342_OFFSET, RAW_BLOCK_SIZE),
        RAW_ERR_OK);

    ok &= m342_check_stats_delta(
        &before, 1u, 0u);

    if (!ok)
        return false;

    uint32_t current_crc =
        crc32_compute(
            raw_buffer,
            RAW_BLOCK_SIZE);

    //
    // Preserve the current Flash contents.
    //
    memcpy(
        m342_backup,
        raw_buffer,
        RAW_BLOCK_SIZE);

    m342_backup_valid = true;

    //
    // R3: Check whether restoration is
    // already complete.
    //
    if (current_crc ==
            M342_RECOVERY_TARGET_CRC &&
        m342_recovery_pattern(
            raw_buffer, true)) {

        m342_original_crc =
            M342_RECOVERY_TARGET_CRC;

        m342_restored_crc =
            current_crc;

        m342_restore_required = false;
        m342_restore_confirmed = true;

        return m342_check(
            "R3: Already restored",
            true);
    }

    //
    // R4: Validate the current block.
    // Never WRITE unexpected contents.
    //
    ok = m342_check_value(
        "R4: Current block CRC32",
        current_crc,
        M342_RECOVERY_BEFORE_CRC);

    ok &= m342_check(
        "R4: Current 4096 B pattern",
        m342_recovery_pattern(
            raw_buffer, false));

    if (!ok)
        return false;

    //
    // R5: Construct the recovery image.
    //
    memcpy(
        m342_expected,
        m342_backup,
        RAW_BLOCK_SIZE);

    memset(
        &m342_expected[M342_META_POS],
        0xEF,
        DISK_METADATA_SIZE);

    m342_original_crc =
        M342_RECOVERY_TARGET_CRC;

    ok = m342_check_value(
        "R5: Recovery image CRC32",
        crc32_compute(
            m342_expected,
            RAW_BLOCK_SIZE),
        M342_RECOVERY_TARGET_CRC);

    ok &= m342_check(
        "R5: Recovery image pattern",
        m342_recovery_pattern(
            m342_expected, true));

    ok &= m342_check(
        "R5: Non-metadata 4064 B retained",
        memcmp(
            m342_expected,
            m342_backup,
            M342_META_POS) == 0);

    ok &= m342_check_session();

    if (!ok)
        return false;

    //
    // R6: Restore the entire 4 KiB block.
    //
    memcpy(
        raw_buffer,
        m342_expected,
        RAW_BLOCK_SIZE);

    raw_test_get_stats(&before);

    m342_restore_required = true;

    ok = m342_check_raw(
        "R6: Recovery WRITE",
        raw_write(
            M342_OFFSET,
            RAW_BLOCK_SIZE),
        RAW_ERR_OK);

    ok &= m342_check_stats_delta(
        &before, 0u, 1u);

    if (!ok)
        return false;

    ok &= m342_check(
        "R6: RAW verify buffer comparison",
        memcmp(
            raw_buffer,
            m342_expected,
            RAW_BLOCK_SIZE) == 0);

    if (!ok)
        return false;

    //
    // R7: Independent Flash READ.
    //
    if (!m342_independent_read())
        return false;

    //
    // R8: Final recovery verification.
    //
    m342_restored_crc =
        crc32_compute(
            raw_buffer,
            RAW_BLOCK_SIZE);

    ok = m342_check_value(
        "R8: Restored CRC32",
        m342_restored_crc,
        M342_RECOVERY_TARGET_CRC);

    ok &= m342_check(
        "R8: Restored 4096 B pattern",
        m342_recovery_pattern(
            raw_buffer, true));

    ok &= m342_check(
        "R8: Non-metadata 4064 B retained",
        memcmp(
            raw_buffer,
            m342_backup,
            M342_META_POS) == 0);

    if (ok) {

        m342_restore_required = false;
        m342_restore_confirmed = true;
    }

    return ok;
}

#endif // M342_RECOVERY_ONLY

static void m342_core1_entry(void) {

#if M342_RECOVERY_ONLY

    bool ok = m342_recovery();

#else

    bool ok =
        m342_test_a() &&
        // m342_test_b() &&
        m342_test_c() &&
        m342_test_d() &&
        m342_test_e() &&
        m342_test_f() &&
        m342_test_g() &&
        m342_test_h() &&
        m342_test_i() &&
        m342_test_j();

    //
    // Restoration must be attempted even
    // when a previous test has failed.
    //
    bool restored = m342_restore();

    ok &= restored;

#endif

    //
    // Never force RELEASE after a failed
    // restoration.
    //
    if (!m342_restore_required &&
        raw_session_matches(M342_DRIVE)) {

        ok &= m342_check_raw(
            "K: RAW RELEASE",
            raw_release(),
            RAW_ERR_OK);
    }

    ok &= m342_check(
        "K: Session released",
        !raw_session_matches(M342_DRIVE));

    ok &= m342_check(
        "K: Owner NONE",
        flash_owner_get() ==
            FLASH_OWNER_NONE);

    raw_test_get_stats(
        &m342_final_stats);

    m342_check(
        "Core1 test completion",
        ok);

    atomic_store_explicit(
        &m342_done,
        true,
        memory_order_release);

    while (true)
        tight_loop_contents();
}

static void m342_poll(void) {
    tud_task();

    cdc_send_poll();
    cdc_receive_poll();

    pt_qmi_flash_poll();
    pt_qmi_floppy_poll();

    flp_service_poll();
    raw_service_poll();

    tight_loop_contents();
}

static bool m342_all_idle(void) {
    return raw_service_is_idle() &&
           !raw_service_has_session() &&
           flash_owner_get() == FLASH_OWNER_NONE &&
           pt_issue_ready() &&
           pt_floppy_issue_ready() &&
           flp_service_is_idle() &&
           m342_flags_idle();
}

static uint8_t m342_memory_pattern(
    uint32_t address) {
    return (uint8_t)(address ^
                     (address >> 8) ^
                     0x96u);
}

static void m342_prepare_memory(void) {
    for (uint32_t i = 0u;
         i < 65536u;
         ++i) {

        mem[i] =
            m342_memory_pattern(i);
    }
}

static bool m342_memory_retained(void) {
    for (uint32_t i = 0u;
         i < 65536u;
         ++i) {

        if (mem[i] !=
            m342_memory_pattern(i))
            return false;
    }

    return true;
}

static void m342_final_checks(void) {
    const raw_test_stats_t *s =
        &m342_final_stats;

    m342_check(
        "K: Backup valid",
        m342_backup_valid);

    m342_check(
        "K: Restoration confirmed",
        m342_restore_confirmed);

    m342_check(
        "K: Restoration not pending",
        !m342_restore_required);

    m342_check_value(
        "K: Total tail READ issues",
        s->tail_read_issue_count, 0u);

    m342_check_value(
        "K: ERASE entry / issue consistency",
        s->erase_enter_count,
        s->erase_issue_count);

    m342_check_value(
        "K: Total PROGRAM consistency",
        s->program_issue_count,
        s->erase_issue_count *
            M342_PAGE_COUNT);

    m342_check_value(
        "K: Total Verify consistency",
        s->verify_read_issue_count,
        s->erase_issue_count);

    m342_check_value(
        "K: Fault hits",
        s->fault_hit_count, 0u);

    m342_check_value(
        "K: Fault pending",
        s->fault_pending, 0u);

    m342_check(
        "K: 64 KiB main memory retention",
        m342_memory_retained());

    m342_check(
        "K: Final all idle",
        m342_all_idle());
}

static void m342_print_results(void) {
    for (uint32_t i = 0u;
         i < m342_log_count;
         ++i) {

        const m342_log_t *p =
            &m342_log[i];

        printf(
            "   %s: %s"
            " (actual=%lu expected=%lu)\n",
            p->label,
            p->actual == p->expected ? "PASS" : "FAIL",
            (unsigned long)p->actual,
            (unsigned long)p->expected);

        tud_task();
    }

    printf(
        "\nOriginal block:\n"
        "   Backup valid=%u\n"
        "   Original CRC32=%08lX\n"
        "   Restored CRC32=%08lX\n"
        "   Restore required=%u\n"
        "   Restore confirmed=%u\n",
        (unsigned int)m342_backup_valid,
        (unsigned long)m342_original_crc,
        (unsigned long)m342_restored_crc,
        (unsigned int)m342_restore_required,
        (unsigned int)m342_restore_confirmed);

    printf("   Original metadata:");

    for (uint32_t i = 0u;
         i < DISK_METADATA_SIZE;
         ++i) {

        printf(
            " %02X",
            (unsigned int)
                m342_backup[M342_META_POS + i]);
    }

    printf("\n");

    printf(
        "\nMetadata operation timing:\n"
        "   WRITE=%lu us\n"
        "   Identical WRITE=%lu us\n"
        "   INVALIDATE=%lu us\n"
        "   EMPTY INVALIDATE=%lu us\n",
        (unsigned long)m342_write_elapsed,
        (unsigned long)m342_skip_elapsed,
        (unsigned long)m342_invalidate_elapsed,
        (unsigned long)m342_invalidate_skip_elapsed);

    const raw_test_stats_t *s =
        &m342_final_stats;

    printf(
        "\nRAW statistics:\n"
        "   Normal READ issues=%lu\n"
        "   Tail READ issues=%lu\n"
        "   ERASE state entries=%lu\n"
        "   ERASE issues=%lu\n"
        "   PROGRAM issues=%lu\n"
        "   Verify READ issues=%lu\n"
        "   Fault hits=%lu\n"
        "   Fault pending=%lu\n",
        (unsigned long)s->read_issue_count,
        (unsigned long)s->tail_read_issue_count,
        (unsigned long)s->erase_enter_count,
        (unsigned long)s->erase_issue_count,
        (unsigned long)s->program_issue_count,
        (unsigned long)s->verify_read_issue_count,
        (unsigned long)s->fault_hit_count,
        (unsigned long)s->fault_pending);

    printf(
        "\nChecks=%lu errors=%lu\n"
        "Logs stored=%lu dropped=%lu\n"
        "MODE 34 SUBTEST 2: %s\n",
        (unsigned long)m342_checks,
        (unsigned long)m342_errors,
        (unsigned long)m342_log_count,
        (unsigned long)m342_log_dropped,
        m342_errors == 0u &&
                m342_log_dropped == 0u
            ? "ALL PASS"
            : "FAIL");

    if (m342_restore_required) {

        printf(
            "\nWARNING:\n"
            "Original block restoration failed.\n"
            "Backup retained in SRAM.\n"
            "Do not reset or power off.\n");
    }
#if M342_RECOVERY_ONLY

    printf(
        "\nRECOVERY RESULT: %s\n",
        m342_restore_confirmed &&
                !m342_restore_required &&
                m342_errors == 0u &&
                m342_log_dropped == 0u
            ? "ALL PASS"
            : "FAIL");

#endif
}

int z80_test_main(void) {
    //
    // Keep external Z80 in RESET.
    //
    z80_gpio_init();

    stdio_init_all();
    cdc_wait_connected();

    printf(
        "\n------ rp2350 start ------\n"
        "CP/M Step 7-5-4-4:\n"
        "Disk metadata Flash test\n"
        "Test mode: 34\n"
        "Subtest: 2\n"
        "WRITE / INVALIDATE / write skip\n"
        "Destructive test: Drive B only\n"
        "Test address: %08lX\n",
        (unsigned long)M342_ADDRESS);
#if M342_RECOVERY_ONLY
    printf(
        "RECOVERY ONLY MODE\n"
        "Expected current CRC32: %08lX\n"
        "Recovery target CRC32: %08lX\n",
        (unsigned long)
            M342_RECOVERY_BEFORE_CRC,
        (unsigned long)
            M342_RECOVERY_TARGET_CRC);
#endif

    z80_pio_init();
    z80_mem_init();
    io_shared_init();

    atomic_store_explicit(
        &z80_reset_request,
        false,
        memory_order_relaxed);

    atomic_store_explicit(
        &z80_restart_request,
        false,
        memory_order_relaxed);

    qmi_init();

    bool flp_ok = flp_service_init();

    printf(
        "Floppy service initialization: %s\n",
        flp_ok ? "PASS" : "FAIL");

    bool raw_ok =
        flp_ok && raw_service_init();

    printf(
        "RAW service initialization: %s\n",
        raw_ok ? "PASS" : "FAIL");

    bool geometry_ok =
        sector_size[0] == 128u &&
        sector_size[1] == 128u &&
        drive_size[0] == 2047u &&
        drive_size[1] == 2047u;

    printf(
        "Floppy geometry: %s\n",
        geometry_ok ? "PASS" : "FAIL");

    if (!raw_ok ||
        !geometry_ok ||
        !m342_all_idle()) {

        printf(
            "MODE 34: Initialization FAIL\n");

        while (true) {

            tud_task();
            tight_loop_contents();
        }
    }

    m342_checks = 0u;
    m342_errors = 0u;

    m342_log_count = 0u;
    m342_log_dropped = 0u;

    m342_backup_valid = false;
    m342_restore_required = false;
    m342_restore_confirmed = false;

    m342_prepare_memory();

    atomic_store_explicit(
        &m342_done,
        false,
        memory_order_relaxed);

    printf("Launching Core1 test...\n");

    uint32_t start = time_us_32();

    multicore_launch_core1(
        m342_core1_entry);

    bool timeout = false;

    while (!atomic_load_explicit(
        &m342_done,
        memory_order_acquire)) {

        m342_poll();

        if ((uint32_t)(time_us_32() - start) >=
            M342_TIMEOUT_US) {

            timeout = true;
            break;
        }
    }

    if (timeout) {

        printf(
            "Overall test timeout: FAIL\n"
            "Keeping services active...\n");

        //
        // Never reset Core1 or force ownership
        // release during a destructive test.
        //
        while (!atomic_load_explicit(
            &m342_done,
            memory_order_acquire)) {

            m342_poll();
        }

        m342_check(
            "Overall test timeout",
            false);
    }

    uint32_t elapsed =
        (uint32_t)(time_us_32() - start);

    m342_final_checks();

    m342_print_results();

    printf(
        "Total elapsed=%lu us\n",
        (unsigned long)elapsed);

    //
    // Keep services available, especially
    // if restoration has failed.
    //
    while (true)
        m342_poll();
}

#undef M342_DRIVE
#undef M342_OFFSET
#undef M342_ADDRESS
#undef M342_META_POS
#undef M342_PAGE_COUNT
#undef M342_TIMEOUT_US
#undef M342_LOG_MAX

#endif // MODE 34 SUBTEST 2
//
// MODE 34 SUBTEST 3:
// FLOPPY boundary / metadata protection.
//

#if Z80_TEST_8_3_MODE == 34 && RAW34_SUBTEST == 3

#define M343_DRIVE 1u
#define M343_OFFSET 0x0003F000u
#define M343_ADDRESS 0x003FF000u
#define M343_META_POS 4064u
#define M343_LOG_MAX 1024u
#define M343_TIMEOUT_US 30000000u

#if M343_SECTOR_SIZE == 128u

#define M343_SECTOR_COUNT 2047u
#define M343_LAST_LBA 2046u
#define M343_DATA_POS 3840u

#else

#define M343_SECTOR_COUNT 1023u
#define M343_LAST_LBA 1022u
#define M343_DATA_POS 3584u

#endif

_Static_assert(NUM_DRIVE == 2,
               "Two drives required");

_Static_assert(FLASH_SIZE == 0x00400000u,
               "4 MiB Flash required");

_Static_assert(DRIVE_A_SIZE == 0x40000u &&
                   DRIVE_B_SIZE == 0x40000u,
               "256 KiB drives required");

_Static_assert(RAW_BLOCK_SIZE == 4096u,
               "4 KiB RAW block required");

_Static_assert(DISK_METADATA_SIZE == 32u,
               "32-byte metadata required");

_Static_assert(
    M343_DATA_POS + M343_SECTOR_SIZE <=
        M343_META_POS,
    "Test sector overlaps metadata");

typedef struct {
    const char *label;
    uint32_t actual;
    uint32_t expected;
} m343_log_t;

static m343_log_t m343_log[M343_LOG_MAX];

static uint32_t m343_checks;
static uint32_t m343_errors;
static uint32_t m343_log_count;
static uint32_t m343_log_dropped;

static atomic_bool m343_done;

static bool m343_backup_valid;
static bool m343_restore_required;
static bool m343_restore_confirmed;

static uint32_t m343_original_crc;
static uint32_t m343_modified_crc;
static uint32_t m343_restored_crc;

static uint32_t m343_write_elapsed;
static uint32_t m343_read_elapsed;

static _Alignas(4) uint8_t
    m343_backup[RAW_BLOCK_SIZE];

static _Alignas(4) uint8_t
    m343_expected[RAW_BLOCK_SIZE];

static _Alignas(4) uint8_t
    m343_reference[RAW_BLOCK_SIZE];

static uint8_t m343_tx[256];
static uint8_t m343_rx[256];
static uint8_t m343_saved[256];

static raw_test_stats_t m343_final_stats;

//
// Logging must never affect test judgment.
//
static bool m343_check_value(
    const char *label,
    uint32_t actual,
    uint32_t expected) {
    bool pass = actual == expected;

    ++m343_checks;

    if (!pass)
        ++m343_errors;

    if (m343_log_count < M343_LOG_MAX) {

        m343_log_t *p =
            &m343_log[m343_log_count++];

        p->label = label;
        p->actual = actual;
        p->expected = expected;

    } else {

        ++m343_log_dropped;
    }

    return pass;
}

static bool m343_check(
    const char *label,
    bool pass) {
    return m343_check_value(
        label, pass ? 1u : 0u, 1u);
}

static bool m343_flags_idle(void) {
    return raw_flag_load(&raw_shared.trigger) == 0u &&
           raw_flag_load(&raw_shared.ack) == 0u &&
           raw_flag_load(&raw_shared.result) == 0u;
}

static bool m343_check_raw(
    const char *label,
    uint32_t result) {
    bool ok = m343_check_value(
        label, result, RAW_ERR_OK);

    ok &= m343_check_value(
        "RAW detail",
        raw_get_detail(), 0u);

    ok &= m343_check(
        "RAW handshake idle",
        m343_flags_idle());

    return ok;
}

static bool m343_no_owner(void) {
    bool ok = m343_check(
        "Drive A session absent",
        !raw_session_matches(0u));

    ok &= m343_check(
        "Drive B session absent",
        !raw_session_matches(1u));

    ok &= m343_check(
        "Owner NONE",
        flash_owner_get() == FLASH_OWNER_NONE);

    ok &= m343_check(
        "FLOPPY issue ready",
        pt_floppy_issue_ready());

    ok &= m343_check(
        "RAW handshake idle",
        m343_flags_idle());

    return ok;
}

static bool m343_acquire(uint32_t drive) {
    if (!m343_no_owner())
        return false;

    if (!m343_check_raw(
            "RAW ACQUIRE",
            raw_acquire(drive)))
        return false;

    bool ok = m343_check(
        "RAW session retained",
        raw_session_matches(drive));

    ok &= m343_check(
        "RAW owner retained",
        flash_owner_get() == FLASH_OWNER_RAW);

    return ok;
}

static bool m343_release(void) {
    if (!m343_check_raw(
            "RAW RELEASE",
            raw_release()))
        return false;

    return m343_no_owner();
}

//
// Wait for both completion and retirement.
//
// Never abandon an active operation.
//
static bool m343_wait_floppy(void) {
    while (!pt_floppy_is_done() ||
           !pt_floppy_issue_ready()) {

        tight_loop_contents();
    }

    bool ok = m343_check_value(
        "FLOPPY completion error",
        (uint32_t)pt_floppy_error_code(),
        PT_FLOPPY_RESULT_OK);

    ok &= m343_no_owner();

    return ok;
}

//
// Core0-only final idle check.
//
static bool m343_all_idle(void) {
    return raw_service_is_idle() &&
           !raw_service_has_session() &&
           flash_owner_get() == FLASH_OWNER_NONE &&
           pt_issue_ready() &&
           pt_floppy_issue_ready() &&
           flp_service_is_idle() &&
           m343_flags_idle();
}

static bool m343_test_a(void) {
    if (!m343_acquire(M343_DRIVE))
        return false;

    if (!m343_check_raw(
            "A: Original block READ",
            raw_read(M343_OFFSET,
                     RAW_BLOCK_SIZE)))
        return false;

    memcpy(
        m343_backup,
        raw_buffer,
        RAW_BLOCK_SIZE);

    m343_original_crc =
        crc32_compute(
            m343_backup,
            RAW_BLOCK_SIZE);

    //
    // Independent backup verification.
    //
    memset(raw_buffer, 0x5Au, RAW_BLOCK_SIZE);

    if (!m343_check_raw(
            "A: Independent block READ",
            raw_read(M343_OFFSET,
                     RAW_BLOCK_SIZE)))
        return false;

    bool ok = m343_check(
        "A: Backup 4096 B comparison",
        memcmp(
            raw_buffer,
            m343_backup,
            RAW_BLOCK_SIZE) == 0);

    ok &= m343_check_value(
        "A: Backup CRC32",
        crc32_compute(
            raw_buffer,
            RAW_BLOCK_SIZE),
        m343_original_crc);

    if (!ok)
        return false;

    m343_backup_valid = true;

    return m343_release();
}

static bool m343_test_b(void) {
    for (uint32_t drive = 0u;
         drive < NUM_DRIVE;
         ++drive) {

        if (!m343_acquire(drive))
            return false;

        if (!m343_check_raw(
                "B: Reference RAW READ",
                raw_read(M343_OFFSET,
                         RAW_BLOCK_SIZE)))
            return false;

        memcpy(
            m343_reference,
            raw_buffer,
            RAW_BLOCK_SIZE);

        if (!m343_release())
            return false;

        memset(m343_rx, 0x5Au,
               sizeof(m343_rx));

        if (!m343_check(
                drive == 0u ? "B: Drive A last LBA READ" : "B: Drive B last LBA READ",
                pt_issue_floppy_read(
                    (int)drive,
                    M343_LAST_LBA,
                    m343_rx)))
            return false;

        if (!m343_wait_floppy())
            return false;

        bool ok = m343_check(
            "B: Sector data comparison",
            memcmp(
                m343_rx,
                &m343_reference[M343_DATA_POS],
                M343_SECTOR_SIZE) == 0);

        //
        // Check bytes beyond the requested
        // sector length.
        //
        for (uint32_t i = M343_SECTOR_SIZE;
             i < sizeof(m343_rx);
             ++i) {

            if (m343_rx[i] != 0x5Au) {
                ok = false;
                break;
            }
        }

        if (!m343_check(
                "B: READ buffer bounds", ok))
            return false;
    }

    return true;
}

static bool m343_test_c(void) {
    const uint32_t invalid_lba[] = {
        M343_SECTOR_COUNT,
        M343_SECTOR_COUNT + 1u,
        UINT32_MAX};

    for (uint32_t drive = 0u;
         drive < NUM_DRIVE;
         ++drive) {

        for (uint32_t i = 0u;
             i < sizeof(invalid_lba) /
                     sizeof(invalid_lba[0]);
             ++i) {

            if (!m343_no_owner())
                return false;

            memset(m343_rx, 0x96u,
                   sizeof(m343_rx));

            memcpy(m343_saved, m343_rx,
                   sizeof(m343_rx));

            bool accepted =
                pt_issue_floppy_read(
                    (int)drive,
                    invalid_lba[i],
                    m343_rx);

            if (!m343_check(
                    "C: Invalid LBA READ rejected",
                    !accepted)) {

                m343_wait_floppy();
                return false;
            }

            bool ok = m343_check(
                "C: READ buffer retained",
                memcmp(
                    m343_rx,
                    m343_saved,
                    sizeof(m343_rx)) == 0);

            ok &= m343_no_owner();

            if (!ok)
                return false;
        }
    }

    return true;
}

static bool m343_test_d(void) {
    if (!m343_check(
            "D: Backup available",
            m343_backup_valid))
        return false;

    if (!m343_no_owner())
        return false;

    //
    // Use the original contents of the
    // reserved final physical sector.
    //
    memcpy(
        m343_tx,
        &m343_backup[RAW_BLOCK_SIZE - M343_SECTOR_SIZE],
        M343_SECTOR_SIZE);

    memcpy(
        m343_saved,
        m343_tx,
        M343_SECTOR_SIZE);

    //
    // Conservatively require restoration
    // before submitting a WRITE request.
    //
    m343_restore_required = true;

    bool accepted =
        pt_issue_floppy_write(
            M343_DRIVE,
            M343_SECTOR_COUNT,
            m343_tx);

    if (!m343_check(
            "D: Reserved LBA WRITE rejected",
            !accepted)) {

        m343_wait_floppy();
        return false;
    }

    bool ok = m343_check(
        "D: WRITE buffer retained",
        memcmp(
            m343_tx,
            m343_saved,
            M343_SECTOR_SIZE) == 0);

    ok &= m343_no_owner();

    return ok;
}

static bool m343_test_e(void) {
    if (!m343_check(
            "E: Backup available",
            m343_backup_valid))
        return false;

    if (!m343_no_owner())
        return false;

    memcpy(
        m343_expected,
        m343_backup,
        RAW_BLOCK_SIZE);

    //
    // Every byte differs from the original.
    //
    for (uint32_t i = 0u;
         i < M343_SECTOR_SIZE;
         ++i) {

        m343_tx[i] =
            m343_backup[M343_DATA_POS + i] ^
            0xFFu;
    }

    memcpy(
        &m343_expected[M343_DATA_POS],
        m343_tx,
        M343_SECTOR_SIZE);

    memcpy(
        m343_saved,
        m343_tx,
        M343_SECTOR_SIZE);

    bool ok = m343_check(
        "E: Metadata excluded from WRITE",
        memcmp(
            &m343_expected[M343_META_POS],
            &m343_backup[M343_META_POS],
            DISK_METADATA_SIZE) == 0);

    if (!ok)
        return false;

    m343_restore_required = true;

    uint32_t start = time_us_32();

    if (!m343_check(
            "E: Last valid LBA WRITE accepted",
            pt_issue_floppy_write(
                M343_DRIVE,
                M343_LAST_LBA,
                m343_tx)))
        return false;

    if (!m343_wait_floppy())
        return false;

    m343_write_elapsed =
        (uint32_t)(time_us_32() - start);

    return m343_check(
        "E: WRITE input retained",
        memcmp(
            m343_tx,
            m343_saved,
            M343_SECTOR_SIZE) == 0);
}

static bool m343_test_f(void) {
    memset(m343_rx, 0x5Au,
           sizeof(m343_rx));

    uint32_t start = time_us_32();

    if (!m343_check(
            "F: Last LBA READ accepted",
            pt_issue_floppy_read(
                M343_DRIVE,
                M343_LAST_LBA,
                m343_rx)))
        return false;

    if (!m343_wait_floppy())
        return false;

    m343_read_elapsed =
        (uint32_t)(time_us_32() - start);

    return m343_check(
        "F: Written sector comparison",
        memcmp(
            m343_rx,
            m343_tx,
            M343_SECTOR_SIZE) == 0);
}

static bool m343_test_g(void) {
    if (!m343_acquire(M343_DRIVE))
        return false;

    if (!m343_check_raw(
            "G: Independent RAW READ",
            raw_read(M343_OFFSET,
                     RAW_BLOCK_SIZE)))
        return false;

    m343_modified_crc =
        crc32_compute(
            raw_buffer,
            RAW_BLOCK_SIZE);

    bool ok = m343_check(
        "G: Written sector comparison",
        memcmp(
            &raw_buffer[M343_DATA_POS],
            m343_tx,
            M343_SECTOR_SIZE) == 0);

    ok &= m343_check(
        "G: Prefix retained",
        memcmp(
            raw_buffer,
            m343_backup,
            M343_DATA_POS) == 0);

    const uint32_t tail =
        M343_DATA_POS + M343_SECTOR_SIZE;

    ok &= m343_check(
        "G: Suffix retained",
        memcmp(
            &raw_buffer[tail],
            &m343_backup[tail],
            RAW_BLOCK_SIZE - tail) == 0);

    ok &= m343_check(
        "G: Metadata 32 B retained",
        memcmp(
            &raw_buffer[M343_META_POS],
            &m343_backup[M343_META_POS],
            DISK_METADATA_SIZE) == 0);

    ok &= m343_check(
        "G: Full 4096 B comparison",
        memcmp(
            raw_buffer,
            m343_expected,
            RAW_BLOCK_SIZE) == 0);

    ok &= m343_check_value(
        "G: Modified block CRC32",
        m343_modified_crc,
        crc32_compute(
            m343_expected,
            RAW_BLOCK_SIZE));

    //
    // Keep RAW ownership for restoration.
    //
    return ok;
}

static bool m343_restore(void) {
    if (!m343_restore_required)
        return true;

    bool ok = m343_check(
        "H: Backup valid",
        m343_backup_valid);

    ok &= m343_check_value(
        "H: Backup CRC32 retained",
        crc32_compute(
            m343_backup,
            RAW_BLOCK_SIZE),
        m343_original_crc);

    if (!ok)
        return false;

    //
    // Acquire RAW ownership if Group G
    // was not reached.
    //
    if (!raw_session_matches(M343_DRIVE)) {

        if (!m343_acquire(M343_DRIVE))
            return false;
    }

    ok = m343_check(
        "H: RAW owner retained",
        flash_owner_get() == FLASH_OWNER_RAW);

    ok &= m343_check(
        "H: FLOPPY issue ready",
        pt_floppy_issue_ready());

    ok &= m343_check(
        "H: RAW handshake idle",
        m343_flags_idle());

    if (!ok)
        return false;

    memcpy(
        raw_buffer,
        m343_backup,
        RAW_BLOCK_SIZE);

    if (!m343_check_raw(
            "H: Restore original block",
            raw_write(M343_OFFSET,
                      RAW_BLOCK_SIZE)))
        return false;

    memset(raw_buffer, 0x5Au,
           RAW_BLOCK_SIZE);

    if (!m343_check_raw(
            "H: Independent restored READ",
            raw_read(M343_OFFSET,
                     RAW_BLOCK_SIZE)))
        return false;

    m343_restored_crc =
        crc32_compute(
            raw_buffer,
            RAW_BLOCK_SIZE);

    ok = m343_check(
        "H: Original 4096 B restored",
        memcmp(
            raw_buffer,
            m343_backup,
            RAW_BLOCK_SIZE) == 0);

    ok &= m343_check_value(
        "H: Original CRC32 restored",
        m343_restored_crc,
        m343_original_crc);

    if (!ok)
        return false;

    m343_restore_required = false;
    m343_restore_confirmed = true;

    return true;
}

static void m343_core1_entry(void) {
    bool ok =
        m343_test_a() &&
        m343_test_b() &&
        m343_test_c() &&
        m343_test_d() &&
        m343_test_e() &&
        m343_test_f() &&
        m343_test_g();

    //
    // Always attempt restoration,
    // independently of test result.
    //
    bool restored = m343_restore();

    ok &= restored;

    //
    // Release any remaining session only
    // when restoration is not pending.
    //
    if (!m343_restore_required) {

        if (raw_session_matches(0u) ||
            raw_session_matches(1u)) {

            ok &= m343_release();
        }
    }

    ok &= m343_no_owner();

    raw_test_get_stats(
        &m343_final_stats);

    m343_check(
        "Core1 test completion", ok);

    atomic_store_explicit(
        &m343_done,
        true,
        memory_order_release);

    while (true)
        tight_loop_contents();
}

static void m343_poll(void) {
    tud_task();

    cdc_send_poll();
    cdc_receive_poll();

    pt_qmi_flash_poll();
    pt_qmi_floppy_poll();

    //
    // No CP/M shared-register requests
    // are processed in this test.
    //
    raw_service_poll();

    tight_loop_contents();
}

static uint8_t m343_memory_pattern(
    uint32_t address) {
    return (uint8_t)(address ^
                     (address >> 8) ^
                     0x96u);
}

static void m343_prepare_memory(void) {
    for (uint32_t i = 0u;
         i < 65536u;
         ++i) {

        mem[i] = m343_memory_pattern(i);
    }
}

static bool m343_memory_retained(void) {
    for (uint32_t i = 0u;
         i < 65536u;
         ++i) {

        if (mem[i] !=
            m343_memory_pattern(i))
            return false;
    }

    return true;
}

static void m343_final_checks(void) {
    const raw_test_stats_t *s =
        &m343_final_stats;

    m343_check(
        "I: Backup valid",
        m343_backup_valid);

    m343_check(
        "I: Restoration confirmed",
        m343_restore_confirmed);

    m343_check(
        "I: Restoration not pending",
        !m343_restore_required);

    m343_check_value(
        "I: RAW normal READ issues",
        s->read_issue_count, 6u);

    m343_check_value(
        "I: RAW tail READ issues",
        s->tail_read_issue_count, 0u);

    m343_check_value(
        "I: RAW ERASE entries",
        s->erase_enter_count, 1u);

    m343_check_value(
        "I: RAW ERASE issues",
        s->erase_issue_count, 1u);

    m343_check_value(
        "I: RAW PROGRAM issues",
        s->program_issue_count, 16u);

    m343_check_value(
        "I: RAW Verify READ issues",
        s->verify_read_issue_count, 1u);

    m343_check_value(
        "I: Fault hits",
        s->fault_hit_count, 0u);

    m343_check_value(
        "I: Fault pending",
        s->fault_pending, 0u);

    m343_check(
        "I: 64 KiB memory retention",
        m343_memory_retained());

    m343_check(
        "I: Final all idle",
        m343_all_idle());
}

static void m343_print_results(void) {
    for (uint32_t i = 0u;
         i < m343_log_count;
         ++i) {

        const m343_log_t *p =
            &m343_log[i];

        printf(
            "   %s: %s"
            " (actual=%lu expected=%lu)\n",
            p->label,
            p->actual == p->expected ? "PASS" : "FAIL",
            (unsigned long)p->actual,
            (unsigned long)p->expected);

        tud_task();
    }

    printf(
        "\nBlock verification:\n"
        "   Backup valid=%u\n"
        "   Original CRC32=%08lX\n"
        "   Modified CRC32=%08lX\n"
        "   Restored CRC32=%08lX\n"
        "   Restore required=%u\n"
        "   Restore confirmed=%u\n",
        (unsigned int)m343_backup_valid,
        (unsigned long)m343_original_crc,
        (unsigned long)m343_modified_crc,
        (unsigned long)m343_restored_crc,
        (unsigned int)m343_restore_required,
        (unsigned int)m343_restore_confirmed);

    printf("   Original metadata:");

    for (uint32_t i = 0u;
         i < DISK_METADATA_SIZE;
         ++i) {

        printf(
            " %02X",
            (unsigned int)
                m343_backup[M343_META_POS + i]);
    }

    printf(
        "\n\nFLOPPY operation timing:\n"
        "   WRITE=%lu us\n"
        "   READ=%lu us\n",
        (unsigned long)m343_write_elapsed,
        (unsigned long)m343_read_elapsed);

    const raw_test_stats_t *s =
        &m343_final_stats;

    printf(
        "\nRAW statistics:\n"
        "   Normal READ issues=%lu\n"
        "   Tail READ issues=%lu\n"
        "   ERASE state entries=%lu\n"
        "   ERASE issues=%lu\n"
        "   PROGRAM issues=%lu\n"
        "   Verify READ issues=%lu\n"
        "   Fault hits=%lu\n"
        "   Fault pending=%lu\n",
        (unsigned long)s->read_issue_count,
        (unsigned long)s->tail_read_issue_count,
        (unsigned long)s->erase_enter_count,
        (unsigned long)s->erase_issue_count,
        (unsigned long)s->program_issue_count,
        (unsigned long)s->verify_read_issue_count,
        (unsigned long)s->fault_hit_count,
        (unsigned long)s->fault_pending);

    printf(
        "\nChecks=%lu errors=%lu\n"
        "Logs stored=%lu dropped=%lu\n"
        "MODE 34 SUBTEST 3 (%u B): %s\n",
        (unsigned long)m343_checks,
        (unsigned long)m343_errors,
        (unsigned long)m343_log_count,
        (unsigned long)m343_log_dropped,
        (unsigned int)M343_SECTOR_SIZE,
        m343_errors == 0u &&
                m343_log_dropped == 0u &&
                m343_restore_confirmed &&
                !m343_restore_required
            ? "ALL PASS"
            : "FAIL");

    if (m343_restore_required) {

        printf(
            "\nWARNING:\n"
            "Original block restoration failed.\n"
            "Backup retained in SRAM.\n"
            "Do not reset or power off.\n");
    }
}

int z80_test_main(void) {
    //
    // Keep external Z80 in RESET.
    //
    z80_gpio_init();

    stdio_init_all();
    cdc_wait_connected();

    printf(
        "\n------ rp2350 start ------\n"
        "CP/M Step 7-5-4-4:\n"
        "Disk metadata Flash test\n"
        "Test mode: 34\n"
        "Subtest: 3\n"
        "FLOPPY boundary / metadata protection\n"
        "Sector size: %u B\n"
        "Expected sector count: %lu\n"
        "Last valid LBA: %lu\n"
        "First invalid LBA: %lu\n"
        "Destructive test: Drive B only\n"
        "Test address: %08lX\n",
        (unsigned int)M343_SECTOR_SIZE,
        (unsigned long)M343_SECTOR_COUNT,
        (unsigned long)M343_LAST_LBA,
        (unsigned long)M343_SECTOR_COUNT,
        (unsigned long)M343_ADDRESS);

    z80_pio_init();
    z80_mem_init();
    io_shared_init();

    atomic_store_explicit(
        &z80_reset_request,
        false,
        memory_order_relaxed);

    atomic_store_explicit(
        &z80_restart_request,
        false,
        memory_order_relaxed);

    qmi_init();

    bool flp_ok = flp_service_init();

    printf(
        "Floppy service initialization: %s\n",
        flp_ok ? "PASS" : "FAIL");

    //
    // Override the default 128-byte
    // geometry before launching Core1.
    //
    bool geometry_init_ok = flp_ok;

#if M343_SECTOR_SIZE == 256u

    if (flp_ok) {

        sector_size[0] = 256u;
        sector_size[1] = 256u;

        geometry_init_ok =
            pt_qmi_floppy_init();
    }

#endif

    bool geometry_ok =
        geometry_init_ok &&
        sector_size[0] == M343_SECTOR_SIZE &&
        sector_size[1] == M343_SECTOR_SIZE &&
        drive_size[0] == M343_SECTOR_COUNT &&
        drive_size[1] == M343_SECTOR_COUNT;

    printf(
        "Drive A: sector=%lu count=%lu\n"
        "Drive B: sector=%lu count=%lu\n"
        "Floppy geometry: %s\n",
        (unsigned long)sector_size[0],
        (unsigned long)drive_size[0],
        (unsigned long)sector_size[1],
        (unsigned long)drive_size[1],
        geometry_ok ? "PASS" : "FAIL");

    bool raw_ok =
        geometry_ok && raw_service_init();

    printf(
        "RAW service initialization: %s\n",
        raw_ok ? "PASS" : "FAIL");

    if (!raw_ok || !m343_all_idle()) {

        printf("Initialization: FAIL\n");

        while (true) {
            tud_task();
            tight_loop_contents();
        }
    }

    m343_checks = 0u;
    m343_errors = 0u;
    m343_log_count = 0u;
    m343_log_dropped = 0u;

    m343_backup_valid = false;
    m343_restore_required = false;
    m343_restore_confirmed = false;

    m343_original_crc = 0u;
    m343_modified_crc = 0u;
    m343_restored_crc = 0u;

    m343_write_elapsed = 0u;
    m343_read_elapsed = 0u;

    m343_prepare_memory();

    atomic_store_explicit(
        &m343_done,
        false,
        memory_order_relaxed);

    printf("Launching Core1 test...\n");

    uint32_t start = time_us_32();

    multicore_launch_core1(
        m343_core1_entry);

    bool timeout = false;

    while (!atomic_load_explicit(
        &m343_done,
        memory_order_acquire)) {

        m343_poll();

        if (!timeout &&
            (uint32_t)(time_us_32() - start) >=
                M343_TIMEOUT_US) {

            timeout = true;

            printf(
                "Overall test timeout: FAIL\n"
                "Keeping services active...\n");
        }
    }

    uint32_t elapsed =
        (uint32_t)(time_us_32() - start);

    if (timeout) {

        m343_check(
            "Overall test timeout",
            false);
    }

    m343_final_checks();
    m343_print_results();

    printf(
        "Total elapsed=%lu us\n",
        (unsigned long)elapsed);

    while (true)
        m343_poll();
}

#undef M343_DRIVE
#undef M343_OFFSET
#undef M343_ADDRESS
#undef M343_META_POS
#undef M343_LOG_MAX
#undef M343_TIMEOUT_US
#undef M343_SECTOR_COUNT
#undef M343_LAST_LBA
#undef M343_DATA_POS

#endif // MODE 34 SUBTEST 3
//
// MODE 34 SUBTEST 4:
// Metadata fault injection / restoration.
//

#if Z80_TEST_8_3_MODE == 34 && RAW34_SUBTEST == 4

#if !RAW_TEST_ENABLE_STATS || \
    !RAW_TEST_ENABLE_FAULT || \
    !RAW_TEST_ENABLE_DESTRUCTIVE_FAULT

#error "MODE 34 SUBTEST 4 requires RAW test features"

#endif

#define M344_DRIVE 1u
#define M344_OFFSET 0x0003F000u
#define M344_ADDRESS 0x003FF000u
#define M344_META_POS 4064u
#define M344_PAGE_SIZE 256u
#define M344_PAGE_COUNT 16u
#define M344_LOG_MAX 2048u
#define M344_TIMEOUT_US 30000000u

_Static_assert(NUM_DRIVE == 2,
               "Two drives required");

_Static_assert(FLASH_SIZE == 0x00400000u,
               "4 MiB Flash required");

_Static_assert(DRIVE_A_SIZE == 0x40000u &&
                   DRIVE_B_SIZE == 0x40000u,
               "256 KiB drives required");

_Static_assert(RAW_BLOCK_SIZE == 4096u,
               "4 KiB RAW block required");

_Static_assert(DISK_METADATA_SIZE == 32u,
               "32-byte metadata required");

_Static_assert(PAGE_SIZE == M344_PAGE_SIZE,
               "Invalid Flash page size");

_Static_assert(
    M344_OFFSET == DRIVE_B_SIZE - RAW_BLOCK_SIZE,
    "Invalid test offset");

_Static_assert(
    FLASH_SIZE - DRIVE_B_SIZE + M344_OFFSET ==
        M344_ADDRESS,
    "Invalid test address");

_Static_assert(
    M344_META_POS ==
        RAW_BLOCK_SIZE - DISK_METADATA_SIZE,
    "Invalid metadata position");

_Static_assert(
    M344_PAGE_SIZE *M344_PAGE_COUNT ==
        RAW_BLOCK_SIZE,
    "Invalid page geometry");

//
// Metadata API operation.
//
typedef enum {

    M344_OP_READ = 0,
    M344_OP_WRITE,
    M344_OP_INVALIDATE

} m344_operation_t;

//
// Test case descriptor.
//
typedef struct {

    const char *name;

    m344_operation_t operation;

    raw_test_fault_t fault;
    uint32_t fault_page;

    disk_metadata_result_t expected_result;

    uint32_t expected_raw_error;
    uint32_t expected_raw_detail;

    uint32_t expected_erase;
    uint32_t expected_program;
    uint32_t expected_verify;

} m344_case_t;

static const m344_case_t m344_cases[] = {

    {"B: Metadata READ fault",
     M344_OP_READ,
     RAW_TEST_FAULT_READ, 0u,
     DISK_METADATA_ERR_READ,
     RAW_ERR_READ, 2u,
     0u, 0u, 0u},

    {"C: WRITE initial READ fault",
     M344_OP_WRITE,
     RAW_TEST_FAULT_READ, 0u,
     DISK_METADATA_ERR_READ,
     RAW_ERR_READ, 2u,
     0u, 0u, 0u},

    {"D: INVALIDATE initial READ fault",
     M344_OP_INVALIDATE,
     RAW_TEST_FAULT_READ, 0u,
     DISK_METADATA_ERR_READ,
     RAW_ERR_READ, 2u,
     0u, 0u, 0u},

    {"E: WRITE ERASE completion fault",
     M344_OP_WRITE,
     RAW_TEST_FAULT_ERASE, 0u,
     DISK_METADATA_ERR_WRITE,
     RAW_ERR_ERASE, 2u,
     1u, 0u, 0u},

    {"F: WRITE PROGRAM page 1 fault",
     M344_OP_WRITE,
     RAW_TEST_FAULT_PROGRAM, 1u,
     DISK_METADATA_ERR_WRITE,
     RAW_ERR_PROGRAM, 2u,
     1u, 1u, 0u},

    {"G: WRITE PROGRAM page 8 fault",
     M344_OP_WRITE,
     RAW_TEST_FAULT_PROGRAM, 8u,
     DISK_METADATA_ERR_WRITE,
     RAW_ERR_PROGRAM, 2u,
     1u, 8u, 0u},

    {"H: WRITE Verify READ fault",
     M344_OP_WRITE,
     RAW_TEST_FAULT_VERIFY_READ, 0u,
     DISK_METADATA_ERR_WRITE,
     RAW_ERR_READ, 2u,
     1u, 16u, 1u},

    {"I: WRITE Verify CRC fault",
     M344_OP_WRITE,
     RAW_TEST_FAULT_VERIFY_CRC, 0u,
     DISK_METADATA_ERR_WRITE,
     RAW_ERR_VERIFY, 0u,
     1u, 16u, 1u},

    {"J: INVALIDATE ERASE fault",
     M344_OP_INVALIDATE,
     RAW_TEST_FAULT_ERASE, 0u,
     DISK_METADATA_ERR_WRITE,
     RAW_ERR_ERASE, 2u,
     1u, 0u, 0u}};

#define M344_CASE_COUNT \
    (sizeof(m344_cases) / sizeof(m344_cases[0]))

//
// Deferred test log.
//
typedef struct {

    const char *label;
    uint32_t actual;
    uint32_t expected;

} m344_log_t;

static m344_log_t m344_log[M344_LOG_MAX];

static uint32_t m344_checks;
static uint32_t m344_errors;
static uint32_t m344_log_count;
static uint32_t m344_log_dropped;

static uint32_t m344_cases_completed;
static uint32_t m344_restore_count;

static atomic_bool m344_done;

static bool m344_backup_valid;
static bool m344_restore_required;
static bool m344_restore_confirmed;

static uint32_t m344_original_crc;
static uint32_t m344_restored_crc;

static _Alignas(4) uint8_t
    m344_backup[RAW_BLOCK_SIZE];

static _Alignas(4) uint8_t
    m344_expected[RAW_BLOCK_SIZE];

static _Alignas(4) uint8_t
    m344_target[RAW_BLOCK_SIZE];

static disk_metadata_t m344_metadata;

static uint8_t
    m344_encoded[DISK_METADATA_SIZE];

static raw_test_stats_t m344_final_stats;

//
// Logging must not affect test judgment.
//
static bool m344_check_value(
    const char *label,
    uint32_t actual,
    uint32_t expected) {
    bool pass = actual == expected;

    ++m344_checks;

    if (!pass)
        ++m344_errors;

    if (m344_log_count < M344_LOG_MAX) {

        m344_log_t *p =
            &m344_log[m344_log_count++];

        p->label = label;
        p->actual = actual;
        p->expected = expected;

    } else {

        ++m344_log_dropped;
    }

    return pass;
}

static bool m344_check(
    const char *label,
    bool pass) {
    return m344_check_value(
        label, pass ? 1u : 0u, 1u);
}

static bool m344_flags_idle(void) {
    return raw_flag_load(&raw_shared.trigger) == 0u &&
           raw_flag_load(&raw_shared.ack) == 0u &&
           raw_flag_load(&raw_shared.result) == 0u;
}

//
// Core1-visible session state.
//
// Do not inspect Core0-private service state.
//
static bool m344_session_safe(void) {
    return raw_session_matches(M344_DRIVE) &&
           !raw_session_matches(0u) &&
           flash_owner_get() == FLASH_OWNER_RAW &&
           pt_floppy_issue_ready() &&
           m344_flags_idle();
}

static bool m344_check_session(void) {
    bool ok = m344_check(
        "Drive B session retained",
        raw_session_matches(M344_DRIVE));

    ok &= m344_check(
        "Drive A session absent",
        !raw_session_matches(0u));

    ok &= m344_check(
        "RAW owner retained",
        flash_owner_get() == FLASH_OWNER_RAW);

    ok &= m344_check(
        "FLOPPY issue ready",
        pt_floppy_issue_ready());

    ok &= m344_check(
        "RAW handshake idle",
        m344_flags_idle());

    return ok;
}

static bool m344_check_raw(
    const char *label,
    uint32_t result) {
    bool ok = m344_check_value(
        label, result, RAW_ERR_OK);

    ok &= m344_check_value(
        "RAW detail",
        raw_get_detail(), 0u);

    ok &= m344_check(
        "RAW handshake idle",
        m344_flags_idle());

    return ok;
}

//
// Core0-only idle check.
//
static bool m344_all_idle(void) {
    return raw_service_is_idle() &&
           !raw_service_has_session() &&
           flash_owner_get() == FLASH_OWNER_NONE &&
           pt_issue_ready() &&
           pt_floppy_issue_ready() &&
           flp_service_is_idle() &&
           m344_flags_idle();
}

static bool m344_check_stats_delta(
    const raw_test_stats_t *before,
    const raw_test_stats_t *after,
    uint32_t reads,
    uint32_t erases,
    uint32_t programs,
    uint32_t verifies,
    uint32_t faults) {
    bool ok = m344_check_value(
        "Normal READ delta",
        after->read_issue_count -
            before->read_issue_count,
        reads);

    ok &= m344_check_value(
        "Tail READ delta",
        after->tail_read_issue_count -
            before->tail_read_issue_count,
        0u);

    ok &= m344_check_value(
        "ERASE entry delta",
        after->erase_enter_count -
            before->erase_enter_count,
        erases);

    ok &= m344_check_value(
        "ERASE issue delta",
        after->erase_issue_count -
            before->erase_issue_count,
        erases);

    ok &= m344_check_value(
        "PROGRAM issue delta",
        after->program_issue_count -
            before->program_issue_count,
        programs);

    ok &= m344_check_value(
        "Verify READ delta",
        after->verify_read_issue_count -
            before->verify_read_issue_count,
        verifies);

    ok &= m344_check_value(
        "Fault hit delta",
        after->fault_hit_count -
            before->fault_hit_count,
        faults);

    ok &= m344_check_value(
        "Fault pending",
        after->fault_pending,
        0u);

    return ok;
}

static bool m344_verify_block(
    const char *label,
    const uint8_t *expected) {
    if (!m344_check_session())
        return false;

    raw_test_stats_t before;
    raw_test_stats_t after;

    raw_test_get_stats(&before);

    if (!m344_check_value(
            "Verify: Fault pending before READ",
            before.fault_pending, 0u))
        return false;

    memset(raw_buffer, 0x5Au,
           RAW_BLOCK_SIZE);

    uint32_t result =
        raw_read(M344_OFFSET,
                 RAW_BLOCK_SIZE);

    raw_test_get_stats(&after);

    bool ok = m344_check_raw(
        label, result);

    ok &= m344_check_stats_delta(
        &before, &after,
        1u, 0u, 0u, 0u, 0u);

    if (result != RAW_ERR_OK)
        return false;

    ok &= m344_check(
        "Physical data area comparison",
        memcmp(
            raw_buffer,
            expected,
            M344_META_POS) == 0);

    ok &= m344_check(
        "Physical metadata comparison",
        memcmp(
            &raw_buffer[M344_META_POS],
            &expected[M344_META_POS],
            DISK_METADATA_SIZE) == 0);

    ok &= m344_check(
        "Physical full 4096 B comparison",
        memcmp(
            raw_buffer,
            expected,
            RAW_BLOCK_SIZE) == 0);

    ok &= m344_check_value(
        "Physical block CRC32",
        crc32_compute(
            raw_buffer,
            RAW_BLOCK_SIZE),
        crc32_compute(
            expected,
            RAW_BLOCK_SIZE));

    ok &= m344_check_session();

    return ok;
}

static bool m344_test_a(void) {
    bool ok = m344_check(
        "A: Initial owner NONE",
        flash_owner_get() == FLASH_OWNER_NONE);

    ok &= m344_check(
        "A: Initial handshake idle",
        m344_flags_idle());

    ok &= m344_check(
        "A: Initial session absent",
        !raw_session_matches(0u) &&
            !raw_session_matches(1u));

    if (!ok)
        return false;

    if (!m344_check_raw(
            "A: RAW ACQUIRE Drive B",
            raw_acquire(M344_DRIVE)))
        return false;

    if (!m344_check_session())
        return false;

    if (!m344_check_raw(
            "A: Original block READ",
            raw_read(M344_OFFSET,
                     RAW_BLOCK_SIZE)))
        return false;

    memcpy(
        m344_backup,
        raw_buffer,
        RAW_BLOCK_SIZE);

    m344_original_crc =
        crc32_compute(
            m344_backup,
            RAW_BLOCK_SIZE);

    if (!m344_verify_block(
            "A: Independent backup READ",
            m344_backup))
        return false;

    m344_backup_valid = true;

    //
    // Construct valid metadata different
    // from the original physical record.
    //
    memset(
        &m344_metadata,
        0,
        sizeof(m344_metadata));

    m344_metadata.size = 256256u;

    memcpy(
        m344_metadata.filename,
        "fault.dsk",
        sizeof("fault.dsk"));

    if (!m344_check_value(
            "A: Test metadata encode",
            disk_metadata_encode(
                M344_DRIVE,
                &m344_metadata,
                m344_encoded),
            DISK_METADATA_OK))
        return false;

    //
    // Avoid WRITE skip even if the original
    // metadata already equals fault.dsk.
    //
    if (memcmp(
            m344_encoded,
            &m344_backup[M344_META_POS],
            DISK_METADATA_SIZE) == 0) {

        m344_metadata.size = 128u;

        if (!m344_check_value(
                "A: Alternate metadata encode",
                disk_metadata_encode(
                    M344_DRIVE,
                    &m344_metadata,
                    m344_encoded),
                DISK_METADATA_OK))
            return false;
    }

    ok = m344_check(
        "A: WRITE target differs",
        memcmp(
            m344_encoded,
            &m344_backup[M344_META_POS],
            DISK_METADATA_SIZE) != 0);

    //
    // INVALIDATE must also require WRITE.
    //
    bool original_empty = true;

    for (uint32_t i = 0u;
         i < DISK_METADATA_SIZE;
         ++i) {

        if (m344_backup[M344_META_POS + i] != 0xFFu) {

            original_empty = false;
            break;
        }
    }

    ok &= m344_check(
        "A: INVALIDATE target differs",
        !original_empty);

    return ok;
}

static void m344_prepare_expected(
    const m344_case_t *tc) {
    //
    // Construct the complete WRITE target.
    //
    memcpy(
        m344_target,
        m344_backup,
        RAW_BLOCK_SIZE);

    switch (tc->operation) {

    case M344_OP_READ:

        break;

    case M344_OP_WRITE:

        memcpy(
            &m344_target[M344_META_POS],
            m344_encoded,
            DISK_METADATA_SIZE);

        break;

    case M344_OP_INVALIDATE:

        memset(
            &m344_target[M344_META_POS],
            0xFFu,
            DISK_METADATA_SIZE);

        break;
    }

    //
    // No ERASE:
    // physical Flash must remain unchanged.
    //
    if (tc->expected_erase == 0u) {

        memcpy(
            m344_expected,
            m344_backup,
            RAW_BLOCK_SIZE);

        return;
    }

    //
    // ERASE has physically completed.
    //
    memset(
        m344_expected,
        0xFFu,
        RAW_BLOCK_SIZE);

    //
    // Completion faults are injected after
    // the specified PROGRAM has completed.
    //
    uint32_t programmed_bytes =
        tc->expected_program *
        M344_PAGE_SIZE;

    memcpy(
        m344_expected,
        m344_target,
        programmed_bytes);
}

//
// Restore original physical block.
//
// Never restore while a fault remains armed.
// Never release ownership before restoration
// has been independently verified.
//
static bool m344_restore(void) {
    if (!m344_restore_required)
        return true;

    bool ok = m344_check(
        "Restore: Backup valid",
        m344_backup_valid);

    ok &= m344_check_value(
        "Restore: Backup CRC32",
        crc32_compute(
            m344_backup,
            RAW_BLOCK_SIZE),
        m344_original_crc);

    ok &= m344_check(
        "Restore: Session safe",
        m344_session_safe());

    if (!ok)
        return false;

    //
    // Cancel any unconsumed fault before
    // issuing restoration requests.
    //
    if (!m344_check(
            "Restore: Fault disarm",
            raw_test_disarm()))
        return false;

    raw_test_stats_t before;
    raw_test_stats_t after;

    raw_test_get_stats(&before);

    if (!m344_check_value(
            "Restore: Fault pending",
            before.fault_pending,
            0u))
        return false;

    memcpy(
        raw_buffer,
        m344_backup,
        RAW_BLOCK_SIZE);

    uint32_t result =
        raw_write(M344_OFFSET,
                  RAW_BLOCK_SIZE);

    raw_test_get_stats(&after);

    bool write_ok = m344_check_raw(
        "Restore: Original block WRITE",
        result);

    bool stats_ok =
        m344_check_stats_delta(
            &before, &after,
            0u, 1u, 16u, 1u, 0u);

    if (result != RAW_ERR_OK ||
        !m344_session_safe())
        return false;

    //
    // Do not skip physical verification
    // merely because a statistics check failed.
    //
    bool verified =
        m344_verify_block(
            "Restore: Independent READ",
            m344_backup);

    if (!verified)
        return false;

    m344_restored_crc =
        crc32_compute(
            raw_buffer,
            RAW_BLOCK_SIZE);

    bool crc_ok = m344_check_value(
        "Restore: Original CRC32",
        m344_restored_crc,
        m344_original_crc);

    if (!crc_ok)
        return false;

    m344_restore_required = false;
    m344_restore_confirmed = true;

    ++m344_restore_count;

    return write_ok && stats_ok;
}

static bool m344_run_case(
    const m344_case_t *tc) {
    m344_check(tc->name, true);

    bool ok = m344_check(
        "Case: Backup valid",
        m344_backup_valid);

    ok &= m344_check(
        "Case: Restoration not pending",
        !m344_restore_required);

    ok &= m344_check_session();

    if (!ok)
        return false;

    m344_prepare_expected(tc);

    //
    // Prepare input/output sentinels.
    //
    disk_metadata_t output;
    disk_metadata_t output_saved;
    disk_metadata_t input;
    disk_metadata_t input_saved;

    memset(&output, 0xA5u,
           sizeof(output));

    memcpy(
        &output_saved,
        &output,
        sizeof(output));

    memcpy(
        &input,
        &m344_metadata,
        sizeof(input));

    memcpy(
        &input_saved,
        &input,
        sizeof(input));

    disk_metadata_error_t error = {
        UINT32_MAX,
        UINT32_MAX};

    raw_test_stats_t before;
    raw_test_stats_t armed;
    raw_test_stats_t after;

    raw_test_get_stats(&before);

    if (!m344_check_value(
            "Case: Initial fault pending",
            before.fault_pending, 0u))
        return false;

    //
    // Arm one-shot fault.
    //
    bool arm_ok;

    if (tc->fault ==
        RAW_TEST_FAULT_PROGRAM) {

        arm_ok =
            raw_test_arm_program(
                tc->fault_page);

    } else {

        arm_ok =
            raw_test_arm(tc->fault);
    }

    if (!m344_check(
            "Case: Fault armed",
            arm_ok))
        return false;

    raw_test_get_stats(&armed);

    if (!m344_check(
            "Case: Fault pending after arm",
            armed.fault_pending != 0u))
        return false;

    //
    // Any WRITE / INVALIDATE may modify Flash
    // if the fault or product code is defective.
    //
    // Set restoration required BEFORE the API.
    //
    if (tc->operation != M344_OP_READ) {

        m344_restore_required = true;
        m344_restore_confirmed = false;
    }

    disk_metadata_result_t result;

    switch (tc->operation) {

    case M344_OP_READ:

        result = disk_metadata_read(
            M344_DRIVE,
            &output,
            &error);

        break;

    case M344_OP_WRITE:

        result = disk_metadata_write(
            M344_DRIVE,
            &input,
            &error);

        break;

    case M344_OP_INVALIDATE:

        result = disk_metadata_invalidate(
            M344_DRIVE,
            &error);

        break;

    default:

        m344_check(
            "Case: Invalid operation",
            false);

        return false;
    }

    //
    // Capture all failure information before
    // issuing another RAW request.
    //
    uint32_t client_detail =
        raw_get_detail();

    raw_test_get_stats(&after);

    ok = m344_check_value(
        "Case: Metadata API result",
        (uint32_t)result,
        (uint32_t)tc->expected_result);

    ok &= m344_check_value(
        "Case: Metadata RAW error",
        error.raw_error,
        tc->expected_raw_error);

    ok &= m344_check_value(
        "Case: Metadata RAW detail",
        error.raw_detail,
        tc->expected_raw_detail);

    ok &= m344_check_value(
        "Case: RAW client detail",
        client_detail,
        tc->expected_raw_detail);

    ok &= m344_check_stats_delta(
        &before, &after,
        1u,
        tc->expected_erase,
        tc->expected_program,
        tc->expected_verify,
        1u);

    if (tc->operation == M344_OP_READ) {

        ok &= m344_check(
            "Case: READ output retained",
            memcmp(
                &output,
                &output_saved,
                sizeof(output)) == 0);
    }

    if (tc->operation == M344_OP_WRITE) {

        ok &= m344_check(
            "Case: WRITE input retained",
            memcmp(
                &input,
                &input_saved,
                sizeof(input)) == 0);
    }

    ok &= m344_check_session();

    //
    // Cancel a possible unconsumed fault
    // before independent physical READ.
    //
    if (!m344_session_safe())
        return false;

    if (!m344_check(
            "Case: Fault disarm",
            raw_test_disarm()))
        return false;

    //
    // Independently verify actual Flash.
    // Run even when API result checks failed.
    //
    bool physical_ok =
        m344_verify_block(
            "Case: Independent physical READ",
            m344_expected);

    ok &= physical_ok;

    //
    // If the physical block is confirmed
    // unchanged, no restoration WRITE is needed.
    //
    if (physical_ok &&
        tc->expected_erase == 0u) {

        m344_restore_required = false;
        m344_restore_confirmed = true;
    }

    //
    // Unexpected modification during READ
    // also requires restoration.
    //
    if (!physical_ok) {

        m344_restore_required = true;
        m344_restore_confirmed = false;
    }

    //
    // Restore after every destructive case,
    // even when the case itself failed.
    //
    bool restored = m344_restore();

    ok &= restored;

    if (ok)
        ++m344_cases_completed;

    return m344_check(
        "Case: Completion", ok);
}

static bool m344_test_k(void) {
    bool ok = m344_check(
        "K: Backup valid",
        m344_backup_valid);

    ok &= m344_check(
        "K: Restoration not pending",
        !m344_restore_required);

    ok &= m344_check_session();

    if (!ok)
        return false;

    if (!m344_check(
            "K: Fault disarm",
            raw_test_disarm()))
        return false;

    bool verified =
        m344_verify_block(
            "K: Final original block READ",
            m344_backup);

    if (!verified) {

        m344_restore_required = true;
        m344_restore_confirmed = false;

        return false;
    }

    m344_restored_crc =
        crc32_compute(
            raw_buffer,
            RAW_BLOCK_SIZE);

    ok = m344_check_value(
        "K: Final original CRC32",
        m344_restored_crc,
        m344_original_crc);

    if (!ok) {

        m344_restore_required = true;
        m344_restore_confirmed = false;

        return false;
    }

    m344_restore_confirmed = true;

    return true;
}

static bool m344_release(void) {
    if (!m344_check(
            "Release: Restoration not pending",
            !m344_restore_required))
        return false;

    if (!m344_check(
            "Release: Session safe",
            m344_session_safe()))
        return false;

    if (!m344_check(
            "Release: Fault disarm",
            raw_test_disarm()))
        return false;

    if (!m344_check_raw(
            "K: RAW RELEASE",
            raw_release()))
        return false;

    bool ok = m344_check(
        "K: Drive A session absent",
        !raw_session_matches(0u));

    ok &= m344_check(
        "K: Drive B session absent",
        !raw_session_matches(M344_DRIVE));

    ok &= m344_check(
        "K: Owner NONE",
        flash_owner_get() == FLASH_OWNER_NONE);

    return ok;
}

static void m344_core1_entry(void) {
    bool ok = m344_test_a();

    //
    // Execute B-J in order.
    // Stop at the first failed case.
    //
    if (ok) {

        for (uint32_t i = 0u;
             i < M344_CASE_COUNT;
             ++i) {

            if (!m344_run_case(
                    &m344_cases[i])) {

                ok = false;
                break;
            }
        }
    }

    if (ok)
        ok = m344_test_k();

    //
    // Cleanup is independent of test success.
    //
    // If a restoration attempt already failed,
    // retain the backup and ownership rather
    // than automatically retrying.
    //
    if (m344_restore_required) {

        m344_check(
            "Cleanup: Restoration pending",
            false);

        ok = false;
    }

    //
    // Cancel faults whenever the handshake
    // is safely idle.
    //
    if (m344_flags_idle()) {

        ok &= m344_check(
            "Cleanup: Fault disarm",
            raw_test_disarm());

    } else {

        ok &= m344_check(
            "Cleanup: Handshake idle",
            false);
    }

    //
    // Release only after restoration has
    // been confirmed or no WRITE was attempted.
    //
    if (!m344_restore_required &&
        raw_session_matches(M344_DRIVE)) {

        ok &= m344_release();
    }

    raw_test_get_stats(
        &m344_final_stats);

    m344_check(
        "Core1 test completion", ok);

    atomic_store_explicit(
        &m344_done,
        true,
        memory_order_release);

    while (true)
        tight_loop_contents();
}

static void m344_poll(void) {
    tud_task();

    cdc_send_poll();
    cdc_receive_poll();

    pt_qmi_flash_poll();
    pt_qmi_floppy_poll();

    flp_service_poll();
    raw_service_poll();

    tight_loop_contents();
}

static uint8_t m344_memory_pattern(
    uint32_t address) {
    return (uint8_t)(address ^
                     (address >> 8) ^
                     0x96u);
}

static void m344_prepare_memory(void) {
    for (uint32_t i = 0u;
         i < 65536u;
         ++i) {

        mem[i] =
            m344_memory_pattern(i);
    }
}

static bool m344_memory_retained(void) {
    for (uint32_t i = 0u;
         i < 65536u;
         ++i) {

        if (mem[i] !=
            m344_memory_pattern(i))
            return false;
    }

    return true;
}

static void m344_final_checks(void) {
    const raw_test_stats_t *s =
        &m344_final_stats;

    m344_check_value(
        "L: Completed fault cases",
        m344_cases_completed,
        M344_CASE_COUNT);

    m344_check_value(
        "L: Restoration count",
        m344_restore_count,
        6u);

    m344_check(
        "L: Backup valid",
        m344_backup_valid);

    m344_check(
        "L: Restoration confirmed",
        m344_restore_confirmed);

    m344_check(
        "L: Restoration not pending",
        !m344_restore_required);

    m344_check_value(
        "L: Restored CRC32",
        m344_restored_crc,
        m344_original_crc);

    m344_check_value(
        "L: RAW normal READ issues",
        s->read_issue_count,
        27u);

    m344_check_value(
        "L: RAW tail READ issues",
        s->tail_read_issue_count,
        0u);

    m344_check_value(
        "L: RAW ERASE entries",
        s->erase_enter_count,
        12u);

    m344_check_value(
        "L: RAW ERASE issues",
        s->erase_issue_count,
        12u);

    m344_check_value(
        "L: RAW PROGRAM issues",
        s->program_issue_count,
        137u);

    m344_check_value(
        "L: RAW Verify READ issues",
        s->verify_read_issue_count,
        8u);

    m344_check_value(
        "L: Fault hits",
        s->fault_hit_count,
        9u);

    m344_check_value(
        "L: Fault pending",
        s->fault_pending,
        0u);

    m344_check(
        "L: 64 KiB memory retention",
        m344_memory_retained());

    m344_check(
        "L: Final all idle",
        m344_all_idle());
}

static void m344_print_results(void) {
    for (uint32_t i = 0u;
         i < m344_log_count;
         ++i) {

        const m344_log_t *p =
            &m344_log[i];

        printf(
            "   %s: %s"
            " (actual=%lu expected=%lu)\n",
            p->label,
            p->actual == p->expected ? "PASS" : "FAIL",
            (unsigned long)p->actual,
            (unsigned long)p->expected);

        tud_task();
    }

    printf(
        "\nFault test summary:\n"
        "   Cases completed=%lu/%lu\n"
        "   Restoration count=%lu\n",
        (unsigned long)m344_cases_completed,
        (unsigned long)M344_CASE_COUNT,
        (unsigned long)m344_restore_count);

    printf(
        "\nBlock verification:\n"
        "   Backup valid=%u\n"
        "   Original CRC32=%08lX\n"
        "   Restored CRC32=%08lX\n"
        "   Restore required=%u\n"
        "   Restore confirmed=%u\n",
        (unsigned int)m344_backup_valid,
        (unsigned long)m344_original_crc,
        (unsigned long)m344_restored_crc,
        (unsigned int)m344_restore_required,
        (unsigned int)m344_restore_confirmed);

    printf("   Original metadata:");

    for (uint32_t i = 0u;
         i < DISK_METADATA_SIZE;
         ++i) {

        printf(
            " %02X",
            (unsigned int)
                m344_backup[M344_META_POS + i]);
    }

    printf("\n");

    const raw_test_stats_t *s =
        &m344_final_stats;

    printf(
        "\nRAW statistics:\n"
        "   Normal READ issues=%lu\n"
        "   Tail READ issues=%lu\n"
        "   ERASE state entries=%lu\n"
        "   ERASE issues=%lu\n"
        "   PROGRAM issues=%lu\n"
        "   Verify READ issues=%lu\n"
        "   Fault hits=%lu\n"
        "   Fault pending=%lu\n",
        (unsigned long)s->read_issue_count,
        (unsigned long)s->tail_read_issue_count,
        (unsigned long)s->erase_enter_count,
        (unsigned long)s->erase_issue_count,
        (unsigned long)s->program_issue_count,
        (unsigned long)s->verify_read_issue_count,
        (unsigned long)s->fault_hit_count,
        (unsigned long)s->fault_pending);

    printf(
        "\nChecks=%lu errors=%lu\n"
        "Logs stored=%lu dropped=%lu\n"
        "MODE 34 SUBTEST 4: %s\n",
        (unsigned long)m344_checks,
        (unsigned long)m344_errors,
        (unsigned long)m344_log_count,
        (unsigned long)m344_log_dropped,
        m344_errors == 0u &&
                m344_log_dropped == 0u &&
                m344_restore_confirmed &&
                !m344_restore_required
            ? "ALL PASS"
            : "FAIL");

    if (m344_restore_required) {

        printf(
            "\nWARNING:\n"
            "Original block restoration "
            "is not confirmed.\n"
            "Backup retained in SRAM.\n"
            "Do not reset or power off.\n");
    }

    if (flash_owner_get() != FLASH_OWNER_NONE) {

        printf(
            "\nWARNING:\n"
            "Flash ownership not released.\n"
            "Do not start Z80.\n");
    }
}

int z80_test_main(void) {
    //
    // Keep external Z80 in RESET.
    //
    z80_gpio_init();

    stdio_init_all();
    cdc_wait_connected();

    printf(
        "\n------ rp2350 start ------\n"
        "CP/M Step 7-5-4-4:\n"
        "Disk metadata Flash test\n"
        "Test mode: 34\n"
        "Subtest: 4\n"
        "Metadata fault injection / restoration\n"
        "Destructive test: Drive B only\n"
        "Test address: %08lX\n"
        "Fault cases: %lu\n",
        (unsigned long)M344_ADDRESS,
        (unsigned long)M344_CASE_COUNT);

    z80_pio_init();
    z80_mem_init();
    io_shared_init();

    atomic_store_explicit(
        &z80_reset_request,
        false,
        memory_order_relaxed);

    atomic_store_explicit(
        &z80_restart_request,
        false,
        memory_order_relaxed);

    qmi_init();

    bool flp_ok = flp_service_init();

    printf(
        "Floppy service initialization: %s\n",
        flp_ok ? "PASS" : "FAIL");

    bool geometry_ok =
        flp_ok &&
        sector_size[0] == 128u &&
        sector_size[1] == 128u &&
        drive_size[0] == 2047u &&
        drive_size[1] == 2047u;

    printf(
        "Floppy geometry: %s\n",
        geometry_ok ? "PASS" : "FAIL");

    bool raw_ok =
        geometry_ok && raw_service_init();

    printf(
        "RAW service initialization: %s\n",
        raw_ok ? "PASS" : "FAIL");

    if (!raw_ok || !m344_all_idle()) {

        printf("Initialization: FAIL\n");

        while (true) {

            tud_task();
            tight_loop_contents();
        }
    }

    m344_checks = 0u;
    m344_errors = 0u;
    m344_log_count = 0u;
    m344_log_dropped = 0u;

    m344_cases_completed = 0u;
    m344_restore_count = 0u;

    m344_backup_valid = false;
    m344_restore_required = false;
    m344_restore_confirmed = false;

    m344_original_crc = 0u;
    m344_restored_crc = 0u;

    m344_prepare_memory();

    atomic_store_explicit(
        &m344_done,
        false,
        memory_order_relaxed);

    printf(
        "Launching Core1 fault tests...\n");

    uint32_t start = time_us_32();

    multicore_launch_core1(
        m344_core1_entry);

    bool timeout = false;

    while (!atomic_load_explicit(
        &m344_done,
        memory_order_acquire)) {

        m344_poll();

        if (!timeout &&
            (uint32_t)(time_us_32() - start) >=
                M344_TIMEOUT_US) {

            timeout = true;

            printf(
                "Overall test timeout: FAIL\n"
                "Keeping services active...\n"
                "Do not reset or power off.\n");
        }
    }

    uint32_t elapsed =
        (uint32_t)(time_us_32() - start);

    if (timeout) {

        m344_check(
            "Overall test timeout",
            false);
    }

    m344_final_checks();
    m344_print_results();

    printf(
        "Total elapsed=%lu us\n",
        (unsigned long)elapsed);

    while (true)
        m344_poll();
}

#undef M344_DRIVE
#undef M344_OFFSET
#undef M344_ADDRESS
#undef M344_META_POS
#undef M344_PAGE_SIZE
#undef M344_PAGE_COUNT
#undef M344_LOG_MAX
#undef M344_TIMEOUT_US
#undef M344_CASE_COUNT

#endif // MODE 34 SUBTEST 4

#endif // MODE >= 19
