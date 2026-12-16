//
// vuart.c: Virtual USART
//
// Minimal subset of Intel 8251 USART.
//
// Core1-side implementation.
// Communication with Core0 through io_shared[].
//

#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdarg.h>

#include "pico.h"
#include "pico/time.h"
#include "hardware/sync.h"

#include "io_shared.h"
#include "vuart.h"

//
// Check whether one transmit byte can be accepted.
//

static inline bool vuart_tx_ready(void) {

    if (IO_VOLATILE(PUTCH_TRIGGER) != 0u) {
        return false;
    }

    __dmb();

    return IO_VOLATILE(PUTCH_TXREADY) != 0u;
}

//
// Publish one transmit byte.
// Core1 only.
// Caller must have obtained a transmit grant.
//
static inline __attribute__((always_inline))
void vuart_tx_publish(uint8_t data) {

    IO_VOLATILE(PUTCH_DATA) = data;

    __dmb();

    IO_VOLATILE(PUTCH_TRIGGER) = 1u;
}

//
// Check whether an unread receive byte is available.
//

static inline bool vuart_rx_ready(void) {

    if (IO_VOLATILE(GETCH_ACK) != 0u) {
        return false;
    }

    __dmb();

    return IO_VOLATILE(GETCH_RXREADY) != 0u;
}

//
// Read USART status register.
//
// D0: TxRDY
// D1: RxRDY
// D2-D7: Always zero
//

uint8_t __time_critical_func(vuart_read_status)(void) {

    uint8_t status = 0u;

    if (vuart_tx_ready()) {
        status |= USART_TXRDY;
    }

    if (vuart_rx_ready()) {
        status |= USART_RXRDY;
    }

    return status;
}

//
// Read USART receive data.
//
// Return 00h if no unread data is available.
//

uint8_t __time_critical_func(vuart_read_data)(void) {

    if (!vuart_rx_ready()) {
        return 0x00u;
    }

    //
    // Acquire published receive data.
    //

    __dmb();

    uint8_t data = IO_VOLATILE(GETCH_DATA);

    //
    // Publish receive acknowledgement.
    //

    __dmb();

    IO_VOLATILE(GETCH_ACK) = 1u;

    return data;
}

//
// Write USART transmit data.
//
// Discard data if no transmit grant is available.
//

//
// Write USART transmit data.
// Discard data if no transmit grant is available.
//
void __time_critical_func(vuart_write_data)(
    uint8_t data) {

    if (!vuart_tx_ready()) {
        return;
    }

    vuart_tx_publish(data);
}

//
// Publish one transmit byte with timeout.
// Core1 only.
//
// true:  Transmit request published.
// false: Timeout; shared registers unchanged.
//
// Success does not mean that Core0 has
// consumed the transmit request.
//
bool vuart_putch_timeout(
    uint8_t data,
    uint32_t timeout_us) {

    uint32_t start_us = time_us_32();

    while (!vuart_tx_ready()) {

        if ((uint32_t)(time_us_32() - start_us)
                >= timeout_us) {
            return false;
        }

        tight_loop_contents();
    }

    vuart_tx_publish(data);

    return true;
}

//
// Wait until Core0 consumes the pending
// transmit request.
//
// Core1 only.
// Does not wait for PUTCH_TXREADY.
// Does not modify shared registers.
//
bool vuart_wait_tx_idle(uint32_t timeout_us) {

    uint32_t start_us = time_us_32();

    while (IO_VOLATILE(PUTCH_TRIGGER) != 0u) {

        if ((uint32_t)(time_us_32() - start_us)
                >= timeout_us) {
            return false;
        }

        tight_loop_contents();
    }

    __dmb();

    return true;
}

//
// Formatted output through virtual USART.
//
// Core1 only.
// Blocking, non-reentrant.
// Maximum output length: 255 bytes per call.
//
// Do not call during Z80 bus service.
//

#define VUPRINTF_BUFFER_SIZE 256u

int vuprintf(const char *format, ...) {

    static char buffer[VUPRINTF_BUFFER_SIZE];

    va_list args;

    va_start(args, format);

    int length = vsnprintf(
        buffer,
        sizeof(buffer),
        format,
        args);

    va_end(args);

    //
    // Formatting error.
    //

    if (length < 0) {
        return length;
    }

    //
    // Limit output to the actual stored length.
    //

    int count = length;

    if (count >= (int)sizeof(buffer)) {
        count = (int)sizeof(buffer) - 1;
    }

    //
    // Transmit through virtual USART.
    //
    for (int i = 0; i < count; ++i) {

        while (!vuart_tx_ready()) {
            tight_loop_contents();
        }

        vuart_tx_publish((uint8_t)buffer[i]);
    }

    return length;
}

//
// Formatted output with transmit timeout.
// Core1 only.
// Blocking with bounded transmit waits.
// Non-reentrant.
//
// Return:
//   >= 0 : Formatted length (vsnprintf result).
//     -1 : Formatting error.
//     -2 : Transmit timeout.
//
// Timeout applies to each byte and to the
// final transmit-request consumption.
//
int vuprintf_timeout(
    uint32_t timeout_us,
    const char *format,
    ...) {

    static char buffer[VUPRINTF_BUFFER_SIZE];

    va_list args;

    va_start(args, format);

    int length = vsnprintf(
        buffer,
        sizeof(buffer),
        format,
        args);

    va_end(args);

    if (length < 0) {
        return -1;
    }

    int count = length;

    if (count >= (int)sizeof(buffer)) {
        count = (int)sizeof(buffer) - 1;
    }

    //
    // Transmit formatted characters.
    //
    for (int i = 0; i < count; ++i) {

        if (!vuart_putch_timeout(
                (uint8_t)buffer[i],
                timeout_us)) {

            return -2;
        }
    }

    //
    // Wait for the final transmit request
    // to be consumed by Core0.
    //
    if (!vuart_wait_tx_idle(timeout_us)) {
        return -2;
    }

    return length;
}
