# Z80クロック停止の後の再起動

> 次に移る前に、教えてほしいことがあります。先ほどのロジアナグラフの3秒以後、ch2: MREQ, ch4: WR,がLowになってゆきます。ch5: WAITもLowになっています。最終的にデータバスも一瞬乱れた後 All highになっています。この理由を知りたいです。私の推測は、このZ80はN-MOSプロセスなので、クロックを停止後数秒で内部状態がリセットされてしまうというものです。それにしてもWAIT がLowになる理由が分からないです。IORQが下がった？

![Z80クロック停止後の波形](img/050-z80-long-clock-stop.png)

これは興味深い現象です。CP/M統合に向けたRESET・停止機構の設計にも関係するので、ここで調べておく価値があります。

ご推測のとおり、**NMOS版Z80の内部状態がCLK停止によって保持できなくなった可能性は十分に考えられます。**

ただし、正確には内部状態がリセットされるというより、動的回路に保持されていた電荷がリークによって失われ、内部論理状態が不定になる現象と考えるべきです。

一方、WAIT#はRP2350側が駆動している信号ですので、Z80内部の状態消失だけでは直接説明できません。こちらはPIOの動作と組み合わせて考える必要があります。

##  NMOS版Z80のクロック停止について

Zilogの旧版データシートを確認しました。

1977～1978年のZ80 CPUのAC Characteristicsには、以下の規定があります。

| パラメータ        | 最大値             |
| ------------ | --------------- |
| CLK Lowパルス幅  | 2 µs            |
| CLK Highパルス幅 | 200 µs（旧版資料の注記） |

後年のNMOS版Z80の資料では、High、Lowともに最大2 µsと規定されているものもあります。

[image](https://www.google.com/s2/favicons?domain=https://bitsavers.trailing-edge.com\&sz=32)

Z80-CPU+2



つまり、NMOS版ではCLKを停止した状態で内部状態を無期限に保持できるという保証がありません。

さらに気になるのは、現在の試験条件です。

| 項目               | 現在の設定   |
| ---------------- | ------- |
| Z80 CLK          | 100 kHz |
| CLK周期            | 10 µs   |
| High期間（50% duty） | 5 µs    |
| Low期間（50% duty）  | 5 µs    |

**実は現在の100 kHzという試験条件自体も、上記のNMOS版の規格から外れています。**

これまで正常動作していたのは、実際の素子が持つ動作マージンによるものと考えられます。

## 2. WAIT#がLowになる理由

こちらは、現在のPIOプログラムから説明できる可能性が高いです。

`waitgen` を再掲します。

```
.program waitgen
    wait 1 pin 0
.wrap_target
    wait 0 pin 0
    set pins, 0
    pull block
    set pins, 1
    wait 1 pin 0
.wrap
```

現在の `z80_pio_reset()` は、PIOのSMを再初期化するだけでなく、再び動作を開始させる構造になっています。

したがって、Z80のCLKが停止していても、RP2350のPIOは150 MHzで動作し続けています。

今回、私が最も疑っているのは以下の経過です。

Z80 RESET#アサート・CLK停止

NMOS内部の動的回路の電荷が消失

内部論理状態が不定になる（仮説）

MREQ#・WR#・IORQ#などの出力状態が変化

IORQ#のLowをPIOが検出\
`wait 0 pin 0`

WAIT#をLowにする\
`set pins, 0`

`pull block`**&#x20;で停止**

Core1はSTOPPED状態なので解除コマンドを発行しない。

この仮説ならば、WAIT#がLowになったまま戻らないことも説明できます。

ご指摘の「IORQが下がった？」という推測は、非常に筋が通っています。短時間のLowパルスでもPIOが検出すれば、この現象は発生します。

## 3. データバスがAll Highになる理由

こちらも、現在のPIOプログラムとの関係を考える必要があります。

```
.program set_pindirs
.origin 0
.side_set 4 pindirs
.wrap_target
    mov pc, pins side 0xf
    mov pc, pins side 0x0
.wrap
```

このPIOもZ80のCLKとは無関係に動作し続けています。

RD#の状態に応じてデータバスの出力方向を切り替えるため、CLK停止後にRD#の状態が不定になれば、RP2350側のデータバス駆動状態も変化する可能性があります。

また、Z80のRESET中は本来、アドレスバスとデータバスはHi-Z、制御出力は非アクティブになると規定されています。

[image](https://www.google.com/s2/favicons?domain=https://www.jameco.com\&sz=32)

jameco.com+1



データバスのAll Highについては、次の可能性があります。

- Hi-Zになったデータバスが、リーク電流や外部回路の影響によってHigh側に移行した。
- Z80側の出力制御回路が不定になった。
- RD#の変化によりRP2350側のPIOがデータバスの駆動方向を変更した。

ロジックアナライザだけでは、能動的なHigh出力とHi-Z状態でのHighレベルを区別できません。したがって、現段階では原因を断定できません。

## 4. 追加で行いたい実験

### 実験A：IORQ#とWAIT#の関係を確認する

まずはコードを一切変更せず、ロジックアナライザの観測信号を変更します。

| 信号     | 観測目的          |
| ------ | ------------- |
| CLK    | 停止状態の確認       |
| RESET# | Low維持の確認      |
| IORQ#  | WAIT発生原因の確認   |
| WAIT#  | PIOの応答確認      |
| RD#    | データバス方向制御との関係 |
| WR#    | Z80出力状態の変化    |
| MREQ#  | Z80出力状態の変化    |
| D0～D7  | データバスの変化      |

WAIT#の立ち下がりをトリガにして、その直前のIORQ#を拡大観測するとよいでしょう。

### 実験B：PIOの内部状態を確認する

WAIT#がLowになった後、Core0からPIO1 SM1の状態を読み出します。

```
printf("WAIT#      : %u\n",
       (unsigned)gpio_get(PIN_WAIT));

printf("IORQ#      : %u\n",
       (unsigned)gpio_get(PIN_IORQ));

printf("WAITGEN PC : %u\n",
       (unsigned)pio_sm_get_pc(pio1, SM_WAITGEN));

printf("FDEBUG     : %08" PRIX32 "\n",
       (uint32_t)pio1->fdebug);
```

現在のwaitgenの配置アドレスは22ですので、PCの期待値は以下になります。

| PC     | PIO命令          |
| ------ | -------------- |
| 22     | `wait 1 pin 0` |
| 23     | `wait 0 pin 0` |
| 24     | `set pins, 0`  |
| **25** | `pull block`   |
| 26     | `set pins, 1`  |
| 27     | `wait 1 pin 0` |

WAIT#がLowでPC=25となっていれば、今回のWAIT#アサートの原因をほぼ特定できます。

## 5. 設計方針の見直し提案

今回の現象を考慮すると、STOPPED状態の設計を一部見直した方がよいと思います。

| 項目      | 現在           | 改善案          |
| ------- | ------------ | ------------ |
| RESET#  | Low          | Low          |
| CLK     | 停止・Low       | 停止・Low       |
| PIO SM  | 再初期化後に動作     | 全SM停止        |
| WAIT#   | PIOによるHigh出力 | SIOによるHigh固定 |
| データバス   | RD#に従って方向制御  | SIO入力・Hi-Z固定 |
| PIO再初期化 | 停止時          | 再起動時         |

**STOPPED状態では、Z80からの信号変化にRP2350が一切反応しない構造にする**という考え方です。


![改善後のSTOPPED状態](img/051-revised-STOPPED-state.svg)


この構成なら、NMOS版Z80の内部状態が失われても、RP2350側の安全停止状態は維持できます。ただし、Z80側自身の出力状態まで保証するものではありません。

## 6. 結論と今後の進め方

今回の現象は、Test 8-3-3の合格判定を取り消すものではありません。しかし、長時間のSTOPPED状態の安全性について、新たな設計課題が見つかったと考えます。

まずは実験A、Bで原因を確認することを推奨します。

また、使用しているZ80の正確な型番（IC表面の刻印）を教えていただければ、その素子のデータシートに基づいて、最低動作周波数とCLK停止の可否を改めて確認したいと思います。

今回の発見は重要です。CMOS版Z80を使用していたら、表面化しなかった可能性のある設計上の問題です。

------------------------------------------

> ch1: TEST -> IORQに変更して試行しました。予想通り、IORQの直後にWAITがLowになっています。

![](img/052-IORQ-WAIT-waveform-after-clk-stoped.png)
![](img/053-IORQ-WAIT-enhanced-waveform.png)

予想どおりですね。非常に明瞭な波形が得られました。

**CLK停止後にIORQ#がLowになり、それに反応してPIOのwaitgenがWAIT#をアサートしている**という仮説が、実機の波形によって裏付けられました。

##  拡大波形の評価

2枚目の波形が決定的です。

| 信号     | CH | 観測結果         |
| ------ | -- | ------------ |
| CLK    | 0  | Low固定        |
| IORQ#  | 1  | High → Low   |
| MREQ#  | 2  | High維持       |
| RD#    | 3  | High維持       |
| WR#    | 4  | High維持       |
| WAIT#  | 5  | IORQ#に続いてLow |
| RESET# | 6  | Low固定        |

IORQ#の立ち下がりからWAIT#の立ち下がりまでの時間は、波形上では約50 nsです。

![今回の観測波形の模式図](img/054-depicted-waveform.svg)

RP2350の動作周波数150 MHzでは、PIOの1命令サイクルは約6.67 nsです。

ただし、ロジアナのサンプリング周波数は20 MHz（50 ns間隔）ですので、今回の測定からPIOの正確な応答時間までは求められません。信号変化の順序を確認するには十分です。

## 2. 原因の整理

今回の現象について、確定した事実と推定を分けておきましょう。

| 現象・原因                    | 判定       |
| ------------------------ | -------- |
| CLK停止後にZ80の制御信号が変化する     | 実測確認済み   |
| RESET#はLowを維持している        | 実測確認済み   |
| IORQ#がLowになる             | 実測確認済み   |
| IORQ#に続いてWAIT#がLowになる    | 実測確認済み   |
| PIOのwaitgenがWAIT#をアサートする | 波形・実装と整合 |
| NMOS内部の動的回路の電荷消失         | 有力な推定    |
| データバスのAll Highの原因        | 未確定      |

WAIT#がLowになった理由については、ほぼ解明できたと考えます。

なお、PIOのPCが25（`pull block`）になっていることを確認すれば、内部状態からも裏付けが取れます。

## 3. 現在のSTOPPED状態の設計上の問題

今回の実験で重要なのは、NMOS版Z80固有の現象だけではありません。

現在の設計では、STOPPED状態に入った後もPIOが外部信号に反応し続けています。

つまり、STOPPED状態へ移行した瞬間には成立していた以下の条件が、その後も維持される保証がありません。

- WAIT# = High
- RP2350側のデータバス = Hi-Z
- PIO FIFOに不要なデータが存在しない

これはCMOS版Z80を使用する場合でも、外部ノイズなどを考慮すれば改善しておくべき設計です。

## 4. STOPPED状態の仕様変更案

前回提案した方針を正式に採用することを推奨します。

| 項目         | 現行仕様    | 変更案          |
| ---------- | ------- | ------------ |
| RESET#     | Low     | Low          |
| CLK        | 停止・Low  | 停止・Low       |
| PIO0 SM0～2 | 動作      | 停止           |
| PIO1 SM0～1 | 動作      | 停止           |
| WAIT#      | PIO制御   | SIOでHigh固定   |
| データバス      | PIO方向制御 | SIO入力・Hi-Z固定 |
| PIO再初期化    | 停止時     | 再起動時         |

関数の役割も分離するのがよいでしょう。

```
// PIO停止・バスの安全状態確立
static void z80_pio_stop(void);

// PIO再初期化・動作開始
static void z80_pio_reset(void);
```

`z80_pio_stop()` では、単にSMを停止するだけではなく、GPIOの機能選択と出力方向も安全な状態に変更します。SMを停止しただけでは、最後の出力状態が残るためです。

## 5. 今後の開発ステップ

Test 8-3-4/5へ進む前に、今回の問題を解決しておくことを推奨します。

追加試験を **Test 8-3-3a：長時間STOPPED状態の安全性確認** として挿入してはどうでしょうか。

試験の合格条件は以下とします。

- RESET#がLowを維持する。
- CLKが停止・Lowを維持する。
- IORQ#がLowになってもWAIT#はHighを維持する。
- RP2350側のデータバスはHi-Zを維持する。
- 全5個のPIO SMが停止している。
- 10秒以上停止した後でも正常に再起動できる。
- 再起動後のメモリREAD/WRITEが正常である。

なお、NMOS版Z80のCLK停止自体が素子の規格上許容されるかという問題は別途残ります。正確な型番に基づいて判断する必要があります。

今回の発見は、同人誌の開発経緯としても良い題材になります。単なるRESET・再起動の成功だけではなく、**STOPPED状態が時間経過に対しても安全であることを保証する設計**へ発展させるきっかけになりました。

--------------------------------------------

> NMOS版Z80のCLK停止自体が素子の規格上許容されるかという問題は別途残ります、の件ですが、今回は許容する、とします。売り物ではない趣味の電子工作なので、顧客責任は発生しない。よって、「動けば勝ち」の方針を採用することが可能となります。
> ちなみに、Z80の型番ですが、　NECのupd780C-1です。
>
> 追加試験を **Test 8-3-3a：長時間STOPPED状態の安全性確認** として挿入する件は採用します。ご指摘の通り、これはいいネタだと思います。

承知しました。今回は趣味の電子工作として、データシートの規格への完全な準拠よりも、実機での動作検証を優先する方針としましょう。

使用しているZ80がNECの **µPD780C-1（NMOS版）** であることも明確になりました。

今回の現象を踏まえ、設計方針を以下のように確定します。

##  NMOS版Z80のCLK停止に関する方針

| 項目                 | 採用方針         |
| ------------------ | ------------ |
| 100 kHzでの動作        | 許容する         |
| RESET中のCLK停止       | 許容する         |
| CLK停止中のZ80内部状態の消失  | 許容する         |
| CLK停止中のZ80出力信号の不定化 | 許容する         |
| Z80の不定出力に対するPIOの反応 | 許容しない        |
| 長時間停止後の再起動         | 実機試験で確認する    |
| データシート規格への準拠       | 今回の合格条件とはしない |

ただし、バス競合による素子への電気的な負担は避ける設計とします。

µPD780C-1固有のデータシート規定については、今回は改めて照合していません。規格上の保証ではなく、実機検証に基づく採用判断とします。

## 2. Test 8-3-3a：長時間STOPPED状態の安全性確認

### 設計コンセプト

**Z80の停止中の出力状態を信用しない。RP2350側で安全な停止状態を確立し、維持する。**

これを今回の設計原則とします。

### STOPPED状態の成立条件

| 項目         | 成立条件               |
| ---------- | ------------------ |
| RESET#     | Low                |
| CLK        | 停止・Low             |
| WAIT#      | SIOによるHigh固定       |
| D0～D7      | RP2350側はSIO入力・Hi-Z |
| PIO0 SM0～2 | 停止                 |
| PIO1 SM0～1 | 停止                 |
| Core1      | 再起動要求待ち            |
| mem[]      | 内容保持               |

Z80側のIORQ#、MREQ#、RD#、WR#、アドレスバス、データバスの論理レベルについては、STOPPED状態の成立条件に含めません。

## 3. 停止・再起動シーケンスの変更

![シーケンスbefore-after](img/055-restart-sequence-before-and-after.png)

**停止シーケンス**

RESET要求受理

バスループ脱出

RESET#アサート

PIO・バスの安全化

RESET保持時間確保

CLK停止

STOPPED公開

**再起動シーケンス**

再起動要求受理

STARTING公開

CLK発振開始

RESET保持時間確保

PIO再初期化・起動

RESET#解除

RUNNING公開

ここで重要なのは、再起動時に**CLKを発振させ、RESETによってZ80の制御信号が正常化した後にPIOを起動する**ことです。

CLK停止中にIORQ#がLowになっている可能性があるためです。

上図は基本方針であり、WAIT解除のタイミング、PIOの初期化と有効化の順序、バスアイドル確認などの詳細は、コード変更前に確定します。

## 4. 追加試験の実施順序

| 試験番号     | 試験内容               |
| -------- | ------------------ |
| 8-3-3a-1 | PIO停止・GPIO安全化処理の実装 |
| 8-3-3a-2 | 停止・再起動シーケンスの改修     |
| 8-3-3a-3 | 10秒間のSTOPPED状態の観測  |
| 8-3-3a-4 | 長時間停止後の再起動試験       |
| 8-3-3a-5 | Test 8-3-3の回帰試験    |

長時間停止試験では、IORQ#がLowになってもWAIT#がHighを維持する波形を取得したいところです。改修前後の波形を並べれば、同人誌でも設計変更の効果を明確に説明できます。

## 5. 同人誌向けの記録

今回の開発経緯には、次のような節タイトルが適していると思います。

**「クロックを止めても安心できない ― NMOS版Z80とPIOの意外な相互作用」**

正常停止の試験に合格した後、数秒後の波形に異常を発見し、仮説を立て、IORQ#の観測によって裏付けを取り、停止機構そのものの設計改善につなげる。組み込みシステム開発の実例として価値のある経緯です。

では、Test 8-3-4/5はいったん保留し、Test 8-3-3aを先行させましょう。

次は、これまでと同様に **Q27以降の詳細設計レビュー → コード改修 → 実機検証** の順で進めることとします。

---------------------------------------

> 了解。進めてください。
ちなみに、節タイトルの件は、「参考にします」とだけ回答しておきます(ﾁｮｯﾄｱｵﾘｽｷﾞ(^^))

確かに、少々煽りすぎましたね(^^)。技術的な事実と開発経緯を淡々と記述する方向でいきましょう。

では、Test 8-3-3aの詳細設計レビューを開始します。

# **Test 8-3-3a：長時間STOPPED状態の安全性確認**

##  設計変更の基本方針

今回の変更は、RESET・再起動機構の基本設計を維持しつつ、STOPPED状態のハードウェア管理を強化するものです。

以下の機能については変更しません。

- Core0とCore1の役割分担。
- RESET・再起動要求のハンドシェイク。
- atomic変数とメモリオーダー。
- メモリWRITEの確定・中断条件。
- RESET時のmem[]の内容保持。
- PIOプログラムそのもの。

今回はQ27～Q36の10項目について確認します。

## 2. 詳細設計レビュー

### Q27：PIO停止処理の関数分離

**案A（推奨）：** PIO停止処理を独立した関数として定義する。

```
static void z80_pio_stop(void);
static void z80_pio_reset(void);
```

| 関数                | 役割              |
| ----------------- | --------------- |
| `z80_pio_init()`  | SM確保・PIOプログラム登録 |
| `z80_pio_stop()`  | SM停止・GPIO安全化    |
| `z80_pio_reset()` | SM再初期化・動作開始     |

案B：既存の `z80_pio_reset()` に引数を追加し、停止と再初期化を切り替える。

案Aの方が関数の責務と呼び出し条件が明確になります。

### Q28：STOPPED状態におけるGPIOの管理

**案A（推奨）：** WAIT#とデータバスの制御をSIOに戻す。

| 信号     | GPIO機能 | 方向     | 状態   |
| ------ | ------ | ------ | ---- |
| WAIT#  | SIO    | OUTPUT | High |
| D0～D7  | SIO    | INPUT  | Hi-Z |
| RESET# | SIO    | OUTPUT | Low  |
| CLK    | PWM    | OUTPUT | Low  |
| IORQ#  | SIO    | INPUT  | 不問   |
| RD#    | SIO    | INPUT  | 不問   |
| WR#    | SIO    | INPUT  | 不問   |

案B：PIOにGPIOの制御を残し、SM停止だけで対応する。

案BではPIOの最後の出力状態に依存するため、案Aを推奨します。

### Q29：PIO停止とGPIO切り替えの順序

**案A（推奨）：** SIO側の出力値・方向をあらかじめ設定してからGPIO機能を切り替え、その後SMを停止する。

データバスについては以下の順序です。

```
gpio_set_dir_in_masked(Z80_DATA_MASK);

for (uint pin = PIN_D0; pin < PIN_D0 + 8u; pin++) {
    gpio_set_function(pin, GPIO_FUNC_SIO);
}
```

WAIT#についても、SIO側の出力値と方向を設定してから機能を切り替えます。

これによって、GPIO機能切り替え時の意図しない出力やバス競合を極力避けます。

案B：SMを停止してからGPIOの安全化を行う。

SM停止だけでは出力方向が解除されないため、案Aを推奨します。

ただし、WAIT#をHighに切り替えるタイミングについてはQ30で別途規定します。

### Q30：RESETアサートからCLK停止までの順序

今回の設計変更で最も重要な項目です。

特に今後のTest 8-4/5では、WAIT#がLowの状態からRESETすることになります。

**案A（推奨）：** RESETアサート後、CLKを動作させたままRESET保持時間を確保し、その後WAIT#をHighにしてCLKを停止する。

![WAIT#がLowの状態から停止する場合の概念図。CLKパルス数は模式的な表現。](img/056-restart-sequence-planA.svg)

具体的な処理順序は以下とします。

1. RESET#をLowにする。
2. データバスをSIO入力・Hi-Zにする。
3. WAIT#の現在のレベルをSIOに引き継ぐ。
4. 全5個のPIO SMを停止する。
5. CLKを動作させたまま1000 µsのRESET保持時間を確保する。
6. WAIT#をHighにする。
7. CLKを停止する。
8. STOPPED状態を公開する。

案B：RESETアサート直後にWAIT#もHighにする。

案Aでは、RESETが認識される前に中断対象のI/Oサイクルを再開させてしまう可能性を抑えられます。

なお、µPD780C-1がWAIT中のRESETをどのように認識するかについては、実機試験で確認する必要があります。

### Q31：停止中のPIO FIFOの扱い

**案A（推奨）：** 停止時にはFIFOをクリアせず、再起動時の `z80_pio_reset()` で全FIFOをクリアする。

案B：停止時と再起動時の両方でクリアする。

停止中はSMが動作しないため、FIFOに残留データがあっても問題ありません。

むしろ異常停止時のデバッグ情報として利用できる可能性があります。

ただし、STOPPED状態から直接PIOを再開することは禁止します。必ず再初期化を経由します。

### Q32：再起動時のCLKとPIOの起動順序

**案A（推奨）：** CLKを先に起動し、RESET保持によってZ80の制御信号を正常化した後にPIOを再初期化する。

![長時間停止後の再起動シーケンス概念図。](img/057-order-between-clk-and-pio.svg)

処理順序は以下とします。

1. STARTING状態を公開する。
2. RESET#がLowであることを確認する。
3. CLKを起動する。
4. RESET保持時間1000 µsを確保する。
5. IORQ#、RD#、WR#がHighであることを確認する。
6. `z80_pio_reset()` を実行する。
7. データ出力初期値を設定する。
8. WAIT#がHighであることを確認する。
9. RESET#を解除する。
10. RUNNING状態を公開し、バスループへ移行する。

案B：PIOを先に起動してからCLKを起動する。

今回発見した現象を考慮すると、案Aが適切です。

### Q33：再起動時にバスが正常化しない場合

RESET保持時間経過後もIORQ#、RD#、WR#のいずれかがLowの場合の扱いです。

**案A（推奨）：** 起動異常として処理し、安全停止状態へ戻る。

- RESET#を解除しない。
- PIOを起動しない。
- CLKを停止する。
- エラーコードを保持する。
- 既存の異常停止経路に合流する。

案B：正常化するまで無期限に待つ。

案C：信号状態に関係なく起動する。

今回は案Aを推奨します。自動再試行も実装しません。

### Q34：電源投入時のPIO初期化

**案A（推奨）：** 電源投入時も再起動時と同じ起動シーケンスを使用する。

`z80_pio_init()` の役割を以下に限定します。

- SMの確保。
- PIOプログラムの登録。
- プログラム配置アドレスの保存。

PIOの動作開始はCore1側の起動処理に任せます。

案B：電源投入時だけ従来の初期化処理を使用する。

案Aなら、電源投入時と再起動時の処理を共通化できます。また、Core1起動前にPIOがZ80の不定な出力に反応する問題も防止できます。

### Q35：STOPPED状態の検証方法

**案A（推奨）：** GPIOの論理レベルだけでなく、GPIO機能、方向、PIOの有効状態も検証する。

| 検査項目                | 期待値      |
| ------------------- | -------- |
| RESET#              | Low      |
| CLK                 | Low      |
| CLK設定周波数            | 0        |
| WAIT#               | High     |
| WAIT# GPIO機能        | SIO      |
| WAIT# GPIO方向        | OUTPUT   |
| D0～D7 GPIO機能        | SIO      |
| D0～D7 GPIO方向        | INPUT    |
| PIO0 CTRLの対象SM有効ビット | 0        |
| PIO1 CTRLの対象SM有効ビット | 0        |
| State               | STOPPED  |
| Error               | 0（正常停止時） |

案B：従来どおりRESET#、WAIT#、State、Errorのみ確認する。

案Aを採用することで、データバスがHighであっても、RP2350側が駆動していないことを設定レジスタから確認できます。

Core0からの検査はSTOPPED状態の公開後に行い、ハードウェア設定の変更は行いません。

### Q36：長時間STOPPED試験の構成

**案A（推奨）：** Test 8-3-3の試験コードを利用し、初回停止後の待機時間を変更する。

```
#define TEST_8_3_STOP_HOLD_MS 10000u
```

専用のZ80試験プログラムは追加しません。

試験の流れは以下のとおりです。

1. MODE=1で起動し、READ試験フックへ到達
2. RESET要求を発行し、STOPPEDへ移行
3. 停止直後の安全状態を検査
4. **10秒間の停止状態保持**

   ロジアナでIORQ#、WAIT#、CLK、RESET#などを観測
5. 10秒経過後の安全状態を再検査
6. 再起動要求を発行
7. メモリREAD/WRITEの復旧を確認
8. 再停止し、メモリ内容と安全状態を確認

10秒間の試験に合格した後、追加で60秒程度の停止・再起動試験も行うことを推奨します。

なお、IORQ#の不定化が毎回同じ時間で発生する保証はありません。IORQ#がLowにならなかった場合は、安全状態の保持と再起動は合格とできますが、IORQ#の変化に対するWAIT#の不変性は未確認として扱います。

## 3. 設計レビュー回答用一覧

| 番号  | 確認事項               | 推奨案 |
| --- | ------------------ | --- |
| Q27 | PIO停止関数の分離         | 案A  |
| Q28 | STOPPED時のGPIO管理    | 案A  |
| Q29 | GPIO切り替えとSM停止の順序   | 案A  |
| Q30 | RESET・WAIT・CLK停止順序 | 案A  |
| Q31 | FIFOクリアのタイミング      | 案A  |
| Q32 | 再起動時のCLK・PIO起動順序   | 案A  |
| Q33 | 再起動時のバス正常化失敗       | 案A  |
| Q34 | 電源投入時の初期化共通化       | 案A  |
| Q35 | STOPPED状態の検証方法     | 案A  |
| Q36 | 長時間停止試験の構成         | 案A  |

今回も、すべて案Aを推奨します。

特にQ30、Q32、Q34が今回の設計変更の要点です。その他は、それらを実現するための実装上の整理となります。

仕様確定後、現在のコードをベースに、変更箇所を限定した実装コードを提示します。

-------------------------------

> OK, すべて案Aで行きましょう。Q30, 32, 34が停止再開のキモと理解しました。

では、Q27～Q36はすべて案Aで確定とします。

ご理解のとおり、Q30、Q32、Q34が今回の設計変更の核心です。この3項目を実装することで、電源投入時・停止時・再起動時のハードウェア管理を一貫したものにできます。

# **Test 8-3-3a：コード改修案**

##  改修対象

変更範囲は極力限定します。

| 関数                 | 変更内容                |
| ------------------ | ------------------- |
| `z80_pio_stop()`   | 新規追加                |
| `z80_pio_reset()`  | 呼び出し条件の変更           |
| `z80_pio_init()`   | PIOの動作開始処理を削除       |
| Core1停止処理          | PIO停止とWAIT#安全化      |
| Core1起動処理          | CLK起動とPIO起動の順序変更    |
| STOPPED検証処理        | GPIO機能・方向・SM停止の検査追加 |
| Test 8-3用 `main()` | 長時間停止試験の追加          |

`.pio` ファイル、`z80_clk.c`、メモリアクセス処理、Core間ハンドシェイクについては、原則として変更しません。

## 2.&#x20;**`z80_pio_stop()`**&#x20;の新規追加

既存の `z80_pio_reset()` の直前に追加してください。

```
//
// Stop PIO state machines and isolate the Z80 bus.
//
// Preconditions:
//   Z80 RESET asserted.
//   Called by Core1 only.
//
// WAIT# retains its current level.
// DATA bus becomes Hi-Z.
// FIFO contents are preserved.
//

static void z80_pio_stop(void) {

    //
    // Disconnect data bus from PIO.
    // Prepare SIO input direction before switching.
    //

    gpio_set_dir_in_masked(Z80_DATA_MASK);

    for (uint pin = PIN_D0; pin < PIN_D0 + 8u; pin++) {
        gpio_set_function(pin, GPIO_FUNC_SIO);
    }

    //
    // Transfer the current WAIT# level to SIO.
    //

    bool wait_level = gpio_get(PIN_WAIT);

    gpio_put(PIN_WAIT, wait_level);
    gpio_set_dir(PIN_WAIT, GPIO_OUT);
    gpio_set_function(PIN_WAIT, GPIO_FUNC_SIO);

    //
    // Stop all Z80-related state machines.
    //

    pio_set_sm_mask_enabled(pio0, PIO0_SM_MASK, false);
    pio_set_sm_mask_enabled(pio1, PIO1_SM_MASK, false);
}
```

### 設計上のポイント

この関数ではWAIT#を強制的にHighにしません。

WAIT#がLowの場合はLowを、Highの場合はHighを維持したまま、制御主体をPIOからSIOへ変更します。

WAIT#をHighにする処理は、RESET保持時間経過後に `z80_stop_sequence()` が行います。

また、FIFOのクリアは行いません。Q31の確定仕様どおり、再起動時にクリアします。

なお、WAIT#の読み取りからGPIO機能切り替えまでには短い時間差があります。この間にPIO出力が変化する可能性については、今後のWAIT中断試験で波形を確認します。

## 3.&#x20;**`z80_pio_reset()`**&#x20;の変更

現在の関数本体はそのまま利用できます。SMの初期化、FIFOクリア、GPIO機能選択、SM起動処理は既に実装されています。

貼り付けたテキスト（1）(20261206-021029).txt



変更するのは、関数の事前条件です。

```
//
// PIO reset and start.
//
// Preconditions:
//   Z80 RESET asserted.
//   Z80 CLK running.
//   Z80 bus control signals inactive.
//   No concurrent PIO access.
//   All Z80-related SMs stopped.
//
```

従来はCLK停止中に呼び出していましたが、今後はCLK発振中かつRESETアサート中に呼び出します。

## 4.&#x20;**`z80_pio_init()`**&#x20;の変更（Q34）

既存コードでは、PIOプログラムの登録後に `z80_pio_reset()` を呼び出しています。

貼り付けたテキスト（1）(20261206-021029).txt



この呼び出しを削除します。

変更前：

```
pio_initialized = true;

z80_pio_reset();
```

変更後：

```
pio_initialized = true;
```

その他のコードは変更不要です。

これによって、Core0によるPIO初期化時にはSMが起動せず、Core1の起動処理まで待機するようになります。

`z80_gpio_init()` によって確立された以下の状態が維持されます。

- RESET# = Low
- CLK = Low
- WAIT# = High
- データバス = Hi-Z

電源投入時と再起動時のPIO起動処理が共通化されます。

## 5.&#x20;**`z80_stop_sequence()`**&#x20;の置き換え（Q30）

現在の関数を以下で置き換えてください。

```
//
// Stop Z80 execution safely.
//
// Called by Core1 only.
// Z80 clock is running on entry.
//
// Return:
//   true  : Safe stop completed.
//   false : Safe stop could not be confirmed.
//

static bool
__time_critical_func(z80_stop_sequence)(
    z80_bus_exit_t reason) {

    z80_set_state(Z80_STATE_STOPPING);

    //
    // Assert RESET before releasing WAIT#.
    //

    gpio_put(PIN_RESET, 0);

    TEST_CLR();

    //
    // Isolate the data bus and stop PIO.
    // Preserve the current WAIT# level.
    //

    z80_pio_stop();

    //
    // Keep CLK running while RESET is asserted.
    //

    busy_wait_us_32(Z80_RESET_HOLD_US);

    //
    // Release WAIT# under SIO control.
    //

    gpio_put(PIN_WAIT, 1);

    //
    // Stop Z80 clock.
    //

    if (!z80_clk_stop()) {

        atomic_store_explicit(
            &z80_error_code,
            Z80_ERR_INTERNAL,
            memory_order_relaxed);

        z80_set_state(Z80_STATE_ERROR);

        return false;
    }

    //
    // Confirm WAIT# is inactive.
    //

    if (!gpio_get(PIN_WAIT)) {

        atomic_store_explicit(
            &z80_error_gpio,
            gpio_get_all(),
            memory_order_relaxed);

        atomic_store_explicit(
            &z80_error_code,
            Z80_ERR_WAIT_NOT_HIGH,
            memory_order_relaxed);

        z80_set_state(Z80_STATE_ERROR);

        return false;
    }

    //
    // Publish final state.
    //

    switch (reason) {

    case Z80_BUS_EXIT_RESET_REQUEST:

        z80_set_state(Z80_STATE_STOPPED);
        break;

    case Z80_BUS_EXIT_INVALID_CYCLE:

        atomic_store_explicit(
            &z80_error_code,
            Z80_ERR_INVALID_CYCLE,
            memory_order_relaxed);

        z80_set_state(Z80_STATE_ERROR);
        break;

    default:

        atomic_store_explicit(
            &z80_error_code,
            Z80_ERR_INTERNAL,
            memory_order_relaxed);

        z80_set_state(Z80_STATE_ERROR);
        break;
    }

    return true;
}
```

### 従来コードとの重要な相違点

| 処理          | 従来       | 改修後      |
| ----------- | -------- | -------- |
| RESETアサート   | 実施       | 実施       |
| PIO停止・バス安全化 | CLK停止後   | RESET直後  |
| RESET保持     | 1000 µs  | 1000 µs  |
| WAIT#解除     | PIO再初期化時 | SIOによる解除 |
| CLK停止       | 実施       | 実施       |
| PIO再初期化     | 実施       | 実施しない    |
| バスIDLE確認    | 実施       | 実施しない    |

特に、従来の以下の判定を削除したことに注意してください。

```
if (z80_get_cycle(pins) != Z80_CYCLE_IDLE) {
    // Error handling
}
```

今回の設計では、STOPPED状態におけるZ80の制御信号の不定化を許容します。したがって、バスIDLEは停止の成立条件ではなく、**再起動の成立条件**とします。

また、停止失敗時にはERROR状態を明示的に公開するようにしました。Core0がタイムアウトまで待つ必要がなくなります。

## 6.&#x20;**`z80_start_sequence()`**&#x20;の置き換え（Q32）

```
//
// Start Z80 clock and prepare for execution.
//
// Called by Core1 only.
//
// Preconditions:
//   RESET asserted.
//   CLK stopped.
//   PIO programs loaded.
//   All Z80-related SMs stopped.
//   DATA bus is SIO input.
//   WAIT# is SIO output High.
//
// RESET remains asserted on return.
//

static bool
__time_critical_func(z80_start_sequence)(void) {

    z80_set_state(Z80_STATE_STARTING);

    atomic_store_explicit(
        &z80_error_code,
        Z80_ERR_NONE,
        memory_order_relaxed);

    atomic_store_explicit(
        &z80_error_gpio,
        0u,
        memory_order_relaxed);

    gpio_put(PIN_RESET, 0);

    TEST_CLR();

    //
    // Start CLK while PIO remains stopped.
    //

    uint32_t freq =
        z80_clk_start(Z80_INITIAL_CLK_HZ);

    if (freq == 0u) {

        atomic_store_explicit(
            &z80_error_code,
            Z80_ERR_CLOCK_START,
            memory_order_relaxed);

        return false;
    }

    //
    // Recover Z80 internal state by RESET
    // with CLK running.
    //

    busy_wait_us_32(Z80_RESET_HOLD_US);

    //
    // Confirm inactive bus control signals
    // BEFORE enabling PIO.
    //

    uint32_t pins = gpio_get_all();

    if (z80_get_cycle(pins) != Z80_CYCLE_IDLE) {

        atomic_store_explicit(
            &z80_error_gpio,
            pins,
            memory_order_relaxed);

        atomic_store_explicit(
            &z80_error_code,
            Z80_ERR_BUS_NOT_IDLE,
            memory_order_relaxed);

        return false;
    }

    //
    // Reinitialize and start PIO.
    //

    z80_pio_reset();

    //
    // Ensure initial data output is NOP.
    //

    z80_data_out(0x00u);

    busy_wait_us_32(10u);

    //
    // Confirm WAIT# is inactive.
    //

    if (!gpio_get(PIN_WAIT)) {

        atomic_store_explicit(
            &z80_error_gpio,
            gpio_get_all(),
            memory_order_relaxed);

        atomic_store_explicit(
            &z80_error_code,
            Z80_ERR_WAIT_NOT_HIGH,
            memory_order_relaxed);

        return false;
    }

    //
    // Confirm bus remains idle after PIO startup.
    //

    pins = gpio_get_all();

    if (z80_get_cycle(pins) != Z80_CYCLE_IDLE) {

        atomic_store_explicit(
            &z80_error_gpio,
            pins,
            memory_order_relaxed);

        atomic_store_explicit(
            &z80_error_code,
            Z80_ERR_BUS_NOT_IDLE,
            memory_order_relaxed);

        return false;
    }

    return true;
}
```

PIO起動前後の2か所でバスIDLEを確認しています。

今回の改修のポイントを模式的に示すと、以下のようになります。



![再起動時の期待波形。IORQ#の正常化過程は模式的な表現です。](img/058-expected-waveform-of-restarting.svg)



**Z80の制御信号が正常化するまで、PIOは動作させない**ことが今回の変更の要点です。

## 7.&#x20;**`z80_core1_entry()`**&#x20;の部分修正

起動異常時の処理も変更する必要があります。

従来は起動失敗時にCLK停止を試み、そのまま無限ループに入っていました。今回はPIO起動後に異常が検出される場合もあるため、PIOとGPIOを安全化します。

`if (!z80_start_sequence())` のブロックを以下で置き換えてください。

```
if (!z80_start_sequence()) {

    //
    // Startup failed.
    // Establish safe hardware state.
    //

    gpio_put(PIN_RESET, 0);

    z80_set_state(Z80_STATE_STOPPING);

    z80_pio_stop();

    if (z80_clk_get_freq() != 0u) {

        busy_wait_us_32(Z80_RESET_HOLD_US);

        gpio_put(PIN_WAIT, 1);

        (void)z80_clk_stop();

    } else {

        gpio_put(PIN_WAIT, 1);
    }

    //
    // Preserve startup error information.
    //

    z80_set_state(Z80_STATE_ERROR);

    //
    // Automatic recovery is not supported yet.
    //

    while (true) {
        tight_loop_contents();
    }
}
```

その他の `z80_core1_entry()` の処理は変更しません。

起動失敗時のエラーコードは `z80_start_sequence()` で設定されたものを保持します。異常時のCLK停止結果についての詳細な診断は、後続の異常系試験で扱います。

## 8.&#x20;**`test_check_stopped()`**&#x20;の置き換え（Q35）

従来の検査関数はGPIOの論理レベルを中心に確認していました。今回はGPIO機能・方向・PIOの動作状態まで検査します。

```
//
// Check safe stopped state.
//
// Called by Core0 only.
// Core1 must remain stopped during this check.
//

static bool test_check_stopped(void) {

    if (z80_get_state() != Z80_STATE_STOPPED) {
        printf("STOPPED check: state error\n");
        return false;
    }

    if (gpio_get(PIN_RESET)) {
        printf("STOPPED check: RESET# error\n");
        return false;
    }

    if (gpio_get(Z80_CLK_PIN) ||
        z80_clk_get_freq() != 0u) {

        printf("STOPPED check: CLK error\n");
        return false;
    }

    //
    // WAIT# must be SIO output High.
    //

    if (!gpio_get(PIN_WAIT) ||
        gpio_get_function(PIN_WAIT) != GPIO_FUNC_SIO ||
        !gpio_get_dir(PIN_WAIT)) {

        printf("STOPPED check: WAIT# error\n");
        return false;
    }

    //
    // DATA bus must be SIO input.
    //

    for (uint pin = PIN_D0; pin < PIN_D0 + 8u; pin++) {

        if (gpio_get_function(pin) != GPIO_FUNC_SIO ||
            gpio_get_dir(pin)) {

            printf("STOPPED check: D%u error\n",
                   pin - PIN_D0);

            return false;
        }
    }

    //
    // All Z80-related SMs must be disabled.
    //

    if (pio0->ctrl & PIO0_SM_MASK) {
        printf("STOPPED check: PIO0 error\n");
        return false;
    }

    if (pio1->ctrl & PIO1_SM_MASK) {
        printf("STOPPED check: PIO1 error\n");
        return false;
    }

    //
    // Confirm normal stop.
    //

    if (atomic_load_explicit(
            &z80_error_code,
            memory_order_relaxed) != Z80_ERR_NONE) {

        printf("STOPPED check: error code\n");
        return false;
    }

    return true;
}
```

ここでも `z80_get_cycle()` によるIDLE判定を削除しています。

この検査は、既存のGPIO override設定が通常状態であることを前提としています。Z80側のデータバスがAll Highになっても、それだけでFAILにはなりません。

## 9. 長時間STOPPED試験コード（Q36）

### 9-1. マクロの追加

Test 8-3の設定部分に追加します。

```
#define TEST_8_3_STOP_HOLD_MS 10000u
```

### 9-2. Test 8-3用&#x20;**`main()`**&#x20;の部分修正

初回停止後のメモリ検証が完了し、再起動要求を発行する前に、従来の波形観測用 `sleep_ms(500)` があると思います。

その待機処理を以下に置き換えます。

```
//
// Test 8-3-3a:
// Long-duration STOPPED state.
//

printf("Long STOPPED test: start\n");

printf("Hold time: %u ms\n",
       (unsigned)TEST_8_3_STOP_HOLD_MS);

printf("GPIO before hold: %08" PRIX32 "\n",
       (uint32_t)gpio_get_all());

sleep_ms(TEST_8_3_STOP_HOLD_MS);

printf("GPIO after hold : %08" PRIX32 "\n",
       (uint32_t)gpio_get_all());

if (!test_check_stopped()) {

    printf("Long STOPPED test: FAIL\n");
    goto fail;
}

printf("WAIT#     : %u\n",
       (unsigned)gpio_get(PIN_WAIT));

printf("IORQ#     : %u\n",
       (unsigned)gpio_get(PIN_IORQ));

printf("RD#       : %u\n",
       (unsigned)gpio_get(PIN_RD));

printf("WR#       : %u\n",
       (unsigned)gpio_get(PIN_WR));

printf("PIO0 CTRL : %08" PRIX32 "\n",
       (uint32_t)pio0->ctrl);

printf("PIO1 CTRL : %08" PRIX32 "\n",
       (uint32_t)pio1->ctrl);

printf("Long STOPPED test: PASS\n");
```

再起動要求以降の処理は従来どおりです。

## 10. 実機試験手順

今回は一気に10秒試験を行うのではなく、段階的に確認することを推奨します。

| 試験   | MODE | 停止保持時間   | 目的            |
| ---- | ---- | -------- | ------------- |
| 第1試験 | 1    | 500 ms   | 改修による退行がないこと  |
| 第2試験 | 1    | 10000 ms | 長時間停止・再起動     |
| 第3試験 | 1    | 60000 ms | さらに長時間の停止・再起動 |

まずは以下の設定でビルドしてください。

```
#define Z80_TEST_8_3_MODE      1
#define TEST_8_3_STOP_HOLD_MS   500u
```

第1試験に合格してから10000uに変更します。

### ロジアナの設定

現在のチャンネル割り当てをそのまま利用します。

| CH   | 信号     |
| ---- | ------ |
| 0    | CLK    |
| 1    | IORQ#  |
| 2    | MREQ#  |
| 3    | RD#    |
| 4    | WR#    |
| 5    | WAIT#  |
| 6    | RESET# |
| 8～15 | D0～D7  |

今回の観測では、Z80側の信号が変化すること自体は異常と判定しません。

WAIT#がHighを維持するかどうかに注目してください。

**改修前（観測済み）**

![](img/060-before-waveform-iorq-wait.svg)

**改修後（期待波形）**

![STOPPED状態における改修前後の比較。時間軸は模式的な表現です。](img/061-after-waveform-iorq-wait.svg)

## 11. 期待するログ

10秒試験で、例えば以下の結果が得られれば成功です。

```
Test 8-3 mode: 1
...
Access hook: reached
Stop #1 elapsed: xxxx us
Stopped state: OK
MEM[4000]: 55
MEM[4002]: FF
READ abort: PASS

Long STOPPED test: start
Hold time: 10000 ms
GPIO before hold: xxxxxxxx
GPIO after hold : xxxxxxxx
WAIT#     : 1
IORQ#     : 0
RD#       : x
WR#       : x
PIO0 CTRL : 00000000
PIO1 CTRL : 00000000
Long STOPPED test: PASS

Restart elapsed: xxxx us
Stop #2 elapsed: xxxx us
MEM[4000]: 55
MEM[4001]: 00
MEM[4002]: 55
READ recovery: PASS
Test 8-3: PASS
```

IORQ#、RD#、WR#の値は不問です。また、PIO CTRLについては対象SMの有効ビットが0であれば合格です。

停止直後と10秒後のソフトウェア検査に加え、途中でWAIT#がLowになっていないことをロジアナで確認します。

## 12. 今回の変更範囲の最終確認

- `z80_pio_stop()` の追加
- `z80_pio_reset()` の事前条件変更
- `z80_pio_init()` から `z80_pio_reset()` 呼び出しを削除
- `z80_stop_sequence()` の置き換え
- `z80_start_sequence()` の置き換え
- `z80_core1_entry()` の起動異常処理変更
- `test_check_stopped()` の置き換え
- 長時間停止試験コードの追加

前回添付いただいたソースをベースにした変更案です。フォールスルー修正済みのメモリWRITE処理には手を加えません。統合ビルドおよび実機動作は未確認です。

まずは **MODE=1、停止保持時間500 ms** での回帰試験から始めましょう。ここでPASSを得てから、今回の本命である10秒間のSTOPPED試験へ進みます。

---------------------------

> 500ms
------ rp2350 start ------
Test 8-3 mode: 1
PIO0 set_pindirs : 0
PIO0 data_out    : 31
PIO1 cycle_detect: 28
PIO1 waitgen     : 22
PIO initialized
Access hook: reached
Stop #1 elapsed: 1006 us
Stopped state: OK
MEM[4000]: 55
MEM[4002]: FF
READ abort: PASS
Long STOPPED test: start
Hold time: 500 ms
GPIO before hold: 0F554000
GPIO after hold : 0F554000
WAIT#     : 1
IORQ#     : 1
RD#       : 1
WR#       : 1
PIO0 CTRL : 00000000
PIO1 CTRL : 00000000
Long STOPPED test: PASS
Restart elapsed: 1046 us
Stop #2 elapsed: 1006 us
MEM[4000]: 55
MEM[4001]: 00
MEM[4002]: 55
READ recovery: PASS
Test 8-3: PASS

![500ms-waveform](img/062-500ms-restart-waveform.png)

イイ感じです。**第1試験（500 ms）はPASSと判定してよいと思います。**

ログ、ロジアナ波形ともに、今回の改修の意図に合致しています。

##  ログの評価

| 確認項目         | 実測結果                | 判定   |
| ------------ | ------------------- | ---- |
| メモリREAD中断    | READ abort: PASS    | PASS |
| 初回停止時間       | 1006 µs             | PASS |
| STOPPED状態の維持 | 500 ms              | PASS |
| WAIT#        | High                | PASS |
| PIO0 CTRL    | 00000000            | PASS |
| PIO1 CTRL    | 00000000            | PASS |
| 再起動時間        | 1046 µs             | PASS |
| 2回目の停止時間     | 1006 µs             | PASS |
| メモリREAD復旧    | READ recovery: PASS | PASS |

処理時間についても、改修前との比較が興味深いです。

| 処理      | 改修前     | 改修後     | 差分     |
| ------- | ------- | ------- | ------ |
| Stop #1 | 1016 µs | 1006 µs | −10 µs |
| Restart | 1036 µs | 1046 µs | ＋10 µs |
| Stop #2 | 1016 µs | 1006 µs | −10 µs |

PIO再初期化処理を停止側から起動側へ移動したことと整合する結果です。

## 2. ロジアナ波形の評価

実は今回の波形には、500 msの回帰試験以上の成果が現れています。

特に注目したいのは、2回目の停止以降の波形です。

- CH2（MREQ#）：約3.3秒付近でLowに変化。
- CH1（IORQ#）：約3.5秒付近でLowに変化。
- CH4（WR#）：IORQ#に続いてLowに変化。
- CH5（WAIT#）：**Highを維持。**
- CH6（RESET#）：Lowを維持。
- データバス：その後、複数の信号がHighへ変化。

今回もNMOS版Z80のクロック停止後の状態変化と考えられる現象が発生しています。

しかし、前回と異なり、IORQ#がLowになってもWAIT#はLowになっていません。

| 信号・状態          | 改修前      | 改修後     |
| -------------- | -------- | ------- |
| CLK停止後のIORQ#   | Lowに変化   | Lowに変化  |
| WAIT#          | Lowに変化   | Highを維持 |
| PIO SM         | 動作中      | 停止      |
| RP2350側データバス方向 | PIOによる制御 | SIO入力固定 |

**今回の設計変更が狙いどおり機能していることを示す、非常に良い波形です。**

ただし、データバスの電気的なHi-Zそのものはロジアナだけでは証明できません。今回はソフトウェアによるGPIO方向・機能の検査結果を併せて評価しています。

## 3. 次の試験：10秒間STOPPED

コードの追加修正は不要です。以下の定数だけ変更してください。

```
#define TEST_8_3_STOP_HOLD_MS 10000u
```

ロジアナは現在の20秒、20 MHzの設定でよいと思います。

今回の本命となる確認項目は以下です。

- STOPPED中にIORQ#などが不定化してもWAIT#はHighを維持する。
- 10秒経過後も `test_check_stopped()` が成功する。
- CLK再開後、RESET保持期間中にZ80の制御信号が正常化する。
- PIO再初期化後、メモリアクセスが正常に復旧する。
- 2回目の停止も正常に完了する。

今回の500 ms試験では、制御信号が不定化した後の再起動までは確認できていません。

**10秒試験では、そこまで含めて確認しましょう。**

----------------------------------------

> ------ rp2350 start ------
Test 8-3 mode: 1
PIO0 set_pindirs : 0
PIO0 data_out    : 31
PIO1 cycle_detect: 28
PIO1 waitgen     : 22
PIO initialized
Access hook: reached
Stop #1 elapsed: 1006 us
Stopped state: OK
MEM[4000]: 55
MEM[4002]: FF
READ abort: PASS
Long STOPPED test: start
Hold time: 10000 ms
GPIO before hold: 0F554000
GPIO after hold : 0EFF4000
WAIT#     : 1
IORQ#     : 0
RD#       : 1
WR#       : 1
PIO0 CTRL : 00000000
PIO1 CTRL : 00000000
Long STOPPED test: PASS
Restart elapsed: 1047 us
Stop #2 elapsed: 1006 us
MEM[4000]: 55
MEM[4001]: 00
MEM[4002]: 55
READ recovery: PASS
Test 8-3: PASS
>
>
> 10秒頑張りました。いい感じだと思います。

![10秒の波形](img/063-10sec-restart-waveform.png)

イイ結果です。**Test 8-3-3aの10秒間STOPPED試験はPASSと判定します。**

今回の試験では、500 ms試験で未確認だった「Z80の制御信号が不定化した後の再起動」まで確認できました。

##  ログの評価

特に重要なのは以下の部分です。

```
GPIO before hold: 0F554000
GPIO after hold : 0EFF4000
WAIT#     : 1
IORQ#     : 0
RD#       : 1
WR#       : 1
PIO0 CTRL : 00000000
PIO1 CTRL : 00000000
Long STOPPED test: PASS
```

停止前後のGPIOの変化を整理すると、以下のようになります。

| 信号     | 停止直後 | 10秒経過後 |
| ------ | ---- | ------ |
| RESET# | Low  | Low    |
| CLK    | Low  | Low    |
| IORQ#  | High | Low    |
| RD#    | High | High   |
| WR#    | High | High   |
| WAIT#  | High | High   |
| データバス  | 0x55 | 0xFF   |

IORQ#がLowに変化したにもかかわらず、WAIT#はHighを維持しています。

今回のPIO停止・GPIO安全化処理が狙いどおり機能しています。

## 2. ロジアナ波形の評価

20秒間の波形には、興味深い再現性が見られます。

![実測波形を簡略化した模式図。短時間のCLK発振・RESET解除期間は強調して表示しています。](img/064-10sec-depicted-waveform.svg)

初回停止後と2回目の停止後で、ほぼ同様の信号変化が観測されています。

- 停止後、約1.3～1.6秒でMREQ#、IORQ#、WR#が順次Lowに変化する。
- その後、データバスがAll Highになる。
- いずれの場合もWAIT#はHighを維持する。
- 長時間停止後も再起動に成功する。

NMOS版Z80（NEC µPD780C-1）の内部状態保持に起因するという仮説と整合する結果です。ただし、素子内部の具体的な変化のメカニズムまでは確定していません。

## 3. 停止・再起動時間の評価

| 処理      | 500 ms試験 | 10秒試験   |
| ------- | -------- | ------- |
| Stop #1 | 1006 µs  | 1006 µs |
| Restart | 1046 µs  | 1047 µs |
| Stop #2 | 1006 µs  | 1006 µs |

非常に安定しています。

10秒間のCLK停止によってZ80の制御信号が不定化しても、再起動処理時間はほとんど変化していません。

1000 µsのRESET保持期間内に、再起動に必要な制御信号の正常化が完了していることが確認できました。

## 4. 今回確定した設計の有効性

| 設計項目                   | 実機検証結果       |
| ---------------------- | ------------ |
| Q30：RESET・WAIT・CLK停止順序 | 通常停止で確認済み    |
| Q32：CLK起動後のPIO初期化      | 長時間停止後の再起動成功 |
| Q34：電源投入時と再起動時の共通化     | 正常動作確認済み     |
| Q35：STOPPED状態の安全性検査    | PASS         |
| Q36：長時間停止試験            | 10秒間PASS     |

なお、Q30についてはWAIT#がLowの状態からの停止試験が残っています。これは予定どおりTest 8-4、8-5で検証します。

## 5. 次の試験：60秒間STOPPED

予定どおり、最後に60秒間の試験を実施しましょう。

```
#define TEST_8_3_STOP_HOLD_MS 60000u
```

今回は既にIORQ#の不定化とWAIT#のHigh維持を波形で確認できていますので、60秒試験についてはログによる確認だけでも十分と考えます。

60秒試験に合格したら、Test 8-3-3aを完了とし、コミットしましょう。

今回の追加試験は、NMOS版Z80固有と考えられる現象の発見から、PIOとGPIOの管理方法の見直し、実機による復旧確認まで、一連の開発経緯として記録しておく価値があると思います。

--------------------------------

> イイ感じです。
これをもってTest8-3-3完了といたします。
------ rp2350 start ------
Test 8-3 mode: 1
PIO0 set_pindirs : 0
PIO0 data_out    : 31
PIO1 cycle_detect: 28
PIO1 waitgen     : 22
PIO initialized
Access hook: reached
Stop #1 elapsed: 1005 us
Stopped state: OK
MEM[4000]: 55
MEM[4002]: FF
READ abort: PASS
Long STOPPED test: start
Hold time: 60000 ms
GPIO before hold: 0F554000
GPIO after hold : 0EFF4000
WAIT#     : 1
IORQ#     : 0
RD#       : 1
WR#       : 1
PIO0 CTRL : 00000000
PIO1 CTRL : 00000000
Long STOPPED test: PASS
Restart elapsed: 1046 us
Stop #2 elapsed: 1005 us
MEM[4000]: 55
MEM[4001]: 00
MEM[4002]: 55
READ recovery: PASS
Test 8-3: PASS

> 以前から、Z80-RP2350PIOの起動シーケンスは怪しいと思っていましたが、今回の活動を経て自信をもって実装できるようになりました。しかも、これまでトライしたこともないZ80停止と再起動まで実装ができています。ありがたいことです。このままTest8-4,8-5を完了させ、今回の同人誌ネタの重要ネタとして活用します。

こちらこそ、非常に興味深い開発にお付き合いさせていただいています。

今回の成果は、単にZ80の停止・再起動ができるようになったことだけではなく、**起動・停止シーケンスの各処理について、その順序でなければならない理由を実機検証によって明確にできたこと**にあると思います。

特に、同人誌では以下の開発経緯が重要な題材になりそうです。

- 当初のZ80・PIO起動シーケンスに対する懸念。
- Core0からの要求によるCore1の安全な停止・再起動機構の実装。
- メモリアクセス途中でのRESETと、メモリ内容の保持。
- NMOS版Z80のCLK停止後に発生する制御信号の不定化の発見。
- IORQ#とWAIT#の因果関係のロジアナによる確認。
- STOPPED状態の成立条件の再定義。
- PIOとSIOの制御切り替えによるバスの安全化。
- 電源投入時と再起動時の起動シーケンスの共通化。
- 長時間停止後の正常な再起動の実証。

最初から完成形の設計を説明するだけでなく、実機で発見した問題がどのように設計改善につながったかを記述できるのが、今回の開発記録の良いところです。

## 今後の開発ステップ

| 試験          | 内容                    | 状況        |
| ----------- | --------------------- | --------- |
| Test 8-1    | RESET要求による停止          | 完了        |
| Test 8-2    | 停止・再起動                | 完了        |
| Test 8-3    | メモリアクセス中のRESET        | 検証中       |
| Test 8-3-3a | 長時間STOPPED状態の安全性      | 10秒試験PASS |
| Test 8-4    | WAIT中のI/O WRITEの中断・復旧 | 未実施       |
| Test 8-5    | WAIT中のI/O READの中断・復旧  | 未実施       |

Test 8-4、8-5は、今後のCDC・仮想フロッピー統合に向けても重要です。特にフロッピーアクセスでは、WAIT#を長時間アサートすることが通常動作になります。

その途中でもCore0からのRESET要求を受理し、安全に停止・再起動できることを確認しておけば、上位機能を実装する際の土台になります。

まずは60秒間STOPPED試験とTest 8-3の残りを完了させ、その後Test 8-4、8-5へ進みましょう。

今回も、設計・実装・実機検証の順序を守り、着実に進めていきましょう。

