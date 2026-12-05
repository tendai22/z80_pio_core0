//
// z80_clk.c
//
// Z80 clock generator for RP2350A
//
// GPIO       : GP29
// PWM slice  : 6
// PWM channel: B
//
// Integer clock divider
// Duty cycle = 50%
//
// Glitchless start/stop using PWM CC double buffering.
//

#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include <inttypes.h>
#include "hardware/structs/io_bank0.h"


#include "pico/stdlib.h"

#include "hardware/pwm.h"
#include "hardware/clocks.h"
#include "hardware/structs/pwm.h"

#include "z80_clk.h"


// ==================================================
// Configuration
// ==================================================

#define Z80_CLK_WRAP_TIMEOUT_US    30000u

#define PWM_DIV_MIN                1u
#define PWM_DIV_MAX                255u

#define PWM_HALF_PERIOD_MIN        1u
#define PWM_HALF_PERIOD_MAX        32768u


// ==================================================
// Internal variables
// ==================================================

static uint pwm_slice;
static uint pwm_channel;

static bool initialized = false;

static uint32_t actual_freq_hz = 0;


// ==================================================
// PWM parameters
// ==================================================

typedef struct {
    uint32_t divider;
    uint32_t period;
    uint32_t freq_hz;
} z80_clk_params_t;


void z80_clk_debug(void)
{
    uint32_t mask = 1u << pwm_slice;

    printf("\n--- Z80 CLK DEBUG ---\n");

    printf("PWM slice   : %u\n", pwm_slice);
    printf("PWM channel : %u\n", pwm_channel);

    printf("actual_freq : %" PRIu32 "\n",
           actual_freq_hz);

    printf("PWM EN      : %08" PRIX32 "\n",
           pwm_hw->en);

    printf("PWM enabled : %u\n",
           (unsigned int)((pwm_hw->en & mask) != 0u));

    printf("PWM CSR     : %08" PRIX32 "\n",
           pwm_hw->slice[pwm_slice].csr);

    printf("PWM CTR     : %08" PRIX32 "\n",
           pwm_hw->slice[pwm_slice].ctr);

    printf("PWM CC      : %08" PRIX32 "\n",
           pwm_hw->slice[pwm_slice].cc);

    printf("GPIO CTRL   : %08" PRIX32 "\n",
           io_bank0_hw->io[Z80_CLK_PIN].ctrl);

    printf("GPIO STATUS : %08" PRIX32 "\n",
           io_bank0_hw->io[Z80_CLK_PIN].status);

    printf("GPIO FUNC   : %u\n",
           (unsigned int)gpio_get_function(Z80_CLK_PIN));

    printf("GPIO LEVEL  : %u\n",
           (unsigned int)gpio_get(Z80_CLK_PIN));

    printf("---------------------\n");
}

// ==================================================
// Calculate PWM parameters
//
// PWM frequency:
//
//              clk_sys
// Fpwm = -------------------
//         divider * period
//
// period = TOP + 1
//
// Duty = 50%:
//
// CC = period / 2
//
// divider : integer, 1 - 255
// period  : even, 2 - 65536
//
// 指定周波数に最も近い組み合わせを求める。
// ==================================================

static bool calc_pwm_params(
    uint32_t freq_hz,
    z80_clk_params_t *params)
{
    const uint32_t sys_hz = clock_get_hz(clk_sys);

    uint32_t best_div = 0;
    uint32_t best_period = 0;

    double best_error = 1.0e30;

    if (sys_hz == 0)
        return false;

    if (freq_hz < Z80_CLK_MIN_HZ ||
        freq_hz > Z80_CLK_MAX_HZ)
        return false;

    //
    // Search integer clock dividers.
    //

    for (uint32_t div = PWM_DIV_MIN;
         div <= PWM_DIV_MAX;
         div++) {

        //
        // Calculate ideal half period.
        //

        uint64_t denominator =
            2ull * div * freq_hz;

        uint32_t half_period =
            (uint32_t)(sys_hz / denominator);

        //
        // 理想値の切り捨て側と切り上げ側を調べる。
        //

        for (uint32_t i = 0; i < 2; i++) {

            uint32_t half = half_period + i;

            if (half < PWM_HALF_PERIOD_MIN)
                half = PWM_HALF_PERIOD_MIN;

            if (half > PWM_HALF_PERIOD_MAX)
                half = PWM_HALF_PERIOD_MAX;

            uint32_t period = half * 2u;

            double freq =
                (double)sys_hz /
                ((double)div * period);

            //
            // Maximum output frequency limit.
            //

            if (freq > Z80_CLK_MAX_HZ)
                continue;

            //
            // Calculate absolute frequency error.
            //

            double error = freq - freq_hz;

            if (error < 0.0)
                error = -error;

            //
            // Update best parameters.
            //
            // 同じ誤差の場合は、先に見つかった
            // 小さいdividerを優先する。
            //

            if (error < best_error) {

                best_error = error;

                best_div = div;
                best_period = period;
            }
        }

        //
        // Exact frequency found.
        //

        if (best_error == 0.0)
            break;
    }

    if (best_div == 0)
        return false;

    //
    // Store calculated parameters.
    //

    uint64_t divisor =
        (uint64_t)best_div * best_period;

    params->divider = best_div;
    params->period = best_period;

    //
    // Round actual frequency to integer Hz.
    //

    params->freq_hz =
        (uint32_t)((sys_hz + divisor / 2u) /
                   divisor);

    return true;
}


// ==================================================
// Wait for PWM wrap
//
// CPU割り込みは使用しない。
// PWMのRAW interrupt statusをポーリングする。
//
// 呼び出し前のWRAPフラグをクリアし、
// 新たなWRAPの発生を待つ。
//
// CC変更後に呼び出すことで、
// CC値の反映を待つことができる。
//
// Return:
//   true  : wrap detected
//   false : timeout
// ==================================================

static bool wait_pwm_wrap(void)
{
    const uint32_t mask = 1u << pwm_slice;

    //
    // Clear previous wrap status.
    //

    pwm_clear_irq(pwm_slice);

    //
    // Start timeout measurement.
    //

    const uint32_t start = time_us_32();

    //
    // Wait for a new wrap event.
    //

    while ((pwm_hw->intr & mask) == 0u) {

        uint32_t elapsed =
            (uint32_t)(time_us_32() - start);

        if (elapsed >= Z80_CLK_WRAP_TIMEOUT_US)
            return false;

        tight_loop_contents();
    }

    //
    // Clear wrap status.
    //

    pwm_clear_irq(pwm_slice);

    return true;
}


// ==================================================
// Force PWM stop
//
// 正常停止時:
//   CC=0が反映された後に呼び出す。
//   既にLowなのでパルス短縮は発生しない。
//
// 異常停止時:
//   パルス幅よりも停止を優先する。
//   パルス短縮が発生する可能性がある。
//
// RESETアサート中にのみ使用する。
// ==================================================

static void force_pwm_stop(void)
{
    //
    // Force external CLK Low.
    //

    gpio_set_outover(
        Z80_CLK_PIN,
        GPIO_OVERRIDE_LOW);

    //
    // Disable PWM counter.
    //

    pwm_set_enabled(pwm_slice, false);

    //
    // Reset compare value and counter.
    //

    pwm_set_chan_level(
        pwm_slice,
        pwm_channel,
        0);

    pwm_set_counter(pwm_slice, 0);

    //
    // Clear remaining wrap status.
    //

    pwm_clear_irq(pwm_slice);

    //
    // Update software state.
    //

    actual_freq_hz = 0;
}


// ==================================================
// Initialize Z80 clock generator
//
// Initial state:
//   PWM disabled
//   CC = 0
//   CTR = 0
//   CLK output = Low
//
// Core1から呼び出す。
// ==================================================

void z80_clk_init(void)
{
    //
    // Initialization is performed only once.
    //

    if (initialized)
        return;

    //
    // Get PWM slice and channel.
    //

    pwm_slice =
        pwm_gpio_to_slice_num(Z80_CLK_PIN);

    pwm_channel =
        pwm_gpio_to_channel(Z80_CLK_PIN);

    //
    // Keep CLK Low using SIO during initialization.
    //

    gpio_init(Z80_CLK_PIN);

    gpio_put(Z80_CLK_PIN, 0);

    gpio_set_dir(Z80_CLK_PIN, GPIO_OUT);

    //
    // Disable PWM.
    //

    pwm_set_enabled(pwm_slice, false);

    //
    // Disable PWM interrupt.
    //
    // RAW interrupt status remains available.
    //

    pwm_set_irq_enabled(pwm_slice, false);

    //
    // Initial PWM configuration.
    //

    pwm_config config =
        pwm_get_default_config();

    pwm_config_set_phase_correct(
        &config, false);

    pwm_config_set_clkdiv(
        &config, 1.0f);

    pwm_config_set_wrap(
        &config, 1);

    //
    // Normal polarity.
    //

    pwm_config_set_output_polarity(
        &config, false, false);

    //
    // Initialize PWM without starting it.
    //

    pwm_init(pwm_slice, &config, false);

    //
    // Set Duty = 0%.
    //

    pwm_set_chan_level(
        pwm_slice,
        pwm_channel,
        0);

    pwm_set_counter(pwm_slice, 0);

    pwm_clear_irq(pwm_slice);

    //
    // Select PWM function.
    //
    // PWM is disabled and CC=0.
    //

    gpio_set_function(
        Z80_CLK_PIN,
        GPIO_FUNC_PWM);

    //
    // Keep external CLK Low.
    //
    // gpio_set_function()の後に設定する。
    //

    gpio_set_outover(
        Z80_CLK_PIN,
        GPIO_OVERRIDE_LOW);

    //
    // Update software state.
    //

    actual_freq_hz = 0;

    initialized = true;
}


// ==================================================
// Start Z80 clock
//
// Glitchless start sequence:
//
//  1. Keep external CLK Low.
//  2. Configure PWM.
//  3. Start PWM with CC=0.
//  4. Wait for wrap.
//  5. Release OUTOVER.
//  6. Write CC for 50% duty.
//  7. Wait for wrap.
//
// 最初のHighパルスから規定のパルス幅となる。
//
// Return:
//   > 0 : actual frequency [Hz]
//     0 : error
// ==================================================

uint32_t z80_clk_start(uint32_t freq_hz)
{
    //
    // Check state and parameters.
    //

    if (!initialized)
        return 0;

    if (actual_freq_hz != 0)
        return 0;

    if (freq_hz < Z80_CLK_MIN_HZ ||
        freq_hz > Z80_CLK_MAX_HZ)
        return 0;

    //
    // Calculate PWM parameters.
    //

    z80_clk_params_t params;

    if (!calc_pwm_params(freq_hz, &params))
        return 0;

    //
    // Keep external CLK Low.
    //

    gpio_set_outover(
        Z80_CLK_PIN,
        GPIO_OVERRIDE_LOW);

    //
    // Disable PWM during configuration.
    //

    pwm_set_enabled(pwm_slice, false);

    //
    // Configure PWM.
    //

    pwm_config config =
        pwm_get_default_config();

    pwm_config_set_phase_correct(
        &config, false);

    //
    // Integer divider only.
    //
    // 1 - 255の整数値はfloatで正確に表現できる。
    //

    pwm_config_set_clkdiv(
        &config,
        (float)params.divider);

    pwm_config_set_wrap(
        &config,
        (uint16_t)(params.period - 1u));

    pwm_config_set_output_polarity(
        &config, false, false);

    pwm_init(pwm_slice, &config, false);

    //
    // Set Duty = 0%.
    //

    pwm_set_chan_level(
        pwm_slice,
        pwm_channel,
        0);

    pwm_set_counter(pwm_slice, 0);

    //
    // Start PWM counter.
    //
    // External CLK remains Low.
    //

    pwm_set_enabled(pwm_slice, true);

    //
    // Wait until CC=0 is latched.
    //

    if (!wait_pwm_wrap()) {

        force_pwm_stop();

        return 0;
    }

    //
    // PWM internal output is Low.
    //
    // Release external output override.
    //

    gpio_set_outover(
        Z80_CLK_PIN,
        GPIO_OVERRIDE_NORMAL);

    //
    // Request Duty = 50%.
    //
    // CC is double buffered.
    // The new value is applied at a wrap boundary.
    //

    pwm_set_chan_level(
        pwm_slice,
        pwm_channel,
        (uint16_t)(params.period / 2u));

    //
    // Wait until the new CC is latched.
    //

    if (!wait_pwm_wrap()) {

        force_pwm_stop();

        return 0;
    }

    //
    // Clock generation started successfully.
    //

    actual_freq_hz = params.freq_hz;

    return actual_freq_hz;
}


// ==================================================
// Stop Z80 clock
//
// Glitchless stop sequence:
//
//  1. Write CC=0.
//  2. Wait for wrap.
//  3. Keep external CLK Low using OUTOVER.
//  4. Disable PWM.
//
// 正常停止時は最後のHighパルスを完結させる。
//
// Return:
//   true  : normal stop
//   false : abnormal stop
// ==================================================

bool z80_clk_stop(void)
{
    if (!initialized)
        return false;

    //
    // Already stopped.
    //

    if (actual_freq_hz == 0)
        return true;

    //
    // Request Duty = 0%.
    //
    // The current pulse is completed by PWM.
    //

    pwm_set_chan_level(
        pwm_slice,
        pwm_channel,
        0);

    //
    // Wait until CC=0 is latched.
    //

    bool success = wait_pwm_wrap();

    //
    // Normal case:
    //   PWM output is already Low.
    //
    // Timeout case:
    //   Emergency shutdown.
    //

    force_pwm_stop();

    return success;
}


// ==================================================
// Get current configured frequency
//
// Return:
//   > 0 : configured frequency [Hz]
//     0 : stopped
// ==================================================

uint32_t z80_clk_get_freq(void)
{
    return actual_freq_hz;
}
