//
// disk_metadata.c
//
// Disk metadata validation / encoding / decoding.
//

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "disk_metadata.h"
#include "crc16.h"
#include "parse_utils.h"
#include "raw_protocol.h"
#include "raw_client.h"

#define METADATA_MAGIC       "FD1:"
#define METADATA_MAGIC_LEN   (sizeof(METADATA_MAGIC) - 1u)
#define METADATA_CRC_HEX_LEN 4u
#define METADATA_PADDING     0xFFu
#define METADATA_SIZE_DIGITS 6u

//
// Maximum logical image size.
//
#define METADATA_MAX_IMAGE_SIZE(capacity) \
    (((capacity) - DISK_METADATA_SIZE) / \
     DISK_IMAGE_SIZE_UNIT * DISK_IMAGE_SIZE_UNIT)

//
// Physical partition capacities.
//
static const uint32_t drive_capacity[NUM_DRIVE] = {
    DRIVE_A_SIZE,
    DRIVE_B_SIZE
};

//
// Compile-time configuration checks.
//
_Static_assert(
    NUM_DRIVE == 2u,
    "Unsupported drive count");

_Static_assert(
    DISK_METADATA_SIZE > 0u &&
    DISK_METADATA_SIZE <= RAW_BLOCK_SIZE,
    "Invalid metadata size");

_Static_assert(
    DRIVE_A_SIZE >= RAW_BLOCK_SIZE &&
    DRIVE_A_SIZE > DISK_METADATA_SIZE &&
    DRIVE_A_SIZE % RAW_BLOCK_SIZE == 0u,
    "Invalid drive A capacity");

_Static_assert(
    DRIVE_B_SIZE >= RAW_BLOCK_SIZE &&
    DRIVE_B_SIZE > DISK_METADATA_SIZE &&
    DRIVE_B_SIZE % RAW_BLOCK_SIZE == 0u,
    "Invalid drive B capacity");

_Static_assert(
    RAW_BLOCK_SIZE % DISK_IMAGE_SIZE_UNIT == 0u,
    "Invalid image size unit");

_Static_assert(
    METADATA_MAX_IMAGE_SIZE(DRIVE_A_SIZE)
        <= 999999u,
    "Drive A image size exceeds six digits");

_Static_assert(
    METADATA_MAX_IMAGE_SIZE(DRIVE_B_SIZE)
        <= 999999u,
    "Drive B image size exceeds six digits");

_Static_assert(
    METADATA_MAGIC_LEN +
    METADATA_SIZE_DIGITS +
    1u +
    DISK_METADATA_FILENAME_MAX +
    1u +
    METADATA_CRC_HEX_LEN +
    1u <= DISK_METADATA_SIZE,
    "Metadata record exceeds reserved area");

//
// Check drive number.
//
static bool metadata_drive_valid(uint32_t drive)
{
    return drive < NUM_DRIVE;
}

//
// Check logical image size.
//
// The drive number must already be validated.
//
static bool metadata_size_valid(
    uint32_t drive,
    uint32_t size)
{
    uint32_t max_size =
        METADATA_MAX_IMAGE_SIZE(
            drive_capacity[drive]);

    return size != 0u &&
           size <= max_size &&
           size % DISK_IMAGE_SIZE_UNIT == 0u;
}

//
// Check a filename character.
//
static bool metadata_filename_char_valid(
    uint8_t c)
{
    return (c >= 'A' && c <= 'Z') ||
           (c >= 'a' && c <= 'z') ||
           (c >= '0' && c <= '9') ||
           c == '.' ||
           c == '-' ||
           c == '_';
}

//
// Validate a bounded NUL-terminated filename.
//
// Empty filename is permitted.
//
static bool metadata_filename_valid(
    const char *filename)
{
    for (size_t i = 0;
         i <= DISK_METADATA_FILENAME_MAX;
         ++i) {

        uint8_t c = (uint8_t)filename[i];

        if (c == '\0') {

            return true;
        }

        if (i == DISK_METADATA_FILENAME_MAX ||
            !metadata_filename_char_valid(c)) {

            return false;
        }
    }

    return false;
}

//
// Encode an unsigned decimal integer.
//
// No leading zeros.
// No terminating NUL is written.
//
// The caller guarantees sufficient space.
//
static size_t metadata_encode_decimal(
    uint8_t *buffer,
    uint32_t value)
{
    uint8_t reversed[METADATA_SIZE_DIGITS];

    size_t length = 0u;

    do {

        reversed[length++] =
            (uint8_t)('0' + value % 10u);

        value /= 10u;

    } while (value != 0u);

    for (size_t i = 0;
         i < length;
         ++i) {

        buffer[i] =
            reversed[length - 1u - i];
    }

    return length;
}

//
// Encode CRC16 as four uppercase hex digits.
//
static void metadata_encode_crc(
    uint8_t *buffer,
    uint16_t crc)
{
    static const char hex[] =
        "0123456789ABCDEF";

    for (size_t i = 0;
         i < METADATA_CRC_HEX_LEN;
         ++i) {

        unsigned int shift =
            (unsigned int)(
                (METADATA_CRC_HEX_LEN - 1u - i)
                * 4u);

        buffer[i] = (uint8_t)hex[
            ((uint32_t)crc >> shift) & 0x0Fu];
    }
}

//
// Decode one ASCII hex digit.
//
static bool metadata_hex_digit(
    uint8_t c,
    uint8_t *digit)
{
    if (c >= '0' && c <= '9') {

        *digit = (uint8_t)(c - '0');

    } else if (c >= 'A' && c <= 'F') {

        *digit = (uint8_t)(c - 'A' + 10u);

    } else if (c >= 'a' && c <= 'f') {

        *digit = (uint8_t)(c - 'a' + 10u);

    } else {

        return false;
    }

    return true;
}

//
// Decode four ASCII hex digits.
//
static bool metadata_decode_crc(
    const uint8_t *buffer,
    uint16_t *crc)
{
    uint16_t result = 0u;

    for (size_t i = 0;
         i < METADATA_CRC_HEX_LEN;
         ++i) {

        uint8_t digit;

        if (!metadata_hex_digit(
                buffer[i], &digit)) {

            return false;
        }

        result = (uint16_t)(
            ((uint32_t)result << 4) | digit);
    }

    *crc = result;

    return true;
}

//
// Validate logical metadata.
//
disk_metadata_result_t disk_metadata_validate(
    uint32_t drive,
    const disk_metadata_t *metadata)
{
    if (!metadata_drive_valid(drive) ||
        metadata == NULL) {

        return DISK_METADATA_ERR_PARAM;
    }

    if (!metadata_size_valid(
            drive, metadata->size)) {

        return DISK_METADATA_INVALID;
    }

    if (!metadata_filename_valid(
            metadata->filename)) {

        return DISK_METADATA_INVALID;
    }

    return DISK_METADATA_OK;
}

//
// Encode logical metadata.
//
disk_metadata_result_t disk_metadata_encode(
    uint32_t drive,
    const disk_metadata_t *metadata,
    uint8_t buffer[DISK_METADATA_SIZE])
{
    if (buffer == NULL) {

        return DISK_METADATA_ERR_PARAM;
    }

    disk_metadata_result_t result =
        disk_metadata_validate(
            drive, metadata);

    if (result != DISK_METADATA_OK) {

        return result;
    }

    //
    // Construct the complete record locally.
    //
    uint8_t encoded[DISK_METADATA_SIZE];

    memset(
        encoded,
        METADATA_PADDING,
        sizeof(encoded));

    size_t pos = 0u;

    //
    // MAGIC.
    //
    memcpy(
        &encoded[pos],
        METADATA_MAGIC,
        METADATA_MAGIC_LEN);

    pos += METADATA_MAGIC_LEN;

    //
    // SIZE.
    //
    pos += metadata_encode_decimal(
        &encoded[pos],
        metadata->size);

    encoded[pos++] = ',';

    //
    // FILENAME.
    //
    size_t filename_length =
        strlen(metadata->filename);

    memcpy(
        &encoded[pos],
        metadata->filename,
        filename_length);

    pos += filename_length;

    //
    // CRC covers the original ASCII prefix,
    // excluding the final comma.
    //
    uint16_t crc =
        crc16_compute(encoded, pos);

    encoded[pos++] = ',';

    metadata_encode_crc(
        &encoded[pos], crc);

    pos += METADATA_CRC_HEX_LEN;

    //
    // Terminate the ASCII record.
    // Remaining bytes are already FF.
    //
    encoded[pos] = '\0';

    //
    // Publish only on success.
    //
    memcpy(
        buffer,
        encoded,
        sizeof(encoded));

    return DISK_METADATA_OK;
}

//
// Decode a metadata record.
//
disk_metadata_result_t disk_metadata_decode(
    uint32_t drive,
    const uint8_t buffer[DISK_METADATA_SIZE],
    disk_metadata_t *metadata)
{
    if (!metadata_drive_valid(drive) ||
        buffer == NULL ||
        metadata == NULL) {

        return DISK_METADATA_ERR_PARAM;
    }

    //
    // Only an entirely erased record is EMPTY.
    //
    bool empty = true;

    for (size_t i = 0;
         i < DISK_METADATA_SIZE;
         ++i) {

        if (buffer[i] != METADATA_PADDING) {

            empty = false;
            break;
        }
    }

    if (empty) {

        return DISK_METADATA_EMPTY;
    }

    //
    // Find the terminating NUL within the record.
    //
    size_t end = 0u;

    while (end < DISK_METADATA_SIZE &&
           buffer[end] != '\0') {

        ++end;
    }

    if (end == DISK_METADATA_SIZE) {

        return DISK_METADATA_INVALID;
    }

    //
    // Minimum record:
    // MAGIC + one SIZE digit + comma +
    // empty filename + comma + CRC16.
    //
    if (end < METADATA_MAGIC_LEN +
              1u + 1u + 1u +
              METADATA_CRC_HEX_LEN) {

        return DISK_METADATA_INVALID;
    }

    //
    // All bytes after NUL must be FF.
    //
    for (size_t i = end + 1u;
         i < DISK_METADATA_SIZE;
         ++i) {

        if (buffer[i] != METADATA_PADDING) {

            return DISK_METADATA_INVALID;
        }
    }

    //
    // Validate MAGIC.
    //
    if (memcmp(
            buffer,
            METADATA_MAGIC,
            METADATA_MAGIC_LEN) != 0) {

        return DISK_METADATA_INVALID;
    }

    //
    // Locate the SIZE delimiter.
    //
    size_t size_begin = METADATA_MAGIC_LEN;
    size_t size_end = size_begin;

    while (size_end < end &&
           buffer[size_end] != ',') {

        ++size_end;
    }

    if (size_end == end) {

        return DISK_METADATA_INVALID;
    }

    //
    // Build the decoded metadata locally.
    //
    disk_metadata_t decoded = {0};

    if (!parse_decimal_u32(
            (const char *)&buffer[size_begin],
            size_end - size_begin,
            &decoded.size)) {

        return DISK_METADATA_INVALID;
    }

    //
    // Locate the FILENAME delimiter.
    //
    size_t filename_begin = size_end + 1u;
    size_t filename_end = filename_begin;

    while (filename_end < end &&
           buffer[filename_end] != ',') {

        ++filename_end;
    }

    if (filename_end == end) {

        return DISK_METADATA_INVALID;
    }

    size_t filename_length =
        filename_end - filename_begin;

    if (filename_length >
            DISK_METADATA_FILENAME_MAX) {

        return DISK_METADATA_INVALID;
    }

    memcpy(
        decoded.filename,
        &buffer[filename_begin],
        filename_length);

    decoded.filename[filename_length] = '\0';

    //
    // Exactly four CRC hex digits must follow
    // the final comma.
    //
    size_t crc_begin = filename_end + 1u;

    if (end - crc_begin !=
            METADATA_CRC_HEX_LEN) {

        return DISK_METADATA_INVALID;
    }

    uint16_t stored_crc;

    if (!metadata_decode_crc(
            &buffer[crc_begin],
            &stored_crc)) {

        return DISK_METADATA_INVALID;
    }

    //
    // Validate logical SIZE and FILENAME.
    //
    disk_metadata_result_t result =
        disk_metadata_validate(
            drive, &decoded);

    if (result != DISK_METADATA_OK) {

        return result;
    }

    //
    // Compute CRC over the original ASCII bytes,
    // not over a re-encoded record.
    //
    uint16_t computed_crc =
        crc16_compute(
            buffer,
            filename_end);

    if (computed_crc != stored_crc) {

        return DISK_METADATA_INVALID;
    }

    //
    // Publish only on success.
    //
    *metadata = decoded;

    return DISK_METADATA_OK;
}

//
// -----------------------------------------------------------------------------
// Flash metadata access.
//
// Core1 only.
// The caller owns the RAW session.
// Not reentrant.
// -----------------------------------------------------------------------------
//

//
// Initialize optional error information.
//
static void metadata_error_init(
    disk_metadata_error_t *error)
{
    if (error != NULL) {

        error->raw_error = 0u;
        error->raw_detail = 0u;
    }
}

//
// Capture RAW error information.
//
// Call immediately after a failed RAW operation,
// before issuing another RAW request.
//
static void metadata_error_capture(
    disk_metadata_error_t *error,
    uint32_t raw_error)
{
    if (error != NULL) {

        error->raw_error = raw_error;
        error->raw_detail = raw_get_detail();
    }
}

//
// Return the offset of the final RAW block.
//
// The drive number must already be validated.
//
static uint32_t metadata_block_offset(
    uint32_t drive)
{
    return drive_capacity[drive]
           - RAW_BLOCK_SIZE;
}

//
// Return the metadata position within
// the final RAW block.
//
static uint32_t metadata_block_position(void)
{
    return RAW_BLOCK_SIZE
           - DISK_METADATA_SIZE;
}

//
// Replace the metadata record.
//
// Preconditions:
//   - drive is valid.
//   - matching RAW session is active.
//   - data points to DISK_METADATA_SIZE bytes.
//   - data does not overlap raw_buffer.
//   - error information is initialized.
//
// Preserve all bytes outside the metadata area
// on successful completion.
//
// No session acquisition or release is performed.
//
static disk_metadata_result_t metadata_replace(
    uint32_t drive,
    const uint8_t data[DISK_METADATA_SIZE],
    disk_metadata_error_t *error)
{
    uint32_t block_offset =
        metadata_block_offset(drive);

    uint32_t metadata_pos =
        metadata_block_position();

    //
    // Read the entire final block.
    //
    uint32_t raw_error =
        raw_read(
            block_offset,
            RAW_BLOCK_SIZE);

    if (raw_error != RAW_ERR_OK) {

        metadata_error_capture(
            error, raw_error);

        return DISK_METADATA_ERR_READ;
    }

    //
    // Skip ERASE / PROGRAM / VERIFY
    // if the complete metadata record
    // is already identical.
    //
    if (memcmp(
            &raw_buffer[metadata_pos],
            data,
            DISK_METADATA_SIZE) == 0) {

        return DISK_METADATA_OK;
    }

    //
    // Replace only the metadata area.
    //
    memcpy(
        &raw_buffer[metadata_pos],
        data,
        DISK_METADATA_SIZE);

    //
    // Write the entire final block.
    //
    // The RAW service performs:
    //   ERASE
    //   PROGRAM
    //   READ-back
    //   CRC32 verification
    //
    raw_error =
        raw_write(
            block_offset,
            RAW_BLOCK_SIZE);

    if (raw_error != RAW_ERR_OK) {

        metadata_error_capture(
            error, raw_error);

        return DISK_METADATA_ERR_WRITE;
    }

    return DISK_METADATA_OK;
}

//
// Read disk metadata.
//
disk_metadata_result_t disk_metadata_read(
    uint32_t drive,
    disk_metadata_t *metadata,
    disk_metadata_error_t *error)
{
    metadata_error_init(error);

    //
    // Validate parameters.
    //
    if (!metadata_drive_valid(drive) ||
        metadata == NULL) {

        return DISK_METADATA_ERR_PARAM;
    }

    //
    // Check the caller's RAW session.
    //
    if (!raw_session_matches(drive)) {

        return DISK_METADATA_ERR_SESSION;
    }

    //
    // Read the final RAW block.
    //
    uint32_t raw_error =
        raw_read(
            metadata_block_offset(drive),
            RAW_BLOCK_SIZE);

    if (raw_error != RAW_ERR_OK) {

        metadata_error_capture(
            error, raw_error);

        return DISK_METADATA_ERR_READ;
    }

    //
    // Decode directly from raw_buffer.
    //
    // The existing Decode function preserves
    // the output metadata on failure.
    //
    return disk_metadata_decode(
        drive,
        &raw_buffer[metadata_block_position()],
        metadata);
}

//
// Write disk metadata.
//
disk_metadata_result_t disk_metadata_write(
    uint32_t drive,
    const disk_metadata_t *metadata,
    disk_metadata_error_t *error)
{
    metadata_error_init(error);

    //
    // Validate parameters.
    //
    if (!metadata_drive_valid(drive) ||
        metadata == NULL) {

        return DISK_METADATA_ERR_PARAM;
    }

    //
    // Check the caller's RAW session.
    //
    if (!raw_session_matches(drive)) {

        return DISK_METADATA_ERR_SESSION;
    }

    //
    // Encode before accessing Flash.
    //
    // Invalid metadata must not cause
    // any RAW operation.
    //
    uint8_t encoded[DISK_METADATA_SIZE];

    disk_metadata_result_t result =
        disk_metadata_encode(
            drive,
            metadata,
            encoded);

    if (result != DISK_METADATA_OK) {

        return result;
    }

    //
    // Replace the metadata record.
    //
    return metadata_replace(
        drive,
        encoded,
        error);
}

//
// Invalidate disk metadata.
//
disk_metadata_result_t disk_metadata_invalidate(
    uint32_t drive,
    disk_metadata_error_t *error)
{
    metadata_error_init(error);

    //
    // Validate parameters.
    //
    if (!metadata_drive_valid(drive)) {

        return DISK_METADATA_ERR_PARAM;
    }

    //
    // Check the caller's RAW session.
    //
    if (!raw_session_matches(drive)) {

        return DISK_METADATA_ERR_SESSION;
    }

    //
    // Construct an erased metadata record.
    //
    uint8_t erased[DISK_METADATA_SIZE];

    memset(
        erased,
        METADATA_PADDING,
        sizeof(erased));

    //
    // Replace the metadata record.
    //
    return metadata_replace(
        drive,
        erased,
        error);
}

#undef METADATA_MAX_IMAGE_SIZE
