#pragma onse
//
// z80_test_code.h
//

// 0: Disable test hooks.
// 1: Memory READ abort test.
// 2: Memory WRITE abort and retention test.
//

#define Z80_TEST_8_3_MODE 1

//
// Test 8-3 configuration.
//

#define TEST_8_3_READ_ADDR 0x4000u
#define TEST_8_3_WRITE_ADDR 0x4001u
#define TEST_8_3_TIMEOUT_US 100000u
#define TEST_8_3_STOP_HOLD_MS 60000u

extern void z80_test_code(void);
