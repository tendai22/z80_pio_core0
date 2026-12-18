# Generated Cmake Pico project file

cmake_minimum_required(VERSION 3.13)

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Initialise pico_sdk from installed location
# (note this can come from environment, CMake cache etc)

# == DO NOT EDIT THE FOLLOWING LINES for the Raspberry Pi Pico VS Code Extension to work ==
if(WIN32)
    set(USERHOME $ENV{USERPROFILE})
else()
    set(USERHOME $ENV{HOME})
endif()
set(sdkVersion 2.3.1)
set(toolchainVersion 15_2_Rel1)
set(picotoolVersion 2.3.1)
set(picoVscode ${USERHOME}/.pico-sdk/cmake/pico-vscode.cmake)
if (EXISTS ${picoVscode})
    include(${picoVscode})
endif()
# ====================================================================================
set(PICO_BOARD waveshare_rp2350_zero CACHE STRING "Board type")

# Disable USB background task.
# USB hardware interrupts remain enabled.
set(PICO_STDIO_USB_ENABLE_IRQ_BACKGROUND_TASK 0 CACHE BOOL
    "Disable stdio USB background task")

# Pull in Raspberry Pi Pico SDK (must be before project)
include(pico_sdk_import.cmake)

project(z80_pio_core0 C CXX ASM)

# Initialise the Raspberry Pi Pico SDK
pico_sdk_init()

#
# Build configuration
#
# Production firmware is the default.
# Development tests must be explicitly enabled to prevent
# test hooks and fault injection from entering release builds.
#
option(Z80_BUILD_TEST
    "Build Z80 development and regression tests"
    OFF
)

#
# Target definition
#
add_executable(z80_pio_core0)

#
# Separate production and test firmware artifact names.
#
# Keep the logical target name unchanged so that existing
# SDK integration and target-specific settings remain valid.
# Distinct output names reduce the risk of accidentally
# flashing development firmware as a production release.
#
if(Z80_BUILD_TEST)
    set_target_properties(z80_pio_core0 PROPERTIES
        OUTPUT_NAME z80_pio_core0_test
    )
endif()

#
# Z80 bus control
#
target_sources(z80_pio_core0 PRIVATE
    z80_pio_core0.c
    z80_clk.c
)

#
# Z80 test framework
#
# Register test sources only when explicitly requested.
# Production builds must not depend on the test directory,
# even when it is absent from the source tree.
#
if(Z80_BUILD_TEST)
    target_sources(z80_pio_core0 PRIVATE
        test/z80_test.c
        test/z80_test2.c
        test/z80_test3.c
        test/z80_test_code.c
    )
endif()

#
# Core0-1 interface
#
target_sources(z80_pio_core0 PRIVATE
    io_shared.c
)

#
# CP/M virtual I/O devices
#
target_sources(z80_pio_core0 PRIVATE
    cpm_system.c
    cpm_io.c
    vuart.c
    cdc_console.c
    flp_service.c
    boot_monitor.c
    raw_service.c
    raw_client.c
)

#
# QMI FLASH / Virtual floppy
#
target_sources(z80_pio_core0 PRIVATE
    qmi_flash.c
    pt_qmi_flash.c
    pt_qmi_floppy.c
    flash_owner.c
    memprt.c
)

#
# Generate protothread tables
#
include(cmake/generate_pt_tables.cmake)

generate_pt_tables(z80_pio_core0
    pt_qmi_flash.c
    pt_qmi_floppy.c
)

#
# Common utility modules
#
target_sources(z80_pio_core0 PRIVATE
    crc32.c
    crc16.c
    parse_utils.c
    disk_metadata.c
    xmodem_packet.c
    xmodem.c
)


target_compile_definitions(z80_pio_core0 PRIVATE
    PICO_STDIO_USB_ENABLE_IRQ_BACKGROUND_TASK=0
)

#
# Explicitly select the C-level build configuration.
#
# CMake uses boolean option values, whereas the common
# configuration header requires a numeric value of 0 or 1.
# Always define the macro to avoid ambiguous build selection.
#
if(Z80_BUILD_TEST)
    target_compile_definitions(z80_pio_core0 PRIVATE
        Z80_BUILD_TEST=1
    )
else()
    target_compile_definitions(z80_pio_core0 PRIVATE
        Z80_BUILD_TEST=0
    )
endif()

pico_set_program_name(z80_pio_core0 "z80_pio_core0")
pico_set_program_version(z80_pio_core0 "0.1")

# no_flash means the target is to run from RAM
# copy_to_ram means burned to FLASH and copy whole of it to ram
pico_set_binary_type(z80_pio_core0 copy_to_ram)

# Generate PIO header
pico_generate_pio_header(z80_pio_core0 
        ${CMAKE_CURRENT_LIST_DIR}/z80_rp2350a.pio)

# Modify the below lines to enable/disable output over UART/USB
pico_enable_stdio_uart(z80_pio_core0 0)
pico_enable_stdio_usb(z80_pio_core0 1)

# unexpected falling-down detection 
target_compile_options(z80_pio_core0 PRIVATE
    -Werror=implicit-fallthrough
)

# Add the standard include files to the build
target_include_directories(z80_pio_core0 PRIVATE
        ${CMAKE_CURRENT_LIST_DIR}
)

# Add any user requested libraries
target_link_libraries(z80_pio_core0
        pico_stdlib
        pico_multicore
        hardware_clocks
        hardware_pio
        hardware_pwm
        )

pico_add_extra_outputs(z80_pio_core0)

