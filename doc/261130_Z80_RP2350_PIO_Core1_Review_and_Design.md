# Z80_RP2350 PIO+Core1 バスアクセス設計議事録

対象: <File>261130_Z80_PIO_Core1.md</File>

## 初期指示: Z80バスアクセス設計(PIO-Core1)

PIOとCore1ソフトの組み合わせによるバスアクセス設計を用意する。

TinyUSB CDCシリアル出力と、QMI flash/floppy emulation を Core0にポーリングベースで実装できたので、これに Core1 でZ80バスアクセスに対応させ、CP/Mを動作させることを目標としてプロジェクトを開始する。

### ピンアサイン

RP2350A使用の基板で動作できるように、GPIO0-29までで収めている。

|Z80|RP2350 GPIO|
|---|---|
|A0-A15|GP0-15
|D0-D7|GP16-23
|IORQ|24
|RD|25
|WR|26
|WAIT|27
|RESET|28
|CLK|29

IORQ,RD,WRの3本で、メモリリードサイクル、メモリライトサイクル、IOリードライトサイクルを
区別している。

|IORQ|RD|WR|サイクル|
|---|---|---|---|
|1|1|1|(サイクル開始を待つ)
|1|1|0|メモリライトサイクル
|1|0|1|メモリリードサイクル
|1|0|0|(生じえない)
|0|1|1|(発生可能性はあるが、待ち状態を続ける)
|0|1|0|IOライトサイクル
|0|0|1|IOリードサイクル
|0|0|0|(生じえない)

### 方針

PIOから上記3bitを連続して読み込み、
アセンブリ言語のcomputed jump で上記に従って
「メモリリード」「メモリライト」「I/Oリード」「I/Oライト」サイクルに分岐させる。

PIO|SM|IN|OUT|SET|役割|
|---|---|---|---|---|---|
0|0|GP0-3|GP16-23,8pin|なし|データバス出力Hi-Z制御<br>(mov pc,pins [sideset])
0|1|GP4-7|GP16-23,8pin|なし|データバス出力Hi-Z制御<br>(mov pc,pins [sideset])
0|2|なし|GP0-7,8pin|なし|データ出力(pull, out pins)
1|0|GP24,3pin|なし|なし|Core1: computed goto dispatch table<br> jump tableの入力、待ちなしで<br>get_pm_fifoを続け、<br>jump table のオフセットとして与える
1|1|GP24,1pin|なし|GP27|IORQが来るとすぐにWAITを掛けて、<br>Core1からfifoプッシュされると<br>起動してWAITを1に戻し、<br>IORQが1になるのを待つ

### 最終的な方針

PIO|SM|IN|OUT|SET|役割|
|---|---|---|---|---|---|
0|0|GP0-3|GP16-23,8pin|なし|データバス出力Hi-Z制御<br>(mov pc,pins [sideset])
0|1|GP4-7|GP16-23,8pin|なし|データバス出力Hi-Z制御<br>(mov pc,pins [sideset])
0|2|なし|GP0-7,8pin|なし|データ出力(pull, out pins)
1|0|GP24,3pin|なし|なし|cycle_detect:<br> IORQ/RD/WRの3ビットをpushする。<br>Core1ではIOサイクル開始の<br>イベントとして扱う。
1|1|GP24,1pin|なし|GP27|waitgen: IORQが来るとすぐにWAITを掛けて、<br>Core1からfifoのプッシュを<br>待ち、WAITを1に戻し、<br>IORQが1になるのを待つ

> cycle_detect: 将来的に conditional jump table を実現する際に、pushされる3 ビットでジャンプテーブルのオフセット計算する。

```
; cycle_detect
; PIO1, SM0: cycle_detect
; IN: IORQ/RD/WR, count 3
.program cycle_detect
.wrap_target
    wait 0 pin 0    ; IORQ
    nop     [2]
    in pins, 3      ; IORQ/RD/WR
    push block
    wait 1 pin 0    ; IORQ
.wrap

; waitgen
; PIO1, SM1: waitgen
; IN: IORQ, count: 1
; SET: WAIT, count: 1
.program waitgen
.wrap_target
    wait 0 pin 0
    set pins, 0
    irq set 0       ; for future inter-SM synchronization
    pull block
    set pins, 1
    wait 1 pin 0
.wrap
```


## 逐次記録(以後、対話の記録)

### 初期レビュー
- MREQ#, RFSH# は GPIO 数制約により未接続。
- 実績として emuz80_pico2 の RP2350 Zero版と同様に IORQ#, RD#, WR# のみで運用する方針。
- 割り込み(INT)は未実装。INTAサイクルは発生しない前提。

### WAIT 方針
- WAIT は I/O アクセス時のみ生成。
- メモリアクセスには WAIT を入れない。
- 初期クロックは約 1MHz とし、ロジアナ観測後に高速化を検討。

### アドレス取得
- Core1 が gpio_get_all() を実行。
- A0-A15 を取得してアドレス生成。
- 当面は確実性優先。

### PINDIRS 制御
- RD# に応じて D0-D7 を Hi-Z/出力切替。
- PIO0 SM0, SM1 を使用。
- mov pc,pins による 0番地/1番地ジャンプテーブルを採用。

### Data Output
- PIO0 SM2 を使用。
- Core1 から pio_sm_put() でデータ供給。

### Cycle Detect
- PIO1 SM0。
- IORQ# アサート後に数サイクル待ってから RD#/WR# をサンプリング。
- FIFOへ状態投入。
- irq set 0 を発行。

### WAIT Generator
- PIO1 SM1。
- IRQイベントにより WAIT 制御。
- Core1 完了後に TX FIFO 書き込みで解除。

### メモリ方針
- メモリリード/ライトは WAIT 無し。
- ram[addr] 読み書き。
- 将来的にアクセスタイムを実測評価する。

## PIOプログラム

```pio
.program set_pindirs
.origin 0
.wrap_target
.side_set 4 pindirs
    mov pc, pins side 0xf
    mov pc, pins side 0x0
.wrap

; data_out
; OUT: D0-D8, count: 8
.program data_out
.wrap_target
    out pins, 8
.wrap

; cycle_detect
; PIO1, SM0: cycle_detect
; IN: IORQ/RD/WR, count 3
.program cycle_detect
.wrap_target
    wait 0 pin 0    ; IORQ
    nop     [2]
    in pins, 3      ; IORQ/RD/WR
    push block
    wait 1 pin 0    ; IORQ
.wrap

; waitgen
; PIO1, SM1: waitgen
; IN: IORQ, count: 1
; SET: WAIT, count: 1
.program waitgen
.wrap_target
    wait 0 pin 0
    set pins, 0
    irq set 0       ; for future inter-SM synchronization
    pull block
    set pins, 1
    wait 1 pin 0
.wrap
```

## PIO初期化コード

> この初期化コードは怪しい。Copilot Chatの限界ですね。
> あとでチェックが必要

```c
#include "hardware/pio.h"
#include "hardware/gpio.h"

#include "z80_bus.pio.h"

#define PIN_IORQ   24
#define PIN_RD     25
#define PIN_WR     26
#define PIN_WAIT   27

#define PIN_D0     16

void z80_pio_init(void)
{
    PIO p0 = pio0;
    PIO p1 = pio1;

    uint off_pindirs;
    uint off_data_out;

    uint off_cycle_detect;
    uint off_waitgen;

    //
    // --------------------------------------------------
    // GPIO function select
    // --------------------------------------------------
    //

    for(int gpio=16; gpio<=27; gpio++) {
        pio_gpio_init(p0, gpio);
        pio_gpio_init(p1, gpio);
    }

    //
    // --------------------------------------------------
    // load programs
    // --------------------------------------------------
    //

    off_pindirs =      pio_add_program(p0, &set_pindirs_program);
    off_data_out =     pio_add_program(p0, &data_out_program);
    off_cycle_detect = pio_add_program(p1, &cycle_detect_program);
    off_waitgen =      pio_add_program(p1, &waitgen_program);

    //
    // ==================================================
    // PIO0 SM0
    // set_pindirs
    // IN: RD, count 1
    // GPIO16-19
    // ==================================================
    //

    for (int pin = 16; pin < 24; pin += 4) {
        // pin = 16 and 20
        pio_sm_config c = 
            set_pindirs_program_get_default_config(off_pindirs);
        sm_config_set_in_pins(&c, PIN_RD);
        sm_config_set_sideset_pins(&c, pin);
        pio_sm_set_consecutive_pindirs(p0, 0, pin, 4, true);
        pio_sm_init(p0, 0, off_pindirs, &c);
        pio_sm_set_enabled(p0, 0, true);
    }

    //
    // ==================================================
    // PIO0 SM1
    // set_pindirs
    // GPIO20-23
    // ==================================================
    //

    {
        pio_sm_config c =
            set_pindirs_program_get_default_config(off_pindirs);
        sm_config_set_in_pins(&c, PIN_RD);
        sm_config_set_sideset_pins(&c, 20);
        pio_sm_set_consecutive_pindirs(p0, 1, 20, 4, true);
        pio_sm_init(p0, 1, off_pindirs, &c);
        pio_sm_set_enabled(p0, 1, true);
    }

    //
    // ==================================================
    // PIO0 SM2
    // data_out
    // GPIO16-23
    // ==================================================
    //

    {
        pio_sm_config c =
            data_out_program_get_default_config(off_data_out);
        sm_config_set_out_pins(&c, PIN_D0, 8);
        sm_config_set_out_shift(&c, false, true, 8);        // autopull==true, 
                                                            //  so need not pull in PIO machine code
        pio_sm_set_consecutive_pindirs(p0, 2, PIN_D0, 8, true);
        pio_sm_init(p0, 2, off_data_out, &c);
        pio_sm_set_enabled(p0, 2, true);
    }

    //
    // ==================================================
    // PIO1 SM0
    // cycle_detect
    // GPIO24-26
    // ==================================================
    //

    {
        pio_sm_config c =
            cycle_detect_program_get_default_config(off_cycle_detect);
        sm_config_set_in_pins(&c, PIN_IORQ);
        sm_config_set_in_pin_count(&c, 3);
        sm_config_set_in_shift(&c, false, true, 3);
        pio_sm_init(p1, 0, off_cycle_detect, &c);
        pio_sm_set_enabled(p1, 0, true);
    }

    //
    // ==================================================
    // PIO1 SM1
    // waitgen
    // IN: IORQ, count: 1
    // SET: WAIT, count 1
    // ==================================================
    //

    {
        pio_sm_config c = 
            waitgen_program_get_default_config(off_waitgen);
        sm_config_set_in_pins(&c, PIN_IORQ);
        sm_config_set_in_pin_count(&c, 1);
        sm_config_set_set_pins(&c, PIN_WAIT, 1);
        pio_sm_set_consecutive_pindirs(p1, 1, PIN_WAIT, 1, true);
        pio_sm_init(p1, 1, off_waitgen, &c);
        pio_sm_set_enabled(p1, 1, true);
    }

    //
    // WAIT# idle = High
    //

    pio_sm_exec(p1, 1, pio_encode_set(pio_pins, 1));
}
```

## Core1メインループ(現時点版)

```c
void core1_main(void)
{
    uint32_t gpio;
    uint16_t addr;
    uint8_t data;

    bool iorq;
    bool rd;
    bool wr;

    for(;;)
    {
        gpio = gpio_get_all();

        iorq = !(gpio & (1u << PIN_IORQ));
        rd   = !(gpio & (1u << PIN_RD));
        wr   = !(gpio & (1u << PIN_WR));

        addr = gpio & 0xffff;

        if(!iorq && rd) {
            data = ram[addr];
            pio_sm_put(pio0, 2, data);
            continue;
        }

        if(!iorq && wr) {
            data = (gpio >> 16) & 0xff;
            ram[addr] = data;
            continue;
        }

        if(pio_sm_is_rx_fifo_empty(pio1, 0))
            continue;
        //
        // IORQ cycle
        //
        (void)pio_sm_get(pio1, 0);  // wait for IORQ/RD/WR stable

        gpio = gpio_get_all();
        addr = gpio & 0xffff;

        rd = !(gpio & (1u << PIN_RD));
        wr = !(gpio & (1u << PIN_WR));

        if(rd) {
            data = io_read(addr);
            pio_sm_put(pio0, 2, data);
        } else if(wr) {
            data = (gpio >> 16) & 0xff;
            io_write(addr, data);
        }
        pio_sm_put(pio1, 1, 0);
    }
}
```

## 今後の実装ステップ

1. PIOビルド確認
2. WAIT生成確認
3. OUT(1),A -> USB CDC
4. IN A,(1) 固定値応答
5. RAMアクセス確認
6. ROM追加
7. CP/M BIOS
8. 内部Flashディスク組込み
9. クロック高速化評価

## 開発方針

- まず動作を優先。
- クロックは約1MHz。
- ロジアナで実測してから高速化。
- Core1処理時間をGPIOトグルで可視化。
- 将来的に computed jump 方式へ発展可能な構成とする。
