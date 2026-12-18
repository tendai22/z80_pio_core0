//
// z80_test_hooks.h
//
// Common test hook interface for the Z80 bus controller.
//
// Keep the bus controller independent of development test
// sources and MODE-specific configuration.
//
// Test builds use the original test hook implementations.
// Production builds use the same disabled hook expansions
// as the existing CP/M system test configuration (MODE 26).
//

#ifndef Z80_TEST_HOOKS_H
#define Z80_TEST_HOOKS_H

#include "z80_build_config.h"

#if Z80_BUILD_TEST

//
// Preserve the original MODE-specific hook definitions,
// including reset requests, fault injection and control
// flow changes required by the regression tests.
//
#include "test/z80_test.h"

#else

//
// Production build.
//
// Disable all development test hooks at preprocessing time.
//
// The disabled hooks must not evaluate their arguments,
// access test state or introduce runtime branches.
//
// Keep these expansions identical to the disabled forms
// in test/z80_test.h to preserve the existing bus control
// behavior and timing.
//

//
// Memory access hooks.
//
#define Z80_TEST_HOOK_MEM_READ(address)  ((void)0)
#define Z80_TEST_HOOK_MEM_WRITE(address) ((void)0)

//
// I/O access hooks.
//
#define Z80_TEST_HOOK_IO_WRITE(port) ((void)0)
#define Z80_TEST_HOOK_IO_READ(port)  ((void)0)

//
// DATA_OUT TX FIFO fault injection hooks.
//
#define Z80_TEST_HOOK_DATA_OUT_INJECT(port) ((void)0)
#define Z80_TEST_HOOK_DATA_OUT_WAIT()       ((void)0)

//
// CYCLE_DETECT RX FIFO fault injection hooks.
//
#define Z80_TEST_HOOK_CYCLE_DETECT_INJECT(port) ((void)0)
#define Z80_TEST_HOOK_CYCLE_DETECT_WAIT()       ((void)0)

//
// WAITGEN TX FIFO fault injection hooks.
//
#define Z80_TEST_HOOK_WAITGEN_INJECT(port) ((void)0)
#define Z80_TEST_HOOK_WAITGEN_WAIT()       ((void)0)

//
// Invalid bus cycle injection hooks.
//
#define Z80_TEST_HOOK_INVALID1(pins)      ((void)0)
#define Z80_TEST_HOOK_INVALID0(port, pins) ((void)0)

//
// The dispatch label is not a statement.
//
// Its disabled form must expand to nothing because the
// call site intentionally has no terminating semicolon.
//
#define Z80_TEST_DISPATCH_LABEL()

#endif // Z80_BUILD_TEST

#endif // Z80_TEST_HOOKS_H
