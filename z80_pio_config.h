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
// 1: GP15 as TEST pin (Z80 A15 is not connected any)
// 0: GP15 as A15 (TEST pin jumper is closed)

#define Z80_USE_TEST_PIN 0

//
// Z80 clock and reset configuration
//

#define Z80_INITIAL_CLK_HZ 2500000u
#define Z80_RESET_HOLD_US 1000u

//
// Stop/restart request timeout
//

#define Z80_STOP_TIMEOUT_US 100000u
#define Z80_RESTART_TIMEOUT_US 100000u

#endif // Z80_PIO_CONFIG_H
