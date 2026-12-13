
#ifndef BOOT_MONITOR_H
#define BOOT_MONITOR_H

#include <stdbool.h>
#include <stdint.h>

#include "z80_test_config.h"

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

// Core1 only. Z80 held in RESET, clock stopped.
// Core0 must continuously poll CDC and floppy services.
// Returns after successfully loading LBA 0 into mem[0x0000].
void boot_monitor_run(void);

//
// MODE 35 test interface.
//
#if Z80_TEST_8_3_MODE == 35

xs_parse_result_t bm_test_xs_parse_args(char *line, xs_args_t *args);

#endif

#endif // BOOT_MONITOR_H
