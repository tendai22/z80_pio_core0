//
// cpm_io.c: CP/M virtual I/O services
//
#include <stdint.h>

#include "cpm_io.h"
#include "flp_protocol.h"
#include "pico.h"
#include "vuart.h"

//
// Virtual FDC definitions.
//

#define FDC_CMD_READ 0u
#define FDC_CMD_WRITE 1u

#define FDC_STATUS_OK 0u
#define FDC_STATUS_ERROR 1u

//
// IBM 3740 floppy geometry.
//

#define FDC_DRIVE_COUNT 2u
#define FDC_TRACK_COUNT 77u
#define FDC_SECTOR_COUNT 26u
#define FDC_SECTOR_SIZE 128u

#define FDC_MEMORY_SIZE 65536u

//
// Core1-owned FDC registers.
//

typedef struct {
    uint8_t drive;
    uint8_t track;
    uint8_t sector;
    uint8_t dma_low;
    uint8_t dma_high;
    uint8_t status;
    uint8_t last_error;
} cpm_fdc_t;

static cpm_fdc_t fdc;

static inline uint16_t fdc_get_dma_address(void) {

    return (uint16_t)(((uint16_t)fdc.dma_high << 8) |
                      (uint16_t)fdc.dma_low);
}

static inline void fdc_set_error(uint8_t error) {

    fdc.last_error = error;

    fdc.status = (error == FLP_ERR_OK)
                     ? FDC_STATUS_OK
                     : FDC_STATUS_ERROR;
}

static inline void fdc_select_drive(uint8_t drive) {

    //
    // Retain even an invalid drive number.
    //

    fdc.drive = drive;

    if (drive >= FDC_DRIVE_COUNT) {

        fdc_set_error(FLP_ERR_DRIVE);

    } else {

        fdc_set_error(FLP_ERR_OK);
    }
}

static uint8_t __time_critical_func(fdc_validate)(
    uint8_t command) {

    //
    // 1. Command validation.
    //

    if (command != FDC_CMD_READ &&
        command != FDC_CMD_WRITE) {

        return FLP_ERR_COMMAND;
    }

    //
    // 2. Drive validation.
    //

    if (fdc.drive >= FDC_DRIVE_COUNT) {

        return FLP_ERR_DRIVE;
    }

    //
    // 3. CHS validation.
    // Head number is fixed at zero.
    //

    if (fdc.track >= FDC_TRACK_COUNT ||
        fdc.sector == 0u ||
        fdc.sector > FDC_SECTOR_COUNT) {

        return FLP_ERR_CHS;
    }

    //
    // 4. DMA buffer validation.
    //

    uint16_t dma_address = fdc_get_dma_address();

    if ((uint32_t)dma_address + FDC_SECTOR_SIZE > FDC_MEMORY_SIZE) {

        return FLP_ERR_BUFFER;
    }

    return FLP_ERR_OK;
}

static void __time_critical_func(fdc_execute)(
    uint8_t command) {

    uint8_t error = fdc_validate(command);

    if (error != FLP_ERR_OK) {

        fdc_set_error(error);
        return;
    }

    //
    // Step 3-4: Dummy FDC operation.
    //
    // No memory transfer.
    // No shared register access.
    // No actual floppy operation.
    //
    // Replace this section in Step 6.
    //

    fdc_set_error(FLP_ERR_OK);
}

//
// Initialize Core1-owned virtual I/O devices.
//
// Called before releasing Z80 RESET.
//

void cpm_io_init(void) {

    fdc = (cpm_fdc_t){
        .drive = 0u,
        .track = 0u,
        .sector = 1u,
        .dma_low = 0x80u,
        .dma_high = 0x00u,
        .status = FDC_STATUS_OK,
        .last_error = FLP_ERR_OK};
}

//
// Read virtual I/O port.
//
// Called by Core1 only.
//

uint8_t __time_critical_func(cpm_io_read)(uint8_t port) {

    switch (port) {

        //
        // Virtual USART
        //

    case USART_STATUS:
        return vuart_read_status();

    case USART_DATA:
        return vuart_read_data();
        //
        // Printer
        //

    case PRTSTA:
        return 0x00u;

    case PRTDAT:
        return 0xFFu;

        //
        // Auxiliary device
        //

    case AUXDAT:
        return 0x1Au;

        //
        // Undefined or not yet implemented
        //
        //
        // Virtual FDC
        //

    case FDCD:
        return fdc.drive;

    case FDCT:
        return fdc.track;

    case FDCS:
        return fdc.sector;

    case FDCOP:
        // Write-only command register.
        return 0xFFu;

    case FDCST:
        // Non-destructive status read.
        return fdc.status;

    case DMAL:
        return fdc.dma_low;

    case DMAH:
        return fdc.dma_high;

    default:
        return 0xFFu;
    }
}

//
// Write virtual I/O port.
//
// Called by Core1 only.
//

void __time_critical_func(cpm_io_write)(
    uint8_t port,
    uint8_t data) {

    switch (port) {

        //
        // Virtual USART
        //

    case USART_DATA:
        vuart_write_data(data);
        break;

    case USART_STATUS:
        // Read-only status register.
        break;

        //
        // Printer and auxiliary device
        //

    case PRTSTA:
    case PRTDAT:
    case AUXDAT:
        break;

        //
        // Virtual FDC
        //

    case FDCD:
        fdc_select_drive(data);
        break;

    case FDCT:
        fdc.track = data;
        break;

    case FDCS:
        fdc.sector = data;
        break;

    case FDCOP:
        fdc_execute(data);
        break;

    case FDCST:
        // Read-only status register.
        break;

    case DMAL:
        fdc.dma_low = data;
        break;

    case DMAH:
        fdc.dma_high = data;
        break;

        //
        // Undefined or not yet implemented
        //

    default:
        break;
    }
}

//
// Diagnostic interface.
//
// Call from Core1, or while Core1 is quiescent.
//

uint8_t cpm_io_get_last_error(void) {

    return fdc.last_error;
}
