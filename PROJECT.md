# Z80駆動 RP2350 PIO and Core1

Z80 のアドレス、データ、IORQ/RD/WR、CLK、RESETを RP2350に接続して、
Z80のバスアクセスを RP2330が処理する。

## 方針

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

## PIO/SM の割り当てと役割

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

