
//
// z80_test3.c
//
// MODE 35 and later.
//
#include "z80_test_config.h"

#if Z80_TEST_8_3_MODE >= 35

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "pico/stdlib.h"
#include "tusb.h"

#include "boot_monitor.h"
#include "cdc_console.h"
#include "z80_pio_internal.h"
#include "z80_test.h"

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
    {"xs b test\x80", XS_PARSE_ERR_FILENAME_CHAR}
};

//
// Test counters.
//
static uint32_t checks;
static uint32_t errors;

static void m351_check(bool pass)
{
    ++checks;

    if (!pass)
        ++errors;
}

//
// Execute one test case.
//
static void m351_run_case(
    size_t index,
    const m351_case_t *test)
{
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
        .filename = "sentinel"
    };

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
static void m351_test_params(void)
{
    xs_args_t args = {
        .drive = 1u,
        .size_specified = true,
        .filename_specified = true,
        .size = 128u,
        .filename = "sentinel"
    };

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
int z80_test_main(void)
{
    //
    // Keep Z80 in RESET.
    //
    z80_gpio_init();

    stdio_init_all();
    cdc_wait_connected();
    printf("------ rp2350b start ---------------\r\n");
    printf(
        "\r\n"
        "CP/M Step 35-2: xs argument parsing test\r\n"
        "Test mode: 35\r\n"
        "Subtest: 1\r\n"
        "Core0 only / No Flash access\r\n\r\n");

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
        "MODE 35 SUBTEST 1: %s\r\n",
        (unsigned)count,
        (unsigned long)checks,
        (unsigned long)errors,
        (unsigned long)elapsed,
        errors == 0u ? "ALL PASS" : "FAIL");

    for (;;) {

        tud_task();

        tight_loop_contents();
    }
}

#endif // MODE 35 SUBTEST 1

#endif // MODE >= 35
