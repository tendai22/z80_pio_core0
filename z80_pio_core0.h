#ifndef Z80_PIO_CORE0_H
#define Z80_PIO_CORE0_H

#include <stdbool.h>

//
// Z80 execution state
//

typedef enum {
    Z80_STATE_STOPPED = 0,
    Z80_STATE_STARTING,
    Z80_STATE_RUNNING,
    Z80_STATE_STOPPING,
    Z80_STATE_ERROR
} z80_state_t;

//
// Z80 error code
//

typedef enum {
    Z80_ERR_NONE = 0,
    Z80_ERR_INVALID_CYCLE,
    Z80_ERR_CLOCK_START,
    Z80_ERR_BUS_NOT_IDLE,
    Z80_ERR_WAIT_NOT_HIGH,
    Z80_ERR_INTERNAL
} z80_error_t;


void z80_pio_init(void);
void z80_pio_reset(void);
void z80_core1_entry(void);

bool z80_request_stop(void);
bool z80_request_restart(void);

#endif // Z80_PIO_CORE0_H
