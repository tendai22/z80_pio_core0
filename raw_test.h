//
// raw_test.h
//
// RAW service fault injection interface.
// MODE 31 SUBTEST 2 / 3 only.
//

#ifndef RAW_TEST_H
#define RAW_TEST_H

#include <stdbool.h>
#include <stdint.h>

#include "z80_test_config.h"

#if Z80_TEST_8_3_MODE == 31 && RAW31_SUBTEST >= 2

typedef enum {
    RAW_TEST_FAULT_NONE = 0,

    RAW_TEST_FAULT_READ,
    RAW_TEST_FAULT_TAIL_READ,

    RAW_TEST_FAULT_ERASE,
    RAW_TEST_FAULT_PROGRAM,

    RAW_TEST_FAULT_VERIFY_READ,
    RAW_TEST_FAULT_VERIFY_CRC

} raw_test_fault_t;

typedef struct {
    uint32_t fault_pending;
    uint32_t fault_hit_count;

    uint32_t read_issue_count;
    uint32_t tail_read_issue_count;

    uint32_t erase_enter_count;
    uint32_t erase_issue_count;

    uint32_t program_issue_count;
    uint32_t verify_read_issue_count;

} raw_test_stats_t;

//
// Core1 test interface.
//
// Call only between RAW requests.
//
bool raw_test_arm(raw_test_fault_t fault);

void raw_test_get_stats(raw_test_stats_t *stats);

#endif
#if RAW31_SUBTEST == 3

//
// Arm PROGRAM completion fault.
// Page number is 1-based.
//
bool raw_test_arm_program(uint32_t page);

//
// Cancel an unconsumed fault.
// Allowed only between RAW requests.
//
bool raw_test_disarm(void);

#endif

#endif // RAW_TEST_H
