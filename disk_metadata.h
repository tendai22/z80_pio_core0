//
// disk_metadata.h
//

#ifndef DISK_METADATA_H
#define DISK_METADATA_H

#include <stdint.h>

#include "conf.h"

#define DISK_IMAGE_SIZE_UNIT       128u
#define DISK_METADATA_FILENAME_MAX  15u

//
// Logical disk metadata.
//
// This structure is not serialized directly.
//
typedef struct {

    uint32_t size;

    char filename[
        DISK_METADATA_FILENAME_MAX + 1u];

} disk_metadata_t;

//
// Metadata operation result.
//
typedef enum {

    DISK_METADATA_OK          = 0,
    DISK_METADATA_EMPTY       = 1,
    DISK_METADATA_INVALID     = 2,
    DISK_METADATA_ERR_PARAM   = 3,
    DISK_METADATA_ERR_READ    = 4,
    DISK_METADATA_ERR_WRITE   = 5,
    DISK_METADATA_ERR_SESSION = 6

} disk_metadata_result_t;

//
// Validate logical metadata.
//
disk_metadata_result_t disk_metadata_validate(
    uint32_t drive,
    const disk_metadata_t *metadata);

//
// Encode metadata into a 32-byte record.
//
// On failure, buffer remains unchanged.
//
disk_metadata_result_t disk_metadata_encode(
    uint32_t drive,
    const disk_metadata_t *metadata,
    uint8_t buffer[DISK_METADATA_SIZE]);

//
// Decode a 32-byte metadata record.
//
// On failure, metadata remains unchanged.
//
disk_metadata_result_t disk_metadata_decode(
    uint32_t drive,
    const uint8_t buffer[DISK_METADATA_SIZE],
    disk_metadata_t *metadata);

#endif // DISK_METADATA_H
