#ifndef VUART_H
#define VUART_H

#include <stdint.h>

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
// Formatted output through virtual USART.
//
// Core1 only.
// Blocking, non-reentrant.
//
int vuprintf(const char *format, ...) __attribute__((format(printf, 1, 2)));

#endif // VUART_H
