// Core1 boot monitor and Intel HEX disk image loader.
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "boot_monitor.h"
#include "crc32.h"
#include "disk_metadata.h"
#include "flp_protocol.h"
#include "hardware/sync.h"
#include "io_shared.h"
#include "parse_utils.h"
#include "pico/stdlib.h"
#include "raw_client.h"
#include "vuart.h"
#include "xmodem.h"
#include "z80_pio_internal.h"

#define BM_DRIVE 0u
#define BM_TRACK_COUNT 77u
#define BM_SECTOR_COUNT 26u
#define BM_SECTOR_SIZE 128u
#define BM_DISK_SIZE (BM_TRACK_COUNT * BM_SECTOR_COUNT * BM_SECTOR_SIZE)
#define BM_DMA_ADDRESS 0x0000u
#define BM_RECORD_MAX (255u + 5u)
#define BM_LINE_MAX (1u + 2u * BM_RECORD_MAX)
//
// Console transmit timeout while holding
// a RAW session.
//
#define BM_TX_TIMEOUT_US 10000000u

typedef struct {
    bool valid;
    bool dirty;
    uint32_t lba;
    uint8_t data[BM_SECTOR_SIZE];
} bm_cache_t;

static bm_cache_t cache;
static char line[BM_LINE_MAX + 1u];
static uint8_t record[BM_RECORD_MAX];
static uint32_t hex_base;
static bool hex_active;
static bool hex_failed;
static bool recovery_required;
static bool skip_lf;
static uint32_t record_count;
static uint32_t byte_count;
static uint32_t sector_count;

static bool drive_a_boot_inhibited = false;

//
// Output one character through virtual USART.
//
// Core1 only.
// Blocking.
//

static void bm_putch(uint8_t ch) {

    while (!(vuart_read_status() & USART_TXRDY)) {
        tight_loop_contents();
    }

    vuart_write_data(ch);
}

static uint8_t bm_getch(void) {
    while (!(vuart_read_status() & USART_RXRDY)) {
        tight_loop_contents();
    }
    return vuart_read_data();
}

//
// Read and edit one input line.
//
// - Character echo.
// - BS / DEL: delete the last character.
// - CR / LF / CRLF: terminate the line.
// - Drain invalid or oversized lines completely.
//

static bool bm_getline(void) {

    size_t length = 0u;
    bool invalid = false;

    for (;;) {

        uint8_t ch = bm_getch();

        //
        // Ignore LF following CR.
        //

        if (skip_lf) {

            skip_lf = false;

            if (ch == '\n')
                continue;
        }

        //
        // End of line.
        //

        if (ch == '\r' || ch == '\n') {

            skip_lf = (ch == '\r');

            line[length] = '\0';

            bm_putch('\r');
            bm_putch('\n');

            return !invalid;
        }

        //
        // Backspace / DEL.
        //

        if (ch == 0x08u || ch == 0x7fu) {

            if (!invalid && length > 0u) {

                --length;

                //
                // Erase the last character
                // on the terminal screen.
                //

                bm_putch('\b');
                bm_putch(' ');
                bm_putch('\b');
            }

            continue;
        }

        //
        // Validate input character and buffer size.
        //

        if (ch < 0x20u ||
            ch > 0x7eu ||
            length >= BM_LINE_MAX) {
            if (!invalid) {
                vuprintf(
                    "\r\n[DEBUG] Invalid input:"
                    " ch=%02X length=%u\r\n",
                    (unsigned int)ch,
                    (unsigned int)length);
            }
            invalid = true;
            continue;
        }

        //
        // Append character and echo.
        //

        if (!invalid) {

            line[length++] = (char)ch;

            bm_putch(ch);
        }
    }
}

//
// RAW session release failure latch.
//
// Once set, further Flash access and
// Z80 startup must be prohibited.
//
static bool raw_release_failed = false;

//
// Split command line into arguments.
//
// ASCII space is the only delimiter.
// Leading, trailing and repeated spaces are ignored.
//
// The input buffer is modified.
// Returns -1 if too many arguments are found.
//
static int bm_split_args(
    char *text,
    char *argv[],
    size_t max_args) {
    size_t argc = 0u;
    char *p = text;

    while (*p != '\0') {

        // Skip delimiters.
        while (*p == ' ')
            ++p;

        if (*p == '\0')
            break;

        if (argc >= max_args)
            return -1;

        argv[argc++] = p;

        // Find the end of this argument.
        while (*p != '\0' && *p != ' ')
            ++p;

        if (*p != '\0')
            *p++ = '\0';
    }

    return (int)argc;
}

//
// Check whether a string consists only
// of ASCII decimal digits.
//
static bool bm_is_decimal_string(const char *text) {
    if (text == NULL || *text == '\0')
        return false;

    while (*text != '\0') {

        if (*text < '0' || *text > '9')
            return false;

        ++text;
    }

    return true;
}

//
// Maximum logical disk image size.
//
static uint32_t bm_max_image_size(uint32_t drive) {
    uint32_t capacity =
        (drive == 0u) ? DRIVE_A_SIZE : DRIVE_B_SIZE;

    return ((capacity - DISK_METADATA_SIZE) / DISK_IMAGE_SIZE_UNIT) * DISK_IMAGE_SIZE_UNIT;
}

//
// Validate and parse SIZE.
//
static xs_parse_result_t bm_xs_parse_size(
    const char *text,
    uint32_t drive,
    uint32_t *size) {
    uint32_t value;

    if (!parse_decimal_u32(
            text, strlen(text), &value))
        return XS_PARSE_ERR_SIZE_FORMAT;

    if (value == 0u ||
        value > bm_max_image_size(drive))
        return XS_PARSE_ERR_SIZE_RANGE;

    if (value % DISK_IMAGE_SIZE_UNIT != 0u)
        return XS_PARSE_ERR_SIZE_ALIGNMENT;

    *size = value;

    return XS_PARSE_OK;
}

//
// Validate and parse FILENAME.
//
// A single '*' clears the filename.
//
static xs_parse_result_t bm_xs_parse_filename(
    const char *text,
    const char **filename) {
    if (strcmp(text, "*") == 0) {

        *filename = "";

        return XS_PARSE_OK;
    }

    if (strlen(text) > DISK_METADATA_FILENAME_MAX)
        return XS_PARSE_ERR_FILENAME_LENGTH;

    for (const char *p = text; *p != '\0'; ++p) {

        char ch = *p;

        if ((ch >= 'A' && ch <= 'Z') ||
            (ch >= 'a' && ch <= 'z') ||
            (ch >= '0' && ch <= '9') ||
            ch == '.' ||
            ch == '-' ||
            ch == '_')
            continue;

        return XS_PARSE_ERR_FILENAME_CHAR;
    }

    *filename = text;

    return XS_PARSE_OK;
}

//
// Parse xs command.
//
// xs drive [SIZE] [FILENAME]
//
// On failure, args remains unchanged.
// The input buffer may be modified.
//
static xs_parse_result_t bm_xs_parse_args(char *text, xs_args_t *args) {
    if (text == NULL || args == NULL)
        return XS_PARSE_ERR_PARAM;

    char *argv[4];
    int argc = bm_split_args(text, argv, sizeof(argv) / sizeof(argv[0]));

    if (argc < 0)
        return XS_PARSE_ERR_ARG_COUNT;

    if (argc == 0)
        return XS_PARSE_ERR_COMMAND;

    if (strcmp(argv[0], "xs") != 0)
        return XS_PARSE_ERR_COMMAND;

    if (argc < 2)
        return XS_PARSE_ERR_ARG_COUNT;

    xs_args_t parsed = {0};

    //
    // Drive.
    //
    if (strcmp(argv[1], "a") == 0)
        parsed.drive = 0u;
    else if (strcmp(argv[1], "b") == 0)
        parsed.drive = 1u;
    else
        return XS_PARSE_ERR_DRIVE;

    xs_parse_result_t result;

    //
    // SIZE or FILENAME.
    //
    if (argc == 3) {

        if (bm_is_decimal_string(argv[2])) {
            result = bm_xs_parse_size(argv[2], parsed.drive, &parsed.size);
            if (result != XS_PARSE_OK)
                return result;

            parsed.size_specified = true;

        } else {
            result = bm_xs_parse_filename(argv[2], &parsed.filename);
            if (result != XS_PARSE_OK)
                return result;

            parsed.filename_specified = true;
        }
    }

    //
    // Explicit SIZE and FILENAME.
    //
    if (argc == 4) {
        result = bm_xs_parse_size(argv[2], parsed.drive, &parsed.size);

        if (result != XS_PARSE_OK)
            return result;

        parsed.size_specified = true;
        result = bm_xs_parse_filename(argv[3], &parsed.filename);
        if (result != XS_PARSE_OK)
            return result;

        parsed.filename_specified = true;
    }

    //
    // Publish only on success.
    //
    *args = parsed;
    return XS_PARSE_OK;
}

//
// Build new metadata from parsed xs arguments
// and existing metadata.
//
// No Flash access.
// No console output.
//
// old_metadata is required only when
// old_result == DISK_METADATA_OK.
//
// On failure, new_metadata remains unchanged.
//
static xs_build_result_t bm_xs_build_metadata(
    const xs_args_t *args,
    disk_metadata_result_t old_result,
    const disk_metadata_t *old_metadata,
    disk_metadata_t *new_metadata) {

    //
    // Validate parameters.
    //
    if (args == NULL ||
        new_metadata == NULL ||
        args->drive >= NUM_DRIVE)
        return XS_BUILD_ERR_PARAM;

    // Display-only requests are not build requests.
    if (!args->size_specified &&
        !args->filename_specified)
        return XS_BUILD_ERR_PARAM;

    if (args->filename_specified &&
        args->filename == NULL)
        return XS_BUILD_ERR_PARAM;

    disk_metadata_t metadata = {0};

    //
    // Initialize from existing metadata.
    //
    switch (old_result) {

    case DISK_METADATA_OK:

        if (old_metadata == NULL)
            return XS_BUILD_ERR_PARAM;

        metadata = *old_metadata;

        break;

    case DISK_METADATA_EMPTY:
    case DISK_METADATA_INVALID:

        if (!args->size_specified)
            return XS_BUILD_ERR_SIZE_REQUIRED;

        break;

    default:

        return XS_BUILD_ERR_OLD_STATUS;
    }

    //
    // Apply explicitly specified SIZE.
    //
    if (args->size_specified)
        metadata.size = args->size;

    //
    // Apply explicitly specified FILENAME.
    //
    if (args->filename_specified) {

        size_t length = strlen(args->filename);

        if (length > DISK_METADATA_FILENAME_MAX)
            return XS_BUILD_ERR_METADATA;

        memset(metadata.filename, 0,
               sizeof(metadata.filename));

        memcpy(metadata.filename,
               args->filename, length);
    }

    //
    // Validate the resulting metadata.
    //
    if (disk_metadata_validate(
            args->drive, &metadata) != DISK_METADATA_OK)
        return XS_BUILD_ERR_METADATA;

    //
    // Publish only on success.
    //
    *new_metadata = metadata;

    return XS_BUILD_OK;
}

//
// Execute xs command.
//
// Core1 only.
// Core0 must continuously poll RAW and CDC services.
//
// The input line may be modified.
//
// Returns true only when the requested operation
// and RAW session release both succeed.
//
static bool bm_xs_execute(char *text) {
    //
    // Check monitor state before parsing.
    //
    if (raw_release_failed) {

        vuprintf(
            "ERROR: RAW release failure latched.\r\n"
            "Flash access and Z80 startup disabled.\r\n");

        return false;
    }

    if (hex_active ||
        hex_failed ||
        recovery_required) {

        vuprintf(
            "ERROR: HEX transfer incomplete\r\n");

        return false;
    }

    //
    // Parse command arguments.
    //
    xs_args_t args;

    xs_parse_result_t parse_result =
        bm_xs_parse_args(text, &args);

    if (parse_result != XS_PARSE_OK) {

        switch (parse_result) {

        case XS_PARSE_ERR_ARG_COUNT:

            vuprintf(
                "Usage: xs drive [SIZE] [FILENAME]\r\n");
            break;

        case XS_PARSE_ERR_DRIVE:

            vuprintf(
                "ERROR: Drive must be a or b\r\n");
            break;

        case XS_PARSE_ERR_SIZE_FORMAT:

            vuprintf(
                "ERROR: SIZE must be decimal\r\n");
            break;

        case XS_PARSE_ERR_SIZE_RANGE:

            vuprintf(
                "ERROR: SIZE out of range\r\n"
                "Drive A: %lu - %lu bytes\r\n"
                "Drive B: %lu - %lu bytes\r\n",
                (unsigned long)DISK_IMAGE_SIZE_UNIT,
                (unsigned long)bm_max_image_size(0u),
                (unsigned long)DISK_IMAGE_SIZE_UNIT,
                (unsigned long)bm_max_image_size(1u));
            break;

        case XS_PARSE_ERR_SIZE_ALIGNMENT:

            vuprintf(
                "ERROR: SIZE must be a multiple of %lu\r\n",
                (unsigned long)DISK_IMAGE_SIZE_UNIT);
            break;

        case XS_PARSE_ERR_FILENAME_LENGTH:

            vuprintf(
                "ERROR: FILENAME maximum length is %lu\r\n",
                (unsigned long)DISK_METADATA_FILENAME_MAX);
            break;

        case XS_PARSE_ERR_FILENAME_CHAR:

            vuprintf(
                "ERROR: Invalid FILENAME character\r\n");
            break;

        default:

            vuprintf(
                "ERROR: xs argument error (%u)\r\n",
                (unsigned)parse_result);
            break;
        }

        return false;
    }

    const bool display_only =
        !args.size_specified &&
        !args.filename_specified;

    const char drive_name =
        (char)('A' + args.drive);

    //
    // Acquire RAW session.
    //
    uint32_t acquire_error =
        raw_acquire(args.drive);

    if (acquire_error != RAW_ERR_OK) {

        uint32_t acquire_detail =
            raw_get_detail();

        vuprintf(
            "ERROR: RAW ACQUIRE=%lu DETAIL=%lu\r\n",
            (unsigned long)acquire_error,
            (unsigned long)acquire_detail);

        return false;
    }

    //
    // From here, always release the RAW session.
    //
    disk_metadata_t old_metadata = {0};
    disk_metadata_t new_metadata = {0};

    disk_metadata_error_t read_error = {0};
    disk_metadata_error_t write_error = {0};

    xs_build_result_t build_result =
        XS_BUILD_OK;

    disk_metadata_result_t write_result =
        DISK_METADATA_OK;

    //
    // Read existing metadata.
    //
    disk_metadata_result_t old_result =
        disk_metadata_read(
            args.drive,
            &old_metadata,
            &read_error);

    const bool read_ok =
        old_result == DISK_METADATA_OK ||
        old_result == DISK_METADATA_EMPTY ||
        old_result == DISK_METADATA_INVALID;

    //
    // Build and write only for update requests.
    //
    if (read_ok && !display_only) {

        build_result =
            bm_xs_build_metadata(
                &args,
                old_result,
                &old_metadata,
                &new_metadata);

        if (build_result == XS_BUILD_OK) {

            write_result =
                disk_metadata_write(
                    args.drive,
                    &new_metadata,
                    &write_error);
        }
    }

    //
    // Release RAW session.
    //
    uint32_t release_error =
        raw_release();

    uint32_t release_detail =
        raw_get_detail();

    if (release_error != RAW_ERR_OK)
        raw_release_failed = true;

    //
    // Report results after release.
    //
    bool operation_ok = false;

    if (!read_ok) {

        vuprintf(
            "ERROR: Metadata READ=%u"
            " RAW=%lu DETAIL=%lu\r\n",
            (unsigned)old_result,
            (unsigned long)read_error.raw_error,
            (unsigned long)read_error.raw_detail);

    } else {

        //
        // Display current / previous metadata.
        //
        vuprintf(
            "Drive %c metadata:\r\n",
            drive_name);

        if (!display_only)
            vuprintf("Before:\r\n");

        switch (old_result) {

        case DISK_METADATA_OK:

            vuprintf(
                "Status   : VALID\r\n"
                "SIZE     : %lu bytes\r\n"
                "FILENAME : %s\r\n",
                (unsigned long)old_metadata.size,
                old_metadata.filename[0] != '\0'
                    ? old_metadata.filename
                    : "(none)");
            break;

        case DISK_METADATA_EMPTY:

            vuprintf(
                "Status   : EMPTY\r\n");
            break;

        case DISK_METADATA_INVALID:

            vuprintf(
                "Status   : INVALID\r\n");
            break;

        default:

            break;
        }

        if (display_only) {

            operation_ok = true;

        } else if (build_result != XS_BUILD_OK) {

            if (build_result ==
                XS_BUILD_ERR_SIZE_REQUIRED) {

                vuprintf(
                    "ERROR: SIZE required"
                    " for EMPTY or INVALID metadata\r\n");

            } else {

                vuprintf(
                    "ERROR: Metadata build=%u\r\n",
                    (unsigned)build_result);
            }

        } else if (write_result != DISK_METADATA_OK) {

            vuprintf(
                "ERROR: Metadata WRITE=%u"
                " RAW=%lu DETAIL=%lu\r\n",
                (unsigned)write_result,
                (unsigned long)write_error.raw_error,
                (unsigned long)write_error.raw_detail);

            if (write_result ==
                DISK_METADATA_ERR_WRITE) {

                vuprintf(
                    "WARNING: Last 4 KiB block"
                    " integrity not guaranteed.\r\n");
            }

        } else {

            //
            // Metadata update succeeded.
            //
            vuprintf(
                "After:\r\n"
                "Status   : VALID\r\n"
                "SIZE     : %lu bytes\r\n"
                "FILENAME : %s\r\n"
                "Metadata update: OK\r\n",
                (unsigned long)new_metadata.size,
                new_metadata.filename[0] != '\0'
                    ? new_metadata.filename
                    : "(none)");

            operation_ok = true;
        }
    }

    //
    // Report release failure independently
    // of the metadata operation result.
    //
    if (release_error != RAW_ERR_OK) {

        vuprintf(
            "ERROR: RAW RELEASE=%lu DETAIL=%lu\r\n"
            "WARNING: RAW ownership release"
            " not confirmed.\r\n"
            "Flash access and Z80 startup disabled.\r\n",
            (unsigned long)release_error,
            (unsigned long)release_detail);
    }

    return operation_ok &&
           release_error == RAW_ERR_OK;
}

//
// XMODEM transmit source.
//
// Reuse the shared 4 KiB RAW buffer.
// Core1 only. Not reentrant.
//

typedef struct {

    uint32_t size;

    bool cache_valid;
    uint32_t cache_offset;

    uint32_t raw_error;
    uint32_t raw_detail;

} bm_xr_source_t;

static bm_xr_source_t xr_source;

//
// Supply DATA to the XMODEM sender.
//
// No console output.
// The caller holds the RAW session.
//
static const uint8_t *bm_xr_read_data(
    uint32_t offset,
    size_t length) {
    //
    // Validate requested image range.
    //
    if (length == 0u ||
        offset >= xr_source.size ||
        length > xr_source.size - offset) {

        xr_source.raw_error = RAW_ERR_RANGE;
        xr_source.raw_detail = offset;

        return NULL;
    }

    //
    // Locate the containing 4 KiB block.
    //
    uint32_t block_offset =
        (offset / RAW_BLOCK_SIZE) *
        RAW_BLOCK_SIZE;

    uint32_t in_block =
        offset - block_offset;

    //
    // A DATA packet must not cross
    // a RAW block boundary.
    //
    if (length > RAW_BLOCK_SIZE - in_block) {

        xr_source.raw_error = RAW_ERR_RANGE;
        xr_source.raw_detail = offset;

        return NULL;
    }

    //
    // Read a new block only on cache miss.
    //
    if (!xr_source.cache_valid ||
        xr_source.cache_offset != block_offset) {

        xr_source.cache_valid = false;

        uint32_t error = raw_read(
            block_offset,
            RAW_BLOCK_SIZE);

        if (error != RAW_ERR_OK) {

            xr_source.raw_error = error;
            xr_source.raw_detail =
                raw_get_detail();

            return NULL;
        }

        xr_source.cache_offset = block_offset;
        xr_source.cache_valid = true;
    }

    //
    // Return a pointer into the RAW buffer.
    //
    return &raw_buffer[in_block];
}

//
// Convert XMODEM result to a diagnostic string.
//
static const char *bm_xmodem_result_string(
    xmodem_result_t result) {
    switch (result) {

    case XMODEM_OK:
        return "OK";

    case XMODEM_ERR_PARAM:
        return "Invalid parameter";

    case XMODEM_ERR_START_TIMEOUT:
        return "Start timeout";

    case XMODEM_ERR_TX_TIMEOUT:
        return "TX timeout";

    case XMODEM_ERR_RETRY_LIMIT:
        return "Retry limit";

    case XMODEM_ERR_CANCELLED:
        return "Cancelled";

    case XMODEM_ERR_SOURCE:
        return "Data source error";

    case XMODEM_ERR_PACKET:
        return "Packet error";
    case XMODEM_ERR_RX_TIMEOUT:
        return "RX timeout";
    case XMODEM_ERR_SEQUENCE:
        return "Error sequence";
    case XMODEM_ERR_SIZE:
        return "Error size";
    case XMODEM_ERR_DESTINATION:
        return "Error destination";

    default:
        return "Unknown error";
    }
}

//
// Execute xr command.
//
// xr drive [raw]
//
// Core1 only.
// Core0 must continuously poll RAW and CDC.
//
// No Flash write operation is performed.
//
static bool bm_xr_execute(char *text) {
    //
    // Check monitor state.
    //
    if (raw_release_failed) {

        vuprintf(
            "ERROR: RAW release failure latched.\r\n"
            "Flash access and Z80 startup disabled.\r\n");

        return false;
    }

    if (hex_active ||
        hex_failed ||
        recovery_required) {

        vuprintf(
            "ERROR: HEX transfer incomplete\r\n");

        return false;
    }

    //
    // Parse arguments.
    //
    char *argv[3];

    int argc = bm_split_args(
        text,
        argv,
        sizeof(argv) / sizeof(argv[0]));

    if (argc < 2 ||
        argc > 3 ||
        strcmp(argv[0], "xr") != 0) {

        vuprintf(
            "Usage: xr drive [raw]\r\n");

        return false;
    }

    uint32_t drive;

    if (strcmp(argv[1], "a") == 0) {

        drive = 0u;

    } else if (strcmp(argv[1], "b") == 0) {

        drive = 1u;

    } else {

        vuprintf(
            "ERROR: Drive must be a or b\r\n");

        return false;
    }

    bool raw_mode = false;

    if (argc == 3) {

        if (strcmp(argv[2], "raw") != 0) {

            vuprintf(
                "Usage: xr drive [raw]\r\n");

            return false;
        }

        raw_mode = true;
    }

    const char drive_name =
        (char)('A' + drive);

    //
    // Acquire RAW session.
    //
    uint32_t acquire_error =
        raw_acquire(drive);

    if (acquire_error != RAW_ERR_OK) {

        uint32_t acquire_detail =
            raw_get_detail();

        vuprintf(
            "ERROR: RAW ACQUIRE=%lu DETAIL=%lu\r\n",
            (unsigned long)acquire_error,
            (unsigned long)acquire_detail);

        return false;
    }

    //
    // From here, always release the RAW session.
    //
    disk_metadata_t metadata = {0};

    disk_metadata_error_t metadata_error = {0};

    disk_metadata_result_t metadata_result =
        DISK_METADATA_OK;

    xmodem_stats_t stats = {0};

    xmodem_result_t transfer_result =
        XMODEM_ERR_PARAM;

    bool transfer_started = false;
    bool announce_failed = false;

    uint32_t size = 0u;

    //
    // Determine transfer size.
    //
    if (raw_mode) {

        size = (drive == 0u)
                   ? DRIVE_A_SIZE
                   : DRIVE_B_SIZE;

    } else {

        metadata_result =
            disk_metadata_read(
                drive,
                &metadata,
                &metadata_error);

        if (metadata_result == DISK_METADATA_OK) {

            size = metadata.size;
        }
    }

    //
    // Start transfer only when the size
    // has been determined successfully.
    //
    if (size != 0u) {

        //
        // Initialize source cache.
        //
        xr_source = (bm_xr_source_t){0};

        xr_source.size = size;
        //
        // Announce transfer with bounded
        // console transmit waits.
        //
        if (vuprintf_timeout(
                BM_TX_TIMEOUT_US,
                "Drive %c: %lu bytes (%s)\r\n",
                drive_name,
                (unsigned long)size,
                raw_mode ? "RAW" : "IMAGE") < 0) {

            announce_failed = true;
        }

        //
        // Report filename only in IMAGE mode.
        //
        if (!announce_failed &&
            !raw_mode &&
            metadata.filename[0] != '\0') {

            if (vuprintf_timeout(
                    BM_TX_TIMEOUT_US,
                    "FILENAME: %s\r\n",
                    metadata.filename) < 0) {

                announce_failed = true;
            }
        }

        //
        // Final transfer-start announcement.
        //
        if (!announce_failed) {

            if (vuprintf_timeout(
                    BM_TX_TIMEOUT_US,
                    "Start XMODEM receive (CRC mode).\r\n") < 0) {

                announce_failed = true;
            }
        }

        //
        // Enter binary communication only
        // when all announcements succeeded.
        //
        if (!announce_failed) {

            //
            // Do not carry CR/LF state
            // across binary communication.
            //
            skip_lf = false;

            transfer_started = true;

            transfer_result =
                xmodem_send(
                    size,
                    bm_xr_read_data,
                    &stats);
        }

        //
        // Invalidate source cache on both
        // normal and abnormal termination.
        //
        xr_source.cache_valid = false;
    }

    //
    // Release RAW session before reporting.
    //
    uint32_t release_error =
        raw_release();

    uint32_t release_detail =
        raw_get_detail();

    if (release_error != RAW_ERR_OK) {

        raw_release_failed = true;
    }

    //
    // Report announcement or metadata errors.
    //
    if (announce_failed) {
        vuprintf(
            "\r\nERROR: Transfer announcement failed.\r\n"
            "XMODEM transfer not started.\r\n");
    } else if (!transfer_started) {

        switch (metadata_result) {

        case DISK_METADATA_EMPTY:
            vuprintf("ERROR: Metadata EMPTY\r\n");
            break;

        case DISK_METADATA_INVALID:
            vuprintf("ERROR: Metadata INVALID\r\n");
            break;

        default:

            vuprintf(
                "ERROR: Metadata READ=%u"
                " RAW=%lu DETAIL=%lu\r\n",
                (unsigned)metadata_result,
                (unsigned long)metadata_error.raw_error,
                (unsigned long)metadata_error.raw_detail);
            break;
        }

    } else {

        //
        // Report transfer result.
        //
        vuprintf(
            "\r\nXMODEM send: %s\r\n",
            bm_xmodem_result_string(
                transfer_result));

        vuprintf(
            "Bytes   : %lu\r\n"
            "Packets : %lu\r\n"
            "Retries : %lu\r\n"
            "CRC32   : %08lX\r\n"
            "Elapsed : %lu ms\r\n",
            (unsigned long)stats.bytes,
            (unsigned long)stats.packets,
            (unsigned long)stats.retries,
            (unsigned long)stats.crc32,
            (unsigned long)stats.elapsed_ms);

        //
        // Report source error independently.
        //
        if (transfer_result ==
            XMODEM_ERR_SOURCE) {

            vuprintf(
                "ERROR: RAW READ=%lu DETAIL=%lu\r\n",
                (unsigned long)xr_source.raw_error,
                (unsigned long)xr_source.raw_detail);
        }
    }

    //
    // Report release failure independently.
    //
    if (release_error != RAW_ERR_OK) {

        vuprintf(
            "ERROR: RAW RELEASE=%lu DETAIL=%lu\r\n"
            "WARNING: RAW ownership release"
            " not confirmed.\r\n"
            "Flash access and Z80 startup disabled.\r\n",
            (unsigned long)release_error,
            (unsigned long)release_detail);
    }

    return transfer_started &&
           transfer_result == XMODEM_OK &&
           release_error == RAW_ERR_OK;
}

//
// XMODEM verify destination.
//
// Core1 only.
//
typedef struct {
    uint32_t size;

    bool cache_valid;
    uint32_t cache_offset;

    uint32_t raw_error;
    uint32_t raw_detail;

    bool range_error;
    bool mismatch;

    uint32_t mismatch_offset;
    uint8_t expected_data;
    uint8_t received_data;

} bm_xv_target_t;

static bm_xv_target_t xv_target;

//
// Compare received DATA against Flash.
//
// Called only for a new, validated packet.
// No Flash write.
// No console output.
//
// Support packets crossing a RAW block boundary.
//
static bool bm_xv_compare_data(
    uint32_t offset,
    const uint8_t *data,
    size_t length) {
    //
    // Defensive range check.
    //
    if (data == NULL ||
        length == 0u ||
        offset >= xv_target.size ||
        length > xv_target.size - offset) {

        xv_target.range_error = true;

        return false;
    }

    while (length != 0u) {

        uint32_t block_offset =
            (offset / RAW_BLOCK_SIZE) *
            RAW_BLOCK_SIZE;

        uint32_t in_block =
            offset - block_offset;

        size_t count =
            RAW_BLOCK_SIZE - in_block;

        if (count > length) {

            count = length;
        }

        //
        // Load RAW block on cache miss.
        //
        if (!xv_target.cache_valid ||
            xv_target.cache_offset != block_offset) {

            xv_target.cache_valid = false;

            uint32_t error = raw_read(
                block_offset,
                RAW_BLOCK_SIZE);

            if (error != RAW_ERR_OK) {

                xv_target.raw_error = error;

                xv_target.raw_detail =
                    raw_get_detail();

                return false;
            }

            xv_target.cache_offset =
                block_offset;

            xv_target.cache_valid = true;
        }

        //
        // Compare DATA byte by byte.
        // Stop at the first mismatch.
        //
        for (size_t i = 0u; i < count; ++i) {

            uint8_t expected =
                raw_buffer[in_block + i];

            if (expected != data[i]) {

                xv_target.mismatch = true;

                xv_target.mismatch_offset =
                    offset + (uint32_t)i;

                xv_target.expected_data =
                    expected;

                xv_target.received_data =
                    data[i];

                return false;
            }
        }

        //
        // Continue into the next RAW block
        // if the packet crosses a boundary.
        //
        offset += (uint32_t)count;
        data += count;
        length -= count;
    }

    return true;
}

//
// Execute xv command.
//
// xv drive [raw]
//
// Core1 only.
// No Flash write operation.
//
static bool bm_xv_execute(char *text) {
    //
    // Check monitor state.
    //
    if (raw_release_failed) {

        vuprintf(
            "ERROR: RAW release failure latched.\r\n"
            "Flash access and Z80 startup disabled.\r\n");

        return false;
    }

    if (hex_active ||
        hex_failed ||
        recovery_required) {

        vuprintf(
            "ERROR: HEX transfer incomplete\r\n");

        return false;
    }

    //
    // Parse arguments.
    //
    char *argv[3];

    int argc = bm_split_args(
        text,
        argv,
        sizeof(argv) / sizeof(argv[0]));

    if (argc < 2 ||
        argc > 3 ||
        strcmp(argv[0], "xv") != 0) {

        vuprintf(
            "Usage: xv drive [raw]\r\n");

        return false;
    }

    uint32_t drive;

    if (strcmp(argv[1], "a") == 0) {

        drive = 0u;

    } else if (strcmp(argv[1], "b") == 0) {

        drive = 1u;

    } else {

        vuprintf(
            "ERROR: Drive must be a or b\r\n");

        return false;
    }

    bool raw_mode = false;

    if (argc == 3) {

        if (strcmp(argv[2], "raw") != 0) {

            vuprintf(
                "Usage: xv drive [raw]\r\n");

            return false;
        }

        raw_mode = true;
    }

    const char drive_name =
        (char)('A' + drive);

    //
    // Acquire RAW session.
    //
    uint32_t acquire_error =
        raw_acquire(drive);

    if (acquire_error != RAW_ERR_OK) {

        uint32_t acquire_detail =
            raw_get_detail();

        vuprintf(
            "ERROR: RAW ACQUIRE=%lu DETAIL=%lu\r\n",
            (unsigned long)acquire_error,
            (unsigned long)acquire_detail);

        return false;
    }

    //
    // From here, always release RAW session.
    //
    disk_metadata_t metadata = {0};

    disk_metadata_error_t metadata_error = {0};

    disk_metadata_result_t metadata_result =
        DISK_METADATA_OK;

    xmodem_stats_t stats = {0};

    xmodem_result_t transfer_result =
        XMODEM_ERR_PARAM;

    bool transfer_started = false;
    bool announce_failed = false;

    uint32_t size = 0u;

    xv_target = (bm_xv_target_t){0};

    //
    // Determine expected image size.
    //
    if (raw_mode) {

        size = (drive == 0u)
                   ? DRIVE_A_SIZE
                   : DRIVE_B_SIZE;

    } else {

        metadata_result =
            disk_metadata_read(
                drive,
                &metadata,
                &metadata_error);

        if (metadata_result == DISK_METADATA_OK) {

            size = metadata.size;
        }
    }

    if (size != 0u) {

        xv_target.size = size;

        //
        // Announce transfer with bounded waits.
        //
        if (vuprintf_timeout(
                BM_TX_TIMEOUT_US,
                "Drive %c: %lu bytes (%s)\r\n",
                drive_name,
                (unsigned long)size,
                raw_mode ? "RAW" : "IMAGE") < 0) {

            announce_failed = true;
        }

        if (!announce_failed &&
            !raw_mode &&
            metadata.filename[0] != '\0') {

            if (vuprintf_timeout(
                    BM_TX_TIMEOUT_US,
                    "FILENAME: %s\r\n",
                    metadata.filename) < 0) {

                announce_failed = true;
            }
        }

        if (!announce_failed) {

            if (vuprintf_timeout(
                    BM_TX_TIMEOUT_US,
                    "Start XMODEM send (CRC mode).\r\n") < 0) {

                announce_failed = true;
            }
        }

        //
        // Enter binary communication.
        //
        if (!announce_failed) {

            skip_lf = false;

            transfer_started = true;

            transfer_result =
                xmodem_receive(
                    size,
                    bm_xv_compare_data,
                    &stats);
        }

        xv_target.cache_valid = false;
    }

    //
    // Release RAW before any result output.
    //
    uint32_t release_error =
        raw_release();

    uint32_t release_detail =
        raw_get_detail();

    if (release_error != RAW_ERR_OK) {

        raw_release_failed = true;
    }

    //
    // Final verify result.
    //
    bool verify_ok =
        transfer_started &&
        transfer_result == XMODEM_OK &&
        stats.bytes == size &&
        !xv_target.mismatch &&
        !xv_target.range_error &&
        xv_target.raw_error == RAW_ERR_OK &&
        release_error == RAW_ERR_OK;

    //
    // Report announcement or metadata errors.
    //
    if (announce_failed) {

        vuprintf(
            "\r\nERROR: Transfer announcement failed.\r\n"
            "XMODEM transfer not started.\r\n");

    } else if (!transfer_started) {

        switch (metadata_result) {

        case DISK_METADATA_EMPTY:
            vuprintf("ERROR: Metadata EMPTY\r\n");
            break;

        case DISK_METADATA_INVALID:
            vuprintf("ERROR: Metadata INVALID\r\n");
            break;

        default:

            vuprintf(
                "ERROR: Metadata READ=%u"
                " RAW=%lu DETAIL=%lu\r\n",
                (unsigned)metadata_result,
                (unsigned long)metadata_error.raw_error,
                (unsigned long)metadata_error.raw_detail);

            break;
        }

    } else {

        //
        // Report transfer statistics.
        //
        vuprintf(
            "\r\nXMODEM receive: %s\r\n",
            xv_target.mismatch
                ? "Compare mismatch"
                : bm_xmodem_result_string(
                      transfer_result));

        vuprintf(
            "Bytes   : %lu\r\n"
            "Packets : %lu\r\n"
            "Retries : %lu\r\n"
            "CRC32   : %08lX\r\n"
            "Elapsed : %lu ms\r\n",
            (unsigned long)stats.bytes,
            (unsigned long)stats.packets,
            (unsigned long)stats.retries,
            (unsigned long)stats.crc32,
            (unsigned long)stats.elapsed_ms);

        //
        // Report first mismatch.
        //
        if (xv_target.mismatch) {

            vuprintf(
                "Offset   : %08lX\r\n"
                "Expected : %02X\r\n"
                "Received : %02X\r\n",
                (unsigned long)xv_target.mismatch_offset,
                (unsigned)xv_target.expected_data,
                (unsigned)xv_target.received_data);
        }

        if (xv_target.range_error) {

            vuprintf(
                "ERROR: Compare range\r\n");
        }

        if (xv_target.raw_error != RAW_ERR_OK) {

            vuprintf(
                "ERROR: RAW READ=%lu DETAIL=%lu\r\n",
                (unsigned long)xv_target.raw_error,
                (unsigned long)xv_target.raw_detail);
        }

        //
        // XMODEM completion alone does not
        // guarantee a complete image match.
        //
        if (transfer_result == XMODEM_OK &&
            stats.bytes != size) {

            vuprintf(
                "ERROR: Size mismatch\r\n"
                "Expected : %lu bytes\r\n"
                "Received : %lu bytes\r\n",
                (unsigned long)size,
                (unsigned long)stats.bytes);
        }
    }

    //
    // Report release failure independently.
    //
    if (release_error != RAW_ERR_OK) {

        vuprintf(
            "ERROR: RAW RELEASE=%lu DETAIL=%lu\r\n"
            "WARNING: RAW ownership release"
            " not confirmed.\r\n"
            "Flash access and Z80 startup disabled.\r\n",
            (unsigned long)release_error,
            (unsigned long)release_detail);
    }

    if (transfer_started) {

        vuprintf(
            "Verify  : %s\r\n",
            verify_ok ? "PASS" : "FAIL");
    }

    return verify_ok;
}

//
// XMODEM write destination.
//
// Core1 only.
// Reuse the shared RAW buffer.
// Not reentrant.
//
typedef struct {

    uint32_t drive;
    uint32_t max_size;

    bool raw_mode;
    bool metadata_invalidated;

    uint32_t position;

    bool cache_valid;
    bool cache_dirty;
    uint32_t cache_offset;

    uint32_t raw_error;
    uint32_t raw_detail;

    disk_metadata_result_t metadata_result;
    disk_metadata_error_t metadata_error;

    bool range_error;
} bm_xw_target_t;

static bm_xw_target_t xw_target;

//
// Discard the current cache.
//
// No Flash access.
// No buffer initialization.
//
static void bm_xw_cache_discard(void) {

    xw_target.cache_valid = false;
    xw_target.cache_dirty = false;
}

//
// Flush the current RAW block.
//
// RAW mode requires a complete block.
// No console output.
//
static bool bm_xw_cache_flush(void) {

    if (!xw_target.cache_valid)
        return true;

    if (xw_target.raw_mode &&
        xw_target.position -
                xw_target.cache_offset !=
            RAW_BLOCK_SIZE) {

        xw_target.range_error = true;

        bm_xw_cache_discard();

        return false;
    }

    //
    // Skip unchanged data block.
    //
    if (!xw_target.cache_dirty) {
        bm_xw_cache_discard();

        return true;
    }

    if (xw_target.drive == 0u)
        drive_a_boot_inhibited = true;

    uint32_t error = raw_write(
        xw_target.cache_offset,
        RAW_BLOCK_SIZE);

    if (error != RAW_ERR_OK) {

        xw_target.raw_error = error;
        xw_target.raw_detail = raw_get_detail();

        bm_xw_cache_discard();

        return false;
    }
    bm_xw_cache_discard();

    return true;
}

//
// Prepare a new RAW block.
//
// IMAGE mode:
//   Read existing block.
//
// RAW mode:
//   No read and no initialization.
//
static bool bm_xw_cache_prepare(
    uint32_t block_offset) {

    //
    // Reuse the current block.
    //
    if (xw_target.cache_valid &&
        xw_target.cache_offset == block_offset) {

        return true;
    }

    //
    // The previous block must have
    // been flushed already.
    //
    if (xw_target.cache_valid) {

        xw_target.range_error = true;

        return false;
    }

    //
    // Preserve existing data in IMAGE mode.
    //
    if (!xw_target.raw_mode) {

        uint32_t error = raw_read(
            block_offset,
            RAW_BLOCK_SIZE);

        if (error != RAW_ERR_OK) {

            xw_target.raw_error = error;
            xw_target.raw_detail =
                raw_get_detail();

            return false;
        }
    }

    xw_target.cache_offset = block_offset;
    xw_target.cache_dirty = false;
    xw_target.cache_valid = true;

    return true;
}

//
// Invalidate metadata before accepting
// the first IMAGE data packet.
//
// Must be called before preparing
// the first RAW cache.
//
static bool bm_xw_invalidate_metadata(void) {

    if (xw_target.raw_mode ||
        xw_target.metadata_invalidated) {

        return true;
    }

    //
    // The metadata operation may modify Flash.
    //
    if (xw_target.drive == 0u)
        drive_a_boot_inhibited = true;

    xw_target.metadata_result =
        disk_metadata_invalidate(
            xw_target.drive,
            &xw_target.metadata_error);

    if (xw_target.metadata_result !=
        DISK_METADATA_OK) {

        return false;
    }

    xw_target.metadata_invalidated = true;

    return true;
}

//
// Store received DATA into the RAW cache.
//
// Called only for a new, validated packet.
// Support packets crossing a RAW block boundary.
//
// No console output.
//
static bool bm_xw_write_data(
    uint32_t offset,
    const uint8_t *data,
    size_t length) {

    //
    // Defensive range and sequence check.
    //
    if (data == NULL ||
        length == 0u ||
        offset != xw_target.position ||
        offset >= xw_target.max_size ||
        length > xw_target.max_size - offset) {

        xw_target.range_error = true;

        return false;
    }

    //
    // Invalidate metadata before loading
    // the first IMAGE block.
    //
    if (!bm_xw_invalidate_metadata())
        return false;

    while (length != 0u) {

        uint32_t block_offset =
            (offset / RAW_BLOCK_SIZE) *
            RAW_BLOCK_SIZE;

        uint32_t in_block =
            offset - block_offset;

        size_t count =
            RAW_BLOCK_SIZE - in_block;

        if (count > length)
            count = length;

        //
        // Prepare the containing block.
        //
        if (!bm_xw_cache_prepare(block_offset))
            return false;

        //
        // RAW mode:
        //   Always copy received DATA.
        //
        // IMAGE mode:
        //   Copy only changed DATA.
        //
        if (xw_target.raw_mode ||
            memcmp(
                &raw_buffer[in_block],
                data,
                count) != 0) {

            memcpy(
                &raw_buffer[in_block],
                data,
                count);

            xw_target.cache_dirty = true;
        }

        //
        // Advance the receive position.
        //
        offset += (uint32_t)count;
        data += count;
        length -= count;

        xw_target.position = offset;

        //
        // Flush a complete block immediately.
        //
        if (in_block + count == RAW_BLOCK_SIZE) {

            if (!bm_xw_cache_flush())
                return false;
        }
    }

    return true;
}

//
// Calculate CRC32 from Flash after writing.
//
// Reuse raw_buffer.
// The caller holds the RAW session.
// No console output.
//
static bool bm_xw_readback_crc32(
    uint32_t size,
    uint32_t *crc32) {

    if (crc32 == NULL ||
        size == 0u ||
        size > xw_target.max_size) {

        xw_target.range_error = true;

        return false;
    }

    //
    // The write cache must no longer be active.
    //
    if (xw_target.cache_valid) {

        xw_target.range_error = true;

        return false;
    }

    uint32_t crc = crc32_init();

    for (uint32_t offset = 0u;
         offset < size;) {

        uint32_t count = size - offset;

        if (count > RAW_BLOCK_SIZE)
            count = RAW_BLOCK_SIZE;

        uint32_t error = raw_read(
            offset,
            RAW_BLOCK_SIZE);

        if (error != RAW_ERR_OK) {

            xw_target.raw_error = error;
            xw_target.raw_detail =
                raw_get_detail();

            return false;
        }

        //
        // Include only received image bytes.
        //
        crc = crc32_update(
            crc,
            raw_buffer,
            count);

        offset += count;
    }

    *crc32 = crc32_finish(crc);

    return true;
}

//
// Execute xw command.
//
// xw drive [raw]
//
// Core1 only.
// Core0 must continuously poll RAW and CDC.
//
static bool bm_xw_execute(char *text) {

    //
    // Check monitor state.
    //
    if (raw_release_failed) {

        vuprintf(
            "ERROR: RAW release failure latched.\r\n"
            "Flash access and Z80 startup disabled.\r\n");

        return false;
    }

    if (hex_active ||
        hex_failed ||
        recovery_required) {

        vuprintf(
            "ERROR: HEX transfer incomplete\r\n");

        return false;
    }

    //
    // Parse arguments.
    //
    char *argv[3];

    int argc = bm_split_args(
        text,
        argv,
        sizeof(argv) / sizeof(argv[0]));

    if (argc < 2 ||
        argc > 3 ||
        strcmp(argv[0], "xw") != 0) {

        vuprintf(
            "Usage: xw drive [raw]\r\n");

        return false;
    }

    uint32_t drive;

    if (strcmp(argv[1], "a") == 0) {

        drive = 0u;

    } else if (strcmp(argv[1], "b") == 0) {

        drive = 1u;

    } else {

        vuprintf(
            "ERROR: Drive must be a or b\r\n");

        return false;
    }

    bool raw_mode = false;

    if (argc == 3) {

        if (strcmp(argv[2], "raw") != 0) {

            vuprintf(
                "Usage: xw drive [raw]\r\n");

            return false;
        }

        raw_mode = true;
    }

    const char drive_name =
        (char)('A' + drive);

    //
    // Determine maximum receive size.
    //
    uint32_t capacity =
        (drive == 0u)
            ? DRIVE_A_SIZE
            : DRIVE_B_SIZE;

    uint32_t max_size = capacity;

    if (!raw_mode) {

        max_size =
            ((capacity - DISK_METADATA_SIZE) /
             DISK_IMAGE_SIZE_UNIT) *
            DISK_IMAGE_SIZE_UNIT;
    }

    //
    // Acquire RAW session.
    //
    uint32_t acquire_error =
        raw_acquire(drive);

    if (acquire_error != RAW_ERR_OK) {

        uint32_t acquire_detail =
            raw_get_detail();

        vuprintf(
            "ERROR: RAW ACQUIRE=%lu DETAIL=%lu\r\n",
            (unsigned long)acquire_error,
            (unsigned long)acquire_detail);

        return false;
    }

    //
    // From here, always release the RAW session.
    //
    xw_target = (bm_xw_target_t){0};

    xw_target.drive = drive;
    xw_target.raw_mode = raw_mode;
    xw_target.max_size = max_size;

    xmodem_stats_t stats = {0};

    xmodem_result_t transfer_result =
        XMODEM_ERR_PARAM;

    bool transfer_started = false;
    bool announce_failed = false;

    bool size_ok = false;
    bool flush_ok = false;
    bool readback_ok = false;
    bool crc_ok = false;
    bool metadata_ok = false;

    uint32_t readback_crc32 = 0u;

    //
    // Announce transfer.
    //
    if (vuprintf_timeout(
            BM_TX_TIMEOUT_US,
            "Drive %c: %lu bytes (%s)\r\n",
            drive_name,
            (unsigned long)max_size,
            raw_mode ? "RAW" : "MAX") < 0) {

        announce_failed = true;
    }

    if (!announce_failed) {

        if (vuprintf_timeout(
                BM_TX_TIMEOUT_US,
                "Start XMODEM send (CRC mode).\r\n") < 0) {

            announce_failed = true;
        }
    }

    //
    // Receive image.
    //
    if (!announce_failed) {

        skip_lf = false;

        transfer_started = true;

        transfer_result =
            xmodem_receive(
                max_size,
                bm_xw_write_data,
                &stats);
    }

    //
    // Validate received size.
    //
    if (transfer_started &&
        transfer_result == XMODEM_OK) {

        size_ok =
            stats.bytes != 0u &&
            stats.bytes <= max_size &&
            stats.bytes % DISK_IMAGE_SIZE_UNIT == 0u &&
            stats.bytes == xw_target.position;

        if (raw_mode) {

            size_ok =
                size_ok &&
                stats.bytes == capacity;

        } else {

            size_ok =
                size_ok &&
                xw_target.metadata_invalidated;
        }
    }

    //
    // Flush the final partial block
    // only after successful reception.
    //
    if (size_ok) {

        flush_ok =
            bm_xw_cache_flush();
    }

    //
    // Discard cache on every termination path.
    //
    bm_xw_cache_discard();

    //
    // Read back the complete received image.
    //
    if (flush_ok) {

        readback_ok =
            bm_xw_readback_crc32(
                stats.bytes,
                &readback_crc32);
    }

    //
    // Compare received and read-back CRC32.
    //
    if (readback_ok) {

        crc_ok =
            readback_crc32 == stats.crc32;
    }

    //
    // Commit metadata only after verification.
    //
    if (crc_ok) {

        if (raw_mode) {

            //
            // RAW includes the metadata area.
            //
            metadata_ok = true;

        } else {

            disk_metadata_t metadata = {0};

            metadata.size = stats.bytes;

            //
            // Empty filename.
            //
            metadata.filename[0] = '\0';

            xw_target.metadata_result =
                disk_metadata_write(
                    drive,
                    &metadata,
                    &xw_target.metadata_error);

            metadata_ok =
                xw_target.metadata_result ==
                DISK_METADATA_OK;
        }
    }

    //
    // Release RAW session before reporting.
    //
    uint32_t release_error =
        raw_release();

    uint32_t release_detail =
        raw_get_detail();

    if (release_error != RAW_ERR_OK) {

        raw_release_failed = true;
    }

    //
    // Determine final result.
    //
    bool verify_ok =
        transfer_started &&
        transfer_result == XMODEM_OK &&
        size_ok &&
        flush_ok &&
        readback_ok &&
        crc_ok &&
        metadata_ok &&
        !xw_target.range_error &&
        xw_target.raw_error == RAW_ERR_OK &&
        release_error == RAW_ERR_OK;

    //
    // Clear Drive A boot inhibit only
    // after complete success.
    //
    if (verify_ok && drive == 0u) {

        drive_a_boot_inhibited = false;
    }

    //
    // Report transfer result.
    //
    if (announce_failed) {

        vuprintf(
            "\r\nERROR: Transfer announcement failed.\r\n"
            "XMODEM transfer not started.\r\n");

    } else if (transfer_started) {

        vuprintf(
            "\r\nXMODEM receive: %s\r\n",
            bm_xmodem_result_string(
                transfer_result));

        vuprintf(
            "Bytes   : %lu\r\n"
            "Packets : %lu\r\n"
            "Retries : %lu\r\n"
            "CRC32   : %08lX\r\n"
            "Elapsed : %lu ms\r\n",
            (unsigned long)stats.bytes,
            (unsigned long)stats.packets,
            (unsigned long)stats.retries,
            (unsigned long)stats.crc32,
            (unsigned long)stats.elapsed_ms);

        //
        // Report size error.
        //
        if (transfer_result == XMODEM_OK &&
            !size_ok) {

            vuprintf(
                "ERROR: Size mismatch\r\n");

            if (raw_mode) {

                vuprintf(
                    "Expected: %lu bytes\r\n"
                    "Received: %lu bytes\r\n",
                    (unsigned long)capacity,
                    (unsigned long)stats.bytes);
            }
        }

        //
        // Report cache range error.
        //
        if (xw_target.range_error) {

            vuprintf(
                "ERROR: RAW cache range\r\n");
        }

        //
        // Report RAW access error.
        //
        if (xw_target.raw_error != RAW_ERR_OK) {

            vuprintf(
                "ERROR: RAW access=%lu DETAIL=%lu\r\n",
                (unsigned long)xw_target.raw_error,
                (unsigned long)xw_target.raw_detail);
        }

        //
        // Report read-back CRC32.
        //
        if (readback_ok) {

            vuprintf(
                "Readback CRC32: %08lX\r\n",
                (unsigned long)readback_crc32);

            if (!crc_ok) {

                vuprintf(
                    "ERROR: CRC32 mismatch\r\n");
            }
        }

        //
        // Report metadata result.
        //
        if (xw_target.metadata_result !=
            DISK_METADATA_OK) {

            vuprintf(
                "ERROR: Metadata %s=%u"
                " RAW=%lu DETAIL=%lu\r\n",
                xw_target.metadata_invalidated
                    ? "COMMIT"
                    : "INVALIDATE",
                (unsigned)xw_target.metadata_result,
                (unsigned long)
                    xw_target.metadata_error.raw_error,
                (unsigned long)
                    xw_target.metadata_error.raw_detail);

            if (xw_target.metadata_result ==
                DISK_METADATA_ERR_WRITE) {

                vuprintf(
                    "WARNING: Last 4 KiB block"
                    " integrity not guaranteed.\r\n");
            }

        } else if (!raw_mode && metadata_ok) {

            vuprintf(
                "Metadata: OK\r\n");
        }
    }

    //
    // Report release failure independently.
    //
    if (release_error != RAW_ERR_OK) {

        vuprintf(
            "ERROR: RAW RELEASE=%lu DETAIL=%lu\r\n"
            "WARNING: RAW ownership release"
            " not confirmed.\r\n"
            "Flash access and Z80 startup disabled.\r\n",
            (unsigned long)release_error,
            (unsigned long)release_detail);
    }

    //
    // Report final verification result.
    //
    if (transfer_started) {
        vuprintf(
            "Verify  : %s\r\n",
            verify_ok ? "PASS" : "FAIL");
    }

    return verify_ok;
}

//
// Display boot monitor help.
//
// No Flash access.
// No monitor state changes.
//
static void bm_help(void) {
    vuprintf(
        "\r\n"
        "Boot Monitor commands:\r\n"
        "  b : Boot CP/M\r\n"
        "  r : Reset HEX loader\r\n"
        "  h : Help\r\n"
        "\r\n"
        "Disk metadata:\r\n"
        "  xs drive [SIZE] [FILENAME]\r\n");
    vuprintf(
        "\r\n"
        "  drive : a or b\r\n"
        "  SIZE  : Decimal bytes\r\n"
        "    Drive A: %lu - %lu bytes\r\n"
        "    Drive B: %lu - %lu bytes\r\n"
        "    Multiple of %lu bytes\r\n",
        (unsigned long)DISK_IMAGE_SIZE_UNIT,
        (unsigned long)bm_max_image_size(0u),
        (unsigned long)DISK_IMAGE_SIZE_UNIT,
        (unsigned long)bm_max_image_size(1u),
        (unsigned long)DISK_IMAGE_SIZE_UNIT);

    vuprintf(
        "  FILENAME:\r\n"
        "    Maximum %lu characters\r\n"
        "    A-Z a-z 0-9 . - _\r\n"
        "    * : Clear filename\r\n"
        "\r\n"
        "  No SIZE/FILENAME: Display metadata\r\n"
        "  Omitted fields retain existing values\r\n"
        "  SIZE required when setting\r\n"
        "    EMPTY or INVALID metadata\r\n"
        "\r\n",
        (unsigned long)DISK_METADATA_FILENAME_MAX);
    vuprintf(
        "Examples:\r\n"
        "  xs a\r\n"
        "  xs b 256256 test.dsk\r\n"
        "  xs b test2.dsk\r\n"
        "  xs b 262016\r\n"
        "  xs b *\r\n");
    vuprintf(
        "\r\n"
        "XMODEM transfer:\r\n"
        "  xr drive [raw]\r\n"
        "\r\n"
        "  drive : a or b\r\n"
        "  No raw: Send image using metadata SIZE\r\n"
        "  raw   : Send entire drive partition\r\n"
        "\r\n"
        "Examples:\r\n"
        "  xr a\r\n"
        "  xr b raw\r\n");
    vuprintf(
        "\r\n"
        "XMODEM verify:\r\n"
        "  xv drive [raw]\r\n"
        "\r\n"
        "  drive : a or b\r\n"
        "  No raw: Verify image using metadata SIZE\r\n"
        "  raw   : Verify entire drive partition\r\n"
        "\r\n"
        "Examples:\r\n"
        "  xv a\r\n"
        "  xv b raw\r\n");
    vuprintf(
        "\r\n"
        "XMODEM write:\r\n"
        "  xw drive [raw]\r\n"
        "\r\n"
        "  drive : a or b\r\n"
        "  No raw: Write image and update metadata\r\n"
        "  raw   : Write entire drive partition\r\n"
        "\r\n"
        "Examples:\r\n"
        "  xw a\r\n"
        "  xw b raw\r\n");
}

//
// Expose internal XS operations only when the dedicated
// regression test interface is enabled.
//
// The feature selection is defined by the build configuration,
// keeping MODE-specific knowledge out of the boot monitor.
//
// Legacy condition: Z80_TEST_8_3_MODE == 35.
//
#if BOOT_MONITOR_TEST_ENABLE_XS

xs_build_result_t bm_test_xs_build_metadata(
    const xs_args_t *args,
    disk_metadata_result_t old_result,
    const disk_metadata_t *old_metadata,
    disk_metadata_t *new_metadata) {

    return bm_xs_build_metadata(
        args,
        old_result,
        old_metadata,
        new_metadata);
}

//
// MODE 35 test wrappers.
//
// Core1 only.
//
bool bm_test_xs_execute(char *text) {
    return bm_xs_execute(text);
}

bool bm_test_raw_release_failed(void) {
    return raw_release_failed;
}

xs_parse_result_t bm_test_xs_parse_args(
    char *text,
    xs_args_t *args) {
    return bm_xs_parse_args(text, args);
}

#endif // MODE 35

// No handshake timeout: a stopped Core0 is a fatal system error.
static bool bm_floppy_transfer(uint8_t command, uint32_t lba) {
    if (lba >= BM_TRACK_COUNT * BM_SECTOR_COUNT)
        return false;
    while (IO_VOLATILE(FLP_TRIGGER) != 0u)
        tight_loop_contents();
    __dmb();
    IO_VOLATILE(FLP_COMMAND) = command;
    IO_VOLATILE(FLP_DRIVE_NO) = BM_DRIVE;
    IO_VOLATILE(FLP_HEAD_NO) = 0u;
    IO_VOLATILE(FLP_TRACK_NO) = (uint8_t)(lba / BM_SECTOR_COUNT);
    IO_VOLATILE(FLP_SECTOR_NO) = (uint8_t)(lba % BM_SECTOR_COUNT + 1u);
    IO_VOLATILE(FLP_BUFFER_L) = (uint8_t)BM_DMA_ADDRESS;
    IO_VOLATILE(FLP_BUFFER_H) = (uint8_t)(BM_DMA_ADDRESS >> 8);
    __dmb();
    IO_VOLATILE(FLP_TRIGGER) = 1u;
    while (IO_VOLATILE(FLP_ACK) == 0u)
        tight_loop_contents();
    __dmb();
    while (IO_VOLATILE(FLP_RESULT) == 0u)
        tight_loop_contents();
    __dmb();
    uint8_t error = IO_VOLATILE(FLP_ERROR);
    __dmb();
    IO_VOLATILE(FLP_RESULT) = 0u;
    while (IO_VOLATILE(FLP_TRIGGER) != 0u)
        tight_loop_contents();
    __dmb();
    if (error != FLP_ERR_OK) {
        vuprintf("ERROR: FDC=%02X LBA=%04lX\r\n", (unsigned)error, (unsigned long)lba);
        return false;
    }
    return true;
}

static bool bm_cache_flush(void) {
    if (!cache.valid || !cache.dirty)
        return true;
    memcpy(&mem[BM_DMA_ADDRESS], cache.data, BM_SECTOR_SIZE);
    if (!bm_floppy_transfer(FLP_CMD_WRITE, cache.lba))
        return false;
    if (!bm_floppy_transfer(FLP_CMD_READ, cache.lba))
        return false;
    if (memcmp(&mem[BM_DMA_ADDRESS], cache.data, BM_SECTOR_SIZE) != 0) {
        vuprintf("ERROR: Verify LBA=%04lX\r\n", (unsigned long)cache.lba);
        return false;
    }
    vuprintf("[CACHE] WRITE LBA=%04lX\r\n", (unsigned long)cache.lba);
    cache.dirty = false;
    ++sector_count;
    return true;
}

static bool bm_cache_select(uint32_t lba) {
    if (cache.valid && cache.lba == lba)
        return true;
    if (!bm_cache_flush())
        return false;
    cache.valid = false;
    if (!bm_floppy_transfer(FLP_CMD_READ, lba))
        return false;
    memcpy(cache.data, &mem[BM_DMA_ADDRESS], BM_SECTOR_SIZE);
    cache.lba = lba;
    cache.valid = true;
    cache.dirty = false;
    return true;
}

static bool bm_disk_write(uint32_t address, const uint8_t *data, uint32_t length) {
    if (address >= BM_DISK_SIZE || length > BM_DISK_SIZE - address)
        return false;
    while (length) {
        uint32_t lba = address / BM_SECTOR_SIZE;
        uint32_t offset = address % BM_SECTOR_SIZE;
        uint32_t count = BM_SECTOR_SIZE - offset;
        if (count > length)
            count = length;
        if (!bm_cache_select(lba))
            return false;
        if (memcmp(&cache.data[offset], data, count) != 0) {
            memcpy(&cache.data[offset], data, count);
            cache.dirty = true;
        }
        address += count;
        data += count;
        length -= count;
    }
    return true;
}

static int bm_hex_digit(char ch) {
    if (ch >= '0' && ch <= '9')
        return ch - '0';
    if (ch >= 'A' && ch <= 'F')
        return ch - 'A' + 10;
    if (ch >= 'a' && ch <= 'f')
        return ch - 'a' + 10;
    return -1;
}

static bool bm_hex_decode(void) {
    size_t length = strlen(line);
    if (length < 11u || line[0] != ':' || ((length - 1u) & 1u))
        return false;
    size_t count = (length - 1u) / 2u;
    if (count > sizeof(record))
        return false;
    uint8_t sum = 0u;
    for (size_t i = 0; i < count; ++i) {
        int hi = bm_hex_digit(line[1u + 2u * i]);
        int lo = bm_hex_digit(line[2u + 2u * i]);
        if (hi < 0 || lo < 0)
            return false;
        record[i] = (uint8_t)((hi << 4) | lo);
        sum = (uint8_t)(sum + record[i]);
    }
    return count == (size_t)record[0] + 5u && sum == 0u;
}

static void bm_hex_reset(void) {
    cache.valid = false;
    cache.dirty = false;
    hex_base = 0u;
    hex_active = false;
    hex_failed = false;
    record_count = byte_count = sector_count = 0u;
}

static bool bm_hex_execute(void) {
    if (!bm_hex_decode()) {
        vuprintf("ERROR: Invalid HEX record\r\n");
        return false;
    }
    uint32_t count = record[0];
    uint32_t offset = ((uint32_t)record[1] << 8) | record[2];
    const uint8_t *data = &record[4];
    switch (record[3]) {
    case 0x00u:
        if (offset + count > 0x10000u || hex_base >= BM_DISK_SIZE ||
            offset >= BM_DISK_SIZE - hex_base || count > BM_DISK_SIZE - hex_base - offset) {
            vuprintf("ERROR: Address range\r\n");
            return false;
        }
        if (!bm_disk_write(hex_base + offset, data, count))
            return false;
        ++record_count;
        byte_count += count;
        return true;
    case 0x01u:
        if (count != 0u || offset != 0u || (recovery_required && byte_count == 0u)) {
            vuprintf("ERROR: Invalid or empty recovery EOF\r\n");
            return false;
        }
        if (!bm_cache_flush())
            return false;
        vuprintf("EOF: OK\r\nRecords : %lu\r\nBytes   : %lu\r\nWritten : %lu sectors\r\nVerify  : PASS\r\n",
                 (unsigned long)record_count, (unsigned long)byte_count, (unsigned long)sector_count);
        cache.valid = false;
        hex_base = 0u;
        hex_active = false;
        recovery_required = false;
        return true;
    case 0x04u: {
        if (count != 2u || offset != 0u) {
            vuprintf("ERROR: Invalid ELA\r\n");
            return false;
        }
        uint32_t base = ((uint32_t)data[0] << 24) | ((uint32_t)data[1] << 16);
        if (base >= BM_DISK_SIZE) {
            vuprintf("ERROR: ELA range\r\n");
            return false;
        }
        hex_base = base;
        return true;
    }
    default:
        vuprintf("ERROR: Unsupported HEX type\r\n");
        return false;
    }
}

//
// Boot monitor.
//
// Core1 only.
// Z80 held in RESET, clock stopped.
//
// Core0 must continuously poll CDC,
// QMI, FLOPPY and RAW services.
//
void boot_monitor_run(void) {
    bm_hex_reset();

    recovery_required = false;
    skip_lf = false;

    //
    // Do not clear raw_release_failed here.
    // A failed RAW release must remain latched.
    //

    vuprintf(
        "\r\n"
        "CP/M Boot Monitor Ver.0.2\r\n"
        "Drive A: %lu bytes\r\n"
        "h: Help\r\n",
        (unsigned long)BM_DISK_SIZE);

    for (;;) {

        vuprintf("]");

        //
        // Read one command line.
        //
        if (!bm_getline()) {
            vuprintf("ERROR: Invalid or oversized line\r\n");

            //
            // Preserve the existing HEX error policy,
            // except when RAW release failure is latched.
            //
            if (!raw_release_failed &&
                (hex_active || hex_failed || recovery_required ||
                 line[0] == ':')) {
                hex_failed = recovery_required = true;
            }
            continue;
        }

        if (line[0] == '\0')
            continue;

        //
        // HELP is always available.
        //
        if (strcmp(line, "h") == 0) {

            bm_help();

            continue;
        }
        //
        // RAW release failure interlock.
        //
        // No Flash access.
        // No HEX reset.
        // No Z80 startup.
        //
        if (raw_release_failed) {

            vuprintf(
                "ERROR: RAW release failure latched.\r\n"
                "Flash access and Z80 startup disabled.\r\n");

            continue;
        }

        //
        // Identify xs command.
        //
        // Leading ASCII spaces are accepted.
        // The original line is not modified here.
        //
        const char *command = line;

        while (*command == ' ')
            ++command;

        if (strncmp(command, "xs", 2u) == 0 &&
            (command[2] == '\0' ||
             command[2] == ' ')) {

            //
            // bm_xs_execute() checks HEX state
            // before parsing or acquiring RAW.
            //
            // Do not modify HEX state on failure.
            //
            bm_xs_execute(line);

            continue;
        }

        //
        // Identify xr command.
        //
        if (strncmp(command, "xr", 2u) == 0 &&
            (command[2] == '\0' ||
             command[2] == ' ')) {

            bm_xr_execute(line);

            continue;
        }

        //
        // Identify xv command.
        //
        if (strncmp(command, "xv", 2u) == 0 &&
            (command[2] == '\0' ||
             command[2] == ' ')) {

            bm_xv_execute(line);

            continue;
        }
        //
        // Identify xw command.
        //
        if (strncmp(command, "xw", 2u) == 0 &&
            (command[2] == '\0' ||
             command[2] == ' ')) {

            bm_xw_execute(line);

            continue;
        }
        //
        // Reset HEX loader.
        //
        if (strcmp(line, "r") == 0) {

            bm_hex_reset();

            hex_active = recovery_required = true;

            vuprintf(
                "HEX loader reset. "
                "Resend complete file.\r\n");

            continue;
        }

        //
        // Boot CP/M.
        //
        if (strcmp(line, "b") == 0) {

            if (hex_active ||
                hex_failed ||
                recovery_required) {

                vuprintf(
                    "ERROR: HEX transfer incomplete\r\n");

                continue;
            }

            //
            // Drive A image write interlock.
            //
            if (drive_a_boot_inhibited) {

                vuprintf(
                    "ERROR: Drive A image write incomplete.\r\n"
                    "Use xw a or xw a raw to recover.\r\n");

                continue;
            }

            if (!bm_floppy_transfer(
                    FLP_CMD_READ, 0u))
                continue;

            vuprintf(
                "Boot sector READ: PASS\r\n"
                "Starting Z80...\r\n");

            return;
        }

        //
        // Intel HEX record.
        //
        if (line[0] == ':') {

            if (hex_failed) {

                vuprintf(
                    "ERROR: Use r to retry\r\n");

                continue;
            }

            if (!hex_active) {

                bm_hex_reset();

                hex_active = true;
            }

            if (!bm_hex_execute())
                hex_failed = recovery_required = true;

            continue;
        }

        //
        // Unknown command.
        //
        vuprintf(
            "ERROR: Unknown command\r\n");

        if (hex_active)
            hex_failed = recovery_required = true;
    }
}
