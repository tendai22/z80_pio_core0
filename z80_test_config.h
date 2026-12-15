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
// 10: Test 8-8: Repeated stop/restart
// 11: CP/M Step 2-5: 64KiB memory test
// 12: CP/M Step 2-6: I/O address decode test
// 13: CP/M Step 2-6: RESET recovery during WAIT
// 14: CP/M Step 3-2: Basic I/O service test (Obsolete)
//     Historical test for the initial stub implementation.
//     Excluded from final regression tests.
// 15: CP/M Step 3-3: Virtual USART unit test
// 16: CP/M Step 3-4: Virtual FDC unit test
// 17: CP/M Step 3-5: Integrated I/O unit test
// 18: CP/M Step 3-6: Dual-core virtual USART test
// 19: CP/M Step 4: Z80 CDC console test
// 27: CP/M Step 7-5-2: Flash ownership test
// 28: CP/M Step 7-5-3-2: RAW Flash service READ test
// 27: CP/M Step 7-5-2: Flash ownership test
// 28: CP/M Step 7-5-3-2: RAW Flash READ test
// 29: CP/M Step 7-5-3-3: RAW WRITE / Verify test
// 30: CP/M Step 7-5-3-4: RAW Core1 Client test
// 31: CP/M Step 7-5-3-5: RAW abnormal / exclusion test
// 32: CP/M Step 7-5-4-2: CRC16 / decimal parsing test
// 33: CP/M Step 7-5-4-3: Disk metadata pure function test
// 34: CP/M Step 7-5-4-4: Disk metadata Flash test
// 35: CP/M Step 7-5-4-5: xs command test
// 36: CP/M Step 7-5-4-6: XMODEM packet test

#define Z80_TEST_8_3_MODE 26

//
// MODE 35 subtest selection.
//
// 1: xs argument parsing
// 2: xs metadata building
// 3: xs Flash integration
// 4: xs fault injection / restoration
// 5: xs RELEASE failure interlock
// 6: Boot Monitor RELEASE interlock
//
#define XS35_SUBTEST 1


//
// MODE 35 SUBTEST 6 fault selection.
//
// 0: RELEASE failure only.
// 1: READ followed by RELEASE failure.
//
#define M356_DOUBLE_FAULT 1

#if Z80_TEST_8_3_MODE == 35 && XS35_SUBTEST == 6

#if M356_DOUBLE_FAULT != 0 && M356_DOUBLE_FAULT != 1
#error "Invalid M356_DOUBLE_FAULT"
#endif

#endif

#if Z80_TEST_8_3_MODE == 35

#if XS35_SUBTEST < 1 || XS35_SUBTEST > 6
#error "Invalid XS35_SUBTEST"
#endif

#endif

//
// MODE 34 subtest selection.
//
// 1: Non-destructive metadata READ / parameters
// 2: Metadata WRITE / INVALIDATE / write skip
// 3: FLOPPY boundary / metadata protection
// 4: Metadata fault injection / restoration
//
#define RAW34_SUBTEST 4

//
// MODE 34 SUBTEST 3 geometry selection.
//
#define M343_SECTOR_SIZE 128u

#if Z80_TEST_8_3_MODE == 34 && RAW34_SUBTEST == 3

#if M343_SECTOR_SIZE != 128u && M343_SECTOR_SIZE != 256u
#error "Invalid M343_SECTOR_SIZE"
#endif

#endif

// MODE 34 Subtext2 flash recover process
#define M342_RECOVERY_ONLY 0


#define M342_RECOVERY_BEFORE_CRC 0x53D9EEBBu
#define M342_RECOVERY_TARGET_CRC 0x8DA151AFu
//
//
//
#define TEST_8_8_SUBTEST 1

//
// MODE 31 subtest selection.
//
// 1: Invalid requests / exclusion
// 2: Non-destructive fault injection
// 3: Destructive fault injection
//
#define RAW31_SUBTEST 1

//
// Validate MODE 34 subtest selection.
//
#if Z80_TEST_8_3_MODE == 34

#if RAW34_SUBTEST < 1 || RAW34_SUBTEST > 4
#error "Invalid RAW34_SUBTEST"
#endif

#endif



#define CPM18_FAULT_CASE 0

#if Z80_TEST_8_3_MODE < 0 || Z80_TEST_8_3_MODE > 36
#error "Invalid Z80_TEST_8_3_MODE"
#endif

//
// RAW test feature selection.
//
// Statistics and fault injection are selected
// independently of destructive test guards.
//

//
// RAW operation statistics.
//
#if (Z80_TEST_8_3_MODE == 31 && RAW31_SUBTEST >= 2) || \
    (Z80_TEST_8_3_MODE == 34) || \
    (Z80_TEST_8_3_MODE == 35 && XS35_SUBTEST >= 3)

#define RAW_TEST_ENABLE_STATS 1

#else

#define RAW_TEST_ENABLE_STATS 0

#endif

//
// One-shot fault injection.
//
#if (Z80_TEST_8_3_MODE == 31 && RAW31_SUBTEST >= 2) || \
    (Z80_TEST_8_3_MODE == 34 && RAW34_SUBTEST == 4) || \
    (Z80_TEST_8_3_MODE == 35 && XS35_SUBTEST >= 4)

#define RAW_TEST_ENABLE_FAULT 1

#else

#define RAW_TEST_ENABLE_FAULT 0

#endif

//
// RAW RELEASE fault injection.
//
#if Z80_TEST_8_3_MODE == 35 && (XS35_SUBTEST == 5 || XS35_SUBTEST == 6)

#define RAW_TEST_ENABLE_RELEASE_FAULT 1

#else

#define RAW_TEST_ENABLE_RELEASE_FAULT 0

#endif

#if RAW_TEST_ENABLE_RELEASE_FAULT && !RAW_TEST_ENABLE_FAULT
#error "RAW RELEASE fault injection requires fault injection"
#endif

//
// Destructive fault injection.
//
#if (Z80_TEST_8_3_MODE == 31 && RAW31_SUBTEST == 3) || \
    (Z80_TEST_8_3_MODE == 34 && RAW34_SUBTEST == 4) || \
    (Z80_TEST_8_3_MODE == 35 && XS35_SUBTEST == 4)

#define RAW_TEST_ENABLE_DESTRUCTIVE_FAULT 1

#else

#define RAW_TEST_ENABLE_DESTRUCTIVE_FAULT 0

#endif

//
// RAW test feature consistency checks.
//
#if RAW_TEST_ENABLE_FAULT && !RAW_TEST_ENABLE_STATS
#error "RAW fault injection requires statistics"
#endif

#if RAW_TEST_ENABLE_DESTRUCTIVE_FAULT && !RAW_TEST_ENABLE_FAULT
#error "Destructive RAW fault injection requires fault injection"
#endif


#if Z80_TEST_8_3_MODE == 31

#if RAW31_SUBTEST < 1 || RAW31_SUBTEST > 3
#error "Invalid RAW31_SUBTEST"
#endif

#endif
//
// Select real floppy service.
//
#if Z80_TEST_8_3_MODE >= 22
#define Z80_USE_REAL_FDC 1
#else
#define Z80_USE_REAL_FDC 0
#endif

//
// Select boot monitor.
//
#if Z80_TEST_8_3_MODE >= 26
#define Z80_USE_BOOT_MONITOR 1
#else
#define Z80_USE_BOOT_MONITOR 0
#endif

//
// MODE 18 fault injection test selection.
//
// 0: Normal tests A-J
// 1: K-1 TX progress timeout
// 2: K-2 RX progress timeout
// 3: K-3 Full-duplex partial stall
// 4: K-4 Core1 completion timeout
// 5: K-5 Abort request
// 6: K-6 Overall group timeout
// 7: K-7 Core1 stop timeout
//

//
// Select virtual I/O service.
//

#if Z80_TEST_8_3_MODE >= 14
#define Z80_USE_CPM_IO 1
#else
#define Z80_USE_CPM_IO 0
#endif

//
// CP/M Step 3-2 configuration.
// Basic CP/M I/O service test.
//
#if Z80_TEST_8_3_MODE == 14

#define TEST_CPM_IO_RESULT_ADDR  0x00FFu
#define TEST_CPM_IO_BEFORE_ADDR  0x4000u
#define TEST_CPM_IO_AFTER_ADDR   0x4100u

#define TEST_CPM_IO_PASS         0xA5u
#define TEST_CPM_IO_TIMEOUT_US   5000000u

#endif

//
// CP/M Step 2-6 configuration.
// RESET recovery during I/O WAIT.
//
#if Z80_TEST_8_3_MODE == 13

#define TEST_WAIT_WRITE_PORT   0x11u
#define TEST_WAIT_READ_PORT    0x11u

#define TEST_WAIT_HOLD_MS      100u
#define TEST_WAIT_TIMEOUT_US   100000u

#define TEST_WAIT_REPEAT       10u

#define TEST_WAIT_RESULT_ADDR  0x4003u
#define TEST_WAIT_PASS         0xA5u

#endif

//
// CP/M Step 2-6 configuration.
// I/O address decode and independence test.
//
#if Z80_TEST_8_3_MODE == 12

#define TEST_IO_RESULT_ADDR  0x00FFu

#define TEST_IO_PASS         0xA5u
#define TEST_IO_FAIL_DECODE  0xE1u
#define TEST_IO_FAIL_NORMAL  0xE2u
#define TEST_IO_FAIL_INVERT  0xE3u

#define TEST_IO_TIMEOUT_US   5000000u

#endif
//
// CP/M Step 2-5 configuration
//
#if Z80_TEST_8_3_MODE == 11

#define TEST_64K_START_ADDR  0x0100u
#define TEST_64K_RESULT_ADDR 0x00FFu

#define TEST_64K_PASS        0xA5u
#define TEST_64K_FAIL        0xFFu

#define TEST_64K_TIMEOUT_US  180000000u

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
