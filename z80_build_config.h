
#ifndef Z80_BUILD_CONFIG_H
#define Z80_BUILD_CONFIG_H

//
// Common build configuration.
//
// Production and test builds share the same feature
// selection interface, but obtain their configuration
// from different sources.
//
// Production configuration must remain independent of
// development test modes and the test directory.
//

//
// The build system must explicitly select the build type.
//
// Do not silently default to either configuration.
// An omitted or invalid definition must fail the build
// rather than produce unintended firmware.
//
#ifndef Z80_BUILD_TEST
#error "Z80_BUILD_TEST must be explicitly defined"
#endif

#if Z80_BUILD_TEST != 0 && Z80_BUILD_TEST != 1
#error "Z80_BUILD_TEST must be 0 or 1"
#endif

//
// Hardware configuration is independent of build type.
//
#include "z80_pio_config.h"

#if Z80_BUILD_TEST

//
// Development and regression test configuration.
//
// Preserve the existing MODE/SUBTEST selection and
// its associated feature settings and safety guards.
//
#include "test/z80_test_config.h"

#else

//
// Production configuration.
//
// Enable all services required by the CP/M system.
// Their availability must not depend on a test mode.
//
#define Z80_USE_REAL_FDC     1
#define Z80_USE_BOOT_MONITOR 1
#define Z80_USE_CPM_IO       1

//
// Exclude RAW test statistics and fault injection.
//
// Production error handling remains active.
// Only development-specific instrumentation and
// artificial fault injection are disabled.
//
#define RAW_TEST_ENABLE_STATS             0
#define RAW_TEST_ENABLE_FAULT             0
#define RAW_TEST_ENABLE_RELEASE_FAULT     0
#define RAW_TEST_ENABLE_DESTRUCTIVE_FAULT 0

//
// Disable floppy test-specific restrictions.
//
// Permanent address range checks, metadata protection,
// and flash ownership checks remain active.
//
#define FLP_TEST_LIMIT_WRITE_LBA2001 0
#define FLP_TEST_BLOCK_DESTRUCTIVE   0
#define FLP_TEST_METADATA_GUARD      0
#define FLP_TEST_ALLOW_LAST_SECTOR   0

//
// Disable RAW test-specific restrictions.
//
// These flags do not control the permanent validation
// and protection mechanisms of the RAW service.
//
#define RAW_TEST_REJECT_WRITE_COMMAND   0
#define RAW_TEST_WRITE_INHIBITED        0
#define RAW_TEST_LIMIT_WRITE_LAST_BLOCK 0
#define RAW_TEST_BLOCK_DESTRUCTIVE      0

//
// Exclude internal boot monitor test entry points.
//
#define BOOT_MONITOR_TEST_ENABLE_XS 0

//
// Production configuration consistency checks.
//
// Keep these checks independent of the feature
// definitions above so that accidental configuration
// changes are detected at compile time.
//

#if Z80_USE_REAL_FDC != 1 || \
    Z80_USE_BOOT_MONITOR != 1 || \
    Z80_USE_CPM_IO != 1
#error "Production build requires all CP/M services"
#endif

#if RAW_TEST_ENABLE_STATS != 0 || \
    RAW_TEST_ENABLE_FAULT != 0 || \
    RAW_TEST_ENABLE_RELEASE_FAULT != 0 || \
    RAW_TEST_ENABLE_DESTRUCTIVE_FAULT != 0
#error "RAW test instrumentation is forbidden in production"
#endif

#if FLP_TEST_LIMIT_WRITE_LBA2001 != 0 || \
    FLP_TEST_BLOCK_DESTRUCTIVE != 0 || \
    FLP_TEST_METADATA_GUARD != 0 || \
    FLP_TEST_ALLOW_LAST_SECTOR != 0
#error "Floppy test guards are forbidden in production"
#endif

#if RAW_TEST_REJECT_WRITE_COMMAND != 0 || \
    RAW_TEST_WRITE_INHIBITED != 0 || \
    RAW_TEST_LIMIT_WRITE_LAST_BLOCK != 0 || \
    RAW_TEST_BLOCK_DESTRUCTIVE != 0
#error "RAW test guards are forbidden in production"
#endif

#if BOOT_MONITOR_TEST_ENABLE_XS != 0
#error "Boot monitor test interfaces are forbidden in production"
#endif

//
// Production CP/M requires the full 64 KiB Z80
// address space.
//
// Enabling the measurement pin repurposes an address
// pin and reduces the accessible address space to
// 32 KiB. Such a configuration is suitable only for
// controlled development measurements.
//
#if Z80_USE_TEST_PIN != 0
#error "Production build requires the full 64 KiB address space"
#endif

#endif // Z80_BUILD_TEST

#endif // Z80_BUILD_CONFIG_H
