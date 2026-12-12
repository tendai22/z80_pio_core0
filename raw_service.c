//
// raw_service.c
//
// Core0 RAW Flash service.
//
// Step 7-5-3-2:
//   ACQUIRE / RELEASE / READ
//   WRITE is not supported yet.
//

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "pico/stdlib.h"

#include "conf.h"
#include "raw_protocol.h"
#include "raw_service.h"

#include "flash_owner.h"
#include "flp_service.h"
#include "pt_qmi.h"
#include "pt_qmi_floppy.h"
#include "qmi_flash.h"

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

//
// Shared SRAM.
//
raw_shared_t raw_shared;

_Alignas(4)
uint8_t raw_buffer[RAW_BLOCK_SIZE];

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
    RAW_EXEC_READ_WAIT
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
} raw_context_t;

static raw_context_t raw;

//
// Partition geometry.
//
// Same allocation rule as pt_qmi_floppy_init().
//
static const uint32_t raw_capacity[NUM_DRIVE] = {
    DRIVE_A_SIZE,
    DRIVE_B_SIZE
};

static const uint32_t raw_base[NUM_DRIVE] = {
    FLASH_SIZE - DRIVE_A_SIZE - DRIVE_B_SIZE,
    FLASH_SIZE - DRIVE_B_SIZE
};

//
// Initialize service.
//
// Call only during startup, before Core1 launch.
//
bool raw_service_init(void)
{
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
        if (sector_size[i] == 0u)
            return false;

        if (raw_capacity[i] % sector_size[i] != 0u)
            return false;

        if (drive_size[i] !=
            raw_capacity[i] / sector_size[i])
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
bool raw_service_is_idle(void)
{
    return raw.initialized &&
           raw.state == RAW_STATE_IDLE &&
           raw_flag_load(&raw_shared.trigger) == 0u &&
           raw_flag_load(&raw_shared.ack) == 0u &&
           raw_flag_load(&raw_shared.result) == 0u;
}

bool raw_service_has_session(void)
{
    return raw.session_active;
}

//
// Publish completion.
//
// All result data must be visible before RESULT=1.
//
static void raw_publish_result(
    uint32_t error,
    uint32_t detail)
{
    raw_shared.error = error;
    raw_shared.detail = detail;

    raw.state = RAW_STATE_WAIT_RESULT_ACK;

    raw_flag_store(&raw_shared.result, 1u);
}

//
// Capture request after acquiring TRIGGER.
//
static void raw_capture_request(void)
{
    raw.command = raw_shared.command;
    raw.drive   = raw_shared.drive;
    raw.offset  = raw_shared.offset;
    raw.length  = raw_shared.length;

    raw.exec_state = RAW_EXEC_BEGIN;
}

//
// ACQUIRE command.
//
static void raw_execute_acquire(void)
{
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
static void raw_execute_release(void)
{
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
static uint32_t raw_validate_access(void)
{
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
static void raw_execute_read(void)
{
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

    raw.exec_state = RAW_EXEC_READ_WAIT;
    raw.state = RAW_STATE_EXECUTE;
}

//
// Accept request.
//
static void raw_accept(void)
{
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
        //
        // MODE 28: No destructive operation.
        //
        raw_publish_result(RAW_ERR_COMMAND, 0u);
        break;

    default:
        raw_publish_result(RAW_ERR_COMMAND, 0u);
        break;
    }
}

//
// Poll execution.
//
// Lower Flash completion must be confirmed before
// publishing the result.
//
static void raw_execute_poll(void)
{
    switch (raw.exec_state) {

    case RAW_EXEC_READ_WAIT:

        if (!pt_is_done() ||
            !pt_issue_ready())
            return;

        {
            int detail = pt_error_code();

            if (detail != 0) {

                raw_publish_result(
                    RAW_ERR_READ,
                    (uint32_t)detail);

            } else {

                raw_publish_result(
                    RAW_ERR_OK, 0u);
            }
        }
        break;

    default:
        //
        // Unexpected internal state.
        // Do not publish completion while Flash is busy.
        //
        if (!pt_issue_ready())
            return;

        raw_publish_result(RAW_ERR_INTERNAL, 0u);
        break;
    }
}

//
// Main Core0 service polling.
//
void raw_service_poll(void)
{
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