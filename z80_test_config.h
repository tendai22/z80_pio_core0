#ifndef Z80_TEST_CONFIG_H
#define Z80_TEST_CONFIG_H

// 0: Disable test hooks.
// 1: Memory READ abort test.
// 2: Memory WRITE abort and retention test.
// 3: Test 8-4：I/O WRITE
// 4: Test 8-5：I/O READ
// 5: Test 8-6-2：DATA_OUT TX FIFO FULL
// 6: Test 8-6-3：CYCLE_DETECT RX FIFO EMPTY
// 7: Test 8-6-4：WAITGEN TX FIFO FULL
// 8: Test 8-7-1：INVALID1 autonomous safe stop
// 9: Test 8-7-2：INVALID0 autonomous safe stop
// 10: Test 8-8：Repeated stop/restart
#define Z80_TEST_8_3_MODE 0
#define TEST_8_8_SUBTEST 1

#if Z80_TEST_8_3_MODE < 0 || Z80_TEST_8_3_MODE > 10
#error "Invalid Z80_TEST_8_3_MODE"
#endif

#if Z80_TEST_8_3_MODE == 10

#if TEST_8_8_SUBTEST == 1

#define TEST_8_8_NAME          "Test 8-8-1"
#define TEST_8_8_REPEAT       10u
#define TEST_8_8_HOLD_MS      100u
#define TEST_8_8_LOG_INTERVAL 1u

#elif TEST_8_8_SUBTEST == 2

#define TEST_8_8_NAME          "Test 8-8-2"
#define TEST_8_8_REPEAT       1000u
#define TEST_8_8_HOLD_MS      0u
#define TEST_8_8_LOG_INTERVAL 100u

#elif TEST_8_8_SUBTEST == 3

#define TEST_8_8_NAME          "Test 8-8-3"
#define TEST_8_8_REPEAT       100u
#define TEST_8_8_LOG_INTERVAL 10u

#else

#error "Invalid TEST_8_8_SUBTEST"

#endif

#define TEST_8_8_TIMEOUT_US 100000u

#endif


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


//
// Test 8-5 configuration.
//
#define TEST_8_5_READ_PORT      0x11u
#define TEST_8_5_WAIT_MS        100u

#endif // Z80_TEST_CONFIG_H
