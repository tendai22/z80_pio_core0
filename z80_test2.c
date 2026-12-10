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
#include "qmi_flash.h"
#include "pt_qmi.h"
#include "pt_qmi_floppy.h"
#include "flp_service.h"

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
#if Z80_TEST_8_3_MODE == 20

#define CPM20_SECTOR_SIZE  128u
#define CPM20_TIMEOUT_US   1000000u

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
    int drive, uint32_t lba, uint8_t *buffer)
{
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

        if ((uint32_t)(time_us_32() - start)
                >= CPM20_TIMEOUT_US) {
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
    cpm20_wait_key();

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

#define CPM21_SECTOR_SIZE  128u
#define CPM21_TIMEOUT_US   1000000u
#define CPM21_MEMORY_SIZE  65536u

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

    return (uint32_t)(time_us_32() - start)
           >= CPM21_TIMEOUT_US;
}

//
// Obtain reference data directly from the lower layer.
//
// No shared register request is issued here.
//
static bool cpm21_read_reference(
    uint8_t drive,
    uint32_t lba)
{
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

    return pt_floppy_error_code()
           == PT_FLOPPY_RESULT_OK;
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
    uint16_t dma)
{
    IO_VOLATILE(FLP_COMMAND)   = FLP_CMD_READ;
    IO_VOLATILE(FLP_DRIVE_NO)  = drive;
    IO_VOLATILE(FLP_HEAD_NO)   = 0u;
    IO_VOLATILE(FLP_TRACK_NO)  = track;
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
    uint16_t dma)
{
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
               ? "PASS" : "FAIL");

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

    cpm21_wait_key();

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

#endif
