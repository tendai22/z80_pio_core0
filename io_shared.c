#include "io_shared.h"

volatile uint8_t io_shared[IO_SHARED_SIZE];

_Static_assert(FLP_ERROR < IO_SHARED_SIZE, "Shared register out of range");

void io_shared_init(void)
{
    for (unsigned int i = 0; i < IO_SHARED_SIZE; ++i) {
        io_shared[i] = 0u;
    }
}
