
//
// z80_test3.c
//
// MODE 35 and later.
//
#include "z80_test_config.h"

#if Z80_TEST_8_3_MODE >= 35

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "pico/multicore.h"
#include "pico/stdlib.h"
#include "tusb.h"

#include "boot_monitor.h"
#include "cdc_console.h"
#include "conf.h"
#include "crc32.h"
#include "flash_owner.h"
#include "flp_service.h"
#include "io_shared.h"
#include "pt_qmi.h"
#include "pt_qmi_floppy.h"
#include "qmi_flash.h"
#include "raw_client.h"
#include "raw_service.h"
#include "raw_test.h"
#include "vuart.h"
#include "z80_pio_internal.h"
#include "z80_test.h"
#include "xmodem_packet.h"

#if Z80_TEST_8_3_MODE == 35 && XS35_SUBTEST == 1

//
// MODE 35 SUBTEST 1:
//
// xs command argument parsing.
//
// Core0 only.
// No Flash access.
// No Core1 launch.
//
typedef struct {

    const char *input;

    xs_parse_result_t expected;

    uint32_t drive;
    bool size_specified;
    bool filename_specified;

    uint32_t size;
    const char *filename;

} m351_case_t;

//
// Test table.
//
static const m351_case_t cases[] = {

    //
    // A: Display only.
    //
    {"xs a", XS_PARSE_OK,
     0, false, false, 0, NULL},

    {"xs b", XS_PARSE_OK,
     1, false, false, 0, NULL},

    //
    // B: SIZE only.
    //
    {"xs a 128", XS_PARSE_OK,
     0, true, false, 128, NULL},

    {"xs b 256256", XS_PARSE_OK,
     1, true, false, 256256, NULL},

    {"xs a 262016", XS_PARSE_OK,
     0, true, false, 262016, NULL},

    {"xs b 262016", XS_PARSE_OK,
     1, true, false, 262016, NULL},

    {"xs b 000128", XS_PARSE_OK,
     1, true, false, 128, NULL},

    //
    // C: FILENAME only.
    //
    {"xs a test.dsk", XS_PARSE_OK,
     0, false, true, 0, "test.dsk"},

    {"xs b Test.DSK", XS_PARSE_OK,
     1, false, true, 0, "Test.DSK"},

    {"xs b *", XS_PARSE_OK,
     1, false, true, 0, ""},

    {"xs b -128", XS_PARSE_OK,
     1, false, true, 0, "-128"},

    {"xs b 0x3E900", XS_PARSE_OK,
     1, false, true, 0, "0x3E900"},

    {"xs b -", XS_PARSE_OK,
     1, false, true, 0, "-"},

    {"xs b A-z_09.dsk", XS_PARSE_OK,
     1, false, true, 0, "A-z_09.dsk"},

    {"xs b abcdefghijklmno", XS_PARSE_OK,
     1, false, true, 0, "abcdefghijklmno"},

    //
    // D: SIZE and FILENAME.
    //
    {"xs b 256256 test.dsk", XS_PARSE_OK,
     1, true, true, 256256, "test.dsk"},

    {"xs b 256256 *", XS_PARSE_OK,
     1, true, true, 256256, ""},

    {"xs b 256256 12345", XS_PARSE_OK,
     1, true, true, 256256, "12345"},

    {"xs a 128 A.DSK", XS_PARSE_OK,
     0, true, true, 128, "A.DSK"},

    //
    // E: Spaces.
    //
    {"  xs a", XS_PARSE_OK,
     0, false, false, 0, NULL},

    {"xs b   ", XS_PARSE_OK,
     1, false, false, 0, NULL},

    {"  xs   b  256256   test.dsk  ",
     XS_PARSE_OK,
     1, true, true, 256256, "test.dsk"},

    //
    // F: Invalid command / argument count.
    //
    {"", XS_PARSE_ERR_COMMAND},
    {"   ", XS_PARSE_ERR_COMMAND},
    {"XS b", XS_PARSE_ERR_COMMAND},
    {"Xs b", XS_PARSE_ERR_COMMAND},
    {"xsx b", XS_PARSE_ERR_COMMAND},
    {"xr b", XS_PARSE_ERR_COMMAND},

    {"xs", XS_PARSE_ERR_ARG_COUNT},
    {"xs   ", XS_PARSE_ERR_ARG_COUNT},
    {"xs b 128 a.dsk extra", XS_PARSE_ERR_ARG_COUNT},
    {"xs b 128 a.dsk x y z", XS_PARSE_ERR_ARG_COUNT},

    //
    // G: Invalid drive.
    //
    {"xs c", XS_PARSE_ERR_DRIVE},
    {"xs A", XS_PARSE_ERR_DRIVE},
    {"xs B", XS_PARSE_ERR_DRIVE},
    {"xs a:", XS_PARSE_ERR_DRIVE},
    {"xs ab", XS_PARSE_ERR_DRIVE},
    {"xs 0", XS_PARSE_ERR_DRIVE},

    //
    // H: Invalid SIZE format.
    //
    {"xs b abc test.dsk", XS_PARSE_ERR_SIZE_FORMAT},
    {"xs b -128 test.dsk", XS_PARSE_ERR_SIZE_FORMAT},
    {"xs b +128 test.dsk", XS_PARSE_ERR_SIZE_FORMAT},
    {"xs b 0x80 test.dsk", XS_PARSE_ERR_SIZE_FORMAT},
    {"xs b 128x test.dsk", XS_PARSE_ERR_SIZE_FORMAT},

    {"xs b 4294967296", XS_PARSE_ERR_SIZE_FORMAT},
    {"xs b 4294967296 a.dsk", XS_PARSE_ERR_SIZE_FORMAT},
    {"xs b 99999999999999999999",
     XS_PARSE_ERR_SIZE_FORMAT},

    //
    // I: SIZE range.
    //
    {"xs b 0", XS_PARSE_ERR_SIZE_RANGE},
    {"xs b 000", XS_PARSE_ERR_SIZE_RANGE},
    {"xs b 262144", XS_PARSE_ERR_SIZE_RANGE},
    {"xs b 262017", XS_PARSE_ERR_SIZE_RANGE},
    {"xs b 4294967295", XS_PARSE_ERR_SIZE_RANGE},
    {"xs a 262144 a.dsk", XS_PARSE_ERR_SIZE_RANGE},

    //
    // J: SIZE alignment.
    //
    {"xs b 1", XS_PARSE_ERR_SIZE_ALIGNMENT},
    {"xs b 127", XS_PARSE_ERR_SIZE_ALIGNMENT},
    {"xs b 129", XS_PARSE_ERR_SIZE_ALIGNMENT},
    {"xs b 12345", XS_PARSE_ERR_SIZE_ALIGNMENT},
    {"xs b 262015", XS_PARSE_ERR_SIZE_ALIGNMENT},
    {"xs b 129 a.dsk", XS_PARSE_ERR_SIZE_ALIGNMENT},

    //
    // K: FILENAME length.
    //
    {"xs b abcdefghijklmnop",
     XS_PARSE_ERR_FILENAME_LENGTH},

    {"xs b 128 abcdefghijklmnop",
     XS_PARSE_ERR_FILENAME_LENGTH},

    //
    // L: FILENAME characters.
    //
    {"xs b test?.dsk", XS_PARSE_ERR_FILENAME_CHAR},
    {"xs b **", XS_PARSE_ERR_FILENAME_CHAR},
    {"xs b *.dsk", XS_PARSE_ERR_FILENAME_CHAR},
    {"xs b +128", XS_PARSE_ERR_FILENAME_CHAR},
    {"xs b a/b", XS_PARSE_ERR_FILENAME_CHAR},
    {"xs b a\\b", XS_PARSE_ERR_FILENAME_CHAR},
    {"xs b a:b", XS_PARSE_ERR_FILENAME_CHAR},
    {"xs b a,b", XS_PARSE_ERR_FILENAME_CHAR},
    {"xs b \"test.dsk\"", XS_PARSE_ERR_FILENAME_CHAR},
    {"xs b 128 *.dsk", XS_PARSE_ERR_FILENAME_CHAR},
    {"xs b test\t.dsk", XS_PARSE_ERR_FILENAME_CHAR},
    {"xs b test\x7f", XS_PARSE_ERR_FILENAME_CHAR},
    {"xs b test\x80", XS_PARSE_ERR_FILENAME_CHAR}};

//
// Test counters.
//
static uint32_t checks;
static uint32_t errors;

static void m351_check(bool pass) {
    ++checks;

    if (!pass)
        ++errors;
}

//
// Execute one test case.
//
static void m351_run_case(
    size_t index,
    const m351_case_t *test) {
    //
    // Guard bytes around the mutable input buffer.
    //
    struct {

        uint8_t before[8];
        char text[522];
        uint8_t after[8];

    } input;

    memset(&input, 0xA5, sizeof(input));

    size_t length = strlen(test->input);

    if (length >= sizeof(input.text)) {

        m351_check(false);

        printf("Case %u: Test input too long\r\n",
               (unsigned)index);

        return;
    }

    memcpy(input.text, test->input, length + 1u);

    //
    // Output sentinel.
    //
    xs_args_t args = {
        .drive = 0x12345678u,
        .size_specified = true,
        .filename_specified = true,
        .size = 0x87654321u,
        .filename = "sentinel"};

    uint8_t saved[sizeof(args)];

    memcpy(saved, &args, sizeof(args));

    uint32_t errors_before = errors;

    xs_parse_result_t result =
        bm_test_xs_parse_args(input.text, &args);

    m351_check(result == test->expected);

    if (result == XS_PARSE_OK &&
        test->expected == XS_PARSE_OK) {

        m351_check(args.drive == test->drive);

        m351_check(args.size_specified ==
                   test->size_specified);

        m351_check(args.filename_specified ==
                   test->filename_specified);

        m351_check(args.size == test->size);

        if (test->filename == NULL) {

            m351_check(args.filename == NULL);

        } else {

            m351_check(
                args.filename != NULL &&
                strcmp(args.filename,
                       test->filename) == 0);
        }

    } else if (result != XS_PARSE_OK) {

        //
        // Failure must preserve output.
        //
        m351_check(
            memcmp(&args, saved, sizeof(args)) == 0);
    }

    //
    // Check input buffer guards.
    //
    bool guards_ok = true;

    for (size_t i = 0; i < sizeof(input.before); ++i) {

        if (input.before[i] != 0xA5u ||
            input.after[i] != 0xA5u)
            guards_ok = false;
    }

    m351_check(guards_ok);

    //
    // Bytes beyond the original string must
    // remain unchanged.
    //
    bool tail_ok = true;

    for (size_t i = length + 1u;
         i < sizeof(input.text);
         ++i) {

        if ((uint8_t)input.text[i] != 0xA5u)
            tail_ok = false;
    }

    m351_check(tail_ok);

    printf(
        "%02u: \"%s\" expected=%u actual=%u %s\r\n",
        (unsigned)index,
        test->input,
        (unsigned)test->expected,
        (unsigned)result,
        errors == errors_before ? "PASS" : "FAIL");

    tud_task();
}

//
// NULL parameter tests.
//
static void m351_test_params(void) {
    xs_args_t args = {
        .drive = 1u,
        .size_specified = true,
        .filename_specified = true,
        .size = 128u,
        .filename = "sentinel"};

    uint8_t saved[sizeof(args)];

    memcpy(saved, &args, sizeof(args));

    uint32_t errors_before = errors;

    m351_check(
        bm_test_xs_parse_args(NULL, &args) ==
        XS_PARSE_ERR_PARAM);

    m351_check(
        memcmp(&args, saved, sizeof(args)) == 0);

    char text[] = "xs b";

    m351_check(
        bm_test_xs_parse_args(text, NULL) ==
        XS_PARSE_ERR_PARAM);

    m351_check(strcmp(text, "xs b") == 0);

    m351_check(
        bm_test_xs_parse_args(NULL, NULL) ==
        XS_PARSE_ERR_PARAM);

    printf("NULL parameter tests: %s\r\n",
           errors == errors_before ? "PASS" : "FAIL");
}

//
// MODE 35 SUBTEST 1 entry.
//
int z80_test_main(void) {
    //
    // Keep Z80 in RESET.
    //
    z80_gpio_init();

    stdio_init_all();
    cdc_wait_connected();
    printf("\r\n------ rp2350b start ---------------\r\n"
            "CP/M Step 35-2: xs argument parsing test\r\n"
           "Test mode: 35\r\n"
           "Subtest: %u\r\n"
           "Core0 only / No Flash access\r\n",
           (unsigned)XS35_SUBTEST);

    checks = 0u;
    errors = 0u;

    const size_t count =
        sizeof(cases) / sizeof(cases[0]);

    uint32_t start = time_us_32();

    for (size_t i = 0; i < count; ++i)
        m351_run_case(i + 1u, &cases[i]);

    m351_test_params();

    uint32_t elapsed = time_us_32() - start;

    printf(
        "\r\n"
        "Test cases: %u\r\n"
        "Checks: %lu\r\n"
        "Errors: %lu\r\n"
        "Elapsed: %lu us\r\n"
        "MODE 35 SUBTEST %u: %s\r\n",
        (unsigned)count,
        (unsigned long)checks,
        (unsigned long)errors,
        (unsigned long)elapsed,
        (unsigned)XS35_SUBTEST,
        errors == 0u ? "ALL PASS" : "FAIL");

    for (;;) {

        tud_task();

        tight_loop_contents();
    }
}

#endif // MODE 35 SUBTEST 1

#if Z80_TEST_8_3_MODE == 35 && XS35_SUBTEST == 2

//
// MODE 35 SUBTEST 2:
//
// xs metadata building test.
//
// Core0 only.
// No Flash access.
// No Core1 launch.
//

typedef struct {

    const char *name;

    disk_metadata_result_t old_result;

    xs_args_t args;

    xs_build_result_t expected;

    uint32_t expected_size;
    const char *expected_filename;

} m352_case_t;

//
// Existing valid metadata.
//
static const disk_metadata_t m352_old = {

    .size = 256256u,
    .filename = "original.dsk"};

//
// Test table.
//
// xs_args_t:
// drive, size_specified, filename_specified,
// size, filename
//
static const m352_case_t m352_cases[] = {

    //
    // A: VALID metadata.
    //
    {
        "A1: Update SIZE",
        DISK_METADATA_OK,
        {0, true, false, 262016, NULL},
        XS_BUILD_OK,
        262016,
        "original.dsk"},
    {"A2: Update FILENAME",
     DISK_METADATA_OK,
     {1, false, true, 0, "Test.DSK"},
     XS_BUILD_OK,
     256256,
     "Test.DSK"},
    {"A3: Clear FILENAME",
     DISK_METADATA_OK,
     {1, false, true, 0, ""},
     XS_BUILD_OK,
     256256,
     ""},
    {"A4: Update both",
     DISK_METADATA_OK,
     {1, true, true, 128, "new.dsk"},
     XS_BUILD_OK,
     128,
     "new.dsk"},
    {"A5: SIZE and clear FILENAME",
     DISK_METADATA_OK,
     {1, true, true, 262016, ""},
     XS_BUILD_OK,
     262016,
     ""},
    {"A6: Identical SIZE",
     DISK_METADATA_OK,
     {1, true, false, 256256, NULL},
     XS_BUILD_OK,
     256256,
     "original.dsk"},
    {"A7: Numeric FILENAME",
     DISK_METADATA_OK,
     {1, true, true, 256256, "12345"},
     XS_BUILD_OK,
     256256,
     "12345"},
    {"A8: Maximum FILENAME length",
     DISK_METADATA_OK,
     {1, false, true, 0, "abcdefghijklmno"},
     XS_BUILD_OK,
     256256,
     "abcdefghijklmno"},

    //
    // B: EMPTY metadata.
    //
    {
        "B1: SIZE only",
        DISK_METADATA_EMPTY,
        {1, true, false, 256256, NULL},
        XS_BUILD_OK,
        256256,
        ""},
    {"B2: FILENAME only",
     DISK_METADATA_EMPTY,
     {1, false, true, 0, "new.dsk"},
     XS_BUILD_ERR_SIZE_REQUIRED},
    {"B3: Clear FILENAME only",
     DISK_METADATA_EMPTY,
     {1, false, true, 0, ""},
     XS_BUILD_ERR_SIZE_REQUIRED},
    {"B4: SIZE and FILENAME",
     DISK_METADATA_EMPTY,
     {1, true, true, 128, "new.dsk"},
     XS_BUILD_OK,
     128,
     "new.dsk"},
    {"B5: SIZE and clear FILENAME",
     DISK_METADATA_EMPTY,
     {1, true, true, 262016, ""},
     XS_BUILD_OK,
     262016,
     ""},

    //
    // C: INVALID metadata.
    //
    {
        "C1: SIZE only",
        DISK_METADATA_INVALID,
        {1, true, false, 256256, NULL},
        XS_BUILD_OK,
        256256,
        ""},
    {"C2: FILENAME only",
     DISK_METADATA_INVALID,
     {1, false, true, 0, "new.dsk"},
     XS_BUILD_ERR_SIZE_REQUIRED},
    {"C3: Clear FILENAME only",
     DISK_METADATA_INVALID,
     {1, false, true, 0, ""},
     XS_BUILD_ERR_SIZE_REQUIRED},
    {"C4: SIZE and FILENAME",
     DISK_METADATA_INVALID,
     {1, true, true, 128, "new.dsk"},
     XS_BUILD_OK,
     128,
     "new.dsk"},
    {"C5: SIZE and clear FILENAME",
     DISK_METADATA_INVALID,
     {1, true, true, 262016, ""},
     XS_BUILD_OK,
     262016,
     ""},

    //
    // D: Metadata operation errors.
    //
    {
        "D1: Old READ error",
        DISK_METADATA_ERR_READ,
        {1, true, true, 256256, "new.dsk"},
        XS_BUILD_ERR_OLD_STATUS},
    {"D2: Old WRITE error",
     DISK_METADATA_ERR_WRITE,
     {1, true, true, 256256, "new.dsk"},
     XS_BUILD_ERR_OLD_STATUS},
    {"D3: Old SESSION error",
     DISK_METADATA_ERR_SESSION,
     {1, true, true, 256256, "new.dsk"},
     XS_BUILD_ERR_OLD_STATUS},
    {"D4: Old PARAM error",
     DISK_METADATA_ERR_PARAM,
     {1, true, true, 256256, "new.dsk"},
     XS_BUILD_ERR_OLD_STATUS},
    {"D5: Unknown old status",
     (disk_metadata_result_t)99,
     {1, true, true, 256256, "new.dsk"},
     XS_BUILD_ERR_OLD_STATUS},

    //
    // E: Invalid build arguments.
    //
    {
        "E1: Invalid drive",
        DISK_METADATA_OK,
        {2, true, false, 128, NULL},
        XS_BUILD_ERR_PARAM},
    {"E2: Display-only request",
     DISK_METADATA_OK,
     {1, false, false, 0, NULL},
     XS_BUILD_ERR_PARAM},
    {"E3: NULL specified FILENAME",
     DISK_METADATA_OK,
     {1, false, true, 0, NULL},
     XS_BUILD_ERR_PARAM},
    {"E4: Zero SIZE",
     DISK_METADATA_OK,
     {1, true, false, 0, NULL},
     XS_BUILD_ERR_METADATA},
    {"E5: Unaligned SIZE",
     DISK_METADATA_OK,
     {1, true, false, 129, NULL},
     XS_BUILD_ERR_METADATA},
    {"E6: Oversized image",
     DISK_METADATA_OK,
     {1, true, false, 262144, NULL},
     XS_BUILD_ERR_METADATA},
    {"E7: UINT32_MAX SIZE",
     DISK_METADATA_OK,
     {1, true, false, UINT32_MAX, NULL},
     XS_BUILD_ERR_METADATA},
    {"E8: FILENAME too long",
     DISK_METADATA_OK,
     {1, false, true, 0, "abcdefghijklmnop"},
     XS_BUILD_ERR_METADATA},
    {"E9: Invalid FILENAME character",
     DISK_METADATA_OK,
     {1, false, true, 0, "test?.dsk"},
     XS_BUILD_ERR_METADATA},
    {"E10: Unconverted wildcard",
     DISK_METADATA_OK,
     {1, false, true, 0, "*"},
     XS_BUILD_ERR_METADATA},
    {"E11: EMPTY with invalid SIZE",
     DISK_METADATA_EMPTY,
     {1, true, false, 127, NULL},
     XS_BUILD_ERR_METADATA}};

//
// Test counters.
//
static uint32_t m352_checks;
static uint32_t m352_errors;

static void m352_check(bool pass) {
    ++m352_checks;

    if (!pass)
        ++m352_errors;
}

//
// Execute one build test.
//
static void m352_run_case(
    const m352_case_t *test) {
    uint32_t errors_before = m352_errors;

    //
    // Local copies of input objects.
    //
    xs_args_t args = test->args;

    disk_metadata_t old_metadata = m352_old;

    uint8_t saved_args[sizeof(args)];
    uint8_t saved_old[sizeof(old_metadata)];

    memcpy(saved_args, &args, sizeof(args));

    memcpy(saved_old, &old_metadata,
           sizeof(old_metadata));

    //
    // Guarded output object.
    //
    struct {

        uint8_t before[8];

        disk_metadata_t metadata;

        uint8_t after[8];

    } output;

    memset(&output, 0xA5, sizeof(output));

    uint8_t saved_output[sizeof(output.metadata)];

    memcpy(saved_output,
           &output.metadata,
           sizeof(output.metadata));

    //
    // EMPTY / INVALID cases intentionally
    // receive NULL old_metadata.
    //
    const disk_metadata_t *old_ptr =
        test->old_result == DISK_METADATA_OK
            ? &old_metadata
            : NULL;

    xs_build_result_t result =
        bm_test_xs_build_metadata(
            &args,
            test->old_result,
            old_ptr,
            &output.metadata);

    //
    // 1: Result code.
    //
    m352_check(result == test->expected);

    //
    // 2-4: Output validation.
    //
    if (test->expected == XS_BUILD_OK) {

        m352_check(
            result == XS_BUILD_OK &&
            output.metadata.size ==
                test->expected_size);

        m352_check(
            result == XS_BUILD_OK &&
            memchr(output.metadata.filename,
                   '\0',
                   sizeof(output.metadata.filename)) != NULL &&
            strcmp(output.metadata.filename,
                   test->expected_filename) == 0);

        m352_check(
            result == XS_BUILD_OK &&
            disk_metadata_validate(
                args.drive,
                &output.metadata) == DISK_METADATA_OK);

    } else {

        m352_check(
            memcmp(&output.metadata,
                   saved_output,
                   sizeof(output.metadata)) == 0);
    }

    //
    // Input retention.
    //
    m352_check(
        memcmp(&args, saved_args,
               sizeof(args)) == 0);

    m352_check(
        memcmp(&old_metadata, saved_old,
               sizeof(old_metadata)) == 0);

    //
    // Output guards.
    //
    bool guards_ok = true;

    for (size_t i = 0;
         i < sizeof(output.before);
         ++i) {

        if (output.before[i] != 0xA5u ||
            output.after[i] != 0xA5u)
            guards_ok = false;
    }

    m352_check(guards_ok);

    printf(
        "%s: expected=%u actual=%u %s\r\n",
        test->name,
        (unsigned)test->expected,
        (unsigned)result,
        m352_errors == errors_before
            ? "PASS"
            : "FAIL");

    tud_task();
}

//
// F: NULL parameter tests.
//
static void m352_test_params(void) {
    uint32_t errors_before = m352_errors;

    const xs_args_t args = {

        .drive = 1u,
        .size_specified = true,
        .filename_specified = false,
        .size = 128u,
        .filename = NULL};

    disk_metadata_t output;

    memset(&output, 0xA5, sizeof(output));

    uint8_t saved[sizeof(output)];

    memcpy(saved, &output, sizeof(output));

    //
    // F1: NULL args.
    //
    m352_check(
        bm_test_xs_build_metadata(
            NULL,
            DISK_METADATA_OK,
            &m352_old,
            &output) == XS_BUILD_ERR_PARAM);

    m352_check(
        memcmp(&output, saved,
               sizeof(output)) == 0);

    //
    // F2: NULL output.
    //
    m352_check(
        bm_test_xs_build_metadata(
            &args,
            DISK_METADATA_OK,
            &m352_old,
            NULL) == XS_BUILD_ERR_PARAM);

    //
    // F3: NULL old metadata with VALID status.
    //
    m352_check(
        bm_test_xs_build_metadata(
            &args,
            DISK_METADATA_OK,
            NULL,
            &output) == XS_BUILD_ERR_PARAM);

    m352_check(
        memcmp(&output, saved,
               sizeof(output)) == 0);

    //
    // F4: All pointers NULL.
    //
    m352_check(
        bm_test_xs_build_metadata(
            NULL,
            DISK_METADATA_OK,
            NULL,
            NULL) == XS_BUILD_ERR_PARAM);

    printf(
        "F: NULL parameter tests: %s\r\n",
        m352_errors == errors_before
            ? "PASS"
            : "FAIL");

    tud_task();
}

//
// MODE 35 SUBTEST 2 entry.
//
int z80_test_main(void) {
    //
    // Keep Z80 in RESET.
    //
    z80_gpio_init();

    stdio_init_all();
    cdc_wait_connected();

    printf(
        "------ rp2350b start ---------------\r\n"
        "\r\n"
        "CP/M Step 35-3: xs metadata building test\r\n"
        "Test mode: 35\r\n"
        "Subtest: 2\r\n"
        "Core0 only / No Flash access\r\n\r\n");

    m352_checks = 0u;
    m352_errors = 0u;

    const size_t count =
        sizeof(m352_cases) / sizeof(m352_cases[0]);

    uint32_t start = time_us_32();

    for (size_t i = 0; i < count; ++i)
        m352_run_case(&m352_cases[i]);

    m352_test_params();

    uint32_t elapsed = time_us_32() - start;

    printf(
        "\r\n"
        "Table cases: %u\r\n"
        "NULL parameter cases: 4\r\n"
        "Total cases: %u\r\n"
        "Checks: %lu\r\n"
        "Errors: %lu\r\n"
        "Elapsed: %lu us\r\n"
        "MODE 35 SUBTEST 2: %s\r\n",
        (unsigned)count,
        (unsigned)(count + 4u),
        (unsigned long)m352_checks,
        (unsigned long)m352_errors,
        (unsigned long)elapsed,
        m352_errors == 0u
            ? "ALL PASS"
            : "FAIL");

    for (;;) {

        tud_task();

        tight_loop_contents();
    }
}

#endif // MODE 35 SUBTEST 2

#if Z80_TEST_8_3_MODE == 35 && \
    (XS35_SUBTEST == 3 || XS35_SUBTEST == 4)

//
// MODE 35 SUBTEST 3:
// xs command Flash integration test.
//
// Core0: CDC / QMI / FLOPPY / RAW services.
// Core1: xs command execution and verification.
//
// Z80 remains in RESET.
//

#define M353_DRIVE 1u
#define M353_OFFSET 0x0003F000u
#define M353_ADDRESS 0x003FF000u
#define M353_META_POS (RAW_BLOCK_SIZE - DISK_METADATA_SIZE)
#define M353_TIMEOUT_US 30000000u

_Static_assert(NUM_DRIVE == 2u,
               "Invalid drive count");

_Static_assert(FLASH_SIZE == 0x00400000u,
               "Invalid Flash capacity");

_Static_assert(DRIVE_A_SIZE == 0x00040000u,
               "Invalid Drive A capacity");

_Static_assert(DRIVE_B_SIZE == 0x00040000u,
               "Invalid Drive B capacity");

_Static_assert(RAW_BLOCK_SIZE == 4096u,
               "Invalid RAW block size");

_Static_assert(DISK_METADATA_SIZE == 32u,
               "Invalid metadata size");

_Static_assert(M353_OFFSET ==
                   DRIVE_B_SIZE - RAW_BLOCK_SIZE,
               "Invalid test offset");

_Static_assert(M353_ADDRESS ==
                   FLASH_SIZE - RAW_BLOCK_SIZE,
               "Invalid test address");

//
// Independent backup and expected block.
//
static _Alignas(4) uint8_t
    m353_backup[RAW_BLOCK_SIZE];

static _Alignas(4) uint8_t
    m353_expected[RAW_BLOCK_SIZE];

static uint32_t m353_original_crc;
static uint32_t m353_restored_crc;

static bool m353_backup_valid;
static bool m353_restore_required;
static bool m353_restore_confirmed;
static bool m353_restore_attempted;

static uint32_t m353_checks;
static uint32_t m353_errors;

static atomic_bool m353_done;

//
// Core1 check and report.
//
static bool m353_check(
    const char *name,
    bool pass) {
    ++m353_checks;

    if (!pass)
        ++m353_errors;

    vuprintf(
        "   %s: %s\r\n",
        name,
        pass ? "PASS" : "FAIL");

    return pass;
}

//
// Shared RAW handshake state.
//
static bool m353_flags_idle(void) {
    return raw_flag_load(&raw_shared.trigger) == 0u &&
           raw_flag_load(&raw_shared.ack) == 0u &&
           raw_flag_load(&raw_shared.result) == 0u;
}

//
// Core1 session state checks.
//
static bool m353_session_safe(void) {
    return raw_session_matches(M353_DRIVE) &&
           !raw_session_matches(0u) &&
           flash_owner_get() == FLASH_OWNER_RAW &&
           m353_flags_idle();
}

static bool m353_session_released(void) {
    return !raw_session_matches(0u) &&
           !raw_session_matches(M353_DRIVE) &&
           flash_owner_get() == FLASH_OWNER_NONE &&
           m353_flags_idle();
}

//
// Core0-only idle check.
//
static bool m353_all_idle(void) {
    return raw_service_is_idle() &&
           !raw_service_has_session() &&
           flash_owner_get() == FLASH_OWNER_NONE &&
           pt_issue_ready() &&
           pt_floppy_issue_ready() &&
           flp_service_is_idle() &&
           m353_flags_idle();
}

//
// Core1: acquire Drive B.
//
static bool m353_acquire(void) {
    if (!m353_check(
            "RAW ACQUIRE",
            raw_acquire(M353_DRIVE) == RAW_ERR_OK))
        return false;

    return m353_check(
        "Drive B session",
        m353_session_safe());
}

//
// Core1: release current RAW session.
//
static bool m353_release(void) {
    if (!m353_check(
            "RAW RELEASE",
            raw_release() == RAW_ERR_OK))
        return false;

    return m353_check(
        "RAW session released",
        m353_session_released());
}

//
// Core1: independent physical block read.
//
static bool m353_read_block(void) {
    if (!m353_session_safe())
        return m353_check(
            "READ session safety", false);

    memset(raw_buffer, 0x5A, RAW_BLOCK_SIZE);

    return m353_check(
        "Physical READ",
        raw_read(M353_OFFSET, RAW_BLOCK_SIZE) == RAW_ERR_OK);
}

//
// Core1: write one complete test block.
//
// Restoration is marked necessary before
// issuing any destructive operation.
//
static bool m353_write_block(
    const uint8_t *block) {
    if (!m353_check(
            "WRITE safety",
            m353_backup_valid &&
                m353_session_safe() &&
                crc32_compute(
                    m353_backup, RAW_BLOCK_SIZE) == m353_original_crc))
        return false;

    m353_restore_required = true;

    memcpy(raw_buffer, block, RAW_BLOCK_SIZE);

    return m353_check(
        "Physical WRITE",
        raw_write(M353_OFFSET, RAW_BLOCK_SIZE) == RAW_ERR_OK);
}

//
// A: Backup original physical block.
//
static bool m353_backup_block(void) {
    vuprintf("\r\nA: Backup original block\r\n");

    if (!m353_acquire())
        return false;

    if (!m353_read_block())
        return false;

    memcpy(
        m353_backup,
        raw_buffer,
        RAW_BLOCK_SIZE);

    m353_original_crc =
        crc32_compute(
            m353_backup,
            RAW_BLOCK_SIZE);

    //
    // Independent second READ.
    //
    if (!m353_read_block())
        return false;

    bool ok = m353_check(
        "Backup full block compare",
        memcmp(
            raw_buffer,
            m353_backup,
            RAW_BLOCK_SIZE) == 0);

    ok &= m353_check(
        "Backup CRC32",
        crc32_compute(
            raw_buffer,
            RAW_BLOCK_SIZE) == m353_original_crc);

    if (!ok)
        return false;

    m353_backup_valid = true;

    vuprintf(
        "   Original CRC32=%08lX\r\n",
        (unsigned long)m353_original_crc);

    return m353_release();
}

//
// Compare actual physical block with expected.
//
// Core1 must not hold a session on entry.
//
static bool m353_verify_expected(void) {
    if (!m353_acquire())
        return false;

    bool ok = m353_read_block();

    if (ok) {

        ok &= m353_check(
            "Image area retained",
            memcmp(
                raw_buffer,
                m353_backup,
                M353_META_POS) == 0);

        ok &= m353_check(
            "Metadata bytes",
            memcmp(
                raw_buffer + M353_META_POS,
                m353_expected + M353_META_POS,
                DISK_METADATA_SIZE) == 0);

        ok &= m353_check(
            "Full block compare",
            memcmp(
                raw_buffer,
                m353_expected,
                RAW_BLOCK_SIZE) == 0);
    }

    bool released = m353_release();

    return ok && released;
}

//
// Prepare EMPTY or INVALID metadata.
//
// All non-metadata bytes are copied
// from the original backup.
//
static bool m353_prepare_status(
    disk_metadata_result_t status) {
    memcpy(
        m353_expected,
        m353_backup,
        RAW_BLOCK_SIZE);

    if (status == DISK_METADATA_EMPTY) {

        memset(
            m353_expected + M353_META_POS,
            0xFF,
            DISK_METADATA_SIZE);

    } else if (status == DISK_METADATA_INVALID) {

        memset(
            m353_expected + M353_META_POS,
            0x00,
            DISK_METADATA_SIZE);

    } else {

        return m353_check(
            "Fixture status", false);
    }

    if (!m353_acquire())
        return false;

    bool ok = m353_write_block(m353_expected);

    if (ok) {

        disk_metadata_t metadata;

        disk_metadata_error_t error;

        disk_metadata_result_t result =
            disk_metadata_read(
                M353_DRIVE,
                &metadata,
                &error);

        ok &= m353_check(
            "Fixture metadata status",
            result == status);
    }

    bool released = m353_release();

    if (!ok || !released)
        return false;

    return m353_verify_expected();
}

//
// Prepare expected VALID metadata.
//
// No Flash access.
//
static bool m353_expect_valid(
    uint32_t size,
    const char *filename) {
    disk_metadata_t metadata = {0};

    metadata.size = size;

    size_t length = strlen(filename);

    if (length > DISK_METADATA_FILENAME_MAX)
        return m353_check(
            "Expected filename length", false);

    memcpy(
        metadata.filename,
        filename,
        length);

    memcpy(
        m353_expected,
        m353_backup,
        RAW_BLOCK_SIZE);

    return m353_check(
        "Expected metadata encoding",
        disk_metadata_encode(
            M353_DRIVE,
            &metadata,
            m353_expected + M353_META_POS) == DISK_METADATA_OK);
}

#if XS35_SUBTEST == 3
//
// Execute one xs command and check RAW statistics.
//
static bool m353_command(
    const char *command,
    bool expected_result,
    uint32_t reads,
    uint32_t erases) {
    char text[128];

    size_t length = strlen(command);

    if (length >= sizeof(text))
        return m353_check(
            "Command length", false);

    memcpy(text, command, length + 1u);

    if (!m353_check(
            "Initial session released",
            m353_session_released() &&
                !bm_test_raw_release_failed()))
        return false;

    raw_test_stats_t before;
    raw_test_stats_t after;

    vuprintf(
        "\r\n] %s\r\n",
        command);

    raw_test_get_stats(&before);

    bool result =
        bm_test_xs_execute(text);

    raw_test_get_stats(&after);

    bool ok = m353_check(
        "Command result",
        result == expected_result);

    ok &= m353_check(
        "RAW session released",
        m353_session_released());

    ok &= m353_check(
        "Release failure not latched",
        !bm_test_raw_release_failed());

    ok &= m353_check(
        "Normal READ count",
        after.read_issue_count -
                before.read_issue_count ==
            reads);

    ok &= m353_check(
        "Tail READ count",
        after.tail_read_issue_count -
                before.tail_read_issue_count ==
            0u);

    ok &= m353_check(
        "ERASE entry count",
        after.erase_enter_count -
                before.erase_enter_count ==
            erases);

    ok &= m353_check(
        "ERASE issue count",
        after.erase_issue_count -
                before.erase_issue_count ==
            erases);

    ok &= m353_check(
        "PROGRAM issue count",
        after.program_issue_count -
                before.program_issue_count ==
            erases * 16u);

    ok &= m353_check(
        "Verify READ count",
        after.verify_read_issue_count -
                before.verify_read_issue_count ==
            erases);

    if (!ok)
        return false;

    return m353_verify_expected();
}

//
// I: Safe write rejection.
//
// Use the already backed-up block only.
// Do not attempt destructive writes to an
// unbacked-up address.
//
static bool m353_test_guard(void) {
    vuprintf(
        "\r\nI: Argument / safety checks\r\n");

    if (!m353_command(
            "xs b 129",
            false, 0u, 0u))
        return false;

    if (!m353_command(
            "xs c",
            false, 0u, 0u))
        return false;

    if (!m353_command(
            "xs b *.dsk",
            false, 0u, 0u))
        return false;

    //
    // Attempt WRITE without a RAW session.
    // No valid destructive request is issued.
    //
    raw_test_stats_t before;
    raw_test_stats_t after;

    raw_test_get_stats(&before);

    uint32_t result =
        raw_write(M353_OFFSET, RAW_BLOCK_SIZE);

    raw_test_get_stats(&after);

    bool ok = m353_check(
        "WRITE without session rejected",
        result == RAW_ERR_OWNER);

    ok &= m353_check(
        "No ERASE issued",
        after.erase_issue_count ==
            before.erase_issue_count);

    ok &= m353_check(
        "No PROGRAM issued",
        after.program_issue_count ==
            before.program_issue_count);

    if (!ok)
        return false;

    return m353_verify_expected();
}




//
// Core1 integration test sequence.
//
static bool m353_run_tests(void) {
    //
    // A: Backup.
    //
    if (!m353_backup_block())
        return false;

    //
    // B: EMPTY metadata.
    //
    vuprintf("\r\nB: EMPTY metadata\r\n");

    if (!m353_prepare_status(
            DISK_METADATA_EMPTY))
        return false;

    if (!m353_command(
            "xs b",
            true, 1u, 0u))
        return false;

    if (!m353_command(
            "xs b test.dsk",
            false, 1u, 0u))
        return false;

    //
    // C: Create metadata.
    //
    vuprintf("\r\nC: Create metadata\r\n");

    if (!m353_expect_valid(
            256256u, "test.dsk"))
        return false;

    if (!m353_command(
            "xs b 256256 test.dsk",
            true, 2u, 1u))
        return false;

    if (!m353_command(
            "xs b",
            true, 1u, 0u))
        return false;

    //
    // D: Update filename, retain SIZE.
    //
    vuprintf("\r\nD: Update FILENAME\r\n");

    if (!m353_expect_valid(
            256256u, "test2.dsk"))
        return false;

    if (!m353_command(
            "xs b test2.dsk",
            true, 2u, 1u))
        return false;

    //
    // E: Update SIZE, retain filename.
    //
    vuprintf("\r\nE: Update SIZE\r\n");

    if (!m353_expect_valid(
            262016u, "test2.dsk"))
        return false;

    if (!m353_command(
            "xs b 262016",
            true, 2u, 1u))
        return false;

    //
    // F: Clear filename.
    //
    vuprintf("\r\nF: Clear FILENAME\r\n");

    if (!m353_expect_valid(
            262016u, ""))
        return false;

    if (!m353_command(
            "xs b *",
            true, 2u, 1u))
        return false;

    //
    // G: Identical update.
    //
    vuprintf("\r\nG: Identical update\r\n");

    if (!m353_command(
            "xs b 262016 *",
            true, 2u, 0u))
        return false;

    //
    // H: INVALID metadata.
    //
    vuprintf("\r\nH: INVALID metadata\r\n");

    if (!m353_prepare_status(
            DISK_METADATA_INVALID))
        return false;

    if (!m353_command(
            "xs b",
            true, 1u, 0u))
        return false;

    if (!m353_command(
            "xs b *",
            false, 1u, 0u))
        return false;

    if (!m353_expect_valid(
            128u, "12345"))
        return false;

    if (!m353_command(
            "xs b 128 12345",
            true, 2u, 1u))
        return false;

    //
    // I: Invalid requests.
    //
    return m353_test_guard();
}

#endif // XS35_SUBTEST == 3
#if XS35_SUBTEST == 4

//
// Verify physical Flash state after
// destructive fault injection.
//
static bool m354_verify_fault_block(void) {
    if (!m353_acquire())
        return false;

    bool ok = m353_read_block();

    if (ok) {

        uint32_t actual_crc =
            crc32_compute(
                raw_buffer,
                RAW_BLOCK_SIZE);

        uint32_t expected_crc =
            crc32_compute(
                m353_expected,
                RAW_BLOCK_SIZE);

        vuprintf(
            "   Expected CRC32=%08lX\r\n"
            "   Actual   CRC32=%08lX\r\n",
            (unsigned long)expected_crc,
            (unsigned long)actual_crc);

        ok &= m353_check(
            "Fault block CRC32",
            actual_crc == expected_crc);

        ok &= m353_check(
            "Fault block full compare",
            memcmp(
                raw_buffer,
                m353_expected,
                RAW_BLOCK_SIZE) == 0);
    }

    bool released = m353_release();

    return ok && released;
}

static bool m353_restore(void);

//
// Execute one destructive xs fault test.
//
// Each case starts from the original block
// and restores it before returning.
//
static bool m354_test_write_fault(
    const char *name,
    raw_test_fault_t fault,
    uint32_t page)
{
    vuprintf("\r\n%s\r\n", name);

    //
    // Determine expected operation counts.
    //
    uint32_t programs;
    uint32_t verifies;

    switch (fault) {

    case RAW_TEST_FAULT_ERASE:

        programs = 0u;
        verifies = 0u;
        break;

    case RAW_TEST_FAULT_PROGRAM:

        if (!m353_check(
                "Fault page range",
                page >= 1u && page <= 16u))
            return false;

        programs = page;
        verifies = 0u;
        break;

    case RAW_TEST_FAULT_VERIFY_READ:
    case RAW_TEST_FAULT_VERIFY_CRC:

        programs = 16u;
        verifies = 1u;
        break;

    default:

        return m353_check(
            "Invalid fault type", false);
    }

    //
    // Safety checks before destructive test.
    //
    if (!m353_check(
            "Destructive test safety",
            m353_backup_valid &&
            !m353_restore_required &&
            m353_session_released() &&
            !bm_test_raw_release_failed() &&
            crc32_compute(
                m353_backup,
                RAW_BLOCK_SIZE)
                    == m353_original_crc))
        return false;

    //
    // Verify original physical block.
    //
    memcpy(
        m353_expected,
        m353_backup,
        RAW_BLOCK_SIZE);

    if (!m353_verify_expected())
        return false;

    //
    // Build expected complete WRITE image.
    //
    if (!m353_expect_valid(
            256256u, "fault.dsk"))
        return false;

    //
    // Ensure this is not an identical update.
    //
    if (!m353_check(
            "Metadata update required",
            memcmp(
                m353_expected + M353_META_POS,
                m353_backup + M353_META_POS,
                DISK_METADATA_SIZE) != 0))
        return false;

    //
    // Convert complete WRITE image into
    // expected physical state after fault.
    //
    uint32_t programmed_bytes =
        programs * 256u;

    memset(
        m353_expected + programmed_bytes,
        0xFF,
        RAW_BLOCK_SIZE - programmed_bytes);

    raw_test_stats_t before;
    raw_test_stats_t after;

    raw_test_get_stats(&before);

    if (!m353_check(
            "No pending fault",
            before.fault_pending == 0u))
        return false;

    //
    // Arm one-shot fault.
    //
    bool armed;

    if (fault == RAW_TEST_FAULT_PROGRAM)
        armed = raw_test_arm_program(page);
    else
        armed = raw_test_arm(fault);

    if (!m353_check(
            "Arm WRITE fault",
            armed))
        return false;

    //
    // Mark restoration necessary BEFORE
    // executing the destructive command.
    //
    m353_restore_required = true;
    m353_restore_confirmed = false;
    m353_restore_attempted = false;

    char text[] = "xs b 256256 fault.dsk";

    vuprintf(
        "\r\n] xs b 256256 fault.dsk\r\n");

    bool result =
        bm_test_xs_execute(text);

    raw_test_get_stats(&after);

    //
    // Check command result and ownership.
    //
    bool ok = m353_check(
        "Command rejected",
        !result);

    ok &= m353_check(
        "Fault consumed",
        after.fault_pending == 0u);

    ok &= m353_check(
        "Exactly one fault hit",
        after.fault_hit_count -
            before.fault_hit_count == 1u);

    ok &= m353_check(
        "RAW session released",
        m353_session_released());

    ok &= m353_check(
        "Release failure not latched",
        !bm_test_raw_release_failed());

    //
    // Check RAW operation counts.
    //
    ok &= m353_check(
        "Normal READ count",
        after.read_issue_count -
            before.read_issue_count == 2u);

    ok &= m353_check(
        "Tail READ count",
        after.tail_read_issue_count -
            before.tail_read_issue_count == 0u);

    ok &= m353_check(
        "ERASE entry count",
        after.erase_enter_count -
            before.erase_enter_count == 1u);

    ok &= m353_check(
        "ERASE issue count",
        after.erase_issue_count -
            before.erase_issue_count == 1u);

    ok &= m353_check(
        "PROGRAM issue count",
        after.program_issue_count -
            before.program_issue_count == programs);

    ok &= m353_check(
        "Verify READ count",
        after.verify_read_issue_count -
            before.verify_read_issue_count == verifies);

    //
    // Remove any unexpected pending fault
    // before verification or restoration.
    //
    if (after.fault_pending != 0u) {

        bool disarmed = raw_test_disarm();

        m353_check(
            "Disarm pending fault",
            disarmed);

        if (!disarmed)
            return false;
    }

    //
    // Never access Flash if ownership
    // release cannot be confirmed.
    //
    if (!m353_session_released() ||
        bm_test_raw_release_failed())
        return false;

    //
    // Independent physical verification.
    //
    bool verified =
        m354_verify_fault_block();

    ok &= m353_check(
        "Physical fault state",
        verified);

    //
    // Restore even if verification failed.
    //
    bool restored =
        m353_restore();

    ok &= m353_check(
        "Original block restored",
        restored);

    return ok;
}

//
// Check that no destructive operation
// was issued during the command.
//
static bool m354_no_destructive_operation(
    const raw_test_stats_t *before,
    const raw_test_stats_t *after) {
    bool ok = m353_check(
        "No tail READ",
        after->tail_read_issue_count ==
            before->tail_read_issue_count);

    ok &= m353_check(
        "No ERASE entry",
        after->erase_enter_count ==
            before->erase_enter_count);

    ok &= m353_check(
        "No ERASE issue",
        after->erase_issue_count ==
            before->erase_issue_count);

    ok &= m353_check(
        "No PROGRAM issue",
        after->program_issue_count ==
            before->program_issue_count);

    ok &= m353_check(
        "No Verify READ",
        after->verify_read_issue_count ==
            before->verify_read_issue_count);

    return ok;
}

//
// A: RAW ACQUIRE conflict.
//
static bool m354_test_acquire_conflict(void) {
    vuprintf(
        "\r\nA: RAW ACQUIRE conflict\r\n");

    if (!m353_acquire())
        return false;

    char text[] = "xs b";

    raw_test_stats_t before;
    raw_test_stats_t after;

    raw_test_get_stats(&before);

    vuprintf("] xs b\r\n");

    bool result =
        bm_test_xs_execute(text);

    raw_test_get_stats(&after);

    bool ok = m353_check(
        "Command rejected",
        !result);

    ok &= m353_check(
        "Existing session retained",
        m353_session_safe());

    ok &= m353_check(
        "Release failure not latched",
        !bm_test_raw_release_failed());

    ok &= m353_check(
        "No normal READ",
        after.read_issue_count ==
            before.read_issue_count);

    ok &= m353_check(
        "No fault consumed",
        after.fault_hit_count ==
            before.fault_hit_count);

    ok &= m354_no_destructive_operation(
        &before, &after);

    //
    // Release the original session explicitly.
    //
    if (!m353_session_safe())
        return false;

    bool released = m353_release();

    if (!ok || !released)
        return false;

    return m353_verify_expected();
}

//
// B/C: Metadata READ fault.
//
// The fault must be consumed by the first
// metadata READ. No WRITE is permitted.
//
static bool m354_test_read_fault(
    const char *command) {
    char text[128];

    size_t length = strlen(command);

    if (!m353_check(
            "Command length",
            length < sizeof(text)))
        return false;

    memcpy(text, command, length + 1u);

    if (!m353_check(
            "Initial session released",
            m353_session_released() &&
                !bm_test_raw_release_failed()))
        return false;

    raw_test_stats_t before;
    raw_test_stats_t after;

    raw_test_get_stats(&before);

    if (!m353_check(
            "No pending fault",
            before.fault_pending == 0u))
        return false;

    if (!m353_check(
            "Arm READ fault",
            raw_test_arm(RAW_TEST_FAULT_READ)))
        return false;

    vuprintf("\r\n] %s\r\n", command);

    bool result =
        bm_test_xs_execute(text);

    raw_test_get_stats(&after);

    bool ok = m353_check(
        "Command rejected",
        !result);

    ok &= m353_check(
        "Fault consumed",
        after.fault_pending == 0u);

    ok &= m353_check(
        "Exactly one fault hit",
        after.fault_hit_count -
                before.fault_hit_count ==
            1u);

    ok &= m353_check(
        "Exactly one normal READ",
        after.read_issue_count -
                before.read_issue_count ==
            1u);

    ok &= m353_check(
        "RAW session released",
        m353_session_released());

    ok &= m353_check(
        "Release failure not latched",
        !bm_test_raw_release_failed());

    ok &= m354_no_destructive_operation(
        &before, &after);

    //
    // Never leave a pending fault for
    // the independent verification READ.
    //
    if (after.fault_pending != 0u) {

        m353_check(
            "Disarm pending fault",
            raw_test_disarm());

        return false;
    }

    if (!ok)
        return false;

    return m353_verify_expected();
}

//
// MODE 35 SUBTEST 4 test sequence.
//
// Phase 1: Non-destructive tests.
//
static bool m353_run_tests(void) {
    //
    // Backup original physical block.
    //
    if (!m353_backup_block())
        return false;

    memcpy(
        m353_expected,
        m353_backup,
        RAW_BLOCK_SIZE);

    //
    // A: ACQUIRE conflict.
    //
    if (!m354_test_acquire_conflict())
        return false;

    //
    // B: Display READ fault.
    //
    vuprintf(
        "\r\nB: Display READ fault\r\n");

    if (!m354_test_read_fault("xs b"))
        return false;

    //
    // C: Update READ fault.
    //
    vuprintf(
        "\r\nC: Update READ fault\r\n");

    if (!m354_test_read_fault(
            "xs b 256256 fault.dsk"))
        return false;

    //
    // Non-destructive phase completed.
    //
    if (!m353_check(
            "Restoration not required",
            !m353_restore_required))
        return false;

    //
    // D: ERASE completion fault.
    //
    if (!m354_test_write_fault(
            "D: ERASE completion fault",
            RAW_TEST_FAULT_ERASE,
            0u))
        return false;

    //
    // E-1: PROGRAM page 1 fault.
    //
    if (!m354_test_write_fault(
            "E-1: PROGRAM page 1 fault",
            RAW_TEST_FAULT_PROGRAM,
            1u))
        return false;

    //
    // E-2: PROGRAM page 8 fault.
    //
    if (!m354_test_write_fault(
            "E-2: PROGRAM page 8 fault",
            RAW_TEST_FAULT_PROGRAM,
            8u))
        return false;

    //
    // F: Verify READ fault.
    //
    if (!m354_test_write_fault(
            "F: Verify READ fault",
            RAW_TEST_FAULT_VERIFY_READ,
            0u))
        return false;

    //
    // G: Verify CRC fault.
    //
    if (!m354_test_write_fault(
            "G: Verify CRC fault",
            RAW_TEST_FAULT_VERIFY_CRC,
            0u))
        return false;

    //
    // Final fault injection state.
    //
    raw_test_stats_t stats;

    raw_test_get_stats(&stats);

    bool ok = m353_check(
        "Total fault hits",
        stats.fault_hit_count == 7u);

    ok &= m353_check(
        "No pending fault",
        stats.fault_pending == 0u);

    ok &= m353_check(
        "Final restoration confirmed",
        m353_restore_confirmed &&
        !m353_restore_required);

    return ok;
}

#endif // XS35_SUBTEST == 4

//
// J: Restore original physical block.
//
// Never retry a failed restoration automatically.
//
static bool m353_restore(void) {
    vuprintf("\r\nJ: Restore original block\r\n");

    if (!m353_check(
            "Backup integrity",
            m353_backup_valid &&
                crc32_compute(
                    m353_backup, RAW_BLOCK_SIZE) == m353_original_crc))
        return false;

    if (!m353_check(
            "Restoration permitted",
            !bm_test_raw_release_failed()))
        return false;

    m353_restore_attempted = true;

#if XS35_SUBTEST == 4

    raw_test_stats_t stats;

    raw_test_get_stats(&stats);

    if (!m353_check(
            "No pending fault before restoration",
            stats.fault_pending == 0u))
        return false;

#endif

    //
    // Reuse the existing session only when
    // its ownership is confirmed.
    //
    if (!m353_session_safe()) {

        if (!m353_check(
                "Safe to acquire",
                m353_session_released()))
            return false;

        if (!m353_acquire())
            return false;
    }

    //
    // Restore complete original block.
    //
    if (!m353_write_block(m353_backup))
        return false;

    //
    // Independent physical READ.
    //
    if (!m353_read_block())
        return false;

    m353_restored_crc =
        crc32_compute(
            raw_buffer,
            RAW_BLOCK_SIZE);

    bool ok = m353_check(
        "Restored CRC32",
        m353_restored_crc ==
            m353_original_crc);

    ok &= m353_check(
        "Restored full 4096 bytes",
        memcmp(
            raw_buffer,
            m353_backup,
            RAW_BLOCK_SIZE) == 0);

    ok &= m353_check(
        "Restored metadata",
        memcmp(
            raw_buffer + M353_META_POS,
            m353_backup + M353_META_POS,
            DISK_METADATA_SIZE) == 0);

    if (!ok)
        return false;

    m353_restore_required = false;
    m353_restore_confirmed = true;

    return m353_release();
}

//
// Core1 test entry.
//
static void m353_core1_entry(void) {
    bool ok = m353_run_tests();

    m353_check(
        "Integration sequence",
        ok);

    //
    // Restoration is required even if the
    // integration sequence failed.
    //
    if (m353_restore_required && !m353_restore_attempted) {

        bool restored = m353_restore();

        m353_check(
            "Restoration sequence",
            restored);
    }

    //
    // Cleanup only if restoration is not pending.
    // Do not retry a latched RELEASE failure.
    //
    if (!m353_restore_required &&
        !bm_test_raw_release_failed() &&
        m353_session_safe()) {

        m353_release();
    }

    m353_check(
        "Final Core1 session state",
        m353_session_released());

    m353_check(
        "Final RELEASE latch",
        !bm_test_raw_release_failed());

    vuprintf(
        "\r\nCore1 tests completed.\r\n");

    //
    // Wait until the last character has
    // been accepted by the CDC path.
    //
    while (!(vuart_read_status() & USART_TXRDY))
        tight_loop_contents();

    atomic_store_explicit(
        &m353_done,
        true,
        memory_order_release);

    for (;;)
        tight_loop_contents();
}

//
// Core0 service polling.
//
static void m353_poll(void) {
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
// Memory retention sentinel.
//
static uint8_t m353_memory_pattern(
    uint32_t address) {
    return (uint8_t)(address ^
                     (address >> 8) ^
                     0x96u);
}

static void m353_prepare_memory(void) {
    for (uint32_t i = 0u; i < 65536u; ++i)
        mem[i] = m353_memory_pattern(i);
}

static bool m353_memory_retained(void) {
    for (uint32_t i = 0u; i < 65536u; ++i) {

        if (mem[i] != m353_memory_pattern(i))
            return false;
    }

    return true;
}

//
// Core0 check after Core1 completion.
//
static void m353_final_check(
    const char *name,
    bool pass) {
    ++m353_checks;

    if (!pass)
        ++m353_errors;

    printf(
        "   %s: %s\r\n",
        name,
        pass ? "PASS" : "FAIL");
}

//
// MODE 35 SUBTEST 3 entry.
//
int z80_test_main(void) {
    //
    // Keep Z80 in RESET.
    //
    z80_gpio_init();

    stdio_init_all();
    cdc_wait_connected();

    printf(
        "------ rp2350b start ---------------\r\n"
        "\r\n"
#if XS35_SUBTEST == 3
        "CP/M Step 35-4-3: xs Flash integration\r\n"
#else
        "CP/M Step 35-6-2: xs fault injection\r\n"
#endif
        "Test mode: 35\r\n"
        "Subtest: %u\r\n", (unsigned)XS35_SUBTEST);
    printf(
        "Destructive test: Drive B only\r\n"
        "Test address: %08lX\r\n",
        (unsigned long)M353_ADDRESS);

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
        "Floppy service initialization: %s\r\n",
        flp_ok ? "PASS" : "FAIL");

    bool geometry_ok =
        flp_ok &&
        sector_size[0] == 128u &&
        sector_size[1] == 128u &&
        drive_size[0] == 2047u &&
        drive_size[1] == 2047u;

    printf(
        "Floppy geometry: %s\r\n",
        geometry_ok ? "PASS" : "FAIL");

    bool raw_ok =
        geometry_ok && raw_service_init();

    printf(
        "RAW service initialization: %s\r\n",
        raw_ok ? "PASS" : "FAIL");

    if (!raw_ok || !m353_all_idle()) {

        printf("Initialization: FAIL\r\n");

        for (;;) {
            tud_task();
            tight_loop_contents();
        }
    }

    m353_checks = 0u;
    m353_errors = 0u;

    m353_backup_valid = false;
    m353_restore_required = false;
    m353_restore_confirmed = false;
    m353_restore_attempted = false;

    m353_original_crc = 0u;
    m353_restored_crc = 0u;

    m353_prepare_memory();

    atomic_store_explicit(
        &m353_done,
        false,
        memory_order_relaxed);

    printf("Launching Core1 xs tests...\r\n");

    uint32_t start = time_us_32();

    multicore_launch_core1(
        m353_core1_entry);

    bool timeout = false;

    while (!atomic_load_explicit(
        &m353_done,
        memory_order_acquire)) {

        m353_poll();

        if (!timeout &&
            (uint32_t)(time_us_32() - start) >= M353_TIMEOUT_US) {

            timeout = true;
        }
    }

    uint32_t elapsed =
        time_us_32() - start;

    //
    // Core1 no longer modifies test results.
    //
    printf(
        "\r\nK: Final verification\r\n");

    m353_final_check(
        "Overall timeout",
        !timeout);

    m353_final_check(
        "Backup valid",
        m353_backup_valid);

    m353_final_check(
        "Backup CRC32 retained",
        crc32_compute(
            m353_backup,
            RAW_BLOCK_SIZE) == m353_original_crc);

    m353_final_check(
        "Restoration confirmed",
        m353_restore_confirmed);

    m353_final_check(
        "Restoration not pending",
        !m353_restore_required);

    m353_final_check(
        "Original / restored CRC32",
        m353_original_crc ==
            m353_restored_crc);

    m353_final_check(
        "64 KiB memory retained",
        m353_memory_retained());

    m353_final_check(
        "All services idle",
        m353_all_idle());

    printf(
        "\r\n"
        "Original CRC32=%08lX\r\n"
        "Restored CRC32=%08lX\r\n"
        "Backup valid=%u\r\n"
        "Restore required=%u\r\n"
        "Restore confirmed=%u\r\n"
        "Checks=%lu\r\n"
        "Errors=%lu\r\n"
        "Elapsed=%lu us\r\n"
        "MODE 35 SUBTEST %u: %s\r\n",
        (unsigned long)m353_original_crc,
        (unsigned long)m353_restored_crc,
        (unsigned)m353_backup_valid,
        (unsigned)m353_restore_required,
        (unsigned)m353_restore_confirmed,
        (unsigned long)m353_checks,
        (unsigned long)m353_errors,
        (unsigned long)elapsed,
        XS35_SUBTEST,
        m353_errors == 0u
            ? "ALL PASS"
            : "FAIL");

    if (m353_restore_required ||
        !m353_all_idle()) {

        printf(
            "\r\nWARNING: Recovery required.\r\n"
            "Backup retained in SRAM.\r\n"
            "Do not reset or power off.\r\n");
    }

    for (;;)
        m353_poll();
}

#undef M353_DRIVE
#undef M353_OFFSET
#undef M353_ADDRESS
#undef M353_META_POS
#undef M353_TIMEOUT_US

#endif // MODE 35 SUBTEST 3
#if Z80_TEST_8_3_MODE == 35 && XS35_SUBTEST == 5

//
// MODE 35 SUBTEST 5:
//
// RAW RELEASE failure interlock.
//
// Non-destructive test.
// Z80 remains in RESET.
// RAW session intentionally remains active.
//

#define M355_DRIVE       1u
#define M355_OFFSET      0x0003F000u
#define M355_ADDRESS     0x003FF000u
#define M355_TIMEOUT_US  30000000u

_Static_assert(NUM_DRIVE == 2u,
               "Invalid drive count");

_Static_assert(FLASH_SIZE == 0x00400000u,
               "Invalid Flash capacity");

_Static_assert(DRIVE_B_SIZE == 0x00040000u,
               "Invalid Drive B capacity");

_Static_assert(RAW_BLOCK_SIZE == 4096u,
               "Invalid RAW block size");

_Static_assert(M355_OFFSET ==
                   DRIVE_B_SIZE - RAW_BLOCK_SIZE,
               "Invalid test offset");

_Static_assert(M355_ADDRESS ==
                   FLASH_SIZE - RAW_BLOCK_SIZE,
               "Invalid test address");

static _Alignas(4) uint8_t
    m355_backup[RAW_BLOCK_SIZE];

static uint32_t m355_original_crc;

static bool m355_backup_valid;

static uint32_t m355_checks;
static uint32_t m355_errors;

static atomic_bool m355_done;

//
// Core1 check and report.
//
static bool m355_check(
    const char *name,
    bool pass)
{
    ++m355_checks;

    if (!pass)
        ++m355_errors;

    vuprintf(
        "   %s: %s\r\n",
        name,
        pass ? "PASS" : "FAIL");

    return pass;
}

//
// RAW handshake idle.
//
static bool m355_flags_idle(void)
{
    return
        raw_flag_load(&raw_shared.trigger) == 0u &&
        raw_flag_load(&raw_shared.ack) == 0u &&
        raw_flag_load(&raw_shared.result) == 0u;
}

//
// Core1 session released.
//
static bool m355_session_released(void)
{
    return
        !raw_session_matches(0u) &&
        !raw_session_matches(M355_DRIVE) &&
        flash_owner_get() == FLASH_OWNER_NONE &&
        m355_flags_idle();
}

//
// Core1 session retained.
//
static bool m355_session_retained(void)
{
    return
        !raw_session_matches(0u) &&
        raw_session_matches(M355_DRIVE) &&
        flash_owner_get() == FLASH_OWNER_RAW &&
        m355_flags_idle();
}

//
// Check absence of destructive operations.
//
static bool m355_no_write(
    const raw_test_stats_t *stats)
{
    return
        stats->tail_read_issue_count == 0u &&
        stats->erase_enter_count == 0u &&
        stats->erase_issue_count == 0u &&
        stats->program_issue_count == 0u &&
        stats->verify_read_issue_count == 0u;
}

//
// A: Backup original physical block.
//
static bool m355_backup_block(void)
{
    vuprintf(
        "\r\nA: Backup original block\r\n");

    if (!m355_check(
            "Initial session released",
            m355_session_released()))
        return false;

    if (!m355_check(
            "Initial RELEASE latch clear",
            !bm_test_raw_release_failed()))
        return false;

    if (!m355_check(
            "RAW ACQUIRE",
            raw_acquire(M355_DRIVE) == RAW_ERR_OK))
        return false;

    if (!m355_check(
            "Drive B session",
            m355_session_retained()))
        return false;

    if (!m355_check(
            "Physical READ",
            raw_read(
                M355_OFFSET,
                RAW_BLOCK_SIZE) == RAW_ERR_OK))
        return false;

    memcpy(
        m355_backup,
        raw_buffer,
        RAW_BLOCK_SIZE);

    m355_original_crc =
        crc32_compute(
            m355_backup,
            RAW_BLOCK_SIZE);

    //
    // Independent second READ.
    //
    memset(
        raw_buffer,
        0x5A,
        RAW_BLOCK_SIZE);

    if (!m355_check(
            "Second physical READ",
            raw_read(
                M355_OFFSET,
                RAW_BLOCK_SIZE) == RAW_ERR_OK))
        return false;

    bool ok = m355_check(
        "Backup full block compare",
        memcmp(
            raw_buffer,
            m355_backup,
            RAW_BLOCK_SIZE) == 0);

    ok &= m355_check(
        "Backup CRC32",
        crc32_compute(
            raw_buffer,
            RAW_BLOCK_SIZE) == m355_original_crc);

    m355_backup_valid = ok;

    vuprintf(
        "   Original CRC32=%08lX\r\n",
        (unsigned long)m355_original_crc);

    bool released = m355_check(
        "RAW RELEASE",
        raw_release() == RAW_ERR_OK);

    ok &= released;

    ok &= m355_check(
        "RAW session released",
        m355_session_released());

    return ok;
}

//
// B/C: RELEASE fault and latch.
//
static bool m355_test_release_fault(void)
{
    vuprintf(
        "\r\nB/C: RELEASE fault and latch\r\n");

    raw_test_stats_t before;
    raw_test_stats_t after;

    raw_test_get_stats(&before);

    if (!m355_check(
            "Initial session released",
            m355_session_released()))
        return false;

    if (!m355_check(
            "Initial RELEASE latch clear",
            !bm_test_raw_release_failed()))
        return false;

    if (!m355_check(
            "No pending fault",
            before.fault_pending == 0u))
        return false;

    if (!m355_check(
            "Arm RELEASE fault",
            raw_test_arm(
                RAW_TEST_FAULT_RELEASE)))
        return false;

    //
    // Execute display-only command.
    //
    char text[] = "xs b";

    vuprintf("\r\n] xs b\r\n");

    bool result =
        bm_test_xs_execute(text);

    raw_test_get_stats(&after);

    bool ok = m355_check(
        "Command rejected",
        !result);

    ok &= m355_check(
        "Fault consumed",
        after.fault_pending == 0u);

    ok &= m355_check(
        "Exactly one fault hit",
        after.fault_hit_count -
            before.fault_hit_count == 1u);

    ok &= m355_check(
        "Exactly one normal READ",
        after.read_issue_count -
            before.read_issue_count == 1u);

    ok &= m355_check(
        "RELEASE error latched",
        bm_test_raw_release_failed());

    ok &= m355_check(
        "RAW session retained",
        m355_session_retained());

    ok &= m355_check(
        "RAW handshake idle",
        m355_flags_idle());

    ok &= m355_check(
        "No destructive operation",
        m355_no_write(&after));

    return ok;
}

//
// D: Reject xs command after RELEASE failure.
//
static bool m355_test_blocked_command(
    const char *command)
{
    char text[128];

    size_t length = strlen(command);

    if (!m355_check(
            "Command length",
            length < sizeof(text)))
        return false;

    memcpy(
        text,
        command,
        length + 1u);

    if (!m355_check(
            "RELEASE latch already set",
            bm_test_raw_release_failed()))
        return false;

    if (!m355_check(
            "Initial session retained",
            m355_session_retained()))
        return false;

    raw_test_stats_t before;
    raw_test_stats_t after;

    raw_test_get_stats(&before);

    //
    // Preserve shared RAW request fields.
    //
    uint32_t saved_command = raw_shared.command;
    uint32_t saved_drive   = raw_shared.drive;
    uint32_t saved_offset  = raw_shared.offset;
    uint32_t saved_length  = raw_shared.length;
    uint32_t saved_error   = raw_shared.error;
    uint32_t saved_detail  = raw_shared.detail;

    vuprintf("\r\n] %s\r\n", command);

    bool result =
        bm_test_xs_execute(text);

    raw_test_get_stats(&after);

    bool ok = m355_check(
        "Command rejected",
        !result);

    ok &= m355_check(
        "RELEASE latch retained",
        bm_test_raw_release_failed());

    ok &= m355_check(
        "RAW session retained",
        m355_session_retained());

    ok &= m355_check(
        "No normal READ",
        after.read_issue_count ==
            before.read_issue_count);

    ok &= m355_check(
        "No destructive operation",
        m355_no_write(&after));

    ok &= m355_check(
        "Fault hit count unchanged",
        after.fault_hit_count ==
            before.fault_hit_count);

    ok &= m355_check(
        "No pending fault",
        after.fault_pending == 0u);

    ok &= m355_check(
        "RAW request fields retained",
        raw_shared.command == saved_command &&
        raw_shared.drive   == saved_drive &&
        raw_shared.offset  == saved_offset &&
        raw_shared.length  == saved_length);

    ok &= m355_check(
        "RAW result fields retained",
        raw_shared.error  == saved_error &&
        raw_shared.detail == saved_detail);

    return ok;
}

//
// Core1 test sequence.
//
static bool m355_run_tests(void)
{
    if (!m355_backup_block())
        return false;

    if (!m355_test_release_fault())
        return false;

    vuprintf(
        "\r\nD: Commands blocked by latch\r\n");

    static const char *const commands[] = {
        "xs a",
        "xs b",
        "xs a 256256 fault.dsk",
        "xs b 256256 fault.dsk",
        "xs b *"
    };

    for (size_t i = 0u;
         i < sizeof(commands) / sizeof(commands[0]);
         ++i) {

        if (!m355_test_blocked_command(
                commands[i]))
            return false;
    }

    //
    // E: Final Core1 state.
    //
    vuprintf(
        "\r\nE: Final Core1 state\r\n");

    raw_test_stats_t stats;

    raw_test_get_stats(&stats);

    bool ok = m355_check(
        "RELEASE latch retained",
        bm_test_raw_release_failed());

    ok &= m355_check(
        "RAW session retained",
        m355_session_retained());

    ok &= m355_check(
        "Total fault hits",
        stats.fault_hit_count == 1u);

    ok &= m355_check(
        "No pending fault",
        stats.fault_pending == 0u);

    ok &= m355_check(
        "Total normal READ count",
        stats.read_issue_count == 3u);

    ok &= m355_check(
        "No destructive operation",
        m355_no_write(&stats));

    return ok;
}

//
// Core1 entry.
//
// Never retry RELEASE.
// Never force ownership release.
//
static void m355_core1_entry(void)
{
    bool ok = m355_run_tests();

    m355_check(
        "Integration sequence",
        ok);

    vuprintf(
        "\r\nCore1 tests completed.\r\n");

    while (!(vuart_read_status() & USART_TXRDY))
        tight_loop_contents();

    atomic_store_explicit(
        &m355_done,
        true,
        memory_order_release);

    for (;;)
        tight_loop_contents();
}

//
// Core0 service polling.
//
static void m355_poll(void)
{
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
// Memory retention sentinel.
//
static uint8_t m355_memory_pattern(
    uint32_t address)
{
    return (uint8_t)(
        address ^
        (address >> 8) ^
        0x96u);
}

static void m355_prepare_memory(void)
{
    for (uint32_t i = 0u; i < 65536u; ++i)
        mem[i] = m355_memory_pattern(i);
}

static bool m355_memory_retained(void)
{
    for (uint32_t i = 0u; i < 65536u; ++i) {

        if (mem[i] != m355_memory_pattern(i))
            return false;
    }

    return true;
}

//
// Core0 final check.
//
static void m355_final_check(
    const char *name,
    bool pass)
{
    ++m355_checks;

    if (!pass)
        ++m355_errors;

    printf(
        "   %s: %s\r\n",
        name,
        pass ? "PASS" : "FAIL");
}

//
// MODE 35 SUBTEST 5 entry.
//
int z80_test_main(void)
{
    //
    // Keep Z80 in RESET.
    //
    z80_gpio_init();

    stdio_init_all();
    cdc_wait_connected();

    printf(
        "------ rp2350b start ---------------\r\n"
        "\r\n"
        "CP/M Step 35-6-3: RAW RELEASE interlock\r\n"
        "Test mode: 35\r\n"
        "Subtest: 5\r\n"
        "Non-destructive test\r\n"
        "Test address: %08lX\r\n",
        (unsigned long)M355_ADDRESS);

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
        "Floppy service initialization: %s\r\n",
        flp_ok ? "PASS" : "FAIL");

    bool geometry_ok =
        flp_ok &&
        sector_size[0] == 128u &&
        sector_size[1] == 128u &&
        drive_size[0] == 2047u &&
        drive_size[1] == 2047u;

    printf(
        "Floppy geometry: %s\r\n",
        geometry_ok ? "PASS" : "FAIL");

    bool raw_ok =
        geometry_ok && raw_service_init();

    printf(
        "RAW service initialization: %s\r\n",
        raw_ok ? "PASS" : "FAIL");

    bool initial_idle =
        raw_ok &&
        raw_service_is_idle() &&
        !raw_service_has_session() &&
        flash_owner_get() == FLASH_OWNER_NONE &&
        pt_issue_ready() &&
        pt_floppy_issue_ready() &&
        flp_service_is_idle() &&
        m355_flags_idle();

    printf(
        "Initial service idle: %s\r\n",
        initial_idle ? "PASS" : "FAIL");

    if (!initial_idle) {

        for (;;) {
            tud_task();
            tight_loop_contents();
        }
    }

    m355_checks = 0u;
    m355_errors = 0u;
    m355_backup_valid = false;
    m355_original_crc = 0u;

    m355_prepare_memory();

    atomic_store_explicit(
        &m355_done,
        false,
        memory_order_relaxed);

    printf(
        "Launching Core1 RELEASE tests...\r\n");

    uint32_t start = time_us_32();

    multicore_launch_core1(
        m355_core1_entry);

    bool timeout = false;

    while (!atomic_load_explicit(
        &m355_done,
        memory_order_acquire)) {

        m355_poll();

        if (!timeout &&
            (uint32_t)(time_us_32() - start)
                >= M355_TIMEOUT_US) {

            timeout = true;
        }
    }

    uint32_t elapsed =
        time_us_32() - start;

    //
    // F: Final Core0 verification.
    //
    printf(
        "\r\nF: Final verification\r\n");

    m355_final_check(
        "Overall timeout",
        !timeout);

    m355_final_check(
        "Backup valid",
        m355_backup_valid);

    m355_final_check(
        "Backup CRC32 retained",
        crc32_compute(
            m355_backup,
            RAW_BLOCK_SIZE) == m355_original_crc);

    m355_final_check(
        "64 KiB memory retained",
        m355_memory_retained());

    m355_final_check(
        "RAW service idle",
        raw_service_is_idle());

    m355_final_check(
        "Core0 RAW session retained",
        raw_service_has_session());

    m355_final_check(
        "Flash owner RAW",
        flash_owner_get() == FLASH_OWNER_RAW);

    m355_final_check(
        "RAW handshake idle",
        m355_flags_idle());

    m355_final_check(
        "Lower Flash idle",
        pt_issue_ready());

    m355_final_check(
        "Lower floppy idle",
        pt_floppy_issue_ready());

    m355_final_check(
        "Floppy service idle",
        flp_service_is_idle());

    printf(
        "\r\n"
        "Original CRC32=%08lX\r\n"
        "Checks=%lu\r\n"
        "Errors=%lu\r\n"
        "Elapsed=%lu us\r\n"
        "MODE 35 SUBTEST 5: %s\r\n",
        (unsigned long)m355_original_crc,
        (unsigned long)m355_checks,
        (unsigned long)m355_errors,
        (unsigned long)elapsed,
        m355_errors == 0u
            ? "ALL PASS"
            : "FAIL");

    printf(
        "\r\n"
        "RAW session intentionally retained.\r\n"
        "No automatic RELEASE retry.\r\n"
        "Reset RP2350 before further operation.\r\n");

    for (;;)
        m355_poll();
}

#undef M355_DRIVE
#undef M355_OFFSET
#undef M355_ADDRESS
#undef M355_TIMEOUT_US

#endif // MODE 35 SUBTEST 5
#if Z80_TEST_8_3_MODE == 35 && XS35_SUBTEST == 6

//
// MODE 35 SUBTEST 6:
//
// Interactive Boot Monitor RELEASE interlock.
//
// Core0: CDC / QMI / FLOPPY / RAW services.
// Core1: Boot Monitor.
//
// Non-destructive test.
// Z80 remains in RESET.
//

#define M356_DRIVE   1u
#define M356_OFFSET  0x0003F000u

_Static_assert(NUM_DRIVE == 2u,
               "Invalid drive count");

_Static_assert(DRIVE_B_SIZE == 0x00040000u,
               "Invalid Drive B capacity");

_Static_assert(RAW_BLOCK_SIZE == 4096u,
               "Invalid RAW block size");

_Static_assert(M356_OFFSET ==
                   DRIVE_B_SIZE - RAW_BLOCK_SIZE,
               "Invalid test offset");

//
// Verify the original physical block
// before arming RELEASE fault.
//
static bool m356_check_original(void)
{
    if (raw_acquire(M356_DRIVE) != RAW_ERR_OK) {

        vuprintf(
            "Initial RAW ACQUIRE: FAIL\r\n");

        return false;
    }

    uint32_t error =
        raw_read(
            M356_OFFSET,
            RAW_BLOCK_SIZE);

    uint32_t crc = 0u;

    if (error == RAW_ERR_OK) {

        crc = crc32_compute(
            raw_buffer,
            RAW_BLOCK_SIZE);
    }

    //
    // Release once, even if READ failed.
    //
    uint32_t release_error =
        raw_release();

    if (release_error != RAW_ERR_OK) {

        vuprintf(
            "Initial RAW RELEASE: FAIL\r\n");

        return false;
    }

    if (error != RAW_ERR_OK) {

        vuprintf(
            "Initial physical READ: FAIL\r\n");

        return false;
    }

    vuprintf(
        "Original CRC32=%08lX\r\n",
        (unsigned long)crc);

    return true;
}

//
// Core1 entry.
//
static void m356_core1_entry(void)
{
    if (!m356_check_original()) {

        vuprintf(
            "Original block check: FAIL\r\n");

        for (;;)
            tight_loop_contents();
    }

    if (bm_test_raw_release_failed() ||
        raw_session_matches(0u) ||
        raw_session_matches(1u) ||
        flash_owner_get() != FLASH_OWNER_NONE) {

        vuprintf(
            "Initial session state: FAIL\r\n");

        for (;;)
            tight_loop_contents();
    }

    vuprintf(
        "Initial session state: PASS\r\n");

//
// Select fault injection sequence.
//
#if M356_DOUBLE_FAULT == 1

    const raw_test_fault_t fault =
        RAW_TEST_FAULT_READ_RELEASE;

    vuprintf(
        "Fault sequence: READ + RELEASE\r\n");

#else

    const raw_test_fault_t fault =
        RAW_TEST_FAULT_RELEASE;

    vuprintf(
        "Fault sequence: RELEASE only\r\n");

#endif

    if (!raw_test_arm(fault)) {

        vuprintf(
            "Arm fault: FAIL\r\n");

        for (;;)
            tight_loop_contents();
    }

    vuprintf(
        "Arm fault: PASS\r\n"
        "Enter xs b as the first command.\r\n");

    //
    // Run the actual production Boot Monitor.
    //
    boot_monitor_run();

    //
    // Returning from Boot Monitor is unexpected.
    // Never start Z80 in this test.
    //
    vuprintf(
        "\r\nFAIL: Boot Monitor returned.\r\n"
        "Z80 startup inhibited by test.\r\n");

    for (;;)
        tight_loop_contents();
}

//
// Core0 service polling.
//
static void m356_poll(void)
{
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
// MODE 35 SUBTEST 6 entry.
//
int z80_test_main(void)
{
    //
    // Keep Z80 in RESET.
    //
    z80_gpio_init();

    stdio_init_all();
    cdc_wait_connected();

    printf(
        "------ rp2350b start ---------------\r\n"
        "\r\n"
        "CP/M Step 35-6-3: Boot Monitor interlock\r\n"
        "Test mode: 35\r\n"
        "Subtest: 6\r\n"
        "Non-destructive interactive test\r\n");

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

    bool flp_ok =
        flp_service_init();

    printf(
        "Floppy service initialization: %s\r\n",
        flp_ok ? "PASS" : "FAIL");

    bool geometry_ok =
        flp_ok &&
        sector_size[0] == 128u &&
        sector_size[1] == 128u &&
        drive_size[0] == 2047u &&
        drive_size[1] == 2047u;

    printf(
        "Floppy geometry: %s\r\n",
        geometry_ok ? "PASS" : "FAIL");

    bool raw_ok =
        geometry_ok &&
        raw_service_init();

    printf(
        "RAW service initialization: %s\r\n",
        raw_ok ? "PASS" : "FAIL");

    bool initial_idle =
        raw_ok &&
        raw_service_is_idle() &&
        !raw_service_has_session() &&
        flash_owner_get() == FLASH_OWNER_NONE &&
        pt_issue_ready() &&
        pt_floppy_issue_ready() &&
        flp_service_is_idle() &&
        raw_flag_load(&raw_shared.trigger) == 0u &&
        raw_flag_load(&raw_shared.ack) == 0u &&
        raw_flag_load(&raw_shared.result) == 0u;

    printf(
        "Initial service idle: %s\r\n",
        initial_idle ? "PASS" : "FAIL");

    if (!initial_idle) {

        for (;;) {
            tud_task();
            tight_loop_contents();
        }
    }

    printf(
        "Launching Core1 Boot Monitor...\r\n");

    multicore_launch_core1(
        m356_core1_entry);

    for (;;)
        m356_poll();
}

#undef M356_DRIVE
#undef M356_OFFSET

#endif // MODE 35 SUBTEST 6
#if Z80_TEST_8_3_MODE == 36

//
// MODE 36:
// XMODEM packet unit test.
//
// Core0 only.
// No Flash access.
// No Core1 launch.
//

static uint32_t m36_checks;
static uint32_t m36_errors;

static void m36_check(
    const char *name,
    bool condition)
{
    ++m36_checks;

    if (!condition)
        ++m36_errors;

    printf(
        "   %s: %s\r\n",
        name,
        condition ? "PASS" : "FAIL");
}

//
// A: Packet constants and payload size.
//
static void m36_test_constants(void)
{
    printf("\r\nA: Packet constants\r\n");

    m36_check(
        "SOH packet size",
        XMODEM_SOH_PACKET_SIZE == 133u);

    m36_check(
        "STX packet size",
        XMODEM_STX_PACKET_SIZE == 1029u);

    m36_check(
        "Maximum packet size",
        XMODEM_MAX_PACKET_SIZE == 1029u);

    m36_check(
        "Packet overhead",
        XMODEM_PACKET_OVERHEAD == 5u);

    m36_check(
        "First packet number",
        XMODEM_FIRST_PACKET_NO == 1u);

    printf("\r\nB: Payload size\r\n");

    m36_check(
        "SOH payload size",
        xmodem_packet_data_length(
            XMODEM_SOH) == 128u);

    m36_check(
        "STX payload size",
        xmodem_packet_data_length(
            XMODEM_STX) == 1024u);

    m36_check(
        "EOT rejected",
        xmodem_packet_data_length(
            XMODEM_EOT) == 0u);

    m36_check(
        "ACK rejected",
        xmodem_packet_data_length(
            XMODEM_ACK) == 0u);

    m36_check(
        "NAK rejected",
        xmodem_packet_data_length(
            XMODEM_NAK) == 0u);

    m36_check(
        "CAN rejected",
        xmodem_packet_data_length(
            XMODEM_CAN) == 0u);

    m36_check(
        "CRC request rejected",
        xmodem_packet_data_length(
            XMODEM_C) == 0u);

    m36_check(
        "00 rejected",
        xmodem_packet_data_length(
            0x00u) == 0u);

    m36_check(
        "FF rejected",
        xmodem_packet_data_length(
            0xFFu) == 0u);
}

//
// Packet build test buffers.
//
static uint8_t m36_data[XMODEM_STX_DATA_SIZE];
static uint8_t m36_packet[XMODEM_MAX_PACKET_SIZE + 2u];
static uint8_t m36_expected[XMODEM_MAX_PACKET_SIZE];

//
// Test one packet build.
//
static void m36_test_build(
    const char *name,
    size_t data_length,
    uint8_t packet_no,
    uint8_t expected_type,
    uint8_t expected_no_inv,
    uint16_t expected_crc)
{
    printf("\r\n%s\r\n", name);

    //
    // Prepare source data.
    //
    for (size_t i = 0u; i < sizeof(m36_data); ++i)
        m36_data[i] = (uint8_t)i;

    //
    // Initialize destination and guard bytes.
    //
    memset(m36_packet, 0xA5, sizeof(m36_packet));

    uint8_t *packet = &m36_packet[1];

    size_t expected_length =
        data_length + 5u;

    size_t packet_length = 0u;

    //
    // Prepare independent expected packet.
    //
    m36_expected[0] = expected_type;
    m36_expected[1] = packet_no;
    m36_expected[2] = expected_no_inv;

    for (size_t i = 0u; i < data_length; ++i)
        m36_expected[3u + i] = (uint8_t)i;

    m36_expected[expected_length - 2u] =
        (uint8_t)(expected_crc >> 8);

    m36_expected[expected_length - 1u] =
        (uint8_t)expected_crc;

    //
    // Build packet with exact capacity.
    //
    xmodem_packet_result_t result =
        xmodem_packet_build(
            packet,
            expected_length,
            packet_no,
            m36_data,
            data_length,
            &packet_length);

    m36_check(
        "Build result",
        result == XMODEM_PACKET_OK);

    m36_check(
        "Packet length",
        packet_length == expected_length);

    m36_check(
        "Packet type",
        packet[0] == expected_type);

    m36_check(
        "Packet number",
        packet[1] == packet_no);

    m36_check(
        "Packet number complement",
        packet[2] == expected_no_inv);

    m36_check(
        "Payload",
        memcmp(
            &packet[3],
            &m36_expected[3],
            data_length) == 0);

    m36_check(
        "CRC high byte",
        packet[expected_length - 2u] ==
            (uint8_t)(expected_crc >> 8));

    m36_check(
        "CRC low byte",
        packet[expected_length - 1u] ==
            (uint8_t)expected_crc);

    m36_check(
        "Complete packet",
        memcmp(
            packet,
            m36_expected,
            expected_length) == 0);

    //
    // Verify source data retention.
    //
    bool source_ok = true;

    for (size_t i = 0u; i < sizeof(m36_data); ++i) {

        if (m36_data[i] != (uint8_t)i) {
            source_ok = false;
            break;
        }
    }

    m36_check(
        "Source data retained",
        source_ok);

    //
    // Verify destination boundaries.
    //
    m36_check(
        "Leading guard",
        m36_packet[0] == 0xA5u);

    bool trailing_ok = true;

    for (size_t i = expected_length + 1u;
         i < sizeof(m36_packet);
         ++i) {

        if (m36_packet[i] != 0xA5u) {
            trailing_ok = false;
            break;
        }
    }

    m36_check(
        "Trailing guard / unused area",
        trailing_ok);

    printf(
        "   Length: %lu bytes\r\n"
        "   CRC16: %02X%02X\r\n",
        (unsigned long)packet_length,
        (unsigned)packet[expected_length - 2u],
        (unsigned)packet[expected_length - 1u]);
}

//
// C / D: SOH and STX packet build.
//
static void m36_test_build_packets(void)
{
    m36_test_build(
        "C: SOH packet build",
        128u,
        0x01u,
        0x01u,
        0xFEu,
        0xE80Au);

    m36_test_build(
        "D: STX packet build",
        1024u,
        0xA5u,
        0x02u,
        0x5Au,
        0xC2E0u);
}

//
// Test one valid received packet.
//
static void m36_test_validate(
    const char *name,
    size_t data_length,
    uint8_t packet_type,
    uint8_t packet_no,
    uint8_t packet_no_inv,
    uint16_t expected_crc)
{
    printf("\r\n%s\r\n", name);

    size_t packet_length =
        data_length + 5u;

    //
    // Prepare an independent received packet.
    // Do not use xmodem_packet_build().
    //
    m36_expected[0] = packet_type;
    m36_expected[1] = packet_no;
    m36_expected[2] = packet_no_inv;

    for (size_t i = 0u; i < data_length; ++i)
        m36_expected[3u + i] = (uint8_t)i;

    m36_expected[packet_length - 2u] =
        (uint8_t)(expected_crc >> 8);

    m36_expected[packet_length - 1u] =
        (uint8_t)expected_crc;

    //
    // Prepare receive buffer and guards.
    //
    memset(m36_packet, 0xA5, sizeof(m36_packet));

    uint8_t *packet = &m36_packet[1];

    memcpy(
        packet,
        m36_expected,
        packet_length);

    //
    // Initialize output information.
    //
    xmodem_packet_info_t info = {
        .packet_no = 0xCCu,
        .data = NULL,
        .data_length = 0u
    };

    //
    // Validate received packet.
    //
    xmodem_packet_result_t result =
        xmodem_packet_validate(
            packet,
            packet_length,
            &info);

    m36_check(
        "Validate result",
        result == XMODEM_PACKET_OK);

    m36_check(
        "Packet number",
        info.packet_no == packet_no);

    m36_check(
        "Payload length",
        info.data_length == data_length);

    m36_check(
        "Payload pointer",
        info.data == &packet[3]);

    //
    // Check payload only when the returned
    // pointer and length are valid.
    //
    bool payload_ok =
        result == XMODEM_PACKET_OK &&
        info.data == &packet[3] &&
        info.data_length == data_length &&
        memcmp(
            info.data,
            &m36_expected[3],
            data_length) == 0;

    m36_check(
        "Payload contents",
        payload_ok);

    //
    // Verify complete packet retention.
    //
    m36_check(
        "Received packet retained",
        memcmp(
            packet,
            m36_expected,
            packet_length) == 0);

    //
    // Verify guard bytes and unused area.
    //
    m36_check(
        "Leading guard",
        m36_packet[0] == 0xA5u);

    bool trailing_ok = true;

    for (size_t i = packet_length + 1u;
         i < sizeof(m36_packet);
         ++i) {

        if (m36_packet[i] != 0xA5u) {
            trailing_ok = false;
            break;
        }
    }

    m36_check(
        "Trailing guard / unused area",
        trailing_ok);

    printf(
        "   Packet number: %02X\r\n"
        "   Payload length: %lu bytes\r\n",
        (unsigned)info.packet_no,
        (unsigned long)info.data_length);
}

//
// E / F: SOH and STX packet validation.
//
static void m36_test_validate_packets(void)
{
    m36_test_validate(
        "E: SOH packet validation",
        128u,
        0x01u,
        0x01u,
        0xFEu,
        0xE80Au);

    m36_test_validate(
        "F: STX packet validation",
        1024u,
        0x02u,
        0xA5u,
        0x5Au,
        0xC2E0u);
}

//
// G: Packet number arithmetic.
//
static void m36_test_packet_numbers(void)
{
    printf("\r\nG: Packet number arithmetic\r\n");

    uint32_t next_errors = 0u;
    uint32_t prev_errors = 0u;
    uint32_t next_prev_errors = 0u;
    uint32_t prev_next_errors = 0u;

    for (unsigned i = 0u; i < 256u; ++i) {

        uint8_t no = (uint8_t)i;

        //
        // Independent expected values.
        //
        uint8_t expected_next =
            i == 255u ? 0u : (uint8_t)(i + 1u);

        uint8_t expected_prev =
            i == 0u ? 255u : (uint8_t)(i - 1u);

        uint8_t next =
            xmodem_packet_next_no(no);

        uint8_t prev =
            xmodem_packet_prev_no(no);

        if (next != expected_next)
            ++next_errors;

        if (prev != expected_prev)
            ++prev_errors;

        if (xmodem_packet_prev_no(next) != no)
            ++next_prev_errors;

        if (xmodem_packet_next_no(prev) != no)
            ++prev_next_errors;
    }

    m36_check(
        "next_no: all 256 values",
        next_errors == 0u);

    m36_check(
        "prev_no: all 256 values",
        prev_errors == 0u);

    m36_check(
        "prev(next(no)): all 256 values",
        next_prev_errors == 0u);

    m36_check(
        "next(prev(no)): all 256 values",
        prev_next_errors == 0u);

    //
    // Explicit wraparound checks.
    //
    m36_check(
        "254 -> 255",
        xmodem_packet_next_no(254u) == 255u);

    m36_check(
        "255 -> 0",
        xmodem_packet_next_no(255u) == 0u);

    m36_check(
        "0 -> 1",
        xmodem_packet_next_no(0u) == 1u);

    m36_check(
        "1 -> 0",
        xmodem_packet_prev_no(1u) == 0u);

    m36_check(
        "0 -> 255",
        xmodem_packet_prev_no(0u) == 255u);

    m36_check(
        "255 -> 254",
        xmodem_packet_prev_no(255u) == 254u);

    printf(
        "   next errors: %lu\r\n"
        "   prev errors: %lu\r\n"
        "   prev(next) errors: %lu\r\n"
        "   next(prev) errors: %lu\r\n",
        (unsigned long)next_errors,
        (unsigned long)prev_errors,
        (unsigned long)next_prev_errors,
        (unsigned long)prev_next_errors);
}

//
// H: Build / validate all SOH packet numbers.
//
static void m36_test_all_packet_numbers(void)
{
    printf("\r\nH: All SOH packet numbers\r\n");

    uint32_t build_errors = 0u;
    uint32_t header_errors = 0u;
    uint32_t validate_errors = 0u;
    uint32_t info_errors = 0u;
    uint32_t crc_errors = 0u;

    //
    // Same payload for every packet.
    //
    for (size_t i = 0u; i < sizeof(m36_data); ++i)
        m36_data[i] = (uint8_t)i;

    uint8_t *packet = &m36_packet[1];

    for (unsigned i = 0u; i < 256u; ++i) {

        uint8_t no = (uint8_t)i;

        size_t packet_length = 0u;

        xmodem_packet_result_t result =
            xmodem_packet_build(
                packet,
                XMODEM_SOH_PACKET_SIZE,
                no,
                m36_data,
                XMODEM_SOH_DATA_SIZE,
                &packet_length);

        if (result != XMODEM_PACKET_OK ||
            packet_length != 133u) {

            ++build_errors;
            continue;
        }

        //
        // Independent header expectation.
        //
        if (packet[0] != 0x01u ||
            packet[1] != no ||
            packet[2] != (uint8_t)(255u - i)) {

            ++header_errors;
        }

        //
        // CRC must be independent of packet number.
        //
        if (packet[131] != 0xE8u ||
            packet[132] != 0x0Au) {

            ++crc_errors;
        }

        xmodem_packet_info_t info = {
            .packet_no = 0xCCu,
            .data = NULL,
            .data_length = 0u
        };

        result = xmodem_packet_validate(
            packet,
            packet_length,
            &info);

        if (result != XMODEM_PACKET_OK) {

            ++validate_errors;
            continue;
        }

        if (info.packet_no != no ||
            info.data != &packet[3] ||
            info.data_length != 128u) {

            ++info_errors;
        }
    }

    m36_check(
        "Build: all 256 values",
        build_errors == 0u);

    m36_check(
        "Header: all 256 values",
        build_errors == 0u &&
        header_errors == 0u);

    m36_check(
        "CRC independent of packet number",
        build_errors == 0u &&
        crc_errors == 0u);

    m36_check(
        "Validate: all 256 values",
        build_errors == 0u &&
        validate_errors == 0u);

    m36_check(
        "Packet information: all 256 values",
        build_errors == 0u &&
        validate_errors == 0u &&
        info_errors == 0u);

    printf(
        "   Packet numbers tested: 256\r\n"
        "   Build errors: %lu\r\n"
        "   Header errors: %lu\r\n"
        "   CRC errors: %lu\r\n"
        "   Validate errors: %lu\r\n"
        "   Information errors: %lu\r\n",
        (unsigned long)build_errors,
        (unsigned long)header_errors,
        (unsigned long)crc_errors,
        (unsigned long)validate_errors,
        (unsigned long)info_errors);
}

//
// I: STX packet number boundaries.
//
static void m36_test_stx_number_boundaries(void)
{
    m36_test_build(
        "I-1: STX build / No.255",
        1024u,
        0xFFu,
        0x02u,
        0x00u,
        0xC2E0u);

    m36_test_validate(
        "I-2: STX validate / No.255",
        1024u,
        0x02u,
        0xFFu,
        0x00u,
        0xC2E0u);

    m36_test_build(
        "I-3: STX build / No.0",
        1024u,
        0x00u,
        0x02u,
        0xFFu,
        0xC2E0u);

    m36_test_validate(
        "I-4: STX validate / No.0",
        1024u,
        0x02u,
        0x00u,
        0xFFu,
        0xC2E0u);
}

//
// J: Packet build error tests.
//
static void m36_test_build_error(
    const char *name,
    size_t data_length,
    size_t packet_capacity,
    bool null_packet,
    bool null_data,
    bool null_length,
    xmodem_packet_result_t expected)
{
    printf("\r\n%s\r\n", name);

    memset(m36_packet, 0xA5, sizeof(m36_packet));

    for (size_t i = 0u; i < sizeof(m36_data); ++i)
        m36_data[i] = (uint8_t)i;

    size_t packet_length = SIZE_MAX;

    xmodem_packet_result_t result =
        xmodem_packet_build(
            null_packet ? NULL : &m36_packet[1],
            packet_capacity,
            0x01u,
            null_data ? NULL : m36_data,
            data_length,
            null_length ? NULL : &packet_length);

    printf(
        "   Expected=%u Actual=%u\r\n",
        (unsigned)expected,
        (unsigned)result);

    m36_check(
        "Error result",
        result == expected);

    bool packet_ok = true;

    for (size_t i = 0u; i < sizeof(m36_packet); ++i) {

        if (m36_packet[i] != 0xA5u) {
            packet_ok = false;
            break;
        }
    }

    m36_check(
        "Output buffer retained",
        packet_ok);

    m36_check(
        "Output length retained",
        packet_length == SIZE_MAX);

    bool data_ok = true;

    for (size_t i = 0u; i < sizeof(m36_data); ++i) {

        if (m36_data[i] != (uint8_t)i) {
            data_ok = false;
            break;
        }
    }

    m36_check(
        "Source data retained",
        data_ok);
}

static void m36_test_build_errors(void)
{
    m36_test_build_error(
        "J-01: NULL packet",
        128u, 133u,
        true, false, false,
        XMODEM_PACKET_ERR_PARAM);

    m36_test_build_error(
        "J-02: NULL data",
        128u, 133u,
        false, true, false,
        XMODEM_PACKET_ERR_PARAM);

    m36_test_build_error(
        "J-03: NULL packet length",
        128u, 133u,
        false, false, true,
        XMODEM_PACKET_ERR_PARAM);

    static const size_t invalid_lengths[] = {
        0u, 1u, 127u, 129u,
        1023u, 1025u, SIZE_MAX
    };

    for (size_t i = 0u;
         i < sizeof(invalid_lengths) /
             sizeof(invalid_lengths[0]);
         ++i) {

        printf(
            "\r\n   Invalid DATA length: %lu\r\n",
            (unsigned long)invalid_lengths[i]);

        m36_test_build_error(
            "J: Invalid DATA length",
            invalid_lengths[i],
            XMODEM_MAX_PACKET_SIZE,
            false, false, false,
            XMODEM_PACKET_ERR_LENGTH);
    }

    m36_test_build_error(
        "J-11: SOH capacity 0",
        128u, 0u,
        false, false, false,
        XMODEM_PACKET_ERR_CAPACITY);

    m36_test_build_error(
        "J-12: SOH capacity 132",
        128u, 132u,
        false, false, false,
        XMODEM_PACKET_ERR_CAPACITY);

    m36_test_build_error(
        "J-13: STX capacity 1028",
        1024u, 1028u,
        false, false, false,
        XMODEM_PACKET_ERR_CAPACITY);
}

//
// Prepare independent packet for error tests.
//
static void m36_prepare_packet(bool stx)
{
    size_t data_length =
        stx ? 1024u : 128u;

    uint16_t crc =
        stx ? 0xC2E0u : 0xE80Au;

    memset(m36_packet, 0xA5, sizeof(m36_packet));

    uint8_t *packet = &m36_packet[1];

    packet[0] = stx ? 0x02u : 0x01u;
    packet[1] = 0x01u;
    packet[2] = 0xFEu;

    for (size_t i = 0u; i < data_length; ++i)
        packet[3u + i] = (uint8_t)i;

    packet[3u + data_length] =
        (uint8_t)(crc >> 8);

    packet[4u + data_length] =
        (uint8_t)crc;
}

//
// Snapshot of receive buffer.
//
static uint8_t m36_snapshot[sizeof(m36_packet)];

//
// Validate error and output retention.
//
static void m36_test_validate_error(
    const char *name,
    size_t packet_length,
    bool null_packet,
    bool null_info,
    xmodem_packet_result_t expected)
{
    printf("\r\n%s\r\n", name);

    memcpy(
        m36_snapshot,
        m36_packet,
        sizeof(m36_packet));

    xmodem_packet_info_t info = {
        .packet_no = 0xCCu,
        .data = m36_data,
        .data_length = SIZE_MAX
    };

    xmodem_packet_result_t result =
        xmodem_packet_validate(
            null_packet ? NULL : &m36_packet[1],
            packet_length,
            null_info ? NULL : &info);

    printf(
        "   Expected=%u Actual=%u\r\n",
        (unsigned)expected,
        (unsigned)result);

    m36_check(
        "Error result",
        result == expected);

    m36_check(
        "Output packet number retained",
        info.packet_no == 0xCCu);

    m36_check(
        "Output data pointer retained",
        info.data == m36_data);

    m36_check(
        "Output data length retained",
        info.data_length == SIZE_MAX);

    m36_check(
        "Receive buffer retained",
        memcmp(
            m36_packet,
            m36_snapshot,
            sizeof(m36_packet)) == 0);
}

//
// K: Packet validation error tests.
//
static void m36_test_validate_errors(void)
{
    uint8_t *packet = &m36_packet[1];

    m36_prepare_packet(false);

    m36_test_validate_error(
        "K-01: NULL packet",
        133u, true, false,
        XMODEM_PACKET_ERR_PARAM);

    m36_test_validate_error(
        "K-02: NULL info",
        133u, false, true,
        XMODEM_PACKET_ERR_PARAM);

    m36_test_validate_error(
        "K-03: Zero packet length",
        0u, false, false,
        XMODEM_PACKET_ERR_LENGTH);

    packet[0] = 0x00u;

    m36_test_validate_error(
        "K-04: Invalid type 00",
        133u, false, false,
        XMODEM_PACKET_ERR_TYPE);

    packet[0] = 0x04u;

    m36_test_validate_error(
        "K-05: EOT as packet",
        133u, false, false,
        XMODEM_PACKET_ERR_TYPE);

    packet[0] = 0xFFu;

    m36_test_validate_error(
        "K-06: Invalid type FF",
        133u, false, false,
        XMODEM_PACKET_ERR_TYPE);

    m36_prepare_packet(false);

    m36_test_validate_error(
        "K-07: SOH length 1",
        1u, false, false,
        XMODEM_PACKET_ERR_LENGTH);

    m36_test_validate_error(
        "K-08: SOH length 132",
        132u, false, false,
        XMODEM_PACKET_ERR_LENGTH);

    m36_test_validate_error(
        "K-09: SOH length 134",
        134u, false, false,
        XMODEM_PACKET_ERR_LENGTH);

    m36_prepare_packet(true);

    m36_test_validate_error(
        "K-10: STX length 1028",
        1028u, false, false,
        XMODEM_PACKET_ERR_LENGTH);

    m36_test_validate_error(
        "K-11: STX length 1030",
        1030u, false, false,
        XMODEM_PACKET_ERR_LENGTH);

    m36_test_validate_error(
        "K-12: Packet length SIZE_MAX",
        SIZE_MAX, false, false,
        XMODEM_PACKET_ERR_LENGTH);

    m36_prepare_packet(false);
    packet[2] ^= 0x01u;

    m36_test_validate_error(
        "K-13: Invalid complement",
        133u, false, false,
        XMODEM_PACKET_ERR_NUMBER);

    m36_prepare_packet(false);
    packet[3] ^= 0x01u;

    m36_test_validate_error(
        "K-14: First DATA byte corrupted",
        133u, false, false,
        XMODEM_PACKET_ERR_CRC);

    m36_prepare_packet(false);
    packet[130] ^= 0x01u;

    m36_test_validate_error(
        "K-15: Last DATA byte corrupted",
        133u, false, false,
        XMODEM_PACKET_ERR_CRC);

    m36_prepare_packet(false);
    packet[131] ^= 0x01u;

    m36_test_validate_error(
        "K-16: CRC high byte corrupted",
        133u, false, false,
        XMODEM_PACKET_ERR_CRC);

    m36_prepare_packet(false);
    packet[132] ^= 0x01u;

    m36_test_validate_error(
        "K-17: CRC low byte corrupted",
        133u, false, false,
        XMODEM_PACKET_ERR_CRC);

    m36_prepare_packet(false);
    packet[131] = 0x0Au;
    packet[132] = 0xE8u;

    m36_test_validate_error(
        "K-18: CRC byte order reversed",
        133u, false, false,
        XMODEM_PACKET_ERR_CRC);

    m36_prepare_packet(true);
    packet[2] ^= 0x01u;

    m36_test_validate_error(
        "K-19: STX invalid complement",
        1029u, false, false,
        XMODEM_PACKET_ERR_NUMBER);

    m36_prepare_packet(true);
    packet[1026] ^= 0x01u;

    m36_test_validate_error(
        "K-20: STX last DATA byte corrupted",
        1029u, false, false,
        XMODEM_PACKET_ERR_CRC);
}

//
// L: Error precedence.
//
static void m36_test_error_precedence(void)
{
    m36_test_build_error(
        "L-01: PARAM before LENGTH/CAPACITY",
        127u, 0u,
        true, false, false,
        XMODEM_PACKET_ERR_PARAM);

    m36_test_build_error(
        "L-02: LENGTH before CAPACITY",
        127u, 0u,
        false, false, false,
        XMODEM_PACKET_ERR_LENGTH);

    uint8_t *packet = &m36_packet[1];

    m36_prepare_packet(false);
    packet[0] = 0xFFu;

    m36_test_validate_error(
        "L-03: PARAM before LENGTH",
        0u, true, false,
        XMODEM_PACKET_ERR_PARAM);

    m36_test_validate_error(
        "L-04: Minimum LENGTH before TYPE",
        0u, false, false,
        XMODEM_PACKET_ERR_LENGTH);

    m36_test_validate_error(
        "L-05: TYPE before exact LENGTH",
        132u, false, false,
        XMODEM_PACKET_ERR_TYPE);

    m36_prepare_packet(false);
    packet[2] ^= 0x01u;

    m36_test_validate_error(
        "L-06: LENGTH before NUMBER",
        132u, false, false,
        XMODEM_PACKET_ERR_LENGTH);

    packet[3] ^= 0x01u;

    m36_test_validate_error(
        "L-07: NUMBER before CRC",
        133u, false, false,
        XMODEM_PACKET_ERR_NUMBER);
}

//
// M: SOH build into maximum capacity buffer.
//
static void m36_test_extra_capacity(void)
{
    printf("\r\nM: SOH with extra capacity\r\n");

    memset(m36_packet, 0xA5, sizeof(m36_packet));

    for (size_t i = 0u; i < sizeof(m36_data); ++i)
        m36_data[i] = (uint8_t)i;

    uint8_t *packet = &m36_packet[1];

    size_t packet_length = 0u;

    xmodem_packet_result_t result =
        xmodem_packet_build(
            packet,
            XMODEM_MAX_PACKET_SIZE,
            0x01u,
            m36_data,
            128u,
            &packet_length);

    m36_check(
        "Build result",
        result == XMODEM_PACKET_OK);

    m36_check(
        "Actual packet length",
        packet_length == 133u);

    m36_check(
        "Header",
        packet[0] == 0x01u &&
        packet[1] == 0x01u &&
        packet[2] == 0xFEu);

    bool payload_ok = true;

    for (size_t i = 0u; i < 128u; ++i) {

        if (packet[3u + i] != (uint8_t)i) {
            payload_ok = false;
            break;
        }
    }

    m36_check(
        "Payload",
        payload_ok);

    m36_check(
        "CRC16",
        packet[131] == 0xE8u &&
        packet[132] == 0x0Au);

    m36_check(
        "Leading guard",
        m36_packet[0] == 0xA5u);

    bool trailing_ok = true;

    for (size_t i = 134u;
         i < sizeof(m36_packet);
         ++i) {

        if (m36_packet[i] != 0xA5u) {
            trailing_ok = false;
            break;
        }
    }

    m36_check(
        "Unused capacity / trailing guard retained",
        trailing_ok);
}

//
// MODE 36 entry.
//
int z80_test_main(void)
{
    //
    // Keep Z80 in RESET.
    //
    z80_gpio_init();

    stdio_init_all();
    cdc_wait_connected();

    printf(
        "\r\n------ rp2350b start ---------------\r\n"
        "CP/M Step 36-6: XMODEM error test\r\n"
        "Test mode: 36\r\n"
        "Core0 only / No Flash access\r\n");

    m36_checks = 0u;
    m36_errors = 0u;

    uint32_t start = time_us_32();

    m36_test_constants();              // A, B
    m36_test_build_packets();          // C, D
    m36_test_validate_packets();       // E, F
    m36_test_packet_numbers();         // G
    m36_test_all_packet_numbers();     // H
    m36_test_stx_number_boundaries();  // I

    m36_test_build_errors();           // J
    m36_test_validate_errors();        // K
    m36_test_error_precedence();       // L
    m36_test_extra_capacity();         // M

    uint32_t elapsed = time_us_32() - start;

    printf(
        "\r\n"
        "Checks: %lu\r\n"
        "Errors: %lu\r\n"
        "Elapsed: %lu us\r\n"
        "MODE 36: %s\r\n",
        (unsigned long)m36_checks,
        (unsigned long)m36_errors,
        (unsigned long)elapsed,
        m36_errors == 0u ? "ALL PASS" : "FAIL");

    for (;;) {
        tud_task();
        tight_loop_contents();
    }
}

#endif // MODE 36

#endif // MODE >= 35
