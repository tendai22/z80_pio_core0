//
// z80_pio_config.h
//
#ifndef Z80_PIO_CONFIG_H
#define Z80_PIO_CONFIG_H

//
// FIFO access configuration
// (#undef/comment out if it is not necessary)

#define STRICT_ABORT 1

//
// Development measurement pin
//

#define Z80_USE_TEST_PIN 1

//
// Z80 clock and reset configuration
//

#define Z80_INITIAL_CLK_HZ 100000u
#define Z80_RESET_HOLD_US 1000u

//
// Stop/restart request timeout
//

#define Z80_STOP_TIMEOUT_US 100000u
#define Z80_RESTART_TIMEOUT_US 100000u

#endif // Z80_PIO_CONFIG_H
