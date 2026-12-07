//
// cpm_io.c: CP/M virtual I/O services
//
#include <stdint.h>

#include "pico.h"
#include "cpm_io.h"

//
// Initialize Core1-owned virtual I/O devices.
//
// Called before releasing Z80 RESET.
//

void cpm_io_init(void) {
    // Reserved for virtual device initialization.
}

//
// Read virtual I/O port.
//
// Called by Core1 only.
//

uint8_t __time_critical_func(cpm_io_read)(uint8_t port) {

    switch (port) {

    //
    // Virtual USART (temporary stub)
    //

    case USART_STATUS:
        return 0x00u;

    case USART_DATA:
        return 0x00u;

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

    default:
        return 0xFFu;
    }
}

//
// Write virtual I/O port.
//
// Called by Core1 only.
//

void __time_critical_func(cpm_io_write)(uint8_t port, uint8_t data) {
    switch (port) {

    case USART_STATUS:
    case USART_DATA:
    case PRTSTA:
    case PRTDAT:
    case AUXDAT:
        // Ignore at this development stage.
        break;

    default:
        // Undefined or not yet implemented.
        break;
    }

    (void)data;
}