#ifndef IO_SHARED_H
#define IO_SHARED_H

#include <stdint.h>

#define IO_SHARED_SIZE 32u

/* CDC shared registers. */
#define PUTCH_TRIGGER  0x00u
#define PUTCH_DATA     0x01u
#define PUTCH_TXREADY  0x02u
#define GETCH_ACK      0x03u
#define GETCH_DATA     0x04u
#define GETCH_RXREADY  0x05u

/* Floppy shared registers. */
#define FLP_TRIGGER    0x10u
#define FLP_COMMAND    0x11u
#define FLP_DRIVE_NO   0x12u
#define FLP_HEAD_NO    0x13u
#define FLP_TRACK_NO   0x14u
#define FLP_SECTOR_NO  0x15u
#define FLP_BUFFER_L   0x16u
#define FLP_BUFFER_H   0x17u
#define FLP_ACK        0x18u
#define FLP_RESULT     0x19u
#define FLP_ERROR      0x1Au

extern volatile uint8_t io_shared[IO_SHARED_SIZE];

#define IO_VOLATILE(addr) (io_shared[(addr)])

/* Call only before concurrent access, or after both users are quiescent. */
void io_shared_init(void);

#endif
