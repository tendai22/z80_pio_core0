//
// z80_test_code.c
//
#include <stdint.h>
#include <string.h>

#include "z80_test_code.h"

#include "z80_pio_internal.h"

//
// STEP 4-1: Z80 test program
//
// 0000: C3 00 00    JP 0000h
//

static const uint8_t test1_program[] = {
    0xC3, 0x00, 0x00};

static const uint8_t test3_program[] = {
    0x3E, 0x55, 0x32, 0x00, 0x40, 0xC3, 0x02, 0x00};

static const uint8_t test4_program[] = {
    0x3E, 0x55,       // LD A,55h
    0x32, 0x00, 0x40, // LD (4000h),A
    0x2F,             // CPL
    0xC3, 0x02, 0x00  // JP 0002h
};

static const uint8_t test5_program[] = {
    0x21, 0x00, 0x40, // LD HL,4000h
    0xAF,             // XOR A
    0x77,             // LD (HL),A
    0x23,             // INC HL
    0x3C,             // INC A
    0x20, 0xFB,       // JR NZ,0004h
    0xC3, 0x00, 0x00  // JP 0000h
};
//
// STEP 4-3: Memory write test
//

static const uint8_t test6_1_program[] = {
    0x3E, 0x55, // LD A,55h
    0xD3, 0x10, // OUT (10h),A

    0x3E, 0xAA, // LD A,AAh
    0xD3, 0x10, // OUT (10h),A

    0xC3, 0x00, 0x00 // JP 0000h
};

static const uint8_t test6_2_program[] = {
    0xDB, 0x10,       // IN A,(10h)
    0x32, 0x00, 0x40, // LD (4000h),A
    0xC3, 0x00, 0x00  // JP 0000h
};

static const uint8_t test6_3_program[] = {
    // LOOP: 0000h
    0x3E, 0x55, // 0000: LD A,55h
    0xD3, 0x10, // 0002: OUT (10h),A

    0x3E, 0xAA, // 0004: LD A,AAh
    0xD3, 0x11, // 0006: OUT (11h),A

    0xAF,       // 0008: XOR A
    0xDB, 0x10, // 0009: IN A,(10h)
    0xFE, 0x55, // 000B: CP 55h
    0x20, 0x0F, // 000D: JR NZ,001Eh

    0xAF,       // 000F: XOR A
    0xDB, 0x11, // 0010: IN A,(11h)
    0xFE, 0xAA, // 0012: CP AAh
    0x20, 0x08, // 0014: JR NZ,001Eh

    // PASS: 0016h
    0x3E, 0xA5,       // 0016: LD A,A5h
    0x32, 0x00, 0x40, // 0018: LD (4000h),A
    0xC3, 0x00, 0x00, // 001B: JP 0000h

    // FAIL: 001Eh
    0x3E, 0xFF,       // 001E: LD A,FFh
    0x32, 0x00, 0x40, // 0020: LD (4000h),A
    0xC3, 0x1E, 0x00  // 0023: JP 001Eh
};

static const uint8_t test8_3_read_program[] = {
    0x3A, 0x00, 0x40, // LD A,(4000H)
    0x32, 0x02, 0x40, // LD (4002H),A
    0xC3, 0x06, 0x00  // JP 0006H
};

static const uint8_t test8_3_write_program[] = {
    0x3E, 0x55,       // LD A,55H
    0x32, 0x00, 0x40, // LD (4000H),A

    0x3E, 0xAA,       // LD A,0AAH
    0x32, 0x01, 0x40, // LD (4001H),A

    0xC3, 0x0A, 0x00 // JP 000AH
};

const uint8_t test8_3_verify_program[] = {
    0x3A, 0x00, 0x40, // LD A,(4000H)
    0xFE, 0x55,       // CP 55H
    0x20, 0x0F,       // JR NZ,FAIL

    0x3A, 0x01, 0x40, // LD A,(4001H)
    0xFE, 0xFF,       // CP FFH
    0x20, 0x08,       // JR NZ,FAIL

    0x3E, 0xA5,       // LD A,A5H
    0x32, 0x02, 0x40, // LD (4002H),A
    0xC3, 0x13, 0x00, // JP 0013H

    0x3E, 0xFF,       // FAIL: LD A,FFH
    0x32, 0x02, 0x40, // LD (4002H),A
    0xC3, 0x1B, 0x00  // JP 001BH
};

//
// Test 8-4:
// Abort I/O WRITE while WAIT# is asserted.
//

static const uint8_t test8_4_program[] = {
    0x3E, 0x55, // LD A,55h
    0xD3, 0x10, // OUT (10h),A

    0x3E, 0xAA, // LD A,0AAh
    0xD3, 0x11, // OUT (11h),A

    0xDB, 0x11,       // IN A,(11h)
    0x32, 0x00, 0x40, // LD (4000h),A

    0xC3, 0x0D, 0x00 // JP 000Dh
};

static const uint8_t test8_5_program[] = {
    0xDB, 0x10,         // IN A,(10h)
    0x32, 0x01, 0x40,   // LD (4001h),A

    0xDB, 0x11,         // IN A,(11h)
    0x32, 0x00, 0x40,   // LD (4000h),A

    0xC3, 0x0A, 0x00    // JP 000Ah
};

//
// Test 8-8:
// Repeated stop/restart verification.
//
// Exercise all four bus access types,
// then publish a completion marker.
//

static const uint8_t test8_8_program[] = {

    // 0000: LD A,55h
    0x3E, 0x55,

    // 0002: LD (4000h),A
    0x32, 0x00, 0x40,

    // 0005: LD A,(4000h)
    0x3A, 0x00, 0x40,

    // 0008: OUT (10h),A
    0xD3, 0x10,

    // 000A: LD A,AAh
    0x3E, 0xAA,

    // 000C: OUT (11h),A
    0xD3, 0x11,

    // 000E: IN A,(10h)
    0xDB, 0x10,

    // 0010: LD (4001h),A
    0x32, 0x01, 0x40,

    // 0013: IN A,(11h)
    0xDB, 0x11,

    // 0015: LD (4002h),A
    0x32, 0x02, 0x40,

    // 0018: LD A,A5h
    0x3E, 0xA5,

    // 001A: LD (4003h),A
    0x32, 0x03, 0x40,

    // 001D: JP 001Dh
    0xC3, 0x1D, 0x00
};

#if Z80_TEST_8_3_MODE == 11

static const uint8_t test64k_program[] = {
    // 0000: DI
    0xF3,

    // 0001: LD C,00h
    0x0E, 0x00,

    // 0003: FILL: LD HL,0100h
    0x21, 0x00, 0x01,

    // 0006: FILL_LOOP
    0x7C,             // LD A,H
    0xAD,             // XOR L
    0xA9,             // XOR C
    0x77,             // LD (HL),A
    0x23,             // INC HL
    0x7C,             // LD A,H
    0xB5,             // OR L
    0x20, 0xF7,       // JR NZ,0006h

    // 000F: LD HL,0100h
    0x21, 0x00, 0x01,

    // 0012: VERIFY_LOOP
    0x7C,             // LD A,H
    0xAD,             // XOR L
    0xA9,             // XOR C
    0xBE,             // CP (HL)
    0x20, 0x12,       // JR NZ,002Ah
    0x23,             // INC HL
    0x7C,             // LD A,H
    0xB5,             // OR L
    0x20, 0xF5,       // JR NZ,0012h

    // 001D:
    0x79,             // LD A,C
    0xB7,             // OR A
    0x20, 0x04,       // JR NZ,0025h
    0x0E, 0xFF,       // LD C,FFh
    0x18, 0xDE,       // JR 0003h

    // 0025: PASS
    0x3E, 0xA5,       // LD A,A5h
    0x18, 0x03,       // JR 002Ch

    // 0029: Padding (not executed)
    0x00,

    // 002A: FAIL
    0x3E, 0xFF,       // LD A,FFh

    // 002C: FINISH
    0x32, 0xFF, 0x00, // LD (00FFh),A

    // 002F: STOP
    0x18, 0xFE        // JR 002Fh
};

_Static_assert(
    sizeof(test64k_program) < TEST_64K_RESULT_ADDR,
    "64K test program overlaps result address");

#endif

#if Z80_TEST_8_3_MODE == 12

static const uint8_t test_io_program[] = {
    // 0000: DI
    0xF3,

    //
    // Upper address decode test.
    //

    // 0001: BC=0010h, write 11h, read FF10h
    0x01, 0x10, 0x00, // LD BC,0010h
    0x3E, 0x11,       // LD A,11h
    0xED, 0x79,       // OUT (C),A
    0x06, 0xFF,       // LD B,FFh
    0xED, 0x78,       // IN A,(C)
    0xFE, 0x11,       // CP 11h
    0xC2, 0x7A, 0x00, // JP NZ,FAIL_DECODE

    // 0011: Write 5510h, read AA10h
    0x06, 0x55,       // LD B,55h
    0x3E, 0x22,       // LD A,22h
    0xED, 0x79,       // OUT (C),A
    0x06, 0xAA,       // LD B,AAh
    0xED, 0x78,       // IN A,(C)
    0xFE, 0x22,       // CP 22h
    0xC2, 0x7A, 0x00, // JP NZ,FAIL_DECODE

    // 0020: Write AA10h, read 0010h
    0x06, 0xAA,       // LD B,AAh
    0x3E, 0x33,       // LD A,33h
    0xED, 0x79,       // OUT (C),A
    0x06, 0x00,       // LD B,00h
    0xED, 0x78,       // IN A,(C)
    0xFE, 0x33,       // CP 33h
    0xC2, 0x7A, 0x00, // JP NZ,FAIL_DECODE

    // 002F: Write FF10h, read 5510h
    0x06, 0xFF,       // LD B,FFh
    0x3E, 0x44,       // LD A,44h
    0xED, 0x79,       // OUT (C),A
    0x06, 0x55,       // LD B,55h
    0xED, 0x78,       // IN A,(C)
    0xFE, 0x44,       // CP 44h
    0xC2, 0x7A, 0x00, // JP NZ,FAIL_DECODE

    //
    // Normal pattern.
    //

    // 003E:
    0x01, 0x00, 0x55, // LD BC,5500h

    // 0041: FILL_NORMAL
    0x79,             // LD A,C
    0xED, 0x79,       // OUT (C),A
    0x0C,             // INC C
    0xC2, 0x41, 0x00, // JP NZ,FILL_NORMAL

    // 0048:
    0x01, 0x00, 0xAA, // LD BC,AA00h

    // 004B: VERIFY_NORMAL
    0xED, 0x78,       // IN A,(C)
    0xB9,             // CP C
    0xC2, 0x7F, 0x00, // JP NZ,FAIL_NORMAL
    0x0C,             // INC C
    0xC2, 0x4B, 0x00, // JP NZ,VERIFY_NORMAL

    //
    // Inverted pattern.
    //

    // 0055:
    0x01, 0x00, 0xAA, // LD BC,AA00h

    // 0058: FILL_INVERT
    0x79,             // LD A,C
    0x2F,             // CPL
    0xED, 0x79,       // OUT (C),A
    0x0C,             // INC C
    0xC2, 0x58, 0x00, // JP NZ,FILL_INVERT

    // 0060:
    0x01, 0x00, 0x55, // LD BC,5500h

    // 0063: VERIFY_INVERT
    0xED, 0x78,       // IN A,(C)
    0x2F,             // CPL
    0xB9,             // CP C
    0xC2, 0x84, 0x00, // JP NZ,FAIL_INVERT
    0x0C,             // INC C
    0xC2, 0x63, 0x00, // JP NZ,VERIFY_INVERT

    //
    // Publish result.
    //

    // 006E: PASS
    0x3E, 0xA5,       // LD A,A5h
    0xC3, 0x86, 0x00, // JP FINISH

    // 0073-0079: Padding
    0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00,

    // 007A: FAIL_DECODE
    0x3E, 0xE1,       // LD A,E1h
    0xC3, 0x86, 0x00, // JP FINISH

    // 007F: FAIL_NORMAL
    0x3E, 0xE2,       // LD A,E2h
    0xC3, 0x86, 0x00, // JP FINISH

    // 0084: FAIL_INVERT
    0x3E, 0xE3,       // LD A,E3h

    // 0086: FINISH
    0x32, 0xFF, 0x00, // LD (00FFh),A

    // 0089: STOP
    0xC3, 0x89, 0x00  // JP STOP
};

_Static_assert(
    sizeof(test_io_program) == 0x8Cu,
    "Unexpected I/O test program size");

_Static_assert(
    sizeof(test_io_program) <= TEST_IO_RESULT_ADDR,
    "I/O test program overlaps result address");

#endif
#if Z80_TEST_8_3_MODE == 14

static const uint8_t test_cpm_io_program[] = {

    // 0000: DI
    0xF3,

    //
    // Read all 256 I/O ports.
    // Store results at 4000h-40FFh.
    //

    // 0001: LD BC,0000h
    0x01, 0x00, 0x00,

    // 0004: LD HL,4000h
    0x21, 0x00, 0x40,

    // 0007: READ_BEFORE
    0xED, 0x78,       // IN A,(C)
    0x77,             // LD (HL),A
    0x23,             // INC HL
    0x0C,             // INC C
    0xC2, 0x07, 0x00, // JP NZ,0007h

    //
    // Write all 256 I/O ports.
    // Data = port number.
    //

    // 000F: LD BC,5500h
    0x01, 0x00, 0x55,

    // 0012: WRITE_ALL
    0x79,             // LD A,C
    0xED, 0x79,       // OUT (C),A
    0x0C,             // INC C
    0xC2, 0x12, 0x00, // JP NZ,0012h

    //
    // Read all 256 I/O ports again.
    // Store results at 4100h-41FFh.
    //

    // 0019: LD BC,AA00h
    0x01, 0x00, 0xAA,

    // 001C: LD HL,4100h
    0x21, 0x00, 0x41,

    // 001F: READ_AFTER
    0xED, 0x78,       // IN A,(C)
    0x77,             // LD (HL),A
    0x23,             // INC HL
    0x0C,             // INC C
    0xC2, 0x1F, 0x00, // JP NZ,001Fh

    //
    // Publish completion marker.
    //

    // 0027: LD A,A5h
    0x3E, 0xA5,

    // 0029: LD (00FFh),A
    0x32, 0xFF, 0x00,

    // 002C: STOP
    0xC3, 0x2C, 0x00  // JP 002Ch
};

_Static_assert(
    sizeof(test_cpm_io_program) == 0x2Fu,
    "Unexpected CP/M I/O test program size");

_Static_assert(
    sizeof(test_cpm_io_program) <= TEST_CPM_IO_RESULT_ADDR,
    "CP/M I/O test program overlaps result address");

#endif

//
//
//
#define LOAD_TEST_CODE(array)              \
    do {                                   \
        memcpy(mem, array, sizeof(array)); \
    } while (0)

void z80_test_code(void) {
#if 0
    memcpy(mem, test1_program, sizeof(test1_program));
#endif
#if 0
    // JP 1234h
    mem[0x0000] = 0xC3;
    mem[0x0001] = 0x34;
    mem[0x0002] = 0x12;

    // JP 0000h
    mem[0x1234] = 0xC3;
    mem[0x1235] = 0x00;
    mem[0x1236] = 0x00;
#endif
#if 0
    memcpy(mem, test3_program, sizeof(test3_program));
    atomic_store_explicit(&z80_write_result, 0u, memory_order_relaxed);
#endif
#if 0
    memcpy(mem, test4_program, sizeof(test4_program));
    atomic_store_explicit(&z80_write_result, 0u, memory_order_relaxed);
#endif
#if 0
    memcpy(mem, test5_program, sizeof(test5_program));
    //atomic_store_explicit(&z80_write_result, 0u, memory_order_relaxed);
#endif
#if 0
    LOAD_TEST_CODE(test6_1_program);
#endif
#if 0
    memset(io_test, 0x00, sizeof(io_test));
    io_test[0x10] = 0x55;
    LOAD_TEST_CODE(test6_2_program);
#endif
#if 0
    memset(io_test, 0x00, sizeof(io_test));
    LOAD_TEST_CODE(test6_3_program);
#endif

//
// Select exactly one test program per mode.
//
// Keep all mode-specific program loaders in a single
// mutually exclusive conditional chain to prevent
// a selected program from being overwritten by
// another loader or the default program.
//
#if Z80_TEST_8_3_MODE == 1 || Z80_TEST_8_3_MODE == 8
    LOAD_TEST_CODE(test8_3_read_program);
    mem[0x4000u] = 0x55u;
    mem[0x4002u] = 0xFFu;
#elif Z80_TEST_8_3_MODE == 2
    LOAD_TEST_CODE(test8_3_write_program);
    mem[0x4000u] = 0xFFu;
    mem[0x4001u] = 0xFFu;
    mem[0x4002u] = 0x00u;
#elif Z80_TEST_8_3_MODE == 3
    LOAD_TEST_CODE(test8_4_program);
    io_test[0x10u] = 0xFFu;
    io_test[0x11u] = 0xFFu;
    mem[0x4000u] = 0xFFu;
#elif Z80_TEST_8_3_MODE == 4 || Z80_TEST_8_3_MODE == 5 || \
      Z80_TEST_8_3_MODE == 6 || Z80_TEST_8_3_MODE == 7 || \
      Z80_TEST_8_3_MODE == 9

    //
    // Test 8-5:
    // RESET recovery during I/O READ.
    //
    // Test 8-6-2:
    // RESET recovery during DATA_OUT TX FIFO FULL.
    //
    // Both tests use the same Z80 program
    // and initial memory/I/O register values.
    //

    LOAD_TEST_CODE(test8_5_program);

    //
    // Initialize I/O READ data.
    //

    io_test[0x10u] = 0x55u;
    io_test[0x11u] = 0xAAu;

    //
    // Initialize verification area.
    //

    mem[0x4000u] = 0xFFu;
    mem[0x4001u] = 0xFFu;
#elif Z80_TEST_8_3_MODE == 10 || Z80_TEST_8_3_MODE == 13
    LOAD_TEST_CODE(test8_8_program);

    //
    // Initialize verification area.
    //

    mem[0x4000u] = 0xFFu;
    mem[0x4001u] = 0xFFu;
    mem[0x4002u] = 0xFFu;
    mem[0x4003u] = 0xFFu;

    io_test[0x10u] = 0xFFu;
    io_test[0x11u] = 0xFFu;

    //
    // Initialize retention check area.
    // These values must survive all restarts.
    //

    mem[0x4100u] = 0x12u;
    mem[0x4101u] = 0x34u;
    mem[0x4102u] = 0x56u;
    mem[0x4103u] = 0x78u;

    io_test[0x20u] = 0x5Au;
    io_test[0x21u] = 0xA5u;
#elif Z80_TEST_8_3_MODE == 11

    LOAD_TEST_CODE(test64k_program);

    mem[TEST_64K_RESULT_ADDR] = 0x00u;
#elif Z80_TEST_8_3_MODE == 12

    LOAD_TEST_CODE(test_io_program);

    //
    // Initialize I/O ports and result area.
    //

    memset(io_test, 0xA5, sizeof(io_test));

    mem[TEST_IO_RESULT_ADDR] = 0x00u;
#elif Z80_TEST_8_3_MODE == 14

    LOAD_TEST_CODE(test_cpm_io_program);

    //
    // Initialize verification areas.
    //

    memset(&mem[TEST_CPM_IO_BEFORE_ADDR],
           0xCC, 256u);

    memset(&mem[TEST_CPM_IO_AFTER_ADDR],
           0xCC, 256u);

    mem[TEST_CPM_IO_RESULT_ADDR] = 0x00u;
#elif Z80_TEST_8_3_MODE == 19

//
// CP/M Step 4-4:
// Z80 USB CDC console echo test.
//

static const uint8_t test_cpm_cdc_program[] = {

    // 0000: DI
    0xF3,

    //
    // RX_WAIT
    //

    // 0001: IN A,(00h)
    0xDB, 0x00,

    // 0003: AND 02h
    0xE6, 0x02,

    // 0005: JR Z,0001h
    0x28, 0xFA,

    // 0007: IN A,(01h)
    0xDB, 0x01,

    // 0009: LD B,A
    0x47,

    //
    // TX_WAIT
    //

    // 000A: IN A,(00h)
    0xDB, 0x00,

    // 000C: AND 01h
    0xE6, 0x01,

    // 000E: JR Z,000Ah
    0x28, 0xFA,

    // 0010: LD A,B
    0x78,

    // 0011: OUT (01h),A
    0xD3, 0x01,

    // 0013: JR 0001h
    0x18, 0xEC
};

_Static_assert(
    sizeof(test_cpm_cdc_program) == 0x15u,
    "Unexpected CDC echo program size");
    LOAD_TEST_CODE(test_cpm_cdc_program);

#else
    LOAD_TEST_CODE(test5_program);
#endif
}
