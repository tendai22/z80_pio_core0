//
// flp_service.c
//
// Core0 virtual floppy shared register service.
//

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "hardware/sync.h"

#include "flp_service.h"
#include "flp_protocol.h"
#include "io_shared.h"
#include "pt_qmi_floppy.h"
#include "z80_pio_internal.h"
#include "flash_owner.h"

//
// CP/M IBM 3740 geometry.
//
#define FLP_DRIVE_COUNT     2u
#define FLP_TRACK_COUNT    77u
#define FLP_SECTOR_COUNT   26u
#define FLP_SECTOR_SIZE   128u

#define FLP_MEMORY_SIZE 65536u

//
// Service states.
//
typedef enum {
    FLP_STATE_IDLE = 0,
    FLP_STATE_ACCEPT,
    FLP_STATE_EXECUTE,
    FLP_STATE_WAIT_RESULT_ACK,
    FLP_STATE_RELEASE
} flp_service_state_t;

//
// Core0-owned context.
//
typedef struct {
    flp_service_state_t state;

    uint8_t command;
    uint8_t drive;
    uint8_t head;
    uint8_t track;
    uint8_t sector;

    uint16_t dma_address;
    uint32_t lba;

    uint8_t error;

    uint8_t sector_buffer[FLP_SECTOR_SIZE];

} flp_service_context_t;

static flp_service_context_t flp;
static bool initialized;

//
// Initialize virtual floppy service.
//
// Call after qmi_init() and io_shared_init(),
// before starting Core1.
//
bool flp_service_init(void) {

    if (!flp_service_is_idle())
        return false;

    if (!pt_floppy_issue_ready())
        return false;

    initialized = false;

    sector_size[0] = FLP_SECTOR_SIZE;
    sector_size[1] = FLP_SECTOR_SIZE;

    if (!pt_qmi_floppy_init())
        return false;

    memset(&flp, 0, sizeof(flp));

    flp.state = FLP_STATE_IDLE;

    initialized = true;

    return true;
}

//
// Check service idle state.
//
bool flp_service_is_idle(void) {

    return flp.state == FLP_STATE_IDLE &&
           IO_VOLATILE(FLP_TRIGGER) == 0u &&
           IO_VOLATILE(FLP_ACK) == 0u &&
           IO_VOLATILE(FLP_RESULT) == 0u &&
           pt_floppy_issue_ready();
}

//
// Capture request parameters.
//
static void flp_capture_request(void) {

    flp.command = IO_VOLATILE(FLP_COMMAND);
    flp.drive   = IO_VOLATILE(FLP_DRIVE_NO);
    flp.head    = IO_VOLATILE(FLP_HEAD_NO);
    flp.track   = IO_VOLATILE(FLP_TRACK_NO);
    flp.sector  = IO_VOLATILE(FLP_SECTOR_NO);

    flp.dma_address =
        (uint16_t)(
            ((uint16_t)IO_VOLATILE(FLP_BUFFER_H) << 8) |
             (uint16_t)IO_VOLATILE(FLP_BUFFER_L));

    flp.error = FLP_ERR_OK;
}

//
// Validate request and calculate LBA.
//
static uint8_t flp_validate_request(void) {

    // Command validation.
    if (flp.command != FLP_CMD_READ &&
        flp.command != FLP_CMD_WRITE) {

        return FLP_ERR_COMMAND;
    }

    // Drive validation.
    if (flp.drive >= FLP_DRIVE_COUNT) {

        return FLP_ERR_DRIVE;
    }

    // CHS validation.
    if (flp.head != 0u ||
        flp.track >= FLP_TRACK_COUNT ||
        flp.sector == 0u ||
        flp.sector > FLP_SECTOR_COUNT) {

        return FLP_ERR_CHS;
    }

    // DMA buffer validation.
    if ((uint32_t)flp.dma_address +
            FLP_SECTOR_SIZE > FLP_MEMORY_SIZE) {

        return FLP_ERR_BUFFER;
    }

    // CHS -> LBA.
    flp.lba =
        (uint32_t)flp.track * FLP_SECTOR_COUNT +
        (uint32_t)flp.sector - 1u;

    // Additional lower-layer geometry check.
    if (flp.lba >= drive_size[flp.drive]) {

        return FLP_ERR_CHS;
    }

    return FLP_ERR_OK;
}

//
// Publish completion.
//
// All completion paths converge here.
//
static void flp_publish_result(uint8_t error) {

    flp.error = error;

    IO_VOLATILE(FLP_ERROR) = error;

    // Publish DMA data and error before RESULT.
    __dmb();

    IO_VOLATILE(FLP_RESULT) = 1u;

    flp.state = FLP_STATE_WAIT_RESULT_ACK;
}

//
// Issue lower-layer operation.
//
static bool flp_issue_request(void) {

    if (!pt_floppy_issue_ready())
        return false;

    if (flp.command == FLP_CMD_READ) {

        return pt_issue_floppy_read(
            flp.drive,
            flp.lba,
            flp.sector_buffer);
    }

    // WRITE:
    // Capture Z80 memory before starting the operation.
    memcpy(
        flp.sector_buffer,
        &mem[flp.dma_address],
        FLP_SECTOR_SIZE);

    return pt_issue_floppy_write(
        flp.drive,
        flp.lba,
        flp.sector_buffer);
}

//
// Core0 polling service.
//
void flp_service_poll(void) {

    if (!initialized)
        return;

    switch (flp.state) {

    //
    // IDLE: Wait for a new request.
    //
    case FLP_STATE_IDLE:

        if (IO_VOLATILE(FLP_TRIGGER) == 0u)
            break;

        // Acquire published request.
        __dmb();

        flp.state = FLP_STATE_ACCEPT;

        break;

    //
    // ACCEPT: Capture and validate request.
    //
    case FLP_STATE_ACCEPT:

        flp_capture_request();

        IO_VOLATILE(FLP_RESULT) = 0u;
        IO_VOLATILE(FLP_ERROR) = FLP_ERR_OK;

        __dmb();

        IO_VOLATILE(FLP_ACK) = 1u;

        //
        // Reject floppy requests during RAW sessions.
        //
        if (flash_owner_get() == FLASH_OWNER_RAW) {
            flp_publish_result(FLP_ERR_BUSY);
            break;
        }

        flp.error = flp_validate_request();

        if (flp.error != FLP_ERR_OK) {

            flp_publish_result(flp.error);
            break;
        }

        if (!flp_issue_request()) {

            flp_publish_result(FLP_ERR_INTERNAL);
            break;
        }

        flp.state = FLP_STATE_EXECUTE;

        break;

    //
    // EXECUTE: Wait for lower-layer completion.
    //
    case FLP_STATE_EXECUTE:

        if (!pt_floppy_is_done())
            break;

        if (!pt_floppy_issue_ready())
            break;

        //
        // Read and clear lower-layer error once.
        //
        int error = pt_floppy_error_code();

        if (error != PT_FLOPPY_RESULT_OK) {

            flp_publish_result(
                flp.command == FLP_CMD_READ
                    ? FLP_ERR_READ
                    : FLP_ERR_WRITE);

            break;
        }

        //
        // READ:
        // Copy data to Z80 memory only on success.
        //
        if (flp.command == FLP_CMD_READ) {

            memcpy(
                &mem[flp.dma_address],
                flp.sector_buffer,
                FLP_SECTOR_SIZE);
        }

        flp_publish_result(FLP_ERR_OK);

        break;

    //
    // WAIT_RESULT_ACK:
    // Wait until Core1 consumes the result.
    //
    case FLP_STATE_WAIT_RESULT_ACK:

        if (IO_VOLATILE(FLP_RESULT) != 0u)
            break;

        __dmb();

        flp.state = FLP_STATE_RELEASE;

        break;

    //
    // RELEASE: Retire the completed request.
    //
    case FLP_STATE_RELEASE:

        IO_VOLATILE(FLP_ACK) = 0u;

        __dmb();

        flp.state = FLP_STATE_IDLE;

        // TRIGGER must be cleared last.
        IO_VOLATILE(FLP_TRIGGER) = 0u;

        break;
    }
}

//
// Recover an outstanding request after Z80 stop.
//
// Core0 only.
//
// Preconditions:
//   - Core1 has completed the Z80 stop sequence.
//   - Z80 restart is not permitted during recovery.
//   - Core0 continues polling all lower layers.
//
// Return:
//   true  : Recovery completed.
//   false : Recovery still in progress.
//
bool flp_service_recover_poll(void) {

    if (z80_get_state() != Z80_STATE_STOPPED)
        return false;

    if (!initialized)
        return false;

    //
    // Consume a completed result on behalf of Core1.
    //
    if (IO_VOLATILE(FLP_RESULT) != 0u) {

        __dmb();

        //
        // Discard the result of the interrupted
        // Z80 operation.
        //
        IO_VOLATILE(FLP_RESULT) = 0u;
    }

    //
    // The normal service state machine will
    // release ACK and TRIGGER.
    //
    return flp_service_is_idle();
}
