#ifndef VUART_H
#define VUART_H

#include <stdint.h>
#include <stdbool.h>

//
// Virtual USART status bits.
// Minimal subset of Intel 8251 USART.
//

#define USART_TXRDY  0x01u
#define USART_RXRDY  0x02u

//
// Virtual USART interface.
//
// All functions are called by Core1 only.
// All functions are non-blocking.
//

uint8_t vuart_read_status(void);

uint8_t vuart_read_data(void);

void vuart_write_data(uint8_t data);

//
// Transmit one byte with timeout.
// Core1 only.
// Success means that the transmit request has been published.
//
bool vuart_putch_timeout(uint8_t data, uint32_t timeout_us);
bool vuart_wait_tx_idle(uint32_t timeout_us);

//
// Formatted output through virtual USART.
//
// Core1 only.
// Blocking, non-reentrant.
//
int vuprintf(const char *format, ...) __attribute__((format(printf, 1, 2)));
int vuprintf_timeout(uint32_t timeout_us, const char *format, ...);

#endif // VUART_H
