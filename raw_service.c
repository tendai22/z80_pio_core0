//
// raw_service.c
//
// Core0 RAW Flash service.
//
// Step 7-5-3-2:
//   ACQUIRE / RELEASE / READ
//   WRITE is not supported yet.
//

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "pico/stdlib.h"

#include "conf.h"
#include "raw_protocol.h"
#include "raw_service.h"
#include "crc32.h"
#include "flash_owner.h"
#include "flp_service.h"
#include "pt_qmi.h"
#include "pt_qmi_floppy.h"
#include "qmi_flash.h"

#include "z80_build_config.h"

//
// Test-only statistics and fault injection interfaces must
// not introduce a dependency on test headers in production.
//
#if Z80_BUILD_TEST
#include "test/raw_test.h"
#endif

//
// Compile-time geometry checks.
//
_Static_assert(NUM_DRIVE == 2,
               "RAW expects two drives");

_Static_assert(RAW_BLOCK_SIZE == SECTOR_SIZE,
               "RAW block must match erase sector");

_Static_assert(DRIVE_A_SIZE >= RAW_BLOCK_SIZE,
               "Invalid Drive A size");

_Static_assert(DRIVE_B_SIZE >= RAW_BLOCK_SIZE,
               "Invalid Drive B size");

_Static_assert(DRIVE_A_SIZE % RAW_BLOCK_SIZE == 0,
               "Invalid Drive A alignment");

_Static_assert(DRIVE_B_SIZE % RAW_BLOCK_SIZE == 0,
               "Invalid Drive B alignment");

_Static_assert(FLASH_SIZE % RAW_BLOCK_SIZE == 0,
               "Invalid Flash alignment");

_Static_assert(DRIVE_A_SIZE + DRIVE_B_SIZE <= FLASH_SIZE,
               "RAW partitions exceed Flash");

_Static_assert(PAGE_SIZE == 256u,
               "RAW expects 256-byte pages");

_Static_assert(RAW_BLOCK_SIZE % PAGE_SIZE == 0u,
               "Invalid RAW page geometry");

// static raw_context_t raw;

//
// Service states.
//
typedef enum {
    RAW_STATE_IDLE = 0,
    RAW_STATE_ACCEPT,
    RAW_STATE_EXECUTE,
    RAW_STATE_WAIT_RESULT_ACK,
    RAW_STATE_RELEASE
} raw_state_t;

//
// Execution substates.
//
// WRITE substates will be added in MODE 29.
//
typedef enum {
    RAW_EXEC_BEGIN = 0,

    RAW_EXEC_READ_WAIT,

    RAW_EXEC_TAIL_READ_WAIT,

    RAW_EXEC_CRC_PREPARE,

    RAW_EXEC_ERASE_ISSUE,
    RAW_EXEC_ERASE_WAIT,

    RAW_EXEC_PROGRAM_ISSUE,
    RAW_EXEC_PROGRAM_WAIT,

    RAW_EXEC_VERIFY_ISSUE,
    RAW_EXEC_VERIFY_WAIT,

    RAW_EXEC_VERIFY_CRC

} raw_exec_state_t;

//
// Core0 private context.
//
typedef struct {
    raw_state_t state;
    raw_exec_state_t exec_state;

    bool initialized;
    bool session_active;

    uint32_t session_drive;

    uint32_t command;
    uint32_t drive;
    uint32_t offset;
    uint32_t length;

    uint32_t address;
    //
    // WRITE execution context.
    //
    uint32_t page_offset;

    uint32_t crc_offset;
    uint32_t crc_work;
    uint32_t crc_expected;

} raw_context_t;

static raw_context_t raw;

//
// -----------------------------------------------------------------------------
// RAW service test instrumentation.
//
// Statistics:
//   Core0 writes.
//   Core1 reads between RAW requests.
//
// Fault injection:
//   Core1 arms.
//   Core0 consumes.
// -----------------------------------------------------------------------------
//

#if RAW_TEST_ENABLE_STATS

static atomic_uint raw_test_read_issues;
static atomic_uint raw_test_tail_read_issues;

static atomic_uint raw_test_erase_enters;
static atomic_uint raw_test_erase_issues;

static atomic_uint raw_test_program_issues;
static atomic_uint raw_test_verify_read_issues;

#define RAW_TEST_COUNT(counter)       \
    ((void)atomic_fetch_add_explicit( \
        &(counter), 1u, memory_order_relaxed))

#else

#define RAW_TEST_COUNT(counter) ((void)0)

#endif // RAW_TEST_ENABLE_STATS


#if RAW_TEST_ENABLE_FAULT

#define RAW_TEST_PAGE_SHIFT 8u

static atomic_uint raw_test_fault =
    ATOMIC_VAR_INIT(RAW_TEST_FAULT_NONE);

static atomic_uint raw_test_fault_hits;

static uint32_t raw_test_encode(
    raw_test_fault_t fault,
    uint32_t page)
{
    return (uint32_t)fault |
           (page << RAW_TEST_PAGE_SHIFT);
}

//
// Check that no RAW request is outstanding.
//
// Core1 only.
//
static bool raw_test_request_idle(void)
{
    return raw_flag_load(&raw_shared.trigger) == 0u &&
           raw_flag_load(&raw_shared.ack) == 0u &&
           raw_flag_load(&raw_shared.result) == 0u;
}

//
// Arm an encoded one-shot fault.
//
// Core1 only.
//
static bool raw_test_arm_encoded(
    raw_test_fault_t fault,
    uint32_t page)
{
    if (!raw_test_request_idle())
        return false;

    unsigned int expected =
        RAW_TEST_FAULT_NONE;

    unsigned int desired =
        raw_test_encode(fault, page);

    return atomic_compare_exchange_strong_explicit(
        &raw_test_fault,
        &expected,
        desired,
        memory_order_acq_rel,
        memory_order_acquire);
}

//
// Arm a one-shot fault.
//
// Core1 only.
//
bool raw_test_arm(raw_test_fault_t fault)
{
    switch (fault) {

    case RAW_TEST_FAULT_READ:
    case RAW_TEST_FAULT_TAIL_READ:

#if RAW_TEST_ENABLE_DESTRUCTIVE_FAULT

    case RAW_TEST_FAULT_ERASE:
    case RAW_TEST_FAULT_VERIFY_READ:
    case RAW_TEST_FAULT_VERIFY_CRC:

#endif
#if RAW_TEST_ENABLE_RELEASE_FAULT

    case RAW_TEST_FAULT_RELEASE:
    case RAW_TEST_FAULT_READ_RELEASE:

#endif
        break;

    default:

        //
        // PROGRAM requires a page number.
        // NONE and invalid values are rejected.
        //
        return false;
    }

    return raw_test_arm_encoded(fault, 0u);
}


#if RAW_TEST_ENABLE_DESTRUCTIVE_FAULT

#define RAW_TEST_NUM_PAGES \
    (RAW_BLOCK_SIZE / PAGE_SIZE)

//
// Arm PROGRAM completion fault.
//
// Core1 only.
//
bool raw_test_arm_program(uint32_t page)
{
    if (page == 0u ||
        page > RAW_TEST_NUM_PAGES)
        return false;

    return raw_test_arm_encoded(
        RAW_TEST_FAULT_PROGRAM,
        page);
}

//
// Cancel an unconsumed fault.
//
// Core1 only.
//
bool raw_test_disarm(void)
{
    if (!raw_test_request_idle())
        return false;

    atomic_store_explicit(
        &raw_test_fault,
        RAW_TEST_FAULT_NONE,
        memory_order_release);

    return true;
}

#endif // RAW_TEST_ENABLE_DESTRUCTIVE_FAULT


//
// Consume a matching one-shot fault.
//
// Core0 only.
//
static bool raw_test_take_fault(
    raw_test_fault_t fault,
    uint32_t page)
{
#if RAW_TEST_ENABLE_RELEASE_FAULT

    //
    // Combined READ / RELEASE fault.
    //
    // Consume READ fault and leave
    // RELEASE fault pending.
    //
    if (fault == RAW_TEST_FAULT_READ &&
        page == 0u) {

        unsigned int expected =
            RAW_TEST_FAULT_READ_RELEASE;

        if (atomic_compare_exchange_strong_explicit(
                &raw_test_fault,
                &expected,
                RAW_TEST_FAULT_RELEASE,
                memory_order_acq_rel,
                memory_order_acquire)) {

            RAW_TEST_COUNT(raw_test_fault_hits);

            return true;
        }
    }

#endif

    //
    // Existing one-shot fault processing.
    //
    unsigned int expected =
        raw_test_encode(fault, page);

    if (!atomic_compare_exchange_strong_explicit(
            &raw_test_fault,
            &expected,
            RAW_TEST_FAULT_NONE,
            memory_order_acq_rel,
            memory_order_acquire)) {

        return false;
    }

    RAW_TEST_COUNT(raw_test_fault_hits);

    return true;
}

//
// Inject a lower-layer completion error.
//
// Core0 only.
//
static void raw_test_inject_error(
    uint32_t *detail)
{
    //
    // Actual lower errors take precedence.
    //
    if (*detail != 0u)
        return;

    raw_test_fault_t fault;
    uint32_t page = 0u;

    switch (raw.exec_state) {

    case RAW_EXEC_READ_WAIT:

        fault = RAW_TEST_FAULT_READ;
        break;

    case RAW_EXEC_TAIL_READ_WAIT:

        fault = RAW_TEST_FAULT_TAIL_READ;
        break;

#if RAW_TEST_ENABLE_DESTRUCTIVE_FAULT

    case RAW_EXEC_ERASE_WAIT:

        fault = RAW_TEST_FAULT_ERASE;
        break;

    case RAW_EXEC_PROGRAM_WAIT:

        fault = RAW_TEST_FAULT_PROGRAM;

        //
        // page_offset still points to the
        // page whose PROGRAM has completed.
        //
        page =
            raw.page_offset / PAGE_SIZE + 1u;

        break;

    case RAW_EXEC_VERIFY_WAIT:

        fault = RAW_TEST_FAULT_VERIFY_READ;
        break;

#endif

    default:

        return;
    }

    if (raw_test_take_fault(fault, page)) {

        //
        // Simulated lower-layer TIMEOUT.
        //
        *detail = 2u;
    }
}

#endif // RAW_TEST_ENABLE_FAULT


#if RAW_TEST_ENABLE_STATS

//
// Snapshot statistics.
//
// Core1 calls this after a synchronous RAW
// request has returned.
//
void raw_test_get_stats(raw_test_stats_t *stats)
{
#if RAW_TEST_ENABLE_FAULT

    stats->fault_pending =
        atomic_load_explicit(
            &raw_test_fault,
            memory_order_acquire);

    stats->fault_hit_count =
        atomic_load_explicit(
            &raw_test_fault_hits,
            memory_order_relaxed);

#else

    //
    // Fault injection is not compiled in.
    //
    stats->fault_pending = 0u;
    stats->fault_hit_count = 0u;

#endif

    stats->read_issue_count =
        atomic_load_explicit(
            &raw_test_read_issues,
            memory_order_relaxed);

    stats->tail_read_issue_count =
        atomic_load_explicit(
            &raw_test_tail_read_issues,
            memory_order_relaxed);

    stats->erase_enter_count =
        atomic_load_explicit(
            &raw_test_erase_enters,
            memory_order_relaxed);

    stats->erase_issue_count =
        atomic_load_explicit(
            &raw_test_erase_issues,
            memory_order_relaxed);

    stats->program_issue_count =
        atomic_load_explicit(
            &raw_test_program_issues,
            memory_order_relaxed);

    stats->verify_read_issue_count =
        atomic_load_explicit(
            &raw_test_verify_read_issues,
            memory_order_relaxed);
}

#endif // RAW_TEST_ENABLE_STATS

//
// RAW destructive test guard.
//
// MODE 29 / 30 / 31 / 34 / 35:
// Restrict destructive operations to the
// last 4 KiB block of Drive B.
//
// Enable the physical block limits required by the
// destructive RAW regression tests.
// Legacy condition: MODE 29, 30, 31, 34 or 35.
#if RAW_TEST_LIMIT_WRITE_LAST_BLOCK

#define RAW_M29_TEST_DRIVE 1u
#define RAW_M29_TEST_OFFSET 0x0003F000u
#define RAW_M29_TEST_ADDRESS 0x003FF000u

_Static_assert(FLASH_SIZE == 0x00400000u,
               "MODE29 requires 4 MiB Flash");

_Static_assert(DRIVE_B_SIZE == 0x00040000u,
               "MODE29 requires 256 KiB Drive B");

_Static_assert(
    RAW_M29_TEST_OFFSET ==
        DRIVE_B_SIZE - RAW_BLOCK_SIZE,
    "Invalid MODE29 test offset");

_Static_assert(
    FLASH_SIZE - DRIVE_B_SIZE +
            RAW_M29_TEST_OFFSET ==
        RAW_M29_TEST_ADDRESS,
    "Invalid MODE29 physical address");

#endif
//
// Shared SRAM.
//
raw_shared_t raw_shared;

_Alignas(4)
    uint8_t raw_buffer[RAW_BLOCK_SIZE];

//
// Partition geometry.
//
// Same allocation rule as pt_qmi_floppy_init().
//
static const uint32_t raw_capacity[NUM_DRIVE] = {
    DRIVE_A_SIZE,
    DRIVE_B_SIZE};

static const uint32_t raw_base[NUM_DRIVE] = {
    FLASH_SIZE - DRIVE_A_SIZE - DRIVE_B_SIZE,
    FLASH_SIZE - DRIVE_B_SIZE};

//
// Initialize service.
//
// Call only during startup, before Core1 launch.
//
bool raw_service_init(void) {
    if (raw.initialized)
        return false;

    if (flash_owner_get() != FLASH_OWNER_NONE)
        return false;

    if (!pt_issue_ready() ||
        !flp_service_is_idle())
        return false;

    for (uint32_t i = 0; i < NUM_DRIVE; ++i) {

        if (!qmi_flash_check_range(
                raw_base[i],
                raw_capacity[i])) {

            return false;
        }

        //
        // Check consistency with initialized floppy geometry.
        //
        // RAW capacity includes the reserved metadata area.
        // FLOPPY logical capacity excludes sectors
        // overlapping that area.
        //
        if (sector_size[i] == 0u)
            return false;

        if (raw_capacity[i] <= DISK_METADATA_SIZE)
            return false;

        if (raw_capacity[i] % sector_size[i] != 0u)
            return false;

        uint32_t expected_drive_size =
            (raw_capacity[i] - DISK_METADATA_SIZE) / sector_size[i];

        if (expected_drive_size == 0u ||
            drive_size[i] != expected_drive_size)
            return false;
    }

    memset(&raw, 0, sizeof(raw));
    memset(&raw_shared, 0, sizeof(raw_shared));
    memset(raw_buffer, 0, sizeof(raw_buffer));

    raw.state = RAW_STATE_IDLE;
    raw.exec_state = RAW_EXEC_BEGIN;

    raw.initialized = true;

    return true;
}

//
// Service idle does not imply owner NONE.
//
bool raw_service_is_idle(void) {
    return raw.initialized &&
           raw.state == RAW_STATE_IDLE &&
           raw_flag_load(&raw_shared.trigger) == 0u &&
           raw_flag_load(&raw_shared.ack) == 0u &&
           raw_flag_load(&raw_shared.result) == 0u;
}

bool raw_service_has_session(void) {
    return raw.session_active;
}

//
// Publish completion.
//
// All result data must be visible before RESULT=1.
//
static void raw_publish_result(
    uint32_t error,
    uint32_t detail) {
    raw_shared.error = error;
    raw_shared.detail = detail;

    raw.state = RAW_STATE_WAIT_RESULT_ACK;

    raw_flag_store(&raw_shared.result, 1u);
}

//
// Capture request after acquiring TRIGGER.
//
static void raw_capture_request(void) {
    raw.command = raw_shared.command;
    raw.drive = raw_shared.drive;
    raw.offset = raw_shared.offset;
    raw.length = raw_shared.length;

    raw.exec_state = RAW_EXEC_BEGIN;

    raw.page_offset = 0u;

    raw.crc_offset = 0u;
    raw.crc_work = 0u;
    raw.crc_expected = 0u;
}

//
// ACQUIRE command.
//
static void raw_execute_acquire(void) {
    if (raw.drive >= NUM_DRIVE) {

        raw_publish_result(RAW_ERR_DRIVE, 0u);
        return;
    }

    if (raw.session_active ||
        !flp_service_is_idle() ||
        !pt_issue_ready()) {

        raw_publish_result(RAW_ERR_BUSY, 0u);
        return;
    }

    if (!flash_owner_try_acquire(FLASH_OWNER_RAW)) {

        raw_publish_result(RAW_ERR_BUSY, 0u);
        return;
    }

    //
    // Recheck after acquiring ownership.
    //
    if (!flp_service_is_idle() ||
        !pt_issue_ready()) {

        if (!flash_owner_release(FLASH_OWNER_RAW))
            panic("RAW acquire rollback failed");

        raw_publish_result(RAW_ERR_BUSY, 0u);
        return;
    }

    raw.session_drive = raw.drive;
    raw.session_active = true;

    raw_publish_result(RAW_ERR_OK, 0u);
}

//
// RELEASE command.
//
static void raw_execute_release(void) {
    if (!raw.session_active ||
        flash_owner_get() != FLASH_OWNER_RAW) {

        raw_publish_result(RAW_ERR_OWNER, 0u);
        return;
    }

    //
    // Never release ownership while lower Flash
    // or floppy service is active.
    //
    if (!pt_issue_ready() ||
        !flp_service_is_idle()) {

        raw_publish_result(RAW_ERR_BUSY, 0u);
        return;
    }

#if RAW_TEST_ENABLE_RELEASE_FAULT

    //
    // Inject RELEASE failure before changing
    // ownership or session state.
    //
    if (raw_test_take_fault(
            RAW_TEST_FAULT_RELEASE, 0u)) {

        raw_publish_result(
            RAW_ERR_INTERNAL, 0u);

        return;
    }

#endif

    if (!flash_owner_release(FLASH_OWNER_RAW)) {

        raw_publish_result(RAW_ERR_INTERNAL, 0u);
        return;
    }

    raw.session_active = false;
    raw.session_drive = 0u;

    raw_publish_result(RAW_ERR_OK, 0u);
}

//
// Validate READ/WRITE request.
//
// OFFSET is relative to the selected partition.
//
static uint32_t raw_validate_access(void) {
    if (!raw.session_active ||
        flash_owner_get() != FLASH_OWNER_RAW)
        return RAW_ERR_OWNER;

    if (raw.drive >= NUM_DRIVE ||
        raw.drive != raw.session_drive)
        return RAW_ERR_DRIVE;

    if (raw.offset % RAW_BLOCK_SIZE != 0u)
        return RAW_ERR_ALIGNMENT;

    if (raw.length == 0u ||
        raw.length > RAW_BLOCK_SIZE)
        return RAW_ERR_LENGTH;

    uint32_t capacity = raw_capacity[raw.drive];

    //
    // Validate the entire erase block.
    // Avoid offset + length overflow.
    //
    if (capacity < RAW_BLOCK_SIZE ||
        raw.offset > capacity - RAW_BLOCK_SIZE)
        return RAW_ERR_RANGE;

    raw.address = raw_base[raw.drive] + raw.offset;

    if (!qmi_flash_check_range(
            raw.address,
            RAW_BLOCK_SIZE))
        return RAW_ERR_RANGE;

    return RAW_ERR_OK;
}

//
// Start READ.
//
// Only the requested LENGTH is read.
//
static void raw_execute_read(void) {
    uint32_t error = raw_validate_access();

    if (error != RAW_ERR_OK) {

        raw_publish_result(error, 0u);
        return;
    }

    if (!pt_issue_ready()) {

        raw_publish_result(RAW_ERR_BUSY, 0u);
        return;
    }

    if (!pt_issue_read(
            raw.address,
            raw_buffer,
            raw.length)) {

        raw_publish_result(RAW_ERR_INTERNAL, 0u);
        return;
    }

    RAW_TEST_COUNT(raw_test_read_issues);

    raw.exec_state = RAW_EXEC_READ_WAIT;
    raw.state = RAW_STATE_EXECUTE;
}

//
// Wait for lower Flash completion.
//
// Return false:
//   lower operation is still active.
//
// Return true:
//   lower operation has completed.
//   *detail contains its error code.
//
// Read and clear the lower error exactly once.
//
static bool raw_lower_completed(
    uint32_t *detail) {
    if (!pt_is_done() ||
        !pt_issue_ready())
        return false;

    *detail = (uint32_t)pt_error_code();
#if RAW_TEST_ENABLE_FAULT

    raw_test_inject_error(detail);

#endif
    return true;
}

//
// Start incremental CRC32 calculation.
//
static void raw_crc_begin(void) {
    raw.crc_offset = 0u;
    raw.crc_work = crc32_init();
}

//
// Process one chunk per service poll.
//
static bool raw_crc_poll(void) {
    uint32_t remaining =
        RAW_BLOCK_SIZE - raw.crc_offset;

    uint32_t length =
        remaining > PAGE_SIZE
            ? PAGE_SIZE
            : remaining;

    if (length != 0u) {

        raw.crc_work = crc32_update(
            raw.crc_work,
            &raw_buffer[raw.crc_offset],
            length);

        raw.crc_offset += length;
    }

    return raw.crc_offset == RAW_BLOCK_SIZE;
}

//
// Additional destructive test guard.
//
// Normal production modes use the partition
// validation performed by raw_validate_access().
//

static bool raw_write_allowed(void) {

// Complete write inhibition takes precedence over
// the restricted write range when both guards are enabled.
// Legacy condition: MODE 34 SUBTEST 1,
// or MODE 35 SUBTEST 1, 2, 5 or 6.
#if RAW_TEST_WRITE_INHIBITED

    //
    // Non-destructive tests.
    //
    return false;

// Apply the restricted write range only when writes
// are not completely inhibited.
// Legacy condition: MODE 29, 30, 31, 34 or 35.
#elif RAW_TEST_LIMIT_WRITE_LAST_BLOCK

    //
    // Restrict destructive tests to the
    // last physical block of Drive B.
    //
    return raw.drive == RAW_M29_TEST_DRIVE &&
           raw.offset == RAW_M29_TEST_OFFSET &&
           raw.address == RAW_M29_TEST_ADDRESS;

#else

    return true;

#endif
}


//
// Start WRITE.
//
// Preserve the unmodified tail before erasing
// the physical Flash block.
//
static void raw_execute_write(void) {
    uint32_t error = raw_validate_access();

    if (error != RAW_ERR_OK) {

        raw_publish_result(error, 0u);
        return;
    }

    //
    // MODE29 destructive test guard.
    //
    if (!raw_write_allowed()) {

        raw_publish_result(RAW_ERR_RANGE, 0u);
        return;
    }

    if (!pt_issue_ready()) {

        raw_publish_result(RAW_ERR_BUSY, 0u);
        return;
    }

    raw.page_offset = 0u;

    //
    // Full-block WRITE.
    //
    if (raw.length == RAW_BLOCK_SIZE) {

        raw_crc_begin();

        raw.exec_state = RAW_EXEC_CRC_PREPARE;
        raw.state = RAW_STATE_EXECUTE;

        return;
    }

    //
    // Partial WRITE.
    //
    // Read only the unmodified tail into the
    // remaining area of the shared buffer.
    //
    uint32_t tail_length =
        RAW_BLOCK_SIZE - raw.length;

    if (!pt_issue_read(
            raw.address + raw.length,
            &raw_buffer[raw.length],
            tail_length)) {

        raw_publish_result(
            RAW_ERR_INTERNAL, 0u);

        return;
    }

    RAW_TEST_COUNT(raw_test_tail_read_issues);

    raw.exec_state = RAW_EXEC_TAIL_READ_WAIT;
    raw.state = RAW_STATE_EXECUTE;
}

//
// Accept request.
//
static void raw_accept(void) {
    raw_capture_request();

    raw_shared.error = RAW_ERR_OK;
    raw_shared.detail = 0u;

    raw_flag_store(&raw_shared.result, 0u);
    raw_flag_store(&raw_shared.ack, 1u);

    switch (raw.command) {

    case RAW_CMD_ACQUIRE:
        raw_execute_acquire();
        break;

    case RAW_CMD_RELEASE:
        raw_execute_release();
        break;

    case RAW_CMD_READ:
        raw_execute_read();
        break;

    case RAW_CMD_WRITE:

// Reject WRITE at command acceptance so that the
// non-destructive regression test cannot initiate a write.
// Legacy condition: MODE 28.
#if RAW_TEST_REJECT_WRITE_COMMAND

        //
        // Keep MODE28 non-destructive.
        //
        raw_publish_result(RAW_ERR_COMMAND, 0u);
#else
        raw_execute_write();
#endif

        break;

    default:
        raw_publish_result(RAW_ERR_COMMAND, 0u);
        break;
    }
}

//
// Poll RAW execution.
//
// At most one lower operation is issued
// in each execution step.
//
static void raw_execute_poll(void) {
    uint32_t detail;

    switch (raw.exec_state) {

    //
    // Normal READ completion.
    //
    case RAW_EXEC_READ_WAIT:

        if (!raw_lower_completed(&detail))
            return;

        if (detail != 0u) {

            raw_publish_result(
                RAW_ERR_READ, detail);

        } else {

            raw_publish_result(
                RAW_ERR_OK, 0u);
        }

        break;

    //
    // Partial WRITE: preserve old tail.
    //
    case RAW_EXEC_TAIL_READ_WAIT:

        if (!raw_lower_completed(&detail))
            return;

        if (detail != 0u) {

            //
            // Never erase after failed tail READ.
            //
            raw_publish_result(
                RAW_ERR_READ, detail);

            break;
        }

        raw_crc_begin();

        raw.exec_state =
            RAW_EXEC_CRC_PREPARE;

        break;

    //
    // Calculate expected CRC32.
    //
    case RAW_EXEC_CRC_PREPARE:

        if (!raw_crc_poll())
            return;

        raw.crc_expected =
            crc32_finish(raw.crc_work);

        raw.exec_state =
            RAW_EXEC_ERASE_ISSUE;

        break;

    //
    // Issue physical 4 KiB ERASE.
    //
    case RAW_EXEC_ERASE_ISSUE:

        if (!pt_issue_ready())
            return;

        RAW_TEST_COUNT(raw_test_erase_enters);

        //
        // Recheck ownership and test guard
        // immediately before destructive access.
        //
        if (!raw.session_active ||
            flash_owner_get() != FLASH_OWNER_RAW) {

            raw_publish_result(
                RAW_ERR_OWNER, 0u);

            break;
        }

        if (!raw_write_allowed()) {

            raw_publish_result(
                RAW_ERR_RANGE, 0u);

            break;
        }
// Independently prevent destructive lower-layer operations
// even if an earlier command check has been passed.
// Legacy condition: MODE 31, RAW31_SUBTEST <= 2.
#if RAW_TEST_BLOCK_DESTRUCTIVE

        //
        // SUBTEST 1 must never erase Flash.
        // Reaching this point is a test failure.
        //
        raw_publish_result(
            RAW_ERR_INTERNAL, 0u);

        break;

#endif
        if (!pt_issue_erase(raw.address)) {

            raw_publish_result(
                RAW_ERR_INTERNAL, 0u);

            break;
        }

        RAW_TEST_COUNT(raw_test_erase_issues);

        raw.exec_state =
            RAW_EXEC_ERASE_WAIT;

        break;

    //
    // Wait ERASE completion.
    //
    case RAW_EXEC_ERASE_WAIT:

        if (!raw_lower_completed(&detail))
            return;

        if (detail != 0u) {

            raw_publish_result(
                RAW_ERR_ERASE, detail);

            break;
        }

        raw.page_offset = 0u;

        raw.exec_state =
            RAW_EXEC_PROGRAM_ISSUE;

        break;

    //
    // Issue one 256-byte PROGRAM.
    //
    case RAW_EXEC_PROGRAM_ISSUE:

        if (!pt_issue_ready())
            return;

        if (!raw.session_active ||
            flash_owner_get() != FLASH_OWNER_RAW) {

            raw_publish_result(
                RAW_ERR_OWNER, 0u);

            break;
        }

        if (!raw_write_allowed()) {

            raw_publish_result(
                RAW_ERR_RANGE, 0u);

            break;
        }

        if (raw.page_offset >
                RAW_BLOCK_SIZE - PAGE_SIZE ||
            raw.page_offset % PAGE_SIZE != 0u) {

            raw_publish_result(
                RAW_ERR_INTERNAL, 0u);

            break;
        }
// Independently prevent destructive lower-layer operations
// even if an earlier command check has been passed.
// Legacy condition: MODE 31, RAW31_SUBTEST <= 2.
#if RAW_TEST_BLOCK_DESTRUCTIVE

        //
        // Independent PROGRAM safety guard.
        //
        raw_publish_result(
            RAW_ERR_INTERNAL, 0u);

        break;

#endif
        if (!pt_issue_program(
                raw.address + raw.page_offset,
                &raw_buffer[raw.page_offset],
                PAGE_SIZE)) {

            raw_publish_result(
                RAW_ERR_INTERNAL, 0u);

            break;
        }

        RAW_TEST_COUNT(raw_test_program_issues);

        raw.exec_state =
            RAW_EXEC_PROGRAM_WAIT;

        break;

    //
    // Wait one PROGRAM completion.
    //
    case RAW_EXEC_PROGRAM_WAIT:

        if (!raw_lower_completed(&detail))
            return;

        if (detail != 0u) {

            //
            // Stop programming subsequent pages.
            //
            raw_publish_result(
                RAW_ERR_PROGRAM, detail);

            break;
        }

        raw.page_offset += PAGE_SIZE;

        if (raw.page_offset == RAW_BLOCK_SIZE) {

            raw.exec_state =
                RAW_EXEC_VERIFY_ISSUE;

        } else {

            raw.exec_state =
                RAW_EXEC_PROGRAM_ISSUE;
        }

        break;

    //
    // Read back the entire physical block.
    //
    case RAW_EXEC_VERIFY_ISSUE:

        if (!pt_issue_ready())
            return;

        if (!pt_issue_read(
                raw.address,
                raw_buffer,
                RAW_BLOCK_SIZE)) {

            raw_publish_result(
                RAW_ERR_INTERNAL, 0u);

            break;
        }

        RAW_TEST_COUNT(raw_test_verify_read_issues);

        raw.exec_state =
            RAW_EXEC_VERIFY_WAIT;

        break;

    //
    // Wait Verify READ completion.
    //
    case RAW_EXEC_VERIFY_WAIT:

        if (!raw_lower_completed(&detail))
            return;

        if (detail != 0u) {

            //
            // Verify READ itself failed.
            //
            raw_publish_result(
                RAW_ERR_READ, detail);

            break;
        }

#if RAW_TEST_ENABLE_DESTRUCTIVE_FAULT

        if (raw_test_take_fault(
                RAW_TEST_FAULT_VERIFY_CRC,
                0u)) {

            //
            // Q35:
            // Corrupt one bit of read-back data.
            //
            raw_buffer[0] ^= 0x01u;
        }

#endif

        raw_crc_begin();

        raw.exec_state =
            RAW_EXEC_VERIFY_CRC;

        break;
    //
    // Calculate read-back CRC32.
    //
    case RAW_EXEC_VERIFY_CRC:

        if (!raw_crc_poll())
            return;

        if (crc32_finish(raw.crc_work) !=
            raw.crc_expected) {

            raw_publish_result(
                RAW_ERR_VERIFY, 0u);

        } else {

            raw_publish_result(
                RAW_ERR_OK, 0u);
        }

        break;

    //
    // Unexpected execution state.
    //
    default:

        if (!pt_issue_ready())
            return;

        raw_publish_result(
            RAW_ERR_INTERNAL, 0u);

        break;
    }
}

//
// Main Core0 service polling.
//
void raw_service_poll(void) {
    if (!raw.initialized)
        return;

    switch (raw.state) {

    case RAW_STATE_IDLE:

        if (raw_flag_load(&raw_shared.trigger) != 0u)
            raw.state = RAW_STATE_ACCEPT;

        break;

    case RAW_STATE_ACCEPT:

        raw_accept();
        break;

    case RAW_STATE_EXECUTE:

        raw_execute_poll();
        break;

    case RAW_STATE_WAIT_RESULT_ACK:

        if (raw_flag_load(&raw_shared.result) == 0u)
            raw.state = RAW_STATE_RELEASE;

        break;

    case RAW_STATE_RELEASE:

        raw_flag_store(&raw_shared.ack, 0u);

        raw.exec_state = RAW_EXEC_BEGIN;
        raw.state = RAW_STATE_IDLE;

        //
        // TRIGGER must be cleared last.
        // Return buffer ownership to Core1.
        //
        raw_flag_store(&raw_shared.trigger, 0u);
        break;

    default:
        panic("Invalid RAW service state");
        break;
    }
}