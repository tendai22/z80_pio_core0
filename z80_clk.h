#ifndef Z80_CLK_H
#define Z80_CLK_H

#include <stdint.h>
#include <stdbool.h>

//
// Z80 clock generator configuration
//

#define Z80_CLK_PIN       29u

#define Z80_CLK_MIN_HZ    100u
#define Z80_CLK_MAX_HZ    20000000u

//
// Initialize Z80 clock generator.
//
// 初期状態は発振停止、CLK出力Low。
//
void z80_clk_init(void);

//
// Start Z80 clock.
//
// freq_hz : requested frequency [Hz]
//
// Return:
//   > 0 : actual configured frequency [Hz]
//     0 : error
//
// RESETアサート中、CLK停止中に呼び出す。
//
uint32_t z80_clk_start(uint32_t freq_hz);

//
// Stop Z80 clock.
//
// Return:
//   true  : normal stop
//   false : abnormal stop
//
// 正常停止では最後のHighパルス幅を維持する。
// 異常停止ではCLKを強制Lowにする。
//
// RESETアサート中に呼び出す。
//
bool z80_clk_stop(void);

//
// Get current configured frequency.
//
// Return:
//   > 0 : configured frequency [Hz]
//     0 : stopped
//
uint32_t z80_clk_get_freq(void);

void z80_clk_debug(void);

#endif // Z80_CLK_H
