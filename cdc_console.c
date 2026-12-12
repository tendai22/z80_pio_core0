//
// cdc_console.c
//
// Core0-side USB CDC console service.
//
// Communication with Core1 through io_shared[].
//
// All TinyUSB functions must be called from Core0.
// Polling functions must not block.
//

#include <stdint.h>
#include <stdbool.h>

#include "pico/stdlib.h"
#include "hardware/sync.h"
#include "tusb.h"

#include "io_shared.h"
#include "cdc_console.h"

#define CDC_ITF 0

//
// CDC transmit polling.
//
// Core0 only.
//
// PUTCH_TRIGGER == 0:
//   Publish transmit availability.
//
// PUTCH_TRIGGER != 0:
//   Transfer one byte to the TinyUSB TX FIFO.
//

void cdc_send_poll(void) {

    //
    // No transmit request.
    //
    if (IO_VOLATILE(PUTCH_TRIGGER) == 0u) {

        IO_VOLATILE(PUTCH_TXREADY) =
            (tud_cdc_n_ready(CDC_ITF) &&
             tud_cdc_n_write_available(CDC_ITF) > 0)
                ? 1u
                : 0u;

        return;
    }

    //
    // A transmit request is pending.
    // Retry on the next poll if CDC cannot accept data.
    //
    if (!tud_cdc_n_ready(CDC_ITF) ||
        tud_cdc_n_write_available(CDC_ITF) == 0) {

        return;
    }

    //
    // Acquire published transmit data.
    //
    __dmb();

    uint8_t data = IO_VOLATILE(PUTCH_DATA);

    //
    // Transfer one byte to the TinyUSB TX FIFO.
    //
    if (tud_cdc_n_write(CDC_ITF, &data, 1) != 1) {
        return;
    }

    tud_cdc_n_write_flush(CDC_ITF);

    //
    // Complete the transmit request.
    //
    // TXREADY must be cleared before TRIGGER.
    //
    IO_VOLATILE(PUTCH_TXREADY) = 0u;

    __dmb();

    IO_VOLATILE(PUTCH_TRIGGER) = 0u;
}

//
// CDC receive polling.
//
// Core0 only.
//
// Process receive acknowledgement first.
// Publish a new byte only when the previous byte
// has been consumed.
//

void cdc_receive_poll(void) {

    //
    // Process acknowledgement from Core1.
    //
    if (IO_VOLATILE(GETCH_ACK) != 0u) {

        __dmb();

        IO_VOLATILE(GETCH_RXREADY) = 0u;

        __dmb();

        IO_VOLATILE(GETCH_ACK) = 0u;

        return;
    }

    //
    // Previous receive data is still pending.
    //
    if (IO_VOLATILE(GETCH_RXREADY) != 0u) {
        return;
    }

    //
    // No data available from USB CDC.
    //
    if (tud_cdc_n_available(CDC_ITF) == 0) {
        return;
    }

    //
    // Receive one byte.
    //
    uint8_t data;

    if (tud_cdc_n_read(CDC_ITF, &data, 1) != 1) {
        return;
    }

    //
    // Store receive data before publishing RXREADY.
    //
    IO_VOLATILE(GETCH_DATA) = data;

    __dmb();

    IO_VOLATILE(GETCH_RXREADY) = 1u;
}

//
// Wait for USB CDC connection.
//
// Core0 only.
// No timeout.
//
void cdc_wait_connected(void) {
    while (!tud_cdc_n_connected(0)) {
        tud_task();
        tight_loop_contents();
    }
}
