#ifndef Z80_TEST_H
#define Z80_TEST_H

#include <stdint.h>
#include <stdatomic.h>
#include "z80_test_config.h"

int z80_test_main(void);

// Temporary shared hook state; move into z80_test.c in R3-R5.
#if Z80_TEST_8_3_MODE != 0
extern atomic_bool test_access_armed;
extern atomic_bool test_access_reached;
#endif
#if Z80_TEST_8_3_MODE == 8 || Z80_TEST_8_3_MODE == 9
extern uint32_t test_invalid_original_gpio;
#endif

#endif // Z80_TEST_H
