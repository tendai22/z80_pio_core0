#pragma onse
//
// z80_test_code.h
//

// 0: Disable test hooks.
// 1: Memory READ abort test.
// 2: Memory WRITE abort and retention test.
// 3: Test 8-4：I/O WRITE
// 4: Test 8-5：I/O READ
// 5: Test 8-6-2：DATA_OUT TX FIFO FULL
// 6: Test 8-6-3：CYCLE_DETECT RX FIFO EMPTY
// 7: Test 8-6-4：WAITGEN TX FIFO FULL

#define Z80_TEST_8_3_MODE 5


//
// Test 8-3 configuration.
//

#define TEST_8_3_READ_ADDR 0x4000u
#define TEST_8_3_WRITE_ADDR 0x4001u
#define TEST_8_3_TIMEOUT_US 100000u
#define TEST_8_3_STOP_HOLD_MS 500u

//
// Test 8-4 configuration.
//

#define TEST_8_4_WRITE_PORT 0x11u
#define TEST_8_4_WAIT_MS    100u

extern void z80_test_code(void);
extern const uint8_t test8_3_verify_program[32];

//
// Test 8-5 configuration.
//
#define TEST_8_5_READ_PORT      0x11u
#define TEST_8_5_WAIT_MS        100u