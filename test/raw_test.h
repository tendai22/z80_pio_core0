//
// raw_test.h
//
// RAW service statistics and fault injection
// interfaces for development tests.
//

#ifndef RAW_TEST_H
#define RAW_TEST_H

#include <stdbool.h>
#include <stdint.h>

//
// Use the common build configuration as the single entry
// point for feature selection.
//
#include "z80_build_config.h"

#if RAW_TEST_ENABLE_FAULT

typedef enum {
    RAW_TEST_FAULT_NONE = 0,

    RAW_TEST_FAULT_READ,
    RAW_TEST_FAULT_TAIL_READ,

    RAW_TEST_FAULT_ERASE,
    RAW_TEST_FAULT_PROGRAM,

    RAW_TEST_FAULT_VERIFY_READ,
    RAW_TEST_FAULT_VERIFY_CRC,

    RAW_TEST_FAULT_RELEASE,
    RAW_TEST_FAULT_READ_RELEASE

} raw_test_fault_t;

//
// Arm a one-shot fault.
//
// Core1 only.
// Call only between RAW requests.
//
bool raw_test_arm(raw_test_fault_t fault);

#endif // RAW_TEST_ENABLE_FAULT


#if RAW_TEST_ENABLE_STATS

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
// Snapshot RAW service statistics.
//
// Core1 only.
// Call only between RAW requests.
//
// Fault-related fields are zero when
// fault injection is disabled.
//
void raw_test_get_stats(raw_test_stats_t *stats);

#endif // RAW_TEST_ENABLE_STATS


#if RAW_TEST_ENABLE_DESTRUCTIVE_FAULT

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

#endif // RAW_TEST_ENABLE_DESTRUCTIVE_FAULT

#endif // RAW_TEST_H
