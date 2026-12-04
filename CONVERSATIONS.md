# 対話の記録

## Question

Core1のZ80バスアクセス部分を作成します。
添付のPROJECT.mdに従い、作りかけですが、pio/main部分を添付します。
あなたが実装者です。この作りかけのコードを完成させ、uint8_t mem[65536];配列上のZ80プログラムを外部のZ80 CPUが実行できる状態にしてください。実機への書き込みと動作確認は私が行います。協力して進めてゆきましょう。

まず、全体方針とステップの確認をします。全体方針とステップについて、あなたの提案をお願いします。

## Answer(全体方針とステップの確認)

添付された `PROJECT.md`、`z80_pio_core0.c`、`z80_rp2350a.pio` の3ファイルを確認しました。

今回は私が設計・実装を担当し、実機への書き込み、波形観測、動作確認をお願いする形で進めましょう。実機での検証結果を受けて、私が原因分析とコードの改修を行います。

これまでのQMI、仮想フロッピー、CDCの開発と同様に、段階的に動作確認を行い、動作実績のある部分を積み上げていく方針を提案します。

# **1. 全体の開発目標**

RP2350AをZ80のメモリおよびI/Oデバイスとして動作させます。

- `uint8_t mem[65536];` をZ80の64KiB主記憶とする。
- 外部のZ80 CPUが `mem[]` 上のプログラムを実行する。
- PIOとCore1の協調動作によってZ80のバスアクセスを処理する。
- RP2350AのGPIO0～29のみを使用する。
- DMAは使用せず、Core1が直接 `mem[]` を読み書きする。
- Core0は将来的にCDC、QMI、仮想フロッピーなどを担当する。

今回はCDCや仮想フロッピーとの統合は行わず、**Z80のバスアクセス機構を単独で完成させること**を目標とします。

# **2. 全体構成**

PIOがバス信号の時間的制約を担当し、Core1がメモリおよびI/Oの処理内容を担当する構成です。

基本的には `PROJECT.md` の設計思想を継承します。特に、データバスのHi-Z制御をCore1のソフトウェア処理に依存させず、PIOで行う点は維持したいと考えます。

## **2.1 GPIO割り当て**

PROJECT.mdの割り当てをそのまま採用します。

| Z80信号  | RP2350 GPIO | RP2350から見た方向 |
| ------ | ----------- | ------------ |
| A0～A15 | GP0～15      | 入力           |
| D0～D7  | GP16～23     | 双方向          |
| /IORQ  | GP24        | 入力           |
| /RD    | GP25        | 入力           |
| /WR    | GP26        | 入力           |
| /WAIT  | GP27        | 出力           |
| /RESET | GP28        | 出力           |
| CLK    | GP29        | 出力           |

この割り当ては、GPIOを32ビット単位で読み出すことにより、アドレス、データ、制御信号をまとめて取得できるという利点があります。

PROJECT.md



例えばCore1では、以下のような処理が可能です。

```
uint32_t pins = sio_hw->gpio_in;

uint16_t address = (uint16_t)pins;
uint8_t data = (uint8_t)(pins >> 16);
uint32_t cycle = (pins >> 24) & 7u;
```

アドレス変換や複雑なビット操作を必要としないので、高速化にも適した配置です。

# **3. 添付コードの初期レビュー**

実装を開始する前に、現時点で修正または確認が必要と判断した箇所を挙げます。

## **3.1 PROJECT.mdと実装の差異**

PROJECT.mdのPIO割り当て表と、C言語コード、PIOコードの間にいくつか差異があります。

| 項目        | PROJECT.md  | 実装コード   |
| --------- | ----------- | ------- |
| Hi-Z制御の入力 | GP0～3、GP4～7 | /RD     |
| データ出力先    | GP0～7       | GP16～23 |
| Hi-Z制御の対象 | 各8ピンとの記載    | 各4ピン    |

参照：PROJECT.mdのPIO/SM割り当て表、z80_pio_init()の各SM初期化部分。

PROJECT.md

z80_pio_core0.c



この部分については、GPIO割り当て表と現在の実装コードから判断して、以下が本来の設計意図であると考えます。

| PIO  | SM | プログラム        | 役割             |
| ---- | -- | ------------ | -------------- |
| PIO0 | 0  | set_pindirs  | GP16～19のHi-Z制御 |
| PIO0 | 1  | set_pindirs  | GP20～23のHi-Z制御 |
| PIO0 | 2  | data_out     | GP16～23へのデータ出力 |
| PIO1 | 0  | cycle_detect | I/Oサイクル検出      |
| PIO1 | 1  | waitgen      | I/OサイクルのWAIT制御 |

この5つのSMを使用する構成を基本として進めることを提案します。

## **3.2 PIO初期化処理の修正**

現時点で、以下の修正が必要と考えています。

| ID  | 修正対象                 | 内容                                 |
| --- | -------------------- | ---------------------------------- |
| R1  | GPIO function select | PIO0とPIO1によるGPIO機能選択の上書きを解消する      |
| R2  | set_pindirs初期化       | SM0を重複して初期化しているループを修正する            |
| R3  | データバス方向              | data_outの初期化でデータバスを出力固定にしない        |
| R4  | mov pc, pins         | /RDの1ビットだけをPCの値として使用する設定を確認する      |
| R5  | data_out             | OSRのシフト方向とTX FIFOに書き込むデータの配置を一致させる |
| R6  | cycle_detect         | autopushと明示的なpushの重複を解消する          |
| R7  | waitgen              | 初期状態をWAIT=Highとした後にSMを起動する         |
| R8  | IRQ                  | 現在未使用のIRQについて整理する                  |
| R9  | main                 | blinkサンプルを削除し、Z80用初期化処理に置き換える      |
| R10 | Core1                | ダミーループをバスアクセス処理に置き換える              |

特にR1～R3は、データバスの衝突を防止するためにも、実機試験前に修正します。

# **4. バスアクセスの基本方針**

## **4.1 バスサイクルの識別**

PROJECT.mdに記載された `/IORQ`、`/RD`、`/WR` の3ビットによる識別方式を採用します。

PROJECT.md



GP24～26をそのまま右シフトして得られる値は、次のようになります。

| cycle値 | IORQ | RD | WR | 処理           |
| ------ | ---- | -- | -- | ------------ |
| 0      | 0    | 0  | 0  | 異常           |
| 1      | 1    | 0  | 0  | 異常           |
| 2      | 0    | 1  | 0  | I/O WRITE    |
| 3      | 1    | 1  | 0  | MEMORY WRITE |
| 4      | 0    | 0  | 1  | I/O READ     |
| 5      | 1    | 0  | 1  | MEMORY READ  |
| 6      | 0    | 1  | 1  | 待機           |
| 7      | 1    | 1  | 1  | 待機           |

この値を将来的にconditional jump tableのインデックスとして使用できるようにします。

初期実装では、可読性とデバッグの容易さを優先し、C言語の `switch` 文を使用します。

## **4.2 MEMORY READサイクル**

WAITを使用しないメモリリードの概念図。実際のタイミングはZ80のクロック周波数とCore1の処理時間によって決まります。

![MEMORY READサイクル](001-memread.svg)

処理シーケンスは以下とします。

1. Z80がアドレスを出力する。
2. Z80が `/RD` をLowにする。
3. PIO0 SM0/SM1がデータバスを出力状態にする。
4. Core1がMEMORY READを検出する。
5. Core1がアドレスを取得し、`mem[address]` を読み出す。
6. Core1がPIO0 SM2のTX FIFOにデータを渡す。
7. PIO0 SM2がデータバスにデータを出力する。
8. Z80がデータを取り込む。
9. `/RD` がHighになると、PIO0 SM0/SM1がデータバスをHi-Zに戻す。

この方式では、READ終了時のHi-Z化をCore1が行う必要はありません。

ただし、READ開始からデータ確定までの間、以前の出力データがバス上に現れる可能性があります。Z80のデータ取り込み時点までに正しいデータが確定することを実機で確認します。

## **4.3 MEMORY WRITEサイクル**

![memory writeサイクル](002-memwrite.svg)

メモリライト時は、RP2350がデータバスを駆動しないことが重要です。

Core1がアドレスとデータを取得し、以下の処理を行います。

```
mem[address] = data;
```

WRITEサイクル中に何度も同じ処理を行うことのないよう、サイクル終了を待ってから次のサイクルの検出に戻ります。

なお、WRITE開始直後のデータを無条件に取り込む設計にはせず、Z80のデータ出力タイミングを考慮したサンプリング位置を決めます。

## **4.4 I/O READ/WRITEサイクル**

I/Oサイクルについては、PROJECT.mdのWAITを使用する方式を継承します。

I/O READサイクルの概念図。データ出力が完了したことを保証してからWAITを解除します。

![IO Read/Writeサイクル](003-iorw.svg)

- `waitgen` が `/IORQ` のLowを検出し、WAITを掛ける。
- `cycle_detect` がサイクル種別をCore1へ通知する。
- Core1がI/O処理を実行する。
- Core1が `waitgen` のTX FIFOに解除指示を送る。
- `waitgen` がWAITを解除する。
- Z80がI/Oサイクルを終了する。

ここでは、現在の `nop [2]` による固定時間待ちで `/RD`、`/WR` の確定を保証できるかを検討します。

また、I/O READではTX FIFOへの書き込み完了と、実際にPIOがデータを出力した時点とは異なります。この点も考慮してWAIT解除処理を設計します。

# **5. Core0とCore1の役割分担**

## **Core0**

初期化とZ80の起動管理を担当します。

```
int main(void)
{
    // RP2350初期化
    // Z80 RESETアサート
    // GPIO初期化
    // mem[]初期化
    // テストプログラムのロード
    // PIO初期化
    // Z80 CLK生成開始
    // Core1起動
    // Core1準備完了待ち
    // Z80 RESET解除

    while (true) {
        // 将来的にCDC/QMI/floppy処理
    }
}
```

Core1のバスアクセス準備が完了するまでは、Z80のRESETを解除しないことを原則とします。

## **Core1**

Z80のバスアクセス専用とします。

```
uint8_t mem[65536];

void __time_critical_func(z80_core1_entry)(void)
{
    // バスアクセス準備
    // Core0へ準備完了通知

    while (true) {
        // バスサイクル検出

        switch (cycle) {
        case CYCLE_MEM_READ:
            // Memory READ
            break;

        case CYCLE_MEM_WRITE:
            // Memory WRITE
            break;

        case CYCLE_IO_READ:
            // I/O READ
            break;

        case CYCLE_IO_WRITE:
            // I/O WRITE
            break;

        default:
            break;
        }
    }
}
```

上記は構造を示すための疑似コードです。

Core1の実装に関しては、以下を原則とします。

- バスアクセス処理コードをSRAMに配置する。
- `printf()`、`sleep_ms()` などを使用しない。
- バスアクセス処理中に不要な関数呼び出しを行わない。
- 初期段階では `mem[]` を内蔵SRAMに配置する。
- Core1における割り込みの影響を排除する方針とする。
- デバッグ情報は必要に応じてSRAMに記録し、Core0から出力する。

以前検討したPSRAM上への64KiB主記憶の配置については、この内蔵SRAM版の動作確認が完了してから取り組むこととします。

# **6. 開発ステップの提案**

一度にすべてを実装するのではなく、以下の9ステップに分割することを提案します。

### **0**

**設計方針・仕様の確定**

今回の作業。GPIO、PIO構成、クロック、WAIT、Core1処理方式などを確定する。

完了条件：設計上の確認事項について合意する。

### **1**

**GPIO・PIO初期化処理の完成**

添付コードの初期化部分を修正する。RESET、CLK、WAITの初期状態を確定する。Z80はRESET状態に保持する。

完了条件：ビルド成功、各GPIOの初期状態が正常。

### **2**

**データバス出力・Hi-Z制御の単体試験**

PIO0 SM0/SM1/SM2の動作を確認する。00h、FFh、55h、AAhなどのデータを使用する。

完了条件：データ出力が正常で、/RDに連動してHi-Zに戻る。

### **3**

**MEMORY READの実装・動作確認**

Core1のバスアクセスループを実装する。mem[]をNOP命令（00h）で埋めてZ80を起動する。

完了条件：Z80のアドレスが順次増加し、NOP命令を継続して実行する。

### **4**

**MEMORY WRITEの実装・動作確認**

Z80からmem[]への書き込みを実装する。テストプログラムで既知のアドレスに既知のデータを書き込む。

完了条件：Core0からmem[]を確認し、期待した書き込み結果を得る。

### **5**

**メモリアクセス総合試験**

JP、CALL、RET、PUSH、POP、LDIRなどを含むプログラムを実行する。0000h、FFFFh付近の境界アクセスも確認する。

完了条件：Z80が64KiBの主記憶を正常に使用できる。

### **6**

**I/O READ/WRITEおよびWAITの実装**

PIO1 SM0/SM1とCore1の協調処理を完成させる。仮想I/Oポートを設け、IN/OUT命令を検証する。

完了条件：WAITの挿入と解除、I/Oデータ転送が正常。

### **7**

**高速化と限界性能の測定**

Core1の処理時間、生成されたアセンブリコード、Z80の最大安定動作クロックを確認する。必要に応じてconditional jump tableを導入する。

完了条件：安定動作周波数とタイミング余裕が明確になる。

### **8**

**最終コード・設計書の整理**

デバッグコードの整理、ファイル構成の見直し、インタフェースの確定、設計書と試験結果のMarkdown化を行う。

完了条件：CDC/QMI/floppyプロジェクトへ統合できる状態になる。

# **7. 最初に実行するZ80テストプログラム**

各段階で使用するテストプログラムも、私が機械語データを含めて用意します。

例えば、STEP 4では次のようなプログラムを使用します。

```
        ORG     0000H

        LD      A,55H
        LD      (8000H),A

        LD      A,0AAH
        LD      (8001H),A

        LD      A,12H
        LD      (0FFFEH),A

        LD      A,34H
        LD      (0FFFFH),A

LOOP:
        JP      LOOP
```

これをC言語の配列として用意します。

```
static const uint8_t test_program[] = {
    0x3E, 0x55,
    0x32, 0x00, 0x80,

    0x3E, 0xAA,
    0x32, 0x01, 0x80,

    0x3E, 0x12,
    0x32, 0xFE, 0xFF,

    0x3E, 0x34,
    0x32, 0xFF, 0xFF,

    0xC3, 0x14, 0x00
};
```

期待する結果は以下のとおりです。

| アドレス  | 期待値 |
| ----- | --- |
| 8000h | 55h |
| 8001h | AAh |
| FFFEh | 12h |
| FFFFh | 34h |

このような単純なプログラムから始め、徐々に複雑な命令を実行させます。

# **8. 設計方針の確認事項**

実装に入る前に、従来の設計レビューと同様にQ番号を付けて確認事項を整理します。

現時点では以下の13項目を提示します。

| ID  | 確認事項         | 推奨案（案A）             |
| --- | ------------ | ------------------- |
| Q1  | GPIO割り当て     | PROJECT.mdのまま変更しない  |
| Q2  | PIO/SM割り当て   | 現在の5SM構成を維持する       |
| Q3  | 主記憶の配置       | 内蔵SRAMに64KiB確保する    |
| Q4  | DMAの使用       | 今回は使用しない            |
| Q5  | RP2350動作周波数  | 150MHz              |
| Q6  | Z80初期動作周波数   | 100kHzから開始する        |
| Q7  | Z80クロック生成    | GP29からPWMで生成する      |
| Q8  | Z80 RESET制御  | Core0が担当する          |
| Q9  | メモリサイクルのWAIT | 原則として使用しない          |
| Q10 | I/OサイクルのWAIT | PIOで自動挿入する          |
| Q11 | Core1の処理方式   | 初期実装はC言語のswitch文とする |
| Q12 | Core1の割り込み   | バスアクセス処理中は無効とする     |
| Q13 | 高速化          | 基本動作確認後に実施する        |

## **8.1 特に確認したい点：メモリサイクルのWAIT**

今回の設計で最も重要な方針の一つです。

**案A：メモリアクセスはWAITなし、I/OアクセスはWAITあり。**

PROJECT.mdの現在の設計思想に沿った方式です。Core1はZ80のメモリアクセスに対してリアルタイムに応答する必要があります。

**案B：メモリアクセス、I/OアクセスともにWAITあり。**

低速な処理やPSRAMアクセスなどに対しても、応答時間を確保しやすくなります。ただし、PIOの構成変更が必要となり、メモリアクセスごとにWAITが入る可能性があります。

私はまず案Aを推奨します。低いZ80クロックで確実に動作させ、その後、どこまでクロック周波数を上げられるかを測定する方針です。

将来的にQMIの排他制御によってCore1を待たせる場合には、メモリサイクルへのWAIT挿入、または安全なZ80停止機構が別途必要になります。

## **8.2 ハードウェアについての確認事項**

添付ファイルからは判断できなかった点です。

| ID  | 確認事項                          |
| --- | ----------------------------- |
| Q14 | 使用するZ80 CPUの型番（NMOS版、CMOS版など） |
| Q15 | Z80の電源電圧およびRP2350とのレベル変換回路の有無 |
| Q16 | Z80の最終的な目標クロック周波数             |
| Q17 | /INT、/NMI、/BUSREQなど未接続信号の処理   |
| Q18 | オシロスコープまたはロジックアナライザによる波形観測の可否 |

特にQ14は、低速クロックでの試験が可能かどうかに関係します。Q15はRP2350のGPIO保護とデータバスの電気的安全性に関係するため、実機起動前に確認したい事項です。

# **9. 実装・デバッグの進め方**

今回も、各ステップについて以下のサイクルで進めたいと思います。

**設計方針の確認・合意**

**私：コードの実装**

変更理由・コード・試験手順の提示

**実機でのビルド・動作確認**

実行結果・波形・エラー情報の共有

**私：結果の分析・必要な改修**

**動作確認完了・次のSTEPへ**

実装コードだけでなく、試験手順、期待値、異常発生時の切り分け方法についても、私の担当範囲とします。

また、今回の開発経緯についても、後日同人誌の原稿に利用できるよう、設計判断や不具合の原因、解決方法を整理していきましょう。

現段階ではまだコードの変更、ビルド、実機検証は行っていません。

**まずはSTEP 0として、Q1～Q18について確認し、全体方針を確定したいと思います。** 合意が得られた後に、STEP 1のGPIO・PIO初期化処理の実装に着手します。

## CLK生成機能の検討

> CLK発生機能の開発をまず行いましょう。ステップ・仕様確認後、Step1に先立ち、CLK発生します。タイマーかPWMか、PIO SMを使用します。最高20MHz程度が出力できるようにします。コードを提案してください。

まず、STEP 1に先立つ独立した開発項目として、**STEP 0.5：Z80 CLK発生機能の実装・動作確認**を設けましょう。

Z80のバスアクセス機構とは切り離して、GP29から安定したクロックを出力する機能を完成させます。

# **1. CLK発生方式の選定**

RP2350でクロックを発生させる方法として、以下の4方式が考えられます。

| 項目       | タイマー  | PWM | PIO SM | GPOUT |
| -------- | ----- | --- | ------ | ----- |
| 20MHz出力  | 不適    | 可能  | 可能     | 可能    |
| CPU負荷    | 大     | なし  | なし     | なし    |
| 周波数変更    | 容易    | 容易  | 容易     | 容易    |
| Duty 50% | ソフト依存 | 可能  | 可能     | 設定依存  |
| PIO SM消費 | なし    | なし  | 1個     | なし    |
| GP29への出力 | 可能    | 可能  | 可能     | 不可    |

GPOUTはRP2350のクロック出力機能ですが、今回のGP29への出力には使用できません。

**今回はPWM方式を推奨します。**

理由は以下のとおりです。

- GP29から直接PWM出力が可能。
- CPUの処理時間を消費しない。
- Z80のバスアクセスに使用するPIO SMを消費しない。
- 低速から20MHz程度まで、広い範囲で周波数を設定できる。
- pico-sdkの標準APIだけで実装できる。

ただし、20MHz付近では分周設定によってクロック周期の揺らぎ（ジッタ）が発生するため、その点も考慮して設計します。

# **2. PWMによるCLK発生の原理**

PWMの出力周波数は、以下の式で決まります。

\\[ f\_{\mathrm{CLK}}= \frac{f\_{\mathrm{sys}}} {\mathrm{CLKDIV}\times(\mathrm{TOP}+1)} \\]

Duty比は、

\\[ D=\frac{\mathrm{CC}}{\mathrm{TOP}+1} \\]

となります。

したがって、`TOP + 1` を偶数にして、

```
CC = (TOP + 1) / 2;
```

とすれば、カウンタ上のDuty比は50%になります。

CLKDIV=1、TOP=5、CC=3の場合。150MHzのclk_sysから25MHz、Duty 50%のクロックを生成する例。

## **2.1 整数分周と小数分周**

RP2350のPWMのCLKDIVには、整数部8ビット、小数部4ビットの分周器が用意されています。

例えば、clk_sys = 150MHzの場合、以下の設定が可能です。

| CLKDIV | TOP  | CC  | 出力周波数    |
| ------ | ---- | --- | -------- |
| 1      | 1499 | 750 | 100kHz   |
| 1      | 149  | 75  | 1MHz     |
| 1      | 29   | 15  | 5MHz     |
| 1      | 19   | 10  | 7.5MHz   |
| 1      | 15   | 8   | 9.375MHz |
| 1      | 9    | 5   | 15MHz    |
| 1      | 7    | 4   | 18.75MHz |
| 1.25   | 5    | 3   | 20MHz    |
| 1      | 5    | 3   | 25MHz    |

CLKDIVに小数を使用すると、平均周波数としては20MHzを生成できますが、個々のパルス幅にclk_sys単位の揺らぎが生じます。

Z80の駆動クロックとしては、平均周波数よりも、各パルスのHigh/Low期間が一定であることを重視したいと考えます。

したがって、**初期実装では整数分周のみを使用し、ジッタのないDuty 50%のクロックを生成する方針**を提案します。

clk_sys = 150MHzのままであれば、20MHz程度という目標に対して18.75MHzを使用します。

# **3. CLK発生機能の仕様案**

独立したモジュールとして実装します。

| ファイル              | 役割            |
| ----------------- | ------------- |
| `z80_clk.h`       | 外部公開API       |
| `z80_clk.c`       | PWMによるCLK発生処理 |
| `z80_pio_core0.c` | CLK発生機能の呼び出し  |

公開APIは以下の4関数とします。

| 関数                       | 機能            |
| ------------------------ | ------------- |
| `z80_clk_init()`         | 初期化、CLK出力Low  |
| `z80_clk_start(freq_hz)` | 指定周波数で発振開始    |
| `z80_clk_stop()`         | 発振停止、CLK出力Low |
| `z80_clk_get_freq()`     | 現在の設定周波数取得    |

`z80_clk_start()` の戻り値は、実際に設定された周波数（Hz）とします。

指定された周波数を正確に生成できない場合には、整数分周、Duty 50%という条件を満たす最も近い周波数を選択します。

なお、初期版では動作中の周波数変更を行わず、Z80をRESET状態にしてからCLKを停止・再設定する仕様とします。

# **4. 実装コード**

## **4.1 z80_clk.h**

```
#ifndef Z80_CLK_H
#define Z80_CLK_H

#include <stdint.h>

#define Z80_CLK_PIN       29u

#define Z80_CLK_MIN_HZ    100u
#define Z80_CLK_MAX_HZ    20000000u

// CLK発生機能の初期化
// 初期状態は停止、出力Low
void z80_clk_init(void);

// CLK発生開始
// 戻り値: 実際の設定周波数 [Hz]
// 失敗時: 0
uint32_t z80_clk_start(uint32_t freq_hz);

// CLK発生停止、出力Low
void z80_clk_stop(void);

// 現在の設定周波数 [Hz]
// 停止中は0
uint32_t z80_clk_get_freq(void);

#endif
```

## **4.2 z80_clk.c**

```
//
// Z80 clock generator
//
// RP2350 PWM
// GPIO29
// Integer clock divider
// Duty cycle = 50%
//

#include <stdint.h>
#include <stdbool.h>

#include "pico/stdlib.h"
#include "hardware/pwm.h"
#include "hardware/clocks.h"

#include "z80_clk.h"

static uint pwm_slice;
static uint pwm_channel;

static bool initialized = false;
static uint32_t actual_freq_hz = 0;


// --------------------------------------------------
// Initialize
// --------------------------------------------------

void z80_clk_init(void)
{
    pwm_slice = pwm_gpio_to_slice_num(Z80_CLK_PIN);
    pwm_channel = pwm_gpio_to_channel(Z80_CLK_PIN);

    // PWM停止
    pwm_set_enabled(pwm_slice, false);

    // GPIO出力を強制Low
    gpio_set_outover(Z80_CLK_PIN, GPIO_OVERRIDE_LOW);

    // GPIO function select
    gpio_set_function(Z80_CLK_PIN, GPIO_FUNC_PWM);

    // PWM初期設定
    pwm_config config = pwm_get_default_config();

    pwm_config_set_phase_correct(&config, false);
    pwm_config_set_clkdiv_int(&config, 1);
    pwm_config_set_wrap(&config, 1);

    pwm_init(pwm_slice, &config, false);

    pwm_set_chan_level(pwm_slice, pwm_channel, 0);
    pwm_set_counter(pwm_slice, 0);

    actual_freq_hz = 0;
    initialized = true;
}


// --------------------------------------------------
// Stop
// --------------------------------------------------

void z80_clk_stop(void)
{
    if (!initialized)
        return;

    // 出力を強制Low
    gpio_set_outover(Z80_CLK_PIN, GPIO_OVERRIDE_LOW);

    // PWM停止
    pwm_set_enabled(pwm_slice, false);

    pwm_set_counter(pwm_slice, 0);

    actual_freq_hz = 0;
}


// --------------------------------------------------
// Start
// --------------------------------------------------

uint32_t z80_clk_start(uint32_t freq_hz)
{
    if (!initialized)
        return 0;

    if (freq_hz < Z80_CLK_MIN_HZ ||
        freq_hz > Z80_CLK_MAX_HZ)
        return 0;

    // 動作中の周波数変更は禁止
    if (actual_freq_hz != 0)
        return 0;

    const uint32_t sys_hz = clock_get_hz(clk_sys);

    uint32_t best_div = 0;
    uint32_t best_period = 0;

    double best_error = 1.0e30;

    //
    // 整数分周器と偶数周期の組み合わせを探索する。
    //
    // DIV    : 1 - 255
    // PERIOD : 2 - 65536 (even)
    //
    // TOP = PERIOD - 1
    // CC  = PERIOD / 2
    //

    for (uint32_t div = 1; div <= 255; div++) {

        uint64_t denominator =
            2ull * div * freq_hz;

        uint32_t half_period =
            (uint32_t)(sys_hz / denominator);

        // 理想値の切り捨て側と切り上げ側を調べる
        for (uint32_t i = 0; i < 2; i++) {

            uint32_t half = half_period + i;

            if (half < 1)
                half = 1;

            if (half > 32768)
                half = 32768;

            uint32_t period = half * 2;

            double freq =
                (double)sys_hz /
                ((double)div * period);

            // 最大出力周波数を超えない
            if (freq > Z80_CLK_MAX_HZ)
                continue;

            double error = freq - freq_hz;

            if (error < 0)
                error = -error;

            if (error < best_error) {
                best_error = error;
                best_div = div;
                best_period = period;
            }
        }

        // 指定周波数と完全一致
        if (best_error == 0.0)
            break;
    }

    if (best_div == 0)
        return 0;

    //
    // PWM configuration
    //

    pwm_config config = pwm_get_default_config();

    pwm_config_set_phase_correct(&config, false);

    pwm_config_set_clkdiv_int(
        &config, best_div);

    pwm_config_set_wrap(
        &config, best_period - 1);

    pwm_init(pwm_slice, &config, false);

    pwm_set_chan_level(
        pwm_slice,
        pwm_channel,
        best_period / 2);

    //
    // Low期間の先頭から開始する
    //

    pwm_set_counter(pwm_slice, best_period / 2);

    // GPIO override解除
    gpio_set_outover(
        Z80_CLK_PIN, GPIO_OVERRIDE_NORMAL);

    // CLK発生開始
    pwm_set_enabled(pwm_slice, true);

    actual_freq_hz = (uint32_t)(
        ((uint64_t)sys_hz +
         (uint64_t)best_div * best_period / 2) /
        ((uint64_t)best_div * best_period)
    );

    return actual_freq_hz;
}


// --------------------------------------------------
// Get frequency
// --------------------------------------------------

uint32_t z80_clk_get_freq(void)
{
    return actual_freq_hz;
}
```

周波数設定部分では浮動小数点演算を使用していますが、これはCLK発生開始時に一度だけ実行されます。

CLK発生中はPWMハードウェアだけが動作するので、Core0、Core1ともにCPU負荷はありません。

また、`clock_get_hz(clk_sys)` を使用しているため、将来的にRP2350の動作周波数を変更した場合にも対応できます。ただし、CLK発生中にclk_sysを変更することは想定していません。

# **5. 周波数設定シミュレーション**

上記の周波数選択アルゴリズムによって、どのような設定値が得られるかを確認できるようにしました。

### **&#x20;Z80 CLK設定シミュレーター&#x20;**

clk_sys (MHz)

Z80要求周波数 (MHz)

0.1 MHz1 MHz4 MHz8 MHz10 MHz15 MHz20 MHz

実際の出力周波数

# **5.769231 MHz**

CLKDIV

## **1**

TOP

## **25**

CC

## **13**

High期間

### **86.667 ns**

Low期間

### **86.667 ns**

周波数誤差

### **-3.846%**

&#x20;設定値をコピー

# **6. CLK発生単体テスト用main()**

まずはPIOおよびCore1を一切使用せず、CLK発生機能だけを動作させます。

既存の `z80_pio_core0.c` を直ちに変更するのではなく、単体テスト用の `z80_clk_test.c` を用意することを提案します。

```
//
// Z80 CLK generator test
//

#include <stdio.h>
#include <stdint.h>
#include <inttypes.h>

#include "pico/stdlib.h"
#include "hardware/clocks.h"

#include "z80_clk.h"

#define Z80_RESET_PIN   28u
#define Z80_TEST_CLK    100000u

int main(void)
{
    //
    // Z80 RESET assert
    //

    gpio_init(Z80_RESET_PIN);
    gpio_put(Z80_RESET_PIN, 0);
    gpio_set_dir(Z80_RESET_PIN, GPIO_OUT);

    stdio_init_all();

    sleep_ms(1000);

    printf("\n");
    printf("Z80 CLK generator test\n");

    printf("clk_sys   : %" PRIu32 " Hz\n",
           clock_get_hz(clk_sys));

    printf("CLK GPIO  : %u\n", Z80_CLK_PIN);

    printf("RESET GPIO: %u\n", Z80_RESET_PIN);

    //
    // CLK generator initialize
    //

    z80_clk_init();

    //
    // CLK generator start
    //

    uint32_t freq = z80_clk_start(Z80_TEST_CLK);

    if (freq == 0) {
        printf("ERROR: CLK start failed\n");

        while (true) {
            tight_loop_contents();
        }
    }

    printf("Requested : %u Hz\n", Z80_TEST_CLK);
    printf("Actual    : %" PRIu32 " Hz\n", freq);

    printf("PWM slice : %u\n",
           pwm_gpio_to_slice_num(Z80_CLK_PIN));

    printf("CLK running\n");
    printf("Z80 RESET remains asserted\n");

    while (true) {
        tight_loop_contents();
    }
}
```

上記テストコードには、PWMの情報表示のため、次のインクルードも追加してください。

```
#include "hardware/pwm.h"
```

この段階では、**Z80のRESETは解除しません。**

まだメモリバスアクセス機構が実装されていないためです。

# **7. CMakeLists.txtへの追加**

既存のテストプロジェクトを利用する場合には、以下のソースファイルとライブラリを追加します。

```
target_sources(z80_clk_test PRIVATE
    z80_clk.c
)

target_link_libraries(z80_clk_test PRIVATE
    pico_stdlib
    hardware_pwm
    hardware_clocks
)
```

独立したテストターゲットを定義する場合は以下のようになります。

```
add_executable(z80_clk_test
    z80_clk_test.c
    z80_clk.c
)

target_link_libraries(z80_clk_test PRIVATE
    pico_stdlib
    hardware_pwm
    hardware_clocks
)

pico_enable_stdio_uart(z80_clk_test 1)
pico_enable_stdio_usb(z80_clk_test 0)

pico_add_extra_outputs(z80_clk_test)
```

従来どおりUART0にデバッグ出力する設定としています。

ただし、最終的なZ80駆動基板ではGP0～15をアドレスバスに使用するので、UART0のGPIO割り当てがアドレスバスと競合しないか確認が必要です。競合する場合はUSB CDC出力に変更します。

# **8. 実機動作確認のステップ**

## **STEP 0.5-1：基本CLK発生**

```
#define Z80_TEST_CLK 100000u
```

GP29をオシロスコープで観測します。

| 測定項目        | 期待値    |
| ----------- | ------ |
| 周波数         | 100kHz |
| 周期          | 10µs   |
| High期間      | 5µs    |
| Low期間       | 5µs    |
| Duty比       | 50%    |
| GP28（RESET） | Low    |

## **STEP 0.5-2：周波数変更試験**

clk_sys = 150MHzを前提とした試験項目です。

### **周波数変更試験チェックリスト**

0/9 完了

|   | 要求周波数  | 期待周波数       | High/Low |
| - | ------ | ----------- | -------- |
|   | 100kHz | 100kHz      | 5µs      |
|   | 1MHz   | 1MHz        | 500ns    |
|   | 2MHz   | 1.973684MHz | 253.33ns |
|   | 4MHz   | 3.947368MHz | 126.67ns |
|   | 5MHz   | 5MHz        | 100ns    |
|   | 8MHz   | 8.333333MHz | 60ns     |
|   | 10MHz  | 9.375MHz    | 53.33ns  |
|   | 15MHz  | 15MHz       | 33.33ns  |
|   | 20MHz  | 18.75MHz    | 26.67ns  |

試験チェックリストをコピー

## **STEP 0.5-3：CLK停止・再開試験**

次のコードを使用して、発振と停止を繰り返します。

```
while (true) {

    z80_clk_start(1000000u);
    sleep_ms(1000);

    z80_clk_stop();
    sleep_ms(1000);
}
```

期待する波形は以下のとおりです。

停止中はGP29がLowになることを確認します。

なお、現在の `z80_clk_stop()` は任意のタイミングで出力をLowにするため、最後のHighパルスが短くなる可能性があります。今回はRESET状態でのみ停止する仕様なので許容します。将来、Z80の実行状態を維持したままCLKを停止する場合は、別途グリッチレスな停止機構を設計します。

# **9. 20MHzを正確に生成する方法**

将来的には、clk_sysを変更することで、小数分周を使用せずに20MHzを生成できます。

| clk_sys | CLKDIV | TOP | CC | Z80 CLK  |
| ------- | ------ | --- | -- | -------- |
| 120MHz  | 1      | 5   | 3  | 20MHz    |
| 150MHz  | 1      | 7   | 4  | 18.75MHz |
| 160MHz  | 1      | 7   | 4  | 20MHz    |
| 200MHz  | 1      | 9   | 5  | 20MHz    |

160MHz、200MHzはRP2350の標準定格150MHzを超える設定ですので、今回の開発では採用しません。

また、これまで開発してきたQMI Flashアクセスなども150MHzを前提としているため、現段階でclk_sysを変更する必要はないと考えます。

# **10. 設計確認事項**

CLK発生機能に関する確認事項は、これまでのQ1～Q18に続く番号とします。

| ID  | 確認事項         | 推奨案（案A）                 |
| --- | ------------ | ----------------------- |
| Q19 | CLK発生方式      | PWMを使用する                |
| Q20 | CLK出力GPIO    | GP29                    |
| Q21 | RP2350動作周波数  | 150MHzを維持する             |
| Q22 | PWM分周方式      | 整数分周のみ使用する              |
| Q23 | Duty比        | 50%固定                   |
| Q24 | 周波数指定範囲      | 100Hz～20MHz             |
| Q25 | 周波数選択        | 条件を満たす最も近い周波数           |
| Q26 | CLK停止時の出力    | Low固定                   |
| Q27 | CLK周波数変更     | RESET中、CLK停止状態で行う       |
| Q28 | モジュール構成      | `z80_clk.[ch]` として独立させる |
| Q29 | 初期試験周波数      | 100kHz                  |
| Q30 | 開発順序         | STEP 0.5として独立試験を行う      |
| Q31 | CLK停止時のパルス短縮 | RESET中に限り許容する           |

今回提示したコードは、まだpico-sdk 2.3.1でのビルドおよび実機動作確認を行っていない初版です。また、GP29が属するPWM slice全体を本モジュールで専有することを前提としています。

まずはQ19～Q31の仕様を確定し、100kHzのCLK発生から動作確認を開始するのがよいと考えます。

> CLKピンはGP29で配線済なので、できればこれを崩したくないです。RP2350Aのペリフェラル割り当て的に、これは可能でしょうか？

**はい、GP29のままで問題ありません。配線を変更せず、PWMによるZ80 CLK発生が可能です。**

RP2350AではGP29にPWM機能を割り当てることができます。また、PIOによるCLK発生も可能です。

今回の用途では、バスアクセス用のPIO SMを消費しないPWM方式が適しています。

## **1. データシートによる確認**

RP2350 Datasheetの「1.2.3. GPIO functions (Bank 0)」、Table 3を確認しました。

GP28、GP29のペリフェラル割り当ては以下のとおりです。

[image](https://www.google.com/s2/favicons?domain=https://pip-assets.raspberrypi.com\&sz=32)

Raspberry Pi+1



| FUNCSEL | GP28（RESET）  | GP29（CLK）   |
| ------- | ------------ | ----------- |
| F1      | SPI1 RX      | SPI1 CSn    |
| F2      | UART0 TX     | UART0 RX    |
| F3      | I2C0 SDA     | I2C0 SCL    |
| F4      | PWM6 A       | **PWM6 B**  |
| F5      | SIO          | SIO         |
| F6      | PIO0         | PIO0        |
| F7      | PIO1         | PIO1        |
| F8      | PIO2         | PIO2        |
| F9      | ―            | ―           |
| F10     | USB VBUS DET | USB VBUS EN |

出典：RP2350 Datasheet（公式PDF）

したがって、GP29をPWM出力として使用すると、以下の割り当てになります。

| 項目          | 設定                  |
| ----------- | ------------------- |
| GPIO        | GP29                |
| FUNCSEL     | 4 (`GPIO_FUNC_PWM`) |
| PWM slice   | 6                   |
| PWM channel | B                   |
| 使用可能なパッケージ  | RP2350A / RP2350B   |

## **2. 今回のペリフェラル割り当て**

既存のGPIO配線を一切変更せずに実現できる構成。

GP28はPWM6 Aにも割り当て可能ですが、SIOを選択してRESET制御に使用するため、PWM6 BによるCLK発生とは競合しません。

同様にGP12、GP13にもPWM6 A/Bが割り当てられていますが、こちらはアドレスバス入力として使用するため、問題ありません。

## **3. pico-sdkによる最小構成コード**

まずは周波数可変機能を組み込む前に、以下の短いコードでも動作確認できます。

```
#include "pico/stdlib.h"
#include "hardware/pwm.h"

#define PIN_CLK    29
#define PIN_RESET  28

int main(void)
{
    // Z80 RESET assert
    gpio_init(PIN_RESET);
    gpio_put(PIN_RESET, 0);
    gpio_set_dir(PIN_RESET, GPIO_OUT);

    // PWM6 B
    uint slice = pwm_gpio_to_slice_num(PIN_CLK);
    uint chan  = pwm_gpio_to_channel(PIN_CLK);

    // PWM configuration
    pwm_config config = pwm_get_default_config();

    pwm_config_set_clkdiv(&config, 1.0f);
    pwm_config_set_wrap(&config, 7);

    pwm_init(slice, &config, false);
    pwm_set_chan_level(slice, chan, 4);

    // GP29: FUNCSEL = PWM
    gpio_set_function(PIN_CLK, GPIO_FUNC_PWM);

    // CLK start
    pwm_set_enabled(slice, true);

    while (true) {
        tight_loop_contents();
    }
}
```

clk_sys = 150MHzの場合、GP29から以下のクロックが出力されます。

出力周波数

# **18.75 MHz**

Duty比

# **50%**

High期間

## **26.667 ns**

Low期間

## **26.667 ns**

このコードは実機未検証ですが、ペリフェラル割り当て上の問題はありません。

## **4. 注意事項**

今回の基板では、GP0～29をすべてZ80との接続に使用していますので、UARTによるデバッグ出力には注意が必要です。

単体試験ではUARTを使用せず、最終的にはUSB CDCによるデバッグ出力とするのがよいでしょう。

また、GP29はADC入力にも使用できるピンなので、基板上にADC用の平滑コンデンサなどが接続されていないことも確認してください。

## **5. 結論**

今回のCLK発生方式について、以下の仕様を推奨します。

| 項目          | 推奨仕様           |
| ----------- | -------------- |
| CLK出力ピン     | GP29（現行配線を維持）  |
| 使用ペリフェラル    | PWM            |
| PWM slice   | 6              |
| PWM channel | B              |
| RESET出力ピン   | GP28（SIO）      |
| clk_sys     | 150MHz         |
| 最大CLK周波数    | 18.75MHz（整数分周） |
| Duty比       | 50%            |
| PIO SM消費    | 0              |
| 発振中のCPU負荷   | なし             |
| 基板配線変更      | 不要             |

**前回提示した&#x20;**`z80_clk.h`**、**`z80_clk.c`**&#x20;のPWM方式をそのまま採用することが可能です。** GP29を変更する必要はありません。

> 周波数を変えて検証した。結果は以下の通り、

## STEP 0.5-2 周波数変更試験

- [x] 指定 100kHz / 期待 100.00kHz / High・Low幅 5µs
- [x] 指定 1MHz / 期待 1.000MHz / High・Low幅 500ns
- [x] 指定 2.5MHz / 期待 2.500MHz / High・Low幅 200ns
- [x] 指定 4MHz / 期待 3.947368MHz / High・Low幅 126.67ns
- [x] 指定 10MHz / 期待 9.375MHz / High・Low幅 53.33ns
- [x] 指定 20MHz / 期待 18.75MHz / High・Low幅 26.67ns
- [x] 指定 100Hz / 期待 100Hz / High・Low幅 5ms

## グリッジレスの開始・停止方式

> 飯食いに行く前に一つだけ検討お願いします。PWMを使用する場合、クロック開始、停止時に中途半端な長さのパルスを出してしまうことが懸念されます。この辺がないように、PWMのスタートストップの設計検討をお願いします。単純にOFFOVERだけではまずいと考えていますので、その辺のレビューもお願いします。

ご指摘のとおりです。前回提示した `z80_clk_start()` / `z80_clk_stop()` については、PWMの定常発振時の波形は問題ないと考えますが、**発振開始・停止時のパルス幅を保証する設計にはなっていません。**

RESET中にのみCLKを開始・停止するという仕様であっても、クロック発生回路としては、不完全なパルスを出さない設計にしておくべきだと考えます。

特に、GPIOの `OUTOVER` による強制Lowは、出力状態を保証する機能であって、PWMのクロックエッジと同期して出力を停止する機能ではありません。

今回はこの点を改めてレビューします。

## **1. 現在の実装の問題点**

### **1.1 CLK停止時**

現在のコードは以下の順序です。

```
gpio_set_outover(Z80_CLK_PIN, GPIO_OVERRIDE_LOW);

pwm_set_enabled(pwm_slice, false);

pwm_set_counter(pwm_slice, 0);
```

PWM出力がHighの期間中に `OUTOVER` を操作すると、その時点で強制的にLowになります。

これは明確な問題です。

### **1.2 CLK開始時**

現在の開始処理では、以下のようにしています。

```
pwm_set_counter(pwm_slice, params.period / 2);

gpio_set_outover(Z80_CLK_PIN, GPIO_OVERRIDE_NORMAL);

pwm_set_enabled(pwm_slice, true);
```

カウンタをLow期間の先頭に設定してから、PWMを開始するという考え方自体は妥当です。

ただし、PWM停止中のカウンタ書き換えに対して、内部の比較出力がどのタイミングで更新されるかを確認せずに `OUTOVER` を解除しているため、厳密な波形保証には不十分です。

開始・停止ともに、CPUによる非同期のGPIO操作にクロック波形の完全性を依存させない方式が望ましいです。

## **2. RP2350 PWMのハードウェア仕様の再確認**

RP2350のデータシートを確認したところ、今回の問題を解決するために適した機能があります。

**PWMのCCレジスタのダブルバッファリング機能です。**

RP2350 Datasheetの以下の節が該当します。

- 12.5.2.2. 0% and 100% Duty Cycle
- 12.5.2.3. Double Buffering
- 12.5.2.4. Clock Divider

[RP2350 Datasheet（公式PDF）](https://datasheets.raspberrypi.com/rp2350/rp2350-datasheet.pdf?utm_source=chatgpt.com)

PWM動作中にCCレジスタを書き換えても、比較器に対して即座に反映されるわけではありません。通常のPWMモードでは、カウンタがTOPから0に戻るタイミングで、新しいCC値が内部の比較器に反映されます。

[image](https://www.google.com/s2/favicons?domain=https://cdn-learn.adafruit.com\&sz=32)

cdn-learn.adafruit.com+1



CC=0への変更は次のカウンタWRAPで反映される。発生中のHighパルスは短縮されない。

さらに、CC=0の場合、PWM出力はグリッチのない0% Duty、すなわちLow固定となります。

この2つのハードウェア機能を組み合わせれば、CPUの処理速度に依存せず、完全なパルスを生成して開始・停止できます。

## **3. 改善方式の比較**

| 方式              | 開始時の安全性    | 停止時の安全性        | 評価     |
| --------------- | ---------- | -------------- | ------ |
| OUTOVERによる強制Low | 要検討        | パルス短縮あり        | 不採用    |
| PWM ENのみ操作      | 要検討        | Highのまま停止する可能性 | 不採用    |
| CTRを監視してEN操作    | CPU処理時間に依存 | 高速時に困難         | 不採用    |
| WRAP割り込みでEN操作   | 割り込み遅延に依存  | 高速時に困難         | 不採用    |
| CCダブルバッファ利用     | 良好         | 良好             | **推奨** |
| PIOによる同期停止      | 良好         | 良好             | 今回は不要  |

18.75MHzではHigh期間が約26.7nsしかありません。150MHz動作のRP2350では、わずか4システムクロック分です。

したがって、CPUがPWMカウンタを監視して適切なタイミングで停止させる方式は採用すべきではありません。

## **4. 改訂版：CLK開始シーケンス**

PWMをいきなりDuty 50%で開始するのではなく、一旦Duty 0%で動作させます。

### **開始手順**

1. OUTOVERでGP29をLowに保持する。
2. PWMを停止する。
3. CLKDIV、TOPを設定する。
4. CC=0、CTR=0を設定する。
5. PWMを動作開始する。
6. 少なくとも1回のWRAPを待つ。
7. OUTOVERを解除する。この時点ではPWM内部出力もLow。
8. CCに50% Dutyの値を書き込む。
9. 次のWRAPでCCが反映され、CLK発振が開始される。

CLK開始時。最初のHighパルスから規定のパルス幅となる。

重要なのは、OUTOVER解除時にはPWM内部出力が既にLowであることです。

実際の発振開始はCPUによるOUTOVER操作ではなく、PWMハードウェアによるCC値の反映によって行われます。

## **5. 改訂版：CLK停止シーケンス**

停止時も同じダブルバッファ機能を利用します。

### **停止手順**

1. PWM動作中にCC=0を書き込む。
2. CC=0が内部比較器に反映されるまで待つ。
3. PWM出力がLow固定となったことを保証する。
4. OUTOVERでGP29をLowに保持する。
5. PWMを停止する。
6. CTR=0を設定する。

CLK停止時。最後のHighパルスを完結させてからPWMを停止する。

この方式では、OUTOVERはクロックを停止するための機能ではなく、**既にLowとなっている出力を安全に保持するための機能**として使用します。

## **6. WRAPの検出方法**

ここでも一つ注意が必要です。

RP2350のPWMには、WRAP発生時にセットされる割り込みステータスがあります。

これをポーリングすることで、PWMの周期境界を検出できます。CPUへの割り込みを有効にする必要はありません。

ただし、以前のWRAPによるフラグが残っている可能性があるため、次の順序を守ります。

```
// CCの変更要求
pwm_set_chan_level(pwm_slice, pwm_channel, 0);

// 古いWRAPフラグをクリア
pwm_clear_irq(pwm_slice);

// 新しいWRAPの発生を待つ
while ((pwm_hw->intr & (1u << pwm_slice)) == 0) {
    tight_loop_contents();
}
```

CC書き込み後にWRAPフラグをクリアすることが重要です。

仮にCC書き込みとフラグクリアの間にWRAPが発生しても、さらに次のWRAPを待つことになるだけなので、安全側に動作します。

PWMの周期が短くても、WRAPフラグはラッチされるため、CPUが個々のクロックエッジを追跡する必要はありません。

## **7. 改訂コード案**

前回提示した `z80_clk.c` に対して、以下の変更を提案します。

`calc_pwm_params()` および `z80_clk.h` は変更不要です。

### **7.1 WRAP待ち関数の追加**

無限待ちを避けるため、タイムアウトを設けます。

```
#define Z80_CLK_WRAP_TIMEOUT_US  30000u

//
// Wait for a new PWM wrap.
//
// CPU interrupt is not required.
//
static bool wait_pwm_wrap(void)
{
    const uint32_t mask = 1u << pwm_slice;

    pwm_clear_irq(pwm_slice);

    const uint32_t start = time_us_32();

    while ((pwm_hw->intr & mask) == 0u) {

        if ((uint32_t)(time_us_32() - start) >=
            Z80_CLK_WRAP_TIMEOUT_US) {

            return false;
        }

        tight_loop_contents();
    }

    pwm_clear_irq(pwm_slice);

    return true;
}
```

最低指定周波数が100Hzなので、最大周期はおおむね10msです。余裕を持たせて30msのタイムアウトを設定しました。

### **7.2 z80_clk_start() 改訂案**

```
uint32_t z80_clk_start(uint32_t freq_hz)
{
    if (!initialized)
        return 0;

    if (freq_hz < Z80_CLK_MIN_HZ ||
        freq_hz > Z80_CLK_MAX_HZ)
        return 0;

    if (actual_freq_hz != 0)
        return 0;

    z80_clk_params_t params;

    if (!calc_pwm_params(freq_hz, &params))
        return 0;

    //
    // Keep external CLK Low during configuration.
    //

    gpio_set_outover(
        Z80_CLK_PIN, GPIO_OVERRIDE_LOW);

    pwm_set_enabled(pwm_slice, false);

    //
    // PWM configuration
    //

    pwm_config config = pwm_get_default_config();

    pwm_config_set_phase_correct(&config, false);

    pwm_config_set_clkdiv_int(
        &config, params.divider);

    pwm_config_set_wrap(
        &config, params.period - 1);

    pwm_init(pwm_slice, &config, false);

    //
    // Start PWM with Duty = 0%.
    //

    pwm_set_chan_level(
        pwm_slice, pwm_channel, 0);

    pwm_set_counter(pwm_slice, 0);

    pwm_set_enabled(pwm_slice, true);

    //
    // Wait until CC=0 is latched.
    //

    if (!wait_pwm_wrap()) {

        pwm_set_enabled(pwm_slice, false);

        return 0;
    }

    //
    // Both internal and external CLK are Low.
    // Release GPIO override.
    //

    gpio_set_outover(
        Z80_CLK_PIN, GPIO_OVERRIDE_NORMAL);

    //
    // Request Duty = 50%.
    //
    // Actual clock generation starts at
    // the next PWM wrap.
    //

    pwm_set_chan_level(
        pwm_slice,
        pwm_channel,
        params.period / 2);

    //
    // Wait until the new CC value is latched.
    //

    if (!wait_pwm_wrap()) {

        // Emergency shutdown.
        gpio_set_outover(
            Z80_CLK_PIN, GPIO_OVERRIDE_LOW);

        pwm_set_enabled(pwm_slice, false);

        return 0;
    }

    actual_freq_hz = params.freq_hz;

    return actual_freq_hz;
}
```

### **7.3 z80_clk_stop() 改訂案**

停止時のタイムアウトを上位層へ通知できるようにするため、戻り値を `void` から `bool` に変更することを追加提案します。

```
bool z80_clk_stop(void)
{
    if (!initialized)
        return false;

    if (actual_freq_hz == 0)
        return true;

    //
    // Request Duty = 0%.
    //
    // The current High pulse is completed
    // by the PWM hardware.
    //

    pwm_set_chan_level(
        pwm_slice, pwm_channel, 0);

    //
    // Wait until CC=0 is latched.
    //

    bool success = wait_pwm_wrap();

    //
    // Normal case:
    // PWM output is already Low.
    //
    // Timeout case:
    // Emergency shutdown.
    //

    gpio_set_outover(
        Z80_CLK_PIN, GPIO_OVERRIDE_LOW);

    pwm_set_enabled(pwm_slice, false);

    pwm_set_counter(pwm_slice, 0);

    actual_freq_hz = 0;

    return success;
}
```

この変更を採用する場合、`z80_clk.h` も以下のように変更します。

```
#include <stdbool.h>

// CLK発生停止、出力Low
// true : 正常停止
// false: 異常停止
bool z80_clk_stop(void);
```

タイムアウト発生時の異常停止については、パルス幅の保証よりもCLKを停止することを優先しています。RESET中のみ操作するという従来の仕様は維持します。

## **8. 開始・停止処理時間**

今回の方式では、同期処理のためにPWMの周期境界を待つ必要があります。

| CLK周波数   | 1周期    | 開始時のWRAP待ち（2回） | 停止時のWRAP待ち（1回） |
| -------- | ------ | -------------- | -------------- |
| 100Hz    | 10ms   | 最大約20ms        | 最大約10ms        |
| 100kHz   | 10µs   | 最大約20µs        | 最大約10µs        |
| 1MHz     | 1µs    | 最大約2µs         | 最大約1µs         |
| 2.5MHz   | 400ns  | 最大約800ns       | 最大約400ns       |
| 18.75MHz | 53.3ns | 最大約107ns       | 最大約53.3ns      |

上記はWRAP待ちそのものの時間であり、CPUによる設定処理時間や周波数計算時間は含んでいません。

今回の用途では、開始・停止は簡易モニタのコマンド処理中に行うため、この程度の待ち時間は問題ないと考えます。

## **9. 実機試験項目の追加**

STEP 0.5-3を単なる停止・再開試験から、グリッチレス開始・停止試験へ変更します。

### **STEP 0.5-3 グリッチレス試験**

0/7

発振開始前にCLKがLowに保持される。

最初のHighパルスが定常発振時と同じ幅である。

定常発振時のHigh/Low幅が等しい。

最後のHighパルスが定常発振時と同じ幅である。

停止後にCLKがLowに保持される。

開始・停止を繰り返しても短縮パルスが発生しない。

周波数を変更して再開しても短縮パルスが発生しない。

&#x20;Markdownにコピー

100kHzでの試験に加えて、高速側でも開始・停止時のパルス幅を確認します。18.75MHzでの短縮パルス検出には、十分な帯域を持つオシロスコープを使用することが望ましいです。

## **10. 追加設計確認事項**

今回のレビュー結果を、Q33以降として整理します。

| ID  | 確認事項           | 推奨案（案A）               |
| --- | -------------- | --------------------- |
| Q33 | CLK開始方式        | CC=0でPWM起動後、CC=50%に変更 |
| Q34 | CLK停止方式        | CC=0に変更後、PWM停止        |
| Q35 | CC反映同期         | WRAPフラグのポーリング         |
| Q36 | OUTOVERの用途     | 設定中・停止中のLow保持に限定      |
| Q37 | WRAP待ちタイムアウト   | 30ms                  |
| Q38 | タイムアウト時        | 強制Low、PWM停止、異常通知      |
| Q39 | stop()の戻り値     | `void` から `bool` に変更  |
| Q40 | 正常開始・停止時の短縮パルス | 許容しない                 |
| Q41 | 異常停止時の短縮パルス    | RESET中に限り許容           |
| Q42 | 実機試験           | 最初と最後のパルス幅の測定を追加      |

Q31で合意した「RESET中に限りパルス短縮を許容する」という仕様は、今回の提案では異常停止時に限定することになります。

## **11. レビュー結論**

今回の問題を解決するために、PIOへの変更や外部回路の追加は不要と考えます。

RP2350のPWMが備えている以下の3機能を活用します。

- CCレジスタのダブルバッファリング
- Duty 0%でのグリッチレスLow出力
- WRAPフラグのラッチ機能

**PWMの開始・停止をENビットの操作で直接行うのではなく、Duty 0%とDuty 50%の切り替えによって実現する**ことが今回の設計変更の要点です。

OUTOVERは補助的な安全機構として残します。

なお、今回の改訂案はデータシートおよびSDKの仕様に基づく設計レビュー結果であり、まだビルド・実機検証は行っていません。

昼食後にQ33～Q42をご確認いただき、合意できれば、この方式を正式なSTEP 0.5の実装として採用しましょう。

> ロジアナのトリガは 上下エッジしかないので、「最初と最後のパルス幅測定」は100us程度の開始後、停止、100us待ち、再開とします。低クロックの場合は手操作でOFFONしてなんとかなるでしょう。

では、STEP 0.5の実装を再開します。

Q19～Q42で確定した仕様を反映した、`z80_clk.c`、`z80_clk.h` の完全版を提示します。これまで提示した暫定版に対する差分ではなく、そのまま置き換えられるコードです。

今回の実装では、以下の仕様を満たします。

- GP29、PWM6 Bを使用する。
- RP2350の標準動作周波数150MHzを維持する。
- 整数分周のみ、Duty比50%とする。
- 指定周波数範囲は100Hz～20MHzとする。
- CCレジスタのダブルバッファリングを利用したグリッチレス開始・停止を行う。
- OUTOVERは設定中および停止中のLow保持に使用する。
- WRAPフラグをポーリングし、30msのタイムアウトを設ける。
- 異常時は強制Low、PWM停止とする。
- RESETおよびCLKの制御はCore1が担当する。

さらに、100µs間隔の発振・停止を繰り返すロジアナ測定用のコードも提示します。

# **1. z80_clk.h（完全版）**

```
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

#endif // Z80_CLK_H
```

# **2. z80_clk.c（完全版）**

周波数計算、WRAP同期、強制停止、公開APIの4つに処理を分けています。

```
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

#include <stdint.h>
#include <stdbool.h>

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
```

## **2.1 前回の改訂案からの変更点**

今回、完全版にまとめる際に、いくつかの処理を整理しました。

| 項目                 | 変更内容                          |
| ------------------ | ----------------------------- |
| `force_pwm_stop()` | 正常停止・異常停止の共通処理として独立           |
| `z80_clk_init()`   | 二重初期化防止を追加                    |
| PWM割り込み            | 明示的に無効化                       |
| PWM出力極性            | 非反転を明示                        |
| CLKDIV設定           | `pwm_config_set_clkdiv()` に統一 |
| WRAP検出             | RAW interrupt statusを直接参照     |
| 停止処理               | CC、CTR、WRAPフラグも初期化            |
| GPIO初期化            | SIOでLow出力してからPWMへ切り替え         |

`pwm_config_set_clkdiv()` は浮動小数点数を引数に取りますが、今回指定する値は1～255の整数のみです。分数分周は使用されません。

また、`gpio_set_function()` によるGPIO制御レジスタの設定変更を考慮して、初期化時のOUTOVER設定はPWMへの機能切り替え後に行っています。

# **3. 内部状態と開始・停止シーケンス**

今回のモジュールでは、非同期処理を行わないため、明示的な状態管理用のenumは導入していません。

`initialized` と `actual_freq_hz` の2変数で状態を管理します。

z80_clkモジュールの状態遷移。開始・停止処理中は関数内部で同期的にWRAPを待つ。

各APIの呼び出し条件と戻り値は以下のとおりです。

| API       | 呼び出し時の状態   | 結果            |
| --------- | ---------- | ------------- |
| `init()`  | 未初期化       | 初期化、停止状態へ     |
| `init()`  | 初期化済み      | 何もしない         |
| `start()` | 停止中        | 発振開始、設定周波数を返す |
| `start()` | 発振中        | 0を返す。発振は継続    |
| `start()` | 指定範囲外      | 0を返す          |
| `start()` | WRAPタイムアウト | 強制停止、0を返す     |
| `stop()`  | 発振中        | 正常停止、trueを返す  |
| `stop()`  | 停止中        | trueを返す       |
| `stop()`  | 未初期化       | falseを返す      |
| `stop()`  | WRAPタイムアウト | 強制停止、falseを返す |

なお、これらのAPIはCore1からのみ呼び出す前提です。マルチコア排他制御は導入していません。

# **4. z80_pio_core0.cの試験コード**

先ほど提示した `z80_gpio_init()`、GPIO定義、`main()` はそのまま使用できます。

今回はCore1エントリ関数を、コンパイル時に試験モードを切り替えられる構成にします。

## **4.1 試験モードの定義**

`Z80_INITIAL_CLK_HZ` の定義付近に追加してください。

```
//
// STEP 0.5 test mode
//

#define Z80_CLK_TEST_CONTINUOUS    0
#define Z80_CLK_TEST_START_STOP    1

//
// Select test mode.
//

#define Z80_CLK_TEST_MODE \
    Z80_CLK_TEST_CONTINUOUS

//
// Initial clock frequency.
//

#define Z80_INITIAL_CLK_HZ         100000u

//
// Start/stop test interval.
//

#define Z80_CLK_TEST_ON_US         100u
#define Z80_CLK_TEST_OFF_US        100u
```

| 試験モード                     | 用途                      |
| ------------------------- | ----------------------- |
| `Z80_CLK_TEST_CONTINUOUS` | STEP 0.5-1、0.5-2の連続発振試験 |
| `Z80_CLK_TEST_START_STOP` | STEP 0.5-3のグリッチレス試験     |

## **4.2 Core1エントリ関数（置き換え版）**

```
//
// Core1 entry
//
// STEP 0.5: Z80 clock generator test
//
// この関数からリターンしない。
//

__attribute__((noinline))
void __time_critical_func(z80_core1_entry)(void)
{
    //
    // Core1 takes over RESET control.
    //

    gpio_put(PIN_RESET, 0);

    //
    // Initialize Z80 clock generator.
    //

    z80_clk_init();

    printf("Z80 CLK initialized\n");

    printf("Z80 CLK requested: %" PRIu32 " Hz\n",
           (uint32_t)Z80_INITIAL_CLK_HZ);

    printf("Z80 RESET remains asserted\n");


#if Z80_CLK_TEST_MODE == Z80_CLK_TEST_CONTINUOUS

    //
    // STEP 0.5-1 / STEP 0.5-2
    //
    // Continuous clock generation test.
    //

    printf("CLK test mode: CONTINUOUS\n");

#if Z80_USE_TEST_PIN
    gpio_put(PIN_TEST, 1);
#endif

    uint32_t freq =
        z80_clk_start(Z80_INITIAL_CLK_HZ);

#if Z80_USE_TEST_PIN
    gpio_put(PIN_TEST, 0);
#endif

    if (freq == 0) {

        printf("ERROR: Z80 CLK start failed\n");

    } else {

        printf("Z80 CLK actual: %" PRIu32 " Hz\n",
               freq);

        printf("Z80 CLK running\n");
    }


#elif Z80_CLK_TEST_MODE == Z80_CLK_TEST_START_STOP

    //
    // STEP 0.5-3
    //
    // Glitchless start/stop test.
    //

    printf("CLK test mode: START/STOP\n");

    printf("ON interval : %u us\n",
           Z80_CLK_TEST_ON_US);

    printf("OFF interval: %u us\n",
           Z80_CLK_TEST_OFF_US);

    //
    // Check actual frequency once.
    //

    uint32_t freq =
        z80_clk_start(Z80_INITIAL_CLK_HZ);

    if (freq == 0) {

        printf("ERROR: Z80 CLK start failed\n");

        goto test_end;
    }

    if (!z80_clk_stop()) {

        printf("ERROR: Z80 CLK stop failed\n");

        goto test_end;
    }

    printf("Z80 CLK actual: %" PRIu32 " Hz\n",
           freq);

    printf("Start/stop test running\n");

    //
    // Repeat start/stop sequence.
    //
    // No printf during normal measurement.
    //

    while (true) {

        //
        // CLK start
        //

#if Z80_USE_TEST_PIN
        gpio_put(PIN_TEST, 1);
#endif

        freq = z80_clk_start(
            Z80_INITIAL_CLK_HZ);

#if Z80_USE_TEST_PIN
        gpio_put(PIN_TEST, 0);
#endif

        if (freq == 0) {

            printf("ERROR: Z80 CLK start failed\n");

            break;
        }

        //
        // Clock running interval.
        //

        busy_wait_us_32(Z80_CLK_TEST_ON_US);

        //
        // CLK stop
        //

#if Z80_USE_TEST_PIN
        gpio_put(PIN_TEST, 1);
#endif

        bool success = z80_clk_stop();

#if Z80_USE_TEST_PIN
        gpio_put(PIN_TEST, 0);
#endif

        if (!success) {

            printf("ERROR: Z80 CLK stop failed\n");

            break;
        }

        //
        // Clock stopped interval.
        //

        busy_wait_us_32(Z80_CLK_TEST_OFF_US);
    }

test_end:

#else

#error Invalid Z80_CLK_TEST_MODE

#endif

    //
    // Keep RESET asserted.
    //
    // Never return from Core1 entry.
    //

    while (true) {
        tight_loop_contents();
    }
}
```

連続発振モードでは、100kHzのCLKを発生したまま待機します。

開始・停止試験モードでは、初回に設定周波数を表示し、それ以降は正常動作中の `printf()` を行いません。測定対象のタイミングにシリアル出力処理が混入することを防止します。

# **5. CMakeLists.txtの変更**

前回の提示内容と同じです。

```
target_sources(z80_pio_core0 PRIVATE
    z80_clk.c
)

target_link_libraries(z80_pio_core0 PRIVATE
    hardware_pwm
    hardware_clocks
)
```

stdioについても、Z80バスとのGPIO競合を避けるため、以下の設定を使用します。

```
pico_enable_stdio_uart(z80_pio_core0 0)
pico_enable_stdio_usb(z80_pio_core0 1)
```

ターゲット名は実際のプロジェクトの定義に合わせてください。

# **6. ロジアナによる開始・停止試験**

## **6.1 チャンネル割り当て**

| CH  | GPIO | 信号     |
| --- | ---- | ------ |
| CH1 | GP29 | CLK    |
| CH2 | GP15 | TEST   |
| CH3 | GP28 | /RESET |

サンプリング周波数は100MHz、時間分解能は10nsとします。

## **6.2 期待するタイミングチャート**

GP15の立ち上がりエッジをトリガとする。時間軸は概念図。

ここで一点、測定時に考慮しておくべきことがあります。

現在の `z80_clk_start()` は、呼び出されるたびに `calc_pwm_params()` を実行します。

従って、TEST信号のHigh期間には以下の時間が含まれます。

- 周波数パラメータ計算時間
- PWM設定時間
- CC=0のWRAP待ち時間
- CC=50%のWRAP待ち時間

特に、整数分周で完全一致しない周波数を指定した場合、最大255通りの分周値を探索するため、計算時間が無視できない可能性があります。

そのため、100µsの停止待ち時間を指定しても、実際のCLK停止期間は100µsより長くなります。ロジアナのキャプチャ期間は、まず1～5ms程度に設定して、全体の処理時間を確認することを推奨します。

今回はまず機能確認を優先し、周波数計算結果のキャッシュ機構は導入していません。必要であれば実測結果を受けて追加します。

# **7. 周波数とPWM設定値の期待値**

以下はclk_sys=150MHzの場合の計算上の期待値です。

| 指定周波数  | 設定周波数       | DIV | TOP   | CC    | High/Low幅 |
| ------ | ----------- | --- | ----- | ----- | --------- |
| 100Hz  | 100Hz       | 24  | 62499 | 31250 | 5ms       |
| 100kHz | 100kHz      | 1   | 1499  | 750   | 5µs       |
| 1MHz   | 1MHz        | 1   | 149   | 75    | 500ns     |
| 2.5MHz | 2.5MHz      | 1   | 59    | 30    | 200ns     |
| 4MHz   | 3.947368MHz | 1   | 37    | 19    | 126.67ns  |
| 5MHz   | 5MHz        | 1   | 29    | 15    | 100ns     |
| 6MHz   | 5.769231MHz | 1   | 25    | 13    | 86.67ns   |
| 8MHz   | 8.333333MHz | 1   | 17    | 9     | 60ns      |
| 10MHz  | 9.375MHz    | 1   | 15    | 8     | 53.33ns   |
| 15MHz  | 15MHz       | 1   | 9     | 5     | 33.33ns   |
| 20MHz  | 18.75MHz    | 1   | 7     | 4     | 26.67ns   |

## **PWM設定値計算ツール**

手元で任意の周波数を指定した場合の設定値を確認できるように、今回の `calc_pwm_params()` と同等の計算ツールを用意しました。

clk_sys [Hz]

指定周波数 [Hz]

100Hz100kHz1MHz2.5MHz4MHz10MHz20MHz

実際の設定周波数

# **100,000 Hz**

周波数誤差：0.00000%

DIV

# **1**

TOP

# **1499**

CC

# **750**

周期 [ns]

## **10000.00**

High/Low [ns]

## **5000.00**

Duty比

## **50%**

定常発振時の期待波形。横軸：ns 設定値をコピー

# **8. STEP 0.5 実施順序とチェックリスト**

今回の試験は、以下の順序で進めることを推奨します。

### **STEP 0.5 試験進捗**

0/18

**STEP 0.5-1：基本発振試験**

ビルド正常終了

clk_sys = 150MHzを確認

GP29から100kHz発振

High/Lowともに5µs

GP28（RESET）Low保持

GP27（WAIT）High保持

**STEP 0.5-2：周波数変更試験**

1MHz発振確認

2.5MHz発振確認

4MHz指定（実際は約3.947MHz）確認

高速側の発振確認（Z80定格に注意）

100Hz低速発振確認

**STEP 0.5-3：グリッチレス試験**

100µs発振・停止の繰り返し動作確認

最初のHighパルス幅確認

最後のHighパルス幅確認

再開後の最初のHighパルス幅確認

停止中のCLK Low保持確認

複数回の開始・停止で異常パルスが観測されない

RESETが全期間Lowに保持される

&#x20;Markdownチェックリストをコピー

# **9. 実装上の残確認事項**

今回の完全版について、以下の前提・制約があります。

- pico-sdk 2.3.1でのビルドおよび実機検証は未実施です。
- PWM6は本モジュールが専有するものとします。
- RESETアサート中であることは、呼び出し側のCore1が保証します。
- 正常開始・停止時はCCダブルバッファリングによってパルス幅を維持する設計ですが、実機による確認はこれからです。
- 異常停止時および初回のGPIO機能切り替え時については、正常開始・停止と同じ波形保証の対象にはしていません。
- 100MHzロジアナでは10ns未満のグリッチを見逃す可能性があります。
- Z80の定格を超える周波数での試験は、Z80を切り離して実施してください。

まずは、以下の設定でビルドをお願いします。

```
#define Z80_CLK_TEST_MODE \
    Z80_CLK_TEST_CONTINUOUS

#define Z80_INITIAL_CLK_HZ    100000u
```

**今回の最初の到達目標は、RESETをアサートした状態でGP29から安定した100kHz、Duty比50%のCLKを発生させることです。**

これが確認できた後、周波数変更試験、グリッチレス開始・停止試験へと進めましょう。

> クロック発振を確認しました。

全項目PASSですね。これで **STEP 0.5：CLK発生機能の開発完了** と判定します。

今回の開発では、単にPWMでクロックを発生させるだけでなく、開始・停止時の不完全なパルスを防止する仕組みまで実装・検証できました。

## **1. STEP 0.5 最終試験結果**

**STEP 0.5-1：基本発振試験**

100kHz、Duty比50%の正常発振を確認

PASS

**STEP 0.5-2：周波数変更試験**

全7周波数で期待どおりの発振を確認

PASS

**STEP 0.5-3：グリッチレス試験**

全6周波数、開始・停止の計12項目PASS

PASS

**STEP 0.5**

## **完了**

### **グリッチレス開始・停止試験結果**

| 発振周波数       | 理論パルス幅   | 開始時  | 停止時  |
| ----------- | -------- | ---- | ---- |
| 100kHz      | 5µs      | PASS | PASS |
| 1MHz        | 500ns    | PASS | PASS |
| 2.5MHz      | 200ns    | PASS | PASS |
| 3.947368MHz | 126.67ns | PASS | PASS |
| 9.375MHz    | 53.33ns  | PASS | PASS |
| 18.75MHz    | 26.67ns  | PASS | PASS |

測定条件：100MHzサンプリング、時間分解能10ns。

測定器の分解能の範囲内で、開始・停止時のパルス短縮は認められませんでした。

## **2. 今回の設計上の成果**

今回の開発で特に重要なのは、以下の設計判断です。

- PWMのENビットを直接操作してクロックを開始・停止する方式を避けた。
- CCレジスタのダブルバッファリングを利用し、Duty 0%と50%の切り替えによって発振を開始・停止した。
- OUTOVERはクロックの切断ではなく、停止状態のLow保持に使用した。
- WRAPフラグのポーリングによって、CC値の反映を確認した。
- CPUによるクロックエッジの追跡を不要とした。
- タイムアウトによる異常停止処理を設けた。

最高18.75MHz、半周期26.67nsという、RP2350のわずか4システムクロック分のパルス幅でも、期待どおりの開始・停止動作を確認できたことは、今回の設計方式の妥当性を裏付ける結果です。

なお、異常停止処理の故障注入試験、10ns未満のグリッチの検出については未検証です。正常系については実用上完成と判断します。

## **3. モジュールの確定**

`z80_clk.c` および `z80_clk.h` を、正常系の動作確認済みモジュールとします。

今後、簡易モニタを実装する際には、現在のAPIをそのまま使用します。

```
void     z80_clk_init(void);
uint32_t z80_clk_start(uint32_t freq_hz);
bool     z80_clk_stop(void);
uint32_t z80_clk_get_freq(void);
```

現時点では、さらなる高速化や周波数計算結果のキャッシュなどは不要と考えます。

## **4. 次の開発工程**

STEP 0：全体設計・仕様確認

完了

STEP 0.5：CLK発生機能

完了

STEP 1：GPIO・PIO初期化処理

次工程

STEP 2：データバス出力・Hi-Z制御

STEP 3：メモリリード

STEP 4：メモリライト

STEP 5：Z80プログラム実行

STEP 6：I/Oアクセス・WAIT制御

STEP 7：高速化・タイミング評価

STEP 8：実装・設計資料の整理

次は、既存の `z80_pio_init()` と `z80_rp2350a.pio` のレビューおよび改修です。今回完成したCLKモジュールを使用し、100kHzでZ80バスアクセス機構を立ち上げてゆきます。

また、今回のグリッチレスCLK発生方式は、年末の同人誌にも独立した技術解説として掲載する価値があると思います。当初案の問題点、ダブルバッファリングによる解決策、実機検証という一連の開発経緯が明確だからです。

実機での全周波数の検証、お疲れさまでした。

# PIO初期設定開始

いよいよ PIO を立ち上げて Z80 のバスアクセスを見る。

まず、現コードのレビューを依頼した。

> では、現時点の z80_pio_initを含む z80_pio_test.c と z80_rp2350a.pio を提示します。レビューをお願いします。

(z80_pio_core0.c, z80_rp2350a.cを提出した)

回答詳細は省略するが、

R8. IORQのあとRD/WRまでの待ち、現状のSM内でサンプリングではなく、Core1ソフトで検知することとする。

既存コードの nop[2] には根拠はない。よって Core1コード側で検知する、で進めましょう。

