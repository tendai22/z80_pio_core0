
#ifndef BOOT_MONITOR_H
#define BOOT_MONITOR_H

#include <stdbool.h>
#include <stdint.h>

#include "disk_metadata.h"

#include "z80_build_config.h"

//
// xs command arguments.
//
typedef struct {

    uint32_t drive;

    bool size_specified;
    bool filename_specified;

    uint32_t size;
    const char *filename;

} xs_args_t;

//
// xs argument parsing result.
//
typedef enum {

    XS_PARSE_OK = 0,
    XS_PARSE_ERR_PARAM,
    XS_PARSE_ERR_COMMAND,
    XS_PARSE_ERR_ARG_COUNT,
    XS_PARSE_ERR_DRIVE,
    XS_PARSE_ERR_SIZE_FORMAT,
    XS_PARSE_ERR_SIZE_RANGE,
    XS_PARSE_ERR_SIZE_ALIGNMENT,
    XS_PARSE_ERR_FILENAME_LENGTH,
    XS_PARSE_ERR_FILENAME_CHAR

} xs_parse_result_t;

//
// xs metadata building result.
//
typedef enum {

    XS_BUILD_OK = 0,
    XS_BUILD_ERR_PARAM,
    XS_BUILD_ERR_OLD_STATUS,
    XS_BUILD_ERR_SIZE_REQUIRED,
    XS_BUILD_ERR_METADATA

} xs_build_result_t;

// Core1 only. Z80 held in RESET, clock stopped.
//
// Core0 must continuously poll CDC,
// QMI, FLOPPY and RAW services.
//
// Returns after successfully loading
// LBA 0 into mem[0x0000].
//
void boot_monitor_run(void);

//
// Keep test-only declarations under the same feature guard
// as their implementations in boot_monitor.c.
//
// Legacy condition: Z80_TEST_8_3_MODE == 35.
//
#if BOOT_MONITOR_TEST_ENABLE_XS

xs_parse_result_t bm_test_xs_parse_args(char *line, xs_args_t *args);
xs_build_result_t bm_test_xs_build_metadata(const xs_args_t *args, disk_metadata_result_t old_result,
    const disk_metadata_t *old_metadata, disk_metadata_t *new_metadata);
bool bm_test_xs_execute(char *text);
bool bm_test_raw_release_failed(void);

#endif

#endif // BOOT_MONITOR_H
