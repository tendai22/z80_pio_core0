//
// raw_client.c
//
// Core1 synchronous RAW Flash client.
//
// Single caller: Core1.
// Not reentrant.
//

#include <stdbool.h>
#include <stdint.h>

#include "pico/stdlib.h"

#include "raw_client.h"

//
// Core1 private session information.
//
static bool session_active;

static uint32_t session_drive;

static uint32_t last_detail;

//
// Execute one complete RAW transaction.
//
static uint32_t raw_request(
    uint32_t command,
    uint32_t drive,
    uint32_t offset,
    uint32_t length)
{
    last_detail = 0u;

    //
    // Previous transaction must be complete.
    //
    if (raw_flag_load(&raw_shared.trigger) != 0u ||
        raw_flag_load(&raw_shared.ack) != 0u ||
        raw_flag_load(&raw_shared.result) != 0u) {

        return RAW_ERR_BUSY;
    }

    //
    // Publish request parameters.
    //
    raw_shared.command = command;
    raw_shared.drive = drive;
    raw_shared.offset = offset;
    raw_shared.length = length;

    //
    // Release store publishes parameters
    // and WRITE data to Core0.
    //
    raw_flag_store(
        &raw_shared.trigger, 1u);

    //
    // Wait for request acceptance.
    //
    while (raw_flag_load(
               &raw_shared.ack) == 0u) {

        tight_loop_contents();
    }

    //
    // Wait for completion.
    //
    while (raw_flag_load(
               &raw_shared.result) == 0u) {

        tight_loop_contents();
    }

    //
    // Acquire load of RESULT guarantees
    // visibility of ERROR and DETAIL.
    //
    uint32_t error = raw_shared.error;

    last_detail = raw_shared.detail;

    //
    // Acknowledge completion.
    //
    raw_flag_store(
        &raw_shared.result, 0u);

    //
    // Wait until Core0 returns ownership
    // of the shared buffer.
    //
    while (raw_flag_load(
               &raw_shared.trigger) != 0u) {

        tight_loop_contents();
    }

    //
    // ACK must already have been cleared.
    //
    if (raw_flag_load(&raw_shared.ack) != 0u ||
        raw_flag_load(&raw_shared.result) != 0u) {

        last_detail = 0u;

        return RAW_ERR_INTERNAL;
    }

    return error;
}

//
// Acquire RAW session.
//
uint32_t raw_acquire(uint32_t drive)
{
    last_detail = 0u;

    if (session_active)
        return RAW_ERR_BUSY;

    uint32_t error = raw_request(
        RAW_CMD_ACQUIRE,
        drive,
        0u,
        0u);

    if (error == RAW_ERR_OK) {

        session_drive = drive;
        session_active = true;
    }

    return error;
}

//
// Release RAW session.
//
uint32_t raw_release(void)
{
    last_detail = 0u;

    if (!session_active)
        return RAW_ERR_OWNER;

    uint32_t error = raw_request(
        RAW_CMD_RELEASE,
        session_drive,
        0u,
        0u);

    if (error == RAW_ERR_OK) {

        session_active = false;
        session_drive = 0u;
    }

    return error;
}

//
// Read from selected partition.
//
uint32_t raw_read(uint32_t offset,
                  uint32_t length)
{
    last_detail = 0u;

    if (!session_active)
        return RAW_ERR_OWNER;

    return raw_request(
        RAW_CMD_READ,
        session_drive,
        offset,
        length);
}

//
// Write to selected partition.
//
uint32_t raw_write(uint32_t offset,
                   uint32_t length)
{
    last_detail = 0u;

    if (!session_active)
        return RAW_ERR_OWNER;

    return raw_request(
        RAW_CMD_WRITE,
        session_drive,
        offset,
        length);
}

//
// Return detail of last API result.
//
uint32_t raw_get_detail(void)
{
    return last_detail;
}

//
// Check the active RAW session.
//
bool raw_session_matches(uint32_t drive)
{
    return session_active &&
           session_drive == drive;
}
