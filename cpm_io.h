//
// cpm_io.h
//
#ifndef CPM_IO_H
#define CPM_IO_H

#include <stdint.h>

//
// CP/M virtual I/O port addresses
//

#define USART_STATUS  0x00u
#define USART_DATA    0x01u

#define PRTSTA        0x02u
#define PRTDAT        0x03u
#define AUXDAT        0x05u

#define FDCD          0x0Au
#define FDCT          0x0Bu
#define FDCS          0x0Cu
#define FDCOP         0x0Du
#define FDCST         0x0Eu
#define DMAL          0x0Fu
#define DMAH          0x10u

//
// CP/M virtual I/O services
//

void cpm_io_init(void);

uint8_t cpm_io_read(uint8_t port);

void cpm_io_write(uint8_t port, uint8_t data);

//
// Diagnostic interface.
//
// Call from Core1, or while Core1 is quiescent.
//

uint8_t cpm_io_get_last_error(void);

#endif // CPM_IO_H