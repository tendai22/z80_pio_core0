# RP2350 PIO `OUT EXEC` 調査・検討 逐次記録

## 対象範囲

この文書は、会話中の次の依頼以後を逐次的に整理した記録である。

> 「RP2350データシートのPM FIFO節を確認して」

主な論点は以下のとおり。

- RP2350 PIOに「PM FIFO」という独立した命令FIFOが存在するか
- TX FIFOからPIO機械語を供給して実行する方法
- `OUT EXEC` 実行時のPC動作
- Instruction Memoryとの関係
- 命令ストリームと即値データを同一TX FIFOで扱う際の制約
- `OUT EXEC` の具体的なPIO/C実装例
- Z80バスアクセスシステムへの適用判断

---

## 1. RP2350データシートのPM FIFO節を確認して

### ユーザー

RP2350データシートのPM FIFO節を確認して。

### 回答・訂正

調査の結果、それまでの回答に重要な誤認があった。

**RP2350 PIOには、「PM FIFO」という独立した命令FIFOは存在しない。**

したがって、それまで説明していた次の構成は成立しない。

```text
PM FIFO      = PIO命令
通常TX FIFO  = オペランドまたは即値データ
```

また、Pico SDKのAPIとして想定していた `pio_pm_put()` も確認できなかった。

PIOブロックには、概ね次の資源が存在する。

- 4つのステートマシン
- 4つのSMで共有する32ワードInstruction Memory
- 各SMのTX FIFO
- 各SMのRX FIFO
- OSR、ISR、X、Y、PC
- `SMx_INSTR` によるforced instruction
- `OUT EXEC` / `MOV EXEC` によるEXEC'd instruction

「TX FIFOから機械語を流して実行する」という方法の実体は、通常TX FIFOからOSRへ命令ビット列を取り込み、`OUT EXEC, 16` で実行する方式である。

```text
CPUまたはDMA
    |
    v
通常TX FIFO
    |
    | PULLまたはAUTOPULL
    v
   OSR
    |
    | OUT EXEC, 16
    v
16bitのPIO命令として実行
```

### Instruction Memoryとの関係

`OUT EXEC` で命令を実行しても、32ワードのInstruction Memoryへその命令を書き込むわけではない。

Instruction Memoryには、`OUT EXEC` を含む常駐ディスパッチャを置く。動的に実行する命令は、TX FIFO、OSR、EXEC経路を通して実行される。

```text
Instruction Memory
    常駐ディスパッチャ
        pull / out exec / loop

通常TX FIFO
    動的に実行する16bit PIO命令
```

Instruction Memoryの内容は保持され、動的命令によって上書きされない。

---

## 2. `OUT EXEC` 実行時のPC動作

### 回答

Instruction Memory上に次の常駐コードがあるとする。

```pio
; address N
    out exec, 16

; address N+1
    nop
```

`out exec, 16` 自身はInstruction Memoryから通常どおりフェッチされる。そのため常駐プログラム側の次の実行位置は、通常どおり `N+1` となる。

一方、OSRから取り出してEXEC経路で実行する命令は、Instruction MemoryからPCによってフェッチされたものではない。そのため、EXECされた命令を1個実行するたびに、通常PCが1ずつ進むわけではない。

概念的には次の動作となる。

```text
PC=N
  |
  v
Instruction Memory[N] = OUT EXEC,16
  |
  +--> OSR下位16bitをPIO命令として実行
  |
  +--> EXECされた命令が完了
  |
  v
Instruction Memory[N+1]から通常実行を継続
```

### PCを変更するEXEC命令

EXECされた命令自身がPCを変更する場合は、その命令の効果によりPCが変化する。

例:

```pio
jmp 12
```

この命令をEXECすると、PCは12へ変更される。

同様に、次のような命令もPCを変更する。

```pio
out pc, 5
```

したがって、PC動作は次のように整理できる。

|EXECされた命令|PCへの影響|
|---|---|
|`SET X, 3`|EXEC命令自身では変更しない|
|`MOV X, Y`|EXEC命令自身では変更しない|
|`OUT PINS, 8`|EXEC命令自身では変更しない|
|`WAIT ...`|条件成立までEXEC経路で停止する|
|`PULL BLOCK`|FIFOにデータが来るまでEXEC経路で停止する|
|`JMP 12`|PCを12へ変更する|
|`OUT PC, 5`|OSRから取り出した値でPCを更新する|

### Stall時の注意

EXECされた命令がstallすると、常駐ディスパッチャも次へ進まない。

例えば次の動的命令を実行した場合、条件成立まで停止する。

```pio
wait 0 pin 0
```

同様に、次の命令をEXECし、TX FIFOが空なら停止する。

```pio
pull block
```

FIFOプロトコルを誤るとSMが永久停止する可能性があるため、命令列とデータ列の境界は明確に設計する必要がある。

---

## 3. 命令と即値データを別FIFOへ分離できるか

### 結論

独立したPM FIFOは存在しないため、次のような分離はできない。

```text
命令専用FIFO + オペランド専用TX FIFO
```

`OUT EXEC`方式では、動的命令と即値データの両方が同じSMのTX FIFOを使用する。

そのためFIFO内を、PIO常駐コードが理解できるレコード形式にする必要がある。

```text
TX FIFO:
    コマンドまたはヘッダ
    命令ワード
    命令ワード
    データワード
    ...
```

PIO側は、そのワードが命令かデータかを自動では判別しない。常駐PIOプログラムの制御フローによって解釈順を決める。

---

## 4. `OUT EXEC`方式の最小実装

### PIOプログラム

TX FIFOの各32bitワードの下位16bitをPIO命令として実行する最小構成。

```pio
.pio_version 1

.program fifo_exec_one

.wrap_target
    pull block
    out exec, 16
.wrap
```

### 初期化コード

```c
#include <stdint.h>
#include <stdbool.h>

#include "pico/stdlib.h"
#include "hardware/pio.h"
#include "hardware/pio_instructions.h"

#include "fifo_exec.pio.h"

static void fifo_exec_one_init(
    PIO pio,
    uint sm,
    uint offset)
{
    pio_sm_config c =
        fifo_exec_one_program_get_default_config(offset);

    /*
     * OSRを右シフトする。
     *
     * TX FIFOへ書いた32bit値の下位16bitを、
     * out exec, 16 でPIO命令として実行する。
     *
     * AUTOPULLは無効。
     * PIOコード中の pull block で明示的に取得する。
     */
    sm_config_set_out_shift(
        &c,
        true,       /* shift_right */
        false,      /* autopull */
        32);

    pio_sm_init(
        pio,
        sm,
        offset,
        &c);

    pio_sm_set_enabled(
        pio,
        sm,
        true);
}
```

### 16bit命令送信関数

```c
static inline void pio_exec_fifo_put(
    PIO pio,
    uint sm,
    uint16_t instruction)
{
    pio_sm_put_blocking(
        pio,
        sm,
        (uint32_t)instruction);
}
```

### 使用例

```c
PIO pio = pio1;
uint sm = 2;

uint offset =
    pio_add_program(
        pio,
        &fifo_exec_one_program);

fifo_exec_one_init(
    pio,
    sm,
    offset);

/* SET X, 17 */
pio_exec_fifo_put(
    pio,
    sm,
    pio_encode_set(pio_x, 17));

/* SET Y, 7 */
pio_exec_fifo_put(
    pio,
    sm,
    pio_encode_set(pio_y, 7));

/* IRQ SET 0 */
pio_exec_fifo_put(
    pio,
    sm,
    pio_encode_irq_set(false, 0));
```

`SET`命令に埋め込める即値は5bitのため、0～31の範囲に限られる。

---

## 5. 複数の動的命令を実行する実用版

公式のPico PIO I2C実装では、命令数をXへ取り出し、`out exec, 16` と `jmp x--` を組み合わせて、TX FIFOから複数のPIO命令を実行する方式が使われている。

### FIFOプロトコル

最初のワードをヘッダとする。

```text
HEADER:
    bits 4:0 = 実行する命令数 - 1

続くワード:
    下位16bit = 実行するPIO命令
```

例:

```text
HEADER = 2        ; 3命令を実行
INSTR0
INSTR1
INSTR2
```

### PIOプログラム

```pio
.pio_version 1

.program fifo_exec_sequence

.wrap_target
    /*
     * ヘッダを取得する。
     * 下位5bitを命令数-1としてXへ入れる。
     * 最大32命令。
     */
    pull block
    out x, 5

exec_loop:
    /*
     * AUTOPULLにより、TX FIFOの次ワードをOSRへ取得する。
     * 下位16bitをPIO命令として実行する。
     */
    out exec, 16

    /*
     * Xは命令数-1。
     * X=0の場合も最初の命令はすでに実行済みなので、
     * 1命令で正しく終了する。
     */
    jmp x-- exec_loop

.wrap
```

### 初期化コード

```c
static void fifo_exec_sequence_init(
    PIO pio,
    uint sm,
    uint offset)
{
    pio_sm_config c =
        fifo_exec_sequence_program_get_default_config(offset);

    /*
     * 右シフト、AUTOPULL有効、閾値16bit。
     *
     * out exec, 16 ごとに次のTX FIFO内容を
     * OSRへ供給する。
     */
    sm_config_set_out_shift(
        &c,
        true,       /* shift_right */
        true,       /* autopull */
        16);

    pio_sm_init(
        pio,
        sm,
        offset,
        &c);

    pio_sm_set_enabled(
        pio,
        sm,
        true);
}
```

### C側の送信関数

```c
#include <assert.h>
#include <stddef.h>
#include <stdint.h>

static void pio_exec_sequence(
    PIO pio,
    uint sm,
    const uint16_t *instructions,
    size_t count)
{
    assert(count >= 1);
    assert(count <= 32);

    /*
     * PIO側のX--ループに合わせて count - 1 を送る。
     */
    pio_sm_put_blocking(
        pio,
        sm,
        (uint32_t)(count - 1));

    /*
     * 各TX FIFOワードの下位16bitにPIO命令を置く。
     */
    for (size_t i = 0; i < count; ++i) {
        pio_sm_put_blocking(
            pio,
            sm,
            (uint32_t)instructions[i]);
    }
}
```

### 使用例

```c
uint16_t program[] = {
    pio_encode_set(pio_x, 7),
    pio_encode_set(pio_y, 3),
    pio_encode_irq_set(false, 0),
};

pio_exec_sequence(
    pio1,
    2,
    program,
    count_of(program));
```

実行順:

```text
SET X, 7
SET Y, 3
IRQ SET 0
```

Instruction Memoryには常駐ディスパッチャだけが存在する。上記3命令はTX FIFOから供給され、EXEC経路で動的に実行される。

---

## 6. 命令列中で任意の32bitデータを扱う場合

### 単純な`PULL`命令注入の問題

次のようなFIFO列を考える。

```text
HEADER
INSTR: PULL BLOCK
DATA:  0x12345678
INSTR: MOV X, OSR
```

動的にEXECした `PULL BLOCK` は、次のTX FIFOワードである `0x12345678` をOSRへ取得する。

しかしその後、常駐ディスパッチャが `out exec, 16` を実行すると、現在OSRにあるデータの下位16bit、すなわち `0x5678` をPIO命令として誤実行する可能性がある。

そのため、次のような単純な混在は安全な一般プロトコルにならない。

```text
OUT EXEC
EXECされたPULL
DATA
次のOUT EXEC
```

### 安全策A: データ処理を常駐PIOコードに置く

命令列終了後に、常駐コード自身がデータを取得する。

```pio
.pio_version 1

.program exec_and_data

.wrap_target
    pull block
    out x, 5

exec_loop:
    out exec, 16
    jmp x-- exec_loop

    /* 動的命令列の終了後、次ワードをデータとして取得 */
    pull block
    mov y, osr

.wrap
```

FIFOの並び:

```text
HEADER
INSTR0
INSTR1
...
DATA
```

命令とデータの解釈を常駐コードが管理するため、安全に分離できる。

### 安全策B: 5bit即値を`SET`命令へ埋め込む

0～31の即値なら、データワードを別に送らず、命令へ埋め込める。

```c
uint16_t instruction =
    pio_encode_set(
        pio_x,
        immediate & 0x1f);
```

この方法には命令とデータの境界問題がない。

### 安全策C: FIFOレコード形式を常駐PIOコードで解釈する

```pio
.pio_version 1

.program fifo_microcode

.wrap_target
    pull block
    out x, 8

    jmp !x load_x
    jmp x-- run_exec

load_x:
    pull block
    mov x, osr
    jmp wrap_target

run_exec:
    out exec, 16
    jmp wrap_target
.wrap
```

FIFOレコード例:

```text
CMD_LOAD_X
DATA

CMD_EXEC
INSTRUCTION
```

この方式なら、命令レコードとデータレコードを明示的に区別できる。

---

## 7. Z80バスアクセス設計への適用判断

現在のZ80バス用 `data_out` は固定処理であり、動的EXECを使う必要はない。

```pio
.program data_out
.wrap_target
    out pins, 8
.wrap
```

AUTOPULLを8bitに設定しておけば、Core1からTX FIFOへデータを書き込んだ後、D0-D7へ出力するまでのPIO命令は1命令で済む。

```text
Core1
  |
  | pio_sm_put()
  v
TX FIFO
  |
  | AUTOPULL
  v
OSR
  |
  | OUT PINS,8
  v
D0-D7
```

この用途では、固定 `OUT PINS,8` の方が次の点で優れている。

- PIO命令数が少ない
- タイミングが明確
- FIFO内容がすべてデータである
- 命令とデータを取り違えない
- Z80メモリリードのホットパスを短くできる

### `OUT EXEC`を試す用途

別SMを実験用に確保する場合、次の用途が考えられる。

```text
PIO0 SM3: fifo_microcode
```

候補:

- 動的な `SET PINS`
- 動的な `SET PINDIRS`
- IRQの設定または解除
- `WAIT GPIO` / `WAIT PIN` / `WAIT IRQ`
- 小さな条件付きJMP
- NOPおよびdelayを組み合わせたタイミング試験
- side-set付き命令列の実験

一方、Z80メモリリードのデータ供給は、現在の次の構成を維持するのが適切である。

```text
Core1 -> TX FIFO -> AUTOPULL -> OUT PINS,8
```

---

## 8. 実装上の注意事項

### 8.1 JMPアドレス

動的にEXECするJMP命令のアドレスは、Instruction Memoryの5bitアドレスである。

```c
pio_encode_jmp(address)
```

`pio_add_program()` によって常駐プログラムがオフセット付きでロードされる場合、ローカルラベル相当へ飛ぶ動的JMPには、実ロードオフセットを加える必要がある。

```c
uint16_t jump =
    pio_encode_jmp(
        offset + local_label_offset);
```

### 8.2 Delayおよびside-set

動的命令へdelayを付加する場合、ベース命令のエンコードと組み合わせる。

```c
uint16_t instruction =
    pio_encode_set(pio_pins, 1)
    | pio_encode_delay(3);
```

side-setを使う場合は、そのSMの `pio_sm_config` に設定したside-set構成と命令エンコードを一致させる必要がある。

### 8.3 Stall監視

EXECされた `WAIT` や `PULL BLOCK` がstallすると、常駐ディスパッチャも停止する。

実験時は以下を確認する。

- TX FIFOに必要ワードがすべて投入されているか
- 命令数ヘッダと実際の命令数が一致しているか
- EXECされた命令がWAIT条件を永久に待っていないか
- JMP先がロード済みInstruction Memoryの範囲内か
- SMのEXEC stall状態を確認できるか

### 8.4 Pico SDKの命令エンコード

動的命令生成には、Pico SDKの `hardware/pio_instructions.h` にある関数を使用する。

代表例:

```c
pio_encode_set(...)
pio_encode_jmp(...)
pio_encode_out(...)
pio_encode_irq_set(...)
pio_encode_wait_gpio(...)
pio_encode_wait_pin(...)
pio_encode_mov(...)
```

ただしSDKバージョンによっては、RP2350対応の `pio_encode_mov()` の宛先列挙値に問題が報告されている場合がある。

特に次の動的エンコードは、使用中のPico SDK版で生成値を確認する。

- `MOV OSR, ...`
- `MOV EXEC, ...`
- `MOV PINDIRS, ...`

確認方法としては、次の比較が有効である。

1. `pioasm` で同じ命令をアセンブルする
2. Cの `pio_encode_*()` で16bit値を生成する
3. 両者の機械語を比較する
4. DebugビルドとReleaseビルドの両方で比較する

初期試験では、比較的単純な次の命令から始める。

- `SET`
- `IRQ`
- `WAIT`
- `OUT`
- `JMP`

---

## 9. 現時点の結論

1. RP2350 PIOに、通常TX FIFOとは別の「PM FIFO」は存在しない。
2. TX FIFOから動的PIO命令を実行する方法は、OSRへ命令を取り込み、`OUT EXEC,16` で実行する方式である。
3. Instruction Memoryの32ワードは保持され、EXEC命令によって書き換えられない。
4. EXECされた通常命令は、それ自体ではInstruction Memory側PCを通常インクリメントしない。
5. EXECされた `JMP` や `OUT PC` は、その命令の効果としてPCを変更する。
6. 命令と任意データは同じTX FIFOを使うため、FIFOレコード形式を明確に設計する必要がある。
7. EXECされた `PULL` の直後に常駐側の `OUT EXEC` を続ける単純構成は、データを命令として誤実行する危険がある。
8. Z80のデータバス出力には、現在の固定 `OUT PINS,8` + AUTOPULL方式が最短かつ安全である。
9. `OUT EXEC` は、別SMを使ったマイクロコード実験、動的WAIT、IRQ、JMP、side-set列などに適する。
10. 実装時は、使用中のPico SDK版における `pio_encode_*()` の生成値を `pioasm` の結果と照合する。

