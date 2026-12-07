//
// cpm_io.c: CP/M virtual I/O services
//
#include <stdint.h>

#include "cpm_io.h"
#include "pico.h"
#include "vuart.h"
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
    // Undefined or not yet implemented
    //

    default:
        break;
    }
}
