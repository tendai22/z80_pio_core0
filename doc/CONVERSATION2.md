# CP/Mシステムの検討

 CP/Mシステム設計仕様書

z80_pio_core0システム上で CP/M システムを動かす。
* Z80コード(CBIOS)は、[z80pack](https://github.com/udo-munk/z80pack)のものをそのまま使用することを目指す。
* CBIOSコードは、https://github.com/udo-munk/z80pack/blob/master/cpmsim/srccpm2/bios.asm である。この定義通り、いわゆる 64k CP/M とする。
* このコードは、以下の I/Oポートを使用している。

```asm
;
;	I/O ports
;
CONSTA	EQU	0		;console status port
CONDAT	EQU	1		;console data port
PRTSTA	EQU	2		;printer status port
PRTDAT	EQU	3		;printer data port
AUXDAT	EQU	5		;auxiliary data port
FDCD	EQU	10		;fdc-port: # of drive
FDCT	EQU	11		;fdc-port: # of track
FDCS	EQU	12		;fdc-port: # of sector
FDCOP	EQU	13		;fdc-port: command
FDCST	EQU	14		;fdc-port: status
DMAL	EQU	15		;dma-port: dma address low
DMAH	EQU	16		;dma-port: dma address high
```

FDCOP, FDCST以外のポートは自明だろう。R/Wすると即座に結果を返す。
FDCPO, FDCSTは、以下の用法である。

```
;
;	enter here from read and write to perform the actual i/o
;	operation.  return a 00h in register a if the operation completes
;	properly, and 01h if an error occurs during the read or write
;
WAITIO: OUT	(FDCOP),A	;start i/o operation
&#x9;    IN	A,(FDCST)	;status of i/o operation -> A
&#x9;    RET
```

OUT (FDCOP), Aは、WAITを掛けてZ80を待たせて、セクタリードライト処理を行うとする。

仮想ドライブは2台、フロッピー仕様は、`https://www.icl1900.co.uk/unix4fun/z80pack/` の以下の記載に従い、以下のパラメータを採用する。

```
To exchange files between the UNIX host and the CP/M disk images download and install cpmtools. The emulator uses 8" SD disk drives as the first 4 drives, which also is the default used in cpmtools version 2.17 at the time of this writing. In case it changes sometime, the disk definition is:
&#x9;diskdef ibm-3740
&#x9;  seclen 128
&#x9;  tracks 77
&#x9;  sectrk 26
&#x9;  blocksize 1024
&#x9;  maxdir 64
&#x9;  skew 6
&#x9;  boottrk 2
&#x9;  os p2dos
&#x9;end
Please note that the data tracks have a skew of 6, but the system tracks have a skew of 1, because I never implemented skews in the UNIX putsys programs. Using the correct skew made sense with Shugart floppy disk drives from 1976. Nowadays with SSD's used in personal computers transferring 500 MB/s and more the skew is only used for compatibility reasons.
```

ディスクイメージは、
* https://github.com/udo-munk/z80pack/blob/master/cpmsim/disks/library/cpm22-1.dsk
* https://github.com/udo-munk/z80pack/blob/master/cpmsim/disks/library/cpm22-2.dsk
を使用する。これらイメージを仮想フロッピー領域に書き込み使用する。

# 本プロジェクトの進め方

あなたは実装者です。意見、提案だけでなく、実際のコードを提示してください。
あなたの判断はすべて根拠を添えて説明してください。事実・原典のない推論はその旨を明示し、事実と分けて報告してください。

おおよそ、以下のステップを経て進めます。

* 上記2イメージを RP2350B 基板の内蔵フラッシュに焼き込み、qmi_floppy/qmi_flash 機能を使いセクタリードライトできるようにします。
* フロッピー仕様は上記の diskdef ibm-3740 を使用してください。
* 焼き込むイメージは、上記の cpm22-1.dsk, cpm22-2.dsk です。
* TinyUSB CDC スタックを使用して、コンソールI/Oを実現してください。

これはたたき台なので、あなたがより適切と思うステップがあれば提案してください。私が判断して最終的なステップを決めて、順に進めてゆきます。

着手に先立ち、上記で示した資料を読み込んで、以下を報告してください。

* I/Oレジスタの仕様、すべて1バイトです。各サービスごとに、INの場合は、読み出した場合のハードウェアの挙動と、返し値を説明してください。OUTの場合は、書き込んだ場合のハードウェアの挙動を説明してください。
* 上記I/Oレジスタを Core1 で実現します。その場合の処理の概要。
* CP/Mメモリマップ、64K CP/Mなので、BIOS/BDOS/CCPの配置はこの値で決まるはずです。
* BIOS内部のメモリマップ、bios.asm で決定していますが、Core1内部処理的に必要なものがあれば、それを報告してください。

この報告に従い、まず z80_pio_core0 側で Core1 無限ループ処理を作成し、デバッグします。よって、上記報告の後、Core1側ループ処理のコードを提示いただきます。

Core0で動作する、qmi_floppy/qmi_flashのメモリインタフェース仕様と、TinyUSB CDCのメモリインタフェース仕様は、別ファイルをアップロードしますので、それを使用してください。

=========================================

# **CP/Mシステム設計仕様書 — 基本設計・原典調査**

対象システム：`z80_pio_core0` / RP2350B / Z80 / CP/M 2.2

今回は実装に先立つ設計レビューとして、z80packのCBIOSと既存の `qmi_floppy`、TinyUSB CDCの共有メモリインタフェースとの接続仕様を整理します。

設計上の基本方針は、**z80packのCBIOSを変更するのではなく、RP2350側でz80pack相当のI/Oハードウェアを実現する**こととします。これにより、既存のCP/Mディスクイメージとの互換性を最大限維持します。

また、今後の実装では、原典で規定されている仕様、既存プロジェクトで確定済みの仕様、今回新たに提案する仕様を区別します。

## **1. システム構成**

![システム図](img/040-cpm-iosystem-block-chart.svg)

| 構成要素      | 担当処理                              |
| --------- | --------------------------------- |
| Z80       | CCP、BDOS、CBIOS、アプリケーションの実行        |
| PIO       | Z80バスサイクルの検出、データ転送、WAIT制御         |
| Core1     | メモリアクセス、I/Oポートのエミュレーション           |
| Core0     | TinyUSB CDC、仮想フロッピー、QMI Flash、モニタ |
| 共有SRAM    | Z80主記憶、Core間通信インタフェース             |
| QMI Flash | CP/Mディスクイメージ2台分の不揮発性記憶            |

Core1はTinyUSBやQMI Flashを直接操作せず、既に設計・検証を進めてきた共有メモリインタフェースを使用します。

今回のI/Oポートエミュレーション層は、Z80から見ると周辺ハードウェア、Core0から見ると従来の共有メモリインタフェースの要求発行主体になります。

## **2. 原典調査で判明した重要事項**

`bios.asm` に加え、起動処理を明確にするため、同じディレクトリにある `boot.asm` も調査対象に加えました。

| 調査資料                                                                                                                   | 調査対象              |
| ---------------------------------------------------------------------------------------------------------------------- | ----------------- |
| [bios.asm](https://github.com/udo-munk/z80pack/blob/master/cpmsim/srccpm2/bios.asm?utm_source=chatgpt.com)             | BIOS、I/Oポート、メモリ配置 |
| [boot.asm](https://github.com/udo-munk/z80pack/blob/master/cpmsim/srccpm2/boot.asm?utm_source=chatgpt.com)             | コールドブート           |
| [z80pack公式資料](https://www.icl1900.co.uk/unix4fun/z80pack/?utm_source=chatgpt.com)                                      | ディスク仕様            |
| [cpm22-1.dsk](https://github.com/udo-munk/z80pack/blob/master/cpmsim/disks/library/cpm22-1.dsk?utm_source=chatgpt.com) | ドライブA             |
| [cpm22-2.dsk](https://github.com/udo-munk/z80pack/blob/master/cpmsim/disks/library/cpm22-2.dsk?utm_source=chatgpt.com) | ドライブB             |
| 添付 qmi_floppy 確定設計仕様書                                                                                                  | Core間フロッピー制御      |
| 添付 cdc_test 設計記録                                                                                                       | Core間コンソール制御      |

特に重要な設計上の論点が5点あります。

- z80packのFDCコマンドはREAD=0、WRITE=1ですが、既存の共有メモリインタフェースではREAD=1、WRITE=2です。Core1で変換が必要です。
- 既存の共有メモリ制御レジスタが置かれている `0xE000` 台は、64K CP/MのTPA（ユーザープログラム領域）と重複します。
- セクタのスキュー変換はCBIOSが実施するため、Core1/Core0では再変換してはいけません。
- コンソールデータポートは、CBIOSが入力待ち・出力待ちを行わないため、必要に応じてFDCと同様にWAITを掛ける必要があります。
- CBIOSはフロッピー4台とハードディスク2台を認識する構造です。今回は2台のみを実装するため、未実装ドライブの扱いを決める必要があります。

以上は、`bios.asm` と添付仕様書の比較から得られた結果です。

[image](https://www.google.com/s2/favicons?domain=https://raw.githubusercontent.com\&sz=32)

GitHub+1

261123_qmi_floppy_memory_interface_final_design(1).md



なかでも、共有メモリ制御レジスタとTPAの重複は、今回の統合に先立って解決すべき問題です。

## **3. I/Oレジスタ仕様**

### **3.1 I/Oポート一覧**

すべて8ビットレジスタとします。ポート番号は、原典の定義が10進数であることに注意してください。

以下の表では、CBIOSで使用されていない方向のアクセスについても、今回の実装案として挙動を定義します。

| 名称     | DEC | HEX | IN        | OUT          |
| ------ | --- | --- | --------- | ------------ |
| CONSTA | 0   | 00h | 受信状態      | 無視           |
| CONDAT | 1   | 01h | 1文字受信     | 1文字送信        |
| PRTSTA | 2   | 02h | プリンタ状態    | 無視           |
| PRTDAT | 3   | 03h | FFh（未定義）  | プリンタ出力       |
| AUXDAT | 5   | 05h | 補助入力      | 補助出力         |
| FDCD   | 10  | 0Ah | ドライブ番号    | ドライブ選択       |
| FDCT   | 11  | 0Bh | トラック番号    | トラック設定       |
| FDCS   | 12  | 0Ch | セクタ番号     | セクタ設定        |
| FDCOP  | 13  | 0Dh | FFh（未定義）  | READ/WRITE実行 |
| FDCST  | 14  | 0Eh | 処理結果      | 無視           |
| DMAL   | 15  | 0Fh | DMAアドレス下位 | DMAアドレス下位設定  |
| DMAH   | 16  | 10h | DMAアドレス上位 | DMAアドレス上位設定  |

FDCD、FDCT、FDCS、DMAL、DMAHの読み戻しはCBIOSが要求している機能ではありませんが、デバッグに有用なので実装することを提案します。

### **3.2 I/Oアドレスのデコード**

**下位8ビットのみをI/Oポート番号として使用します。**

Z80の `IN A,(n)` および `OUT (n),A` 命令では、アドレスバスの上位8ビットにも値が出力されます。そのため、16ビットアドレス全体を比較すると正常にポートを認識できない場合があります。

```
uint8_t port = (uint8_t)(address & 0xffu);
```

メモリアクセスの場合は、従来どおり16ビットすべてを使用します。

### **3.3 CONSTA — コンソール入力状態**

ポート：`0x00`

**IN**

| 返し値    | 意味     |
| ------ | ------ |
| `0x00` | 入力文字なし |
| `0xFF` | 入力文字あり |

Core1では、既存の `kbhit()` 相当の処理を実行します。

```
static uint8_t console_status(void)
{
    if (MEM_VOLATILE(GETCH_ACK) != 0)
        return 0x00;

    __dmb();

    return MEM_VOLATILE(GETCH_RXREADY) != 0
           ? 0xff : 0x00;
}
```

受信データを消費しません。WAITによる長時間の待機も行いません。

**OUT**

何もしません。

根拠：CBIOSの `CONST` および既存CDCインタフェースの `kbhit()` 仕様です。

cdc_test_design_note_2026-11-15.md



### **3.4 CONDAT — コンソールデータ**

ポート：`0x01`

**IN**

受信済みの1文字を返します。受信文字がない場合は、WAITを掛けたまま文字が到着するまで待ちます。

既存の `getch()` を使用できます。

**OUT**

書き込まれた1バイトをTinyUSB CDCへ送信します。

前回の送信要求が残っている場合、または送信可能状態でない場合は、WAITを掛けて待ちます。今回の送信要求を共有メモリに発行した時点でI/Oサイクルを終了できます。

これは添付仕様書で確定したパイプライン式 `putch()` の仕様と一致します。

cdc_test_design_note_2026-11-15.md



ここは、ご提示の「FDCOP以外は即座に結果を返す」という方針に対する修正提案です。

CBIOSの `CONIN`、`CONOUT` には、データの準備完了を待つ処理がありません。即座に返す設計では、入力文字がない場合の誤入力や、連続出力時の文字欠落が発生する可能性があります。

### **3.5 PRTSTA / PRTDAT — プリンタ**

ポート：`0x02` / `0x03`

今回は物理プリンタを実装しないため、以下のダミーデバイス方式を提案します。

| 操作         | 挙動         |
| ---------- | ---------- |
| IN PRTSTA  | `0xFF` を返す |
| OUT PRTSTA | 無視         |
| IN PRTDAT  | `0xFF` を返す |
| OUT PRTDAT | データを破棄する   |

プリンタを常時受付可能なダミーデバイスとして実装します。

`PRTSTA=0x00` を返す方式もありますが、プリンタの準備完了を待つアプリケーションが永久待ちになる可能性があります。

これはz80packのプリンタ実装を再現するものではなく、今回の未実装デバイスに対する提案です。

### **3.6 AUXDAT — 補助入出力**

ポート：`0x05`

| 操作  | 挙動         |
| --- | ---------- |
| IN  | `0x1A` を返す |
| OUT | データを破棄する   |

`0x1A` はCP/MでテキストのEOFとして慣用的に使用される文字です。補助入力装置を未接続とする今回のダミー実装案です。

将来、別のUSB CDCチャネルやUARTに接続することも可能です。

### **3.7 FDCD — ドライブ選択**

ポート：`0x0A`

| 値     | 意味     |
| ----- | ------ |
| 0     | ドライブA  |
| 1     | ドライブB  |
| 2～255 | 今回は未実装 |

**OUT**

書き込まれた値をCore1内部のレジスタに保持します。

この時点ではQMI Flashへのアクセスを行いません。不正なドライブ番号もそのまま保持し、FDCOP実行時にエラーとします。

**IN**

保持しているドライブ番号を返します。

### **3.8 FDCT — トラック設定**

ポート：`0x0B`

**OUT**

トラック番号を保持します。有効範囲は0～76です。

**IN**

保持しているトラック番号を返します。

### **3.9 FDCS — セクタ設定**

ポート：`0x0C`

**OUT**

セクタ番号を保持します。有効範囲は1～26です。

**IN**

保持しているセクタ番号を返します。

トラック、セクタの範囲検証はFDCOP実行時に行います。FDCD、FDCT、FDCSの各OUT命令は、単なるレジスタ設定として短時間で終了します。

### **3.10 FDCOP — フロッピー操作実行**

ポート：`0x0D`

今回のシステムで最も重要なI/Oポートです。

**OUT**

| 書き込み値  | z80packの意味 | FLP_COMMANDへの変換 |
| ------ | ---------- | --------------- |
| `0x00` | READ       | `1`             |
| `0x01` | WRITE      | `2`             |
| その他    | 未定義        | エラー処理           |

OUT命令のバスサイクルにWAITを掛け、Core1がCore0へフロッピー要求を発行します。

READの場合は128バイトのデータがZ80メモリ上に格納され、WRITEの場合はQMI Flashへの書き込みが完了するまで待ちます。

Core0とのハンドシェイクが完全に終了した後、WAITを解除します。

**IN**

`0xFF` を返します。CBIOSでは使用されません。

### **3.11 FDCST — フロッピー操作結果**

ポート：`0x0E`

**IN**

| 返し値    | 意味   |
| ------ | ---- |
| `0x00` | 正常終了 |
| `0x01` | 異常終了 |

既存の `FLP_ERROR` は詳細なエラーコードを持っていますが、CBIOSへは0または1に変換して返します。

```
fdc_status = (flp_error == 0) ? 0 : 1;
```

詳細エラーはRP2350側に保持しておき、UART0のデバッグ出力やモニタから確認できるようにします。

FDCSTを読み出しても結果はクリアしません。次回FDCOPの完了時に更新します。

**OUT**

無視します。

### **3.12 DMAL / DMAH — DMAアドレス**

ポート：`0x0F` / `0x10`

128バイトのセクタ転送先または転送元となるZ80メモリアドレスを指定します。

```
uint16_t dma_address =
    ((uint16_t)dma_high << 8) | dma_low;
```

| 操作       | 挙動        |
| -------- | --------- |
| IN DMAL  | 下位8ビットを返す |
| OUT DMAL | 下位8ビットを設定 |
| IN DMAH  | 上位8ビットを返す |
| OUT DMAH | 上位8ビットを設定 |

ここでいうDMAは、CP/Mおよびz80packにおける論理的なデータ転送アドレスです。

RP2350のハードウェアDMAチャネルを使用する必要はありません。既存のCore0側の `mem[]` へのコピー処理で実現できます。

## **4. 仮想フロッピーの仕様**

### **4.1 ディスクジオメトリ**

ご指定のIBM-3740形式を採用します。

| パラメータ          | 値             |
| -------------- | ------------- |
| ドライブ数          | 2             |
| ヘッド数           | 1             |
| トラック数          | 77            |
| セクタ数／トラック      | 26            |
| セクタサイズ         | 128 bytes     |
| アロケーションブロックサイズ | 1024 bytes    |
| ディレクトリエントリ数    | 64            |
| データトラックのスキュー   | 6             |
| システムトラックのスキュー  | 1             |
| システムトラック数      | 2             |
| 総セクタ数／ドライブ     | 2002          |
| イメージサイズ／ドライブ   | 256,256 bytes |
| イメージサイズ（HEX）   | `0x3E900`     |

### **4.2 既存の仮想フロッピー領域との整合性**

既存設計では、各ドライブに256 KiBを割り当てています。この領域をそのまま使用できます。

1ドライブ当たりの容量使用率

# **97.75%**

ディスクイメージ：256,256 B

余り：5,888 B

| 項目           | サイズ       |
| ------------ | --------- |
| 既存の割当容量      | `0x40000` |
| IBM-3740イメージ | `0x3E900` |
| 未使用領域        | `0x01700` |

既存の4 MiB Flash末尾512 KiBを使用する構成を継続する場合、配置は以下になります。

![フロッピーイメージ配置](img/041-qmi-floppy-drive-map.svg)

| ドライブ | イメージ先頭     | イメージ末尾（含む） |
| ---- | ---------- | ---------- |
| A    | `0x380000` | `0x3BE8FF` |
| B    | `0x3C0000` | `0x3FE8FF` |

この配置は既存プロジェクトと同じ4 MiB Flashを前提としたものです。RP2350B基板の実際の搭載Flash容量は、焼き込み工程で改めて確認します。

### **4.3 CHS → LBA変換**

既存のqmi_floppy共有メモリインタフェースの変換式をそのまま使用できます。

```
lba = track * 26u + (sector - 1u);
```

HEADS=1、head=0で固定します。

| Track | Sector | LBA  | イメージ内オフセット |
| ----- | ------ | ---- | ---------- |
| 0     | 1      | 0    | `0x00000`  |
| 0     | 2      | 1    | `0x00080`  |
| 0     | 26     | 25   | `0x00C80`  |
| 1     | 1      | 26   | `0x00D00`  |
| 2     | 1      | 52   | `0x01A00`  |
| 76    | 26     | 2001 | `0x3E880`  |

### **4.4 スキュー変換の責務**

これは重要な点です。

`bios.asm` には `TRANS` というセクタ変換テーブルが存在し、`SECTRAN` がこれを参照します。

[image](https://www.google.com/s2/favicons?domain=https://raw.githubusercontent.com\&sz=32)

GitHub+1

![SECTRAN処理の流れ](img/042-qmi-flash-sectran-process-flow.png)

**BDOS**

論理セクタ番号

**CBIOS：SECTRAN**

TRANSテーブルでスキュー変換

**Core1：FDCS**

変換済みセクタ番号を保持

**Core0：CHS → LBA**

単純なオフセット計算のみ

**qmi_floppy / qmi_flash**

**Core1、Core0、qmi_floppyのいずれにもスキュー変換機能を追加しません。**

また、コールドブート、ウォームブートでは、ブートコードがシステムトラックを直接連続して読み出します。これによってシステムトラックのスキュー1にも対応できます。

## **5. 64K CP/Mのメモリマップ**

### **5.1 CCP、BDOS、BIOSの配置**

**原典から確定できる事項です。**

`bios.asm` の先頭にある定義から計算します。

```
MSIZE   EQU 64
BIAS    EQU (MSIZE-20)*1024
CCP     EQU 3400H+BIAS
BDOS    EQU CCP+806H
BIOS    EQU CCP+1600H
NSECTS  EQU (BIOS-CCP)/128
```

計算結果は以下のとおりです。

| シンボル   | 値        | 意味               |
| ------ | -------- | ---------------- |
| MSIZE  | 64       | メモリ容量（KiB）       |
| BIAS   | `0xB000` | 20K CP/Mからの移動量   |
| CCP    | `0xE400` | CCP先頭            |
| BDOS   | `0xEC06` | BDOSエントリポイント     |
| BIOS   | `0xFA00` | BIOS先頭           |
| NSECTS | 44       | ウォームブート時の読出しセクタ数 |

BDOSの領域先頭は `0xEC00`、呼び出しエントリポイントは `0xEC06` です。この2つは区別します。

![CP/Mシステムメモリマップ](img/043-cpm-memory-map.svg)

領域の高さは説明用であり、実際の容量比ではありません。

| 開始      | 終了      | サイズ      | 用途              |
| ------- | ------- | -------- | --------------- |
| `0000h` | `00FFh` | 256 B    | Page Zero       |
| `0100h` | `E3FFh` | 58,112 B | TPA（CCPを保持する場合） |
| `E400h` | `EBFFh` | 2,048 B  | CCP             |
| `EC00h` | `F9FFh` | 3,584 B  | BDOS            |
| `FA00h` | `FFFFh` | 1,536 B  | CBIOS用領域        |

CP/MのアプリケーションによってはCCP領域も一時的に使用します。ウォームブートでCCPが再ロードされるためです。

### **5.2 Page Zeroのメモリマップ**

| アドレス          | 用途                   |
| ------------- | -------------------- |
| `0000h～0002h` | ウォームブートへのJP命令        |
| `0003h`       | IOBYTE               |
| `0004h`       | 現在のディスク番号等           |
| `0005h～0007h` | BDOSへのJP命令           |
| `0008h～005Bh` | RSTベクタ等を含む低位メモリ領域    |
| `005Ch～006Bh` | 第1デフォルトFCB先頭部分       |
| `006Ch～007Fh` | 第2デフォルトFCB先頭部分等      |
| `0080h～00FFh` | デフォルトDMAバッファ、コマンドテール |
| `0100h～`      | COMプログラムのロード先        |

CBIOSの `GOCPM` が設定するJP命令は次のようになります。

```
0000: C3 03 FA    JP FA03H
0005: C3 06 EC    JP EC06H
```

また、デフォルトDMAアドレスとして `0080h` が設定されます。

## **6. BIOS内部のメモリマップ**

### **6.1 BIOSジャンプテーブル**

CBIOS先頭には17個のJP命令が配置されています。1命令3バイトなので、合計51バイトです。

| アドレス    | エントリ    | 機能        |
| ------- | ------- | --------- |
| `FA00h` | BOOT    | コールドブート   |
| `FA03h` | WBOOT   | ウォームブート   |
| `FA06h` | CONST   | コンソール入力状態 |
| `FA09h` | CONIN   | コンソール入力   |
| `FA0Ch` | CONOUT  | コンソール出力   |
| `FA0Fh` | LIST    | プリンタ出力    |
| `FA12h` | PUNCH   | 補助出力      |
| `FA15h` | READER  | 補助入力      |
| `FA18h` | HOME    | トラック0選択   |
| `FA1Bh` | SELDSK  | ディスク選択    |
| `FA1Eh` | SETTRK  | トラック設定    |
| `FA21h` | SETSEC  | セクタ設定     |
| `FA24h` | SETDMA  | DMAアドレス設定 |
| `FA27h` | READ    | セクタREAD   |
| `FA2Ah` | WRITE   | セクタWRITE  |
| `FA2Dh` | LISTST  | プリンタ状態    |
| `FA30h` | SECTRAN | セクタ番号変換   |

### **6.2 BIOS固定データ領域**

ジャンプテーブルに続いて配置されるデータについて、原典の `DEFW`、`DEFB` のサイズからアドレスを算出しました。

| 開始      | 終了      | シンボル           | サイズ         |
| ------- | ------- | -------------- | ----------- |
| `FA33h` | `FA42h` | DPBASE / DPH A | 16 B        |
| `FA43h` | `FA52h` | DPH B          | 16 B        |
| `FA53h` | `FA62h` | DPH C          | 16 B        |
| `FA63h` | `FA72h` | DPH D          | 16 B        |
| `FA73h` | `FA8Ch` | TRANS          | 26 B        |
| `FA8Dh` | `FA9Bh` | DPBLK          | 15 B        |
| `FA9Ch` | `FAABh` | HDB1           | 16 B        |
| `FAACh` | `FABBh` | HDB2           | 16 B        |
| `FABCh` | `FACAh` | HDBLK          | 15 B        |
| `FACBh` | —       | SIGNON以降       | メッセージ・実行コード |

これらはソース上の配置順序から算出した値です。実際のアセンブラ出力による照合はまだ行っていません。

### **6.3 Disk Parameter Block（DPB）**

フロッピー用のDPBLKは次の内容です。

| パラメータ | 値     | 意味             |
| ----- | ----- | -------------- |
| SPT   | 26    | セクタ数／トラック      |
| BSH   | 3     | ブロックシフト        |
| BLM   | 7     | ブロックマスク        |
| EXM   | 0     | エクステントマスク      |
| DSM   | 242   | 最大ブロック番号       |
| DRM   | 63    | 最大ディレクトリエントリ番号 |
| AL0   | `C0h` | ディレクトリ用ブロック予約  |
| AL1   | `00h` | 同上             |
| CKS   | 16    | チェックベクタサイズ     |
| OFF   | 2     | 予約システムトラック数    |

今回採用するIBM-3740形式と一致しています。

### **6.4 BIOS未初期化データ領域**

CBIOS末尾にはBDOSが使用する作業領域が存在します。

| シンボル        | サイズ       | 用途               |
| ----------- | --------- | ---------------- |
| DIRBF       | 128 B     | ディレクトリバッファ       |
| ALL00       | 31 B      | ドライブAのアロケーションベクタ |
| ALL01       | 31 B      | ドライブBのアロケーションベクタ |
| ALL02       | 31 B      | ドライブCのアロケーションベクタ |
| ALL03       | 31 B      | ドライブDのアロケーションベクタ |
| ALLHD1      | 255 B     | HDD用アロケーションベクタ   |
| ALLHD2      | 255 B     | HDD用アロケーションベクタ   |
| CHK00～CHK03 | 各16 B     | チェックベクタ          |
| **合計**      | **826 B** |                  |

`BEGDAT` から `ENDDAT` までの領域です。

原典の `boot.asm` では、BIOSのロード長を `0x0300`（768バイト）と定義しています。ただし、これは未初期化データを含むBIOS全体の使用メモリサイズではありません。

**BIOSの後半領域をRP2350用の共有レジスタ領域として流用してはいけません。**

BEGDAT、ENDDATの正確なアドレスと64 KiB内への収まりについては、アセンブルリストまたはシンボルテーブルを生成して確認することを開発ステップに含めます。

### **6.5 Core1が参照する必要のあるBIOS内部情報**

結論として、通常動作中のCore1はBIOS内部の構造を意識する必要がありません。

Core1は、I/Oポートから渡されるドライブ番号、トラック番号、セクタ番号、DMAアドレスだけで処理できます。

DPH、DPB、TRANS、DIRBF、ALLxx等を直接参照する設計にはしません。

これによって、将来別のCBIOSに変更した場合にも、I/O仕様が同じであればRP2350側を変更せずに使用できます。

## **7. 共有メモリインタフェースの配置変更**

### **7.1 現行設計の問題点**

既存のCDCおよびqmi_floppy共有メモリインタフェースは、以下のアドレスを使用しています。

| インタフェース | アドレス          | サイズ  |
| ------- | ------------- | ---- |
| CDC     | `E000h～E005h` | 6 B  |
| FLP     | `E010h～E01Ah` | 11 B |

これらは添付仕様書で確定済みの配置です。

cdc_test_design_note_2026-11-15.md

261123_qmi_floppy_memory_interface_final_design(1).md



しかし、今回の64K CP/Mでは `E000h` 台はTPAに含まれます。

例えば、アプリケーションが `E000h` に値を書き込むと、意図せずCDC送信要求を発行してしまう可能性があります。

逆に、Core0が `FLP_RESULT` を更新すると、CP/Mアプリケーションのメモリを破壊する可能性があります。

### **7.2 解決案の比較**

| 案 | 内容                                    | 評価                |
| - | ------------------------------------- | ----------------- |
| A | 共有制御レジスタを `mem[]` の外に独立配置             | 推奨                |
| B | `mem[]` を64 KiBより大きくして、その直後に制御レジスタを配置 | 改修量が少ない           |
| C | BIOSの未使用領域に配置                         | 将来の互換性に問題         |
| D | CP/Mのメモリサイズを縮小                        | 64K CP/Mという条件に反する |

### **7.3 推奨案A：共有制御レジスタの独立**

今回の構成では、Z80が共有制御レジスタを直接読み書きする必要はありません。

Core1がI/Oポートと共有制御レジスタの変換を担当するためです。

**従来構成**

![CP/MのTPAと衝突](img/044-cpm-memmap1.svg)

**変更案**

![制御レジスタを完全分離](img/045-cpm-memmap2.svg)

具体的には、次の構成を提案します。

```
uint8_t mem[65536];
volatile uint8_t io_shared[32];

#define IO_VOLATILE(addr) (io_shared[(addr)])
```

共有制御レジスタの下位オフセットは従来の配置を維持します。

```
// CDC interface
#define PUTCH_TRIGGER  0x00
#define PUTCH_DATA     0x01
#define PUTCH_TXREADY  0x02
#define GETCH_ACK      0x03
#define GETCH_DATA     0x04
#define GETCH_RXREADY  0x05

// Floppy interface
#define FLP_TRIGGER    0x10
#define FLP_COMMAND    0x11
#define FLP_DRIVE_NO   0x12
#define FLP_HEAD_NO    0x13
#define FLP_TRACK_NO   0x14
#define FLP_SECTOR_NO  0x15
#define FLP_BUFFER_L   0x16
#define FLP_BUFFER_H   0x17
#define FLP_ACK        0x18
#define FLP_RESULT     0x19
#define FLP_ERROR      0x1a
```

この変更で、既存のハンドシェイク仕様そのものは変更する必要がありません。

Core0側の変更箇所は、制御レジスタへのアクセスマクロ、初期化処理、DMAバッファの検証処理、HEX/S-recordロード時の制御レジスタ保護処理です。

`E000h` 台へのイメージロードを禁止する必要もなくなります。

## **8. Core1の内部処理**

### **8.1 Core1内部に保持するI/Oレジスタ**

Core1専用の構造体を定義することを提案します。

```
typedef struct {
    uint8_t drive;
    uint8_t track;
    uint8_t sector;
    uint8_t dma_low;
    uint8_t dma_high;
    uint8_t status;
    uint8_t last_error;
} cpm_fdc_t;

static cpm_fdc_t fdc = {
    .drive      = 0,
    .track      = 0,
    .sector     = 1,
    .dma_low    = 0x80,
    .dma_high   = 0,
    .status     = 0,
    .last_error = 0
};
```

これらはCore1だけがアクセスするため、通常は `volatile` やatomic変数にする必要がありません。

Core0モニタから直接参照する機能を追加する場合には、別途同期規約を設けます。

### **8.2 Core1の無限ループ**

基本構造は、4種類のバスサイクルを処理するループになります。

![](img/046-core1-loop-process.svg)



MEM RD、MEM WRについては、昨日までに実機確認を進めた処理を維持し、I/O RD、I/O WRの分岐を追加する構成が適切と考えます。

I/Oのサービス処理は、PIO操作から独立した次の2関数に集約します。

```
uint8_t cpm_io_read(uint8_t port);
void cpm_io_write(uint8_t port, uint8_t data);
```

これにより、Z80を接続しない状態でも、Core1のC言語テストコードからI/O機能を検証できます。

### **8.3 FDCOP実行時のCore間ハンドシェイク**

既存qmi_floppy確定仕様書のハンドシェイクを変更せずに使用します。

![](img/047-cpm-floppy-rw-sector.svg)


Core1は `FLP_RESULT=1` を確認してから `FLP_ERROR` を取得し、`FLP_RESULT=0` を書き込みます。その後、Core0が `FLP_TRIGGER=0` に戻すまで待ちます。

この順序は、添付仕様書の4.1節および4.2節に従います。

261123_qmi_floppy_memory_interface_final_design(1).md



### **8.4 FDCOP処理の実装原案**

設計の具体性を確認するため、現時点でのサービス関数の原案を提示します。

共有レジスタ独立案Aを採用した場合のコードです。

```
static void fdc_execute(uint8_t command)
{
    // z80pack command validation
    if (command > 1u) {
        fdc.last_error = FLP_ERR_COMMAND;
        fdc.status = 1;
        return;
    }

    // Wait for the previous transaction to finish.
    while (IO_VOLATILE(FLP_TRIGGER) != 0) {
        tight_loop_contents();
    }
    __dmb();

    // Prepare parameters.
    IO_VOLATILE(FLP_COMMAND)   = command + 1u;
    IO_VOLATILE(FLP_DRIVE_NO)  = fdc.drive;
    IO_VOLATILE(FLP_HEAD_NO)   = 0;
    IO_VOLATILE(FLP_TRACK_NO)  = fdc.track;
    IO_VOLATILE(FLP_SECTOR_NO) = fdc.sector;
    IO_VOLATILE(FLP_BUFFER_L)  = fdc.dma_low;
    IO_VOLATILE(FLP_BUFFER_H)  = fdc.dma_high;

    // Publish request.
    __dmb();
    IO_VOLATILE(FLP_TRIGGER) = 1;

    // Wait for acceptance.
    while (IO_VOLATILE(FLP_ACK) == 0) {
        tight_loop_contents();
    }
    __dmb();

    // Wait for completion.
    while (IO_VOLATILE(FLP_RESULT) == 0) {
        tight_loop_contents();
    }
    __dmb();

    // Get result.
    fdc.last_error = IO_VOLATILE(FLP_ERROR);
    fdc.status = (fdc.last_error == 0) ? 0 : 1;

    // Acknowledge completion.
    __dmb();
    IO_VOLATILE(FLP_RESULT) = 0;

    // Wait for complete release.
    while (IO_VOLATILE(FLP_TRIGGER) != 0) {
        tight_loop_contents();
    }
    __dmb();
}
```

この関数が復帰するまで、Z80にはWAITを掛け続けます。

Core0側は従来どおり非ブロッキング処理なので、フロッピー操作中もTinyUSB CDCのpollを継続できます。

なお、これは実装原案であり、現行 `z80_pio_core0` のPIOコードと接続してビルド・実機検証したものではありません。

### **8.5 WAIT制御に関する注意点**

今回の設計では、Core1が長時間待機する場合があります。

| 操作          | 待機時間                   |
| ----------- | ---------------------- |
| MEM RD / WR | 従来のバス処理時間              |
| CONSTA      | 短時間                    |
| CONDAT IN   | 文字入力まで                 |
| CONDAT OUT  | 送信受付可能になるまで            |
| FDCOP READ  | セクタREAD完了まで            |
| FDCOP WRITE | READ・ERASE・PROGRAM完了まで |
| その他         | 短時間                    |

特に `CONDAT IN` は、ユーザーがキー入力するまで数秒以上待機する可能性があります。

WAITはCore1がI/Oサービスを実行する前に、PIO側で適切なタイミングでアサートされている必要があります。

また、長時間WAIT中にモニタからZ80をRESETする場合、Core1の待機ループをどう解除するかについても設計が必要です。進行中のFlash WRITEは強制中断せず、従来の非常脱出方針を維持します。

## **9. CP/Mの起動処理**

今回の開発ステップに、ブートローダの起動を明示的に追加することを提案します。

### **9.1 コールドブート**

Z80はRESET解除後、`0000h` から実行を開始します。

したがって、Core0はRESET解除前に、ドライブAの先頭セクタを `mem[0x0000]` に読み込んでおく必要があります。

原典の `boot.asm` によれば、ロード対象は以下のとおりです。

[image](https://www.google.com/s2/favicons?domain=https://raw.githubusercontent.com\&sz=32)

GitHub



| パラメータ      | 値                  |
| ---------- | ------------------ |
| ロード元ドライブ   | A                  |
| 開始トラック     | 0                  |
| 開始セクタ      | 2                  |
| ロード先       | `E400h`            |
| ロードサイズ     | `0x1900` = 6,400 B |
| ロードセクタ数    | 50                 |
| BIOSロードサイズ | `0x0300`           |
| ロード完了後の実行先 | `FA00h`            |

![boot.asmから算出したシステムトラックのロード配置。実ディスクのバイナリ照合は未実施。](img/049-cpm-system-track-allocation.svg)

RP2350側が最初からCCP、BDOS、BIOSをすべてロードする方法もありますが、今回は採用しないことを推奨します。

本来のブートローダを動作させることで、FDC、DMAアドレス設定、WAIT、セクタREADを含むシステム全体の動作確認になるからです。

### **9.2 ウォームブート**

CBIOSのWBOOTは、CCPとBDOSを再ロードします。

| 項目        | 値             |
| --------- | ------------- |
| 開始LBA     | 1             |
| セクタ数      | 44            |
| 転送先       | `E400h～F9FFh` |
| 転送サイズ     | 5,632 B       |
| BIOSの再ロード | なし            |

したがって、CP/Mのプロンプトが表示された時点では、まだウォームブートの動作確認が完了したとはいえません。

`Ctrl+C` やCOMプログラムからの復帰についても、独立した試験項目とします。

## **10. 開発ステップの提案**

ご提示の開発ステップをベースに、故障箇所を切り分けやすいように細分化しました。

特に、QMI FlashやTinyUSBを接続する前に、Z80のI/Oバス処理を単独で完成させることを推奨します。

## **0**

**Step 0 — 基本設計の確定**

共有レジスタ配置、I/O仕様、WAIT、未実装デバイスの扱いを確定する。

完了条件：設計レビュー完了

## **1**

**Step 1 — Core1 I/Oバス処理の実装**

既存MEM RD/WRを維持し、I/O RD/WRを追加。ダミーレジスタを使用する。

完了条件：IN/OUT命令の実機テストPASS

## **2**

**Step 2 — Core1 CP/M I/Oレジスタの実装**

cpm_io_read/write、FDCパラメータ保持、ステータス、DMAアドレスを実装する。

完了条件：全I/Oポートの単体テストPASS

## **3**

**Step 3 — TinyUSB CDCの統合**

CONSTA、CONDATを既存CDC共有インタフェースへ接続する。

完了条件：Z80アセンブリによるエコーバックPASS

## **4**

**Step 4 — ディスクイメージの焼き込み**

2イメージのサイズ・ハッシュ確認、Flash領域確保、焼き込み、読み戻し照合。

完了条件：両ドライブの全バイト一致

## **5**

**Step 5 — qmi_floppyの統合**

128バイトセクタ設定、CHS変換、FDCOPとCore0の接続。

完了条件：Z80からのセクタREAD/WRITE PASS

## **6**

**Step 6 — CP/Mコールドブート**

LBA 0を0000hにロードし、RESET解除。boot.asmを実行する。

完了条件：CP/M起動メッセージとA>表示

## **7**

**Step 7 — CP/M基本機能試験**

DIR、TYPE、STAT、PIP、COM実行、ウォームブートを確認する。

完了条件：A/Bドライブの正常動作

## **8**

**Step 8 — 異常系・長時間試験**

不正CHS、未実装ドライブ、USB切断、RESET、Flashエラー、連続書き込みを確認する。

完了条件：異常系を含む統合試験完了

### **Step 1で使用するテストコードの例**

まずはZ80側で、I/Oポートへの書き込みと読み戻しを確認します。

```
        ORG     0100H

        LD      A,1
        OUT     (10),A
        IN      A,(10)
        CP      1
        JP      NZ,FAIL

        LD      A,76
        OUT     (11),A
        IN      A,(11)
        CP      76
        JP      NZ,FAIL

        LD      A,26
        OUT     (12),A
        IN      A,(12)
        CP      26
        JP      NZ,FAIL

        LD      A,34H
        OUT     (15),A
        LD      A,12H
        OUT     (16),A

        IN      A,(15)
        CP      34H
        JP      NZ,FAIL

        IN      A,(16)
        CP      12H
        JP      NZ,FAIL

PASS:   LD      A,0A5H
        LD      (0200H),A
        HALT

FAIL:   LD      A,0FFH
        LD      (0200H),A
        HALT

        END
```

昨日までのメモリREAD/WRITE試験と同様に、`mem[0x0200]` の値によって判定できます。

このコードはCDCやQMI Flashが動作していなくても試験可能です。

## **11. 設計レビュー確認事項**

これまでのqmi_floppy開発時と同様に、実装着手前に設計上の選択肢を確定させたいと思います。

### **Q1：共有制御レジスタの配置**

- **案A（推奨）**：`io_shared[32]` を独立させる。
- 案B：`mem[]` の64 KiB直後に制御レジスタを追加する。

根拠：64K CP/Mの全メモリ空間を維持し、制御レジスタとの衝突を防止するため。

### **Q2：CONDATのWAIT制御**

- **案A（推奨）**：入力文字がない場合、送信受付不能の場合はWAITを掛ける。
- 案B：即座に復帰し、文字がない場合等の特殊な挙動を定義する。

根拠：既存CBIOSに待機処理がないため、案Aでなければ正常な文字入出力を保証できません。

### **Q3：プリンタの扱い**

- **案A（推奨）**：PRTSTAはFFh、PRTDATへの出力は破棄。
- 案B：PRTSTAは00h、PRTDATへの出力は破棄。
- 案C：UART0等へ出力する。

### **Q4：補助入出力の扱い**

- **案A（推奨）**：INは1Ah、OUTは破棄。
- 案B：別の通信デバイスを実装する。

### **Q5：未実装ドライブの扱い**

- **案A（推奨）**：CBIOSを変更せず、FDCOP実行時にエラーを返す。
- 案B：CBIOSのSELDSKを変更し、A/B以外ではHL=0を返す。

案AではCBIOSがC、D、I、Jドライブの選択自体を許す点が残ります。ただし、実際のディスクアクセスはエラーとなります。

### **Q6：設定系I/Oポートの読み戻し**

- **案A（推奨）**：FDCD、FDCT、FDCS、DMAL、DMAHのINで保持値を返す。
- 案B：CBIOSで使用しないため未実装とする。

根拠：Z80側からの単体テストが容易になるため。

### **Q7：未定義I/Oポート**

- **案A（推奨）**：INはFFh、OUTは無視。
- 案B：デバッグエラーとしてZ80を停止する。

通常動作では案Aとし、必要ならデバッグビルドでアクセス履歴を記録することを推奨します。

### **Q8：ブート方式**

- **案A（推奨）**：Core0が先頭セクタだけを0000hにロードし、原典のブートローダを実行する。
- 案B：Core0がCP/Mシステム全体をロードする。

### **Q9：FDCOPの完了条件**

- **案A（推奨）**：FLP_RESULTを受領し、FLP_TRIGGERが0になった後にWAITを解除する。
- 案B：FLP_RESULTを受領した時点でWAITを解除する。

案Aは既存の共有メモリインタフェースの全ハンドシェイクが完了してからZ80へ制御を戻す方式です。

### **Q10：開発ステップ**

- **案A（推奨）**：第10章で提示したStep 0～8を採用する。
- 案B：ディスクイメージの焼き込みを先行する。

## **設計レビュー回答票**

初期選択はすべて推奨案Aです。変更する項目だけ選び直してください。

Q1：共有制御レジスタ

ABC

Q2：CONDATのWAIT

AB

Q3：プリンタ

ABC

Q4：補助入出力

AB

Q5：未実装ドライブ

AB

Q6：設定レジスタ読み戻し

AB

Q7：未定義ポート

AB

Q8：ブート方式

AB

Q9：FDCOP完了条件

AB

Q10：開発ステップ

AB

補足・変更指示

設計レビュー回答を送信

## **12. 今回の調査結果と残る確認事項**

今回、原典の `bios.asm`、`boot.asm` および添付された2つの設計仕様書から、基本的なシステム構成、I/Oポート仕様、メモリマップ、Core間インタフェースの接続方法を整理しました。

ただし、以下は未確認事項として残しています。

| 項目                 | 状況                       |
| ------------------ | ------------------------ |
| CBIOSのI/O仕様        | 原典確認済み                   |
| CCP/BDOS/BIOSの配置   | 原典から算出済み                 |
| IBM-3740ジオメトリ      | 確定可能                     |
| Core間ハンドシェイク       | 添付仕様書確認済み                |
| 2つのディスクイメージ        | GitHub上の存在確認済み、バイナリ内容未照合 |
| z80packホスト側I/O実装   | ソース取得未完了                 |
| BIOSのBEGDAT/ENDDAT | アセンブルリストによる確認が必要         |
| 現行PIOとの接続          | 最新ソースコード確認が必要            |
| 長時間WAIT中のRESET処理   | 別途設計が必要                  |
| 提示したCコード           | 未ビルド・未実機検証               |

したがって、CBIOSで使用しないポートアクセスやダミーデバイスの挙動については、z80packの完全なハードウェア互換仕様としてではなく、今回の実装提案として提示しています。

## **13. 次回の実装について**

設計レビューの確定後、Step 1として `z80_pio_core0` のCore1無限ループ処理を実装します。

その際には、現行のCore1処理、PIOプログラム、関連ヘッダファイルを提示いただければ、既存の動作確認済みメモリREAD/WRITE処理を維持したまま、I/O READ/WRITE処理を追加した具体的なコードを提示します。

今回の設計で最も重要な変更は、**Z80の64 KiB主記憶とRP2350内部の共有制御レジスタを完全に分離すること**です。

これによって、これまで開発してきた `qmi_flash`、`pt_qmi_floppy`、TinyUSB CDCの成果を活用しながら、z80packのCBIOSを変更せずに動作させる構成が成立すると考えます。

-------------------------

> 回答は以下になります。

* z80packのFDCコマンドはREAD=0、WRITE=1ですが、既存の共有メモリインタフェースではREAD=1、WRITE=2です。Core1で変換が必要です。→了解です。変換処理を進めてください。
* 既存の共有メモリ制御レジスタが置かれている 0xE000 台は、64K CP/MのTPA（ユーザープログラム領域）と重複する件ですが、mem[0xe000]からでなく、mem配列の外で必要な領域をC言語配列として確保してください。ご提案のvolatile uint8_t io_shared[32];
#define IO_VOLATILE(addr) (io_shared[(addr)])を採用します。

* コンソールデータインは、BIOSを使う側で、statusをポーリングして、読み出し可能データがある場合のみ data を読み込むことを想定してよいです。読み出し可能データがない場合の data読込みの挙動は unspecified でよいです。具体的には、直前の値を再度返す、でよいです。コンソールデータアウトは、ブロックライトとしてください。書き込み可能となるまで待ち、書いてからOUT命令を完了して返る。

* CBIOSはフロッピー4台とハードディスク2台を認識する構造です。今回は2台のみを実装するため、未実装ドライブの扱いを決める必要があります。→未実装ドライブは存在しないものとして扱います。ドライブセレクトで存在しないドライブを指定した場合はエラーを返してください。

* FDCD、FDCT、FDCS、DMAL、DMAHの読み戻しはCBIOSが要求している機能ではありませんが、デバッグに有用なので実装することを提案します。この提案を採用します。読み戻しも合わせて実装してください。

* PRT/AUX関連のレジスタは未実装でよいです。エラーを返せるならエラーを返してください。

* Core1、Core0、qmi_floppyのいずれにもスキュー変換機能を追加しません。この方針を採用します。

* 今回の開発ステップに、ブートローダの起動を明示的に追加することを提案します。この提案を採用します。

ここまでの回答を受けて再検討し、あなたの提案の最後の設計レビュー確認事項、Q1-Q10がどこまで解決したかを確認のうえ、未解決・要検討項目を報告してください。

========================================

# **CP/Mシステム設計レビュー（第2回）**

ご回答を受けて、前回提示したQ1～Q10を再整理しました。

今回の回答によって、Core1が担当するI/Oポートエミュレーションの基本仕様は、かなり明確になりました。

ただし、**未実装ドライブの選択時にエラーを返す方法については、CBIOSを無変更で使用するという当初の方針との整合性を検討する必要があります。** また、コンソール出力のブロックライトについても、どの時点を完了とするか明確にしておきたいと思います。

以下、確定事項と未解決事項を区別して報告します。

## **1. Q1～Q10の回答状況**

確定：4件

方針確定・詳細要検討：4件

未回答：2件

| No. | 検討項目           | 状況    | 回答・決定内容                  |
| --- | -------------- | ----- | ------------------------ |
| Q1  | 共有制御レジスタの配置    | 確定    | 案A。`io_shared[32]` を独立配置 |
| Q2  | CONDATのWAIT制御  | 詳細要検討 | INは非ブロッキング、OUTはブロッキング    |
| Q3  | プリンタの扱い        | 詳細要検討 | 未実装。可能ならエラーを返す           |
| Q4  | 補助入出力の扱い       | 詳細要検討 | 未実装。可能ならエラーを返す           |
| Q5  | 未実装ドライブの扱い     | 詳細要検討 | ドライブ選択時にエラーを返す           |
| Q6  | 設定系I/Oポートの読み戻し | 確定    | 案A。保持値を返す                |
| Q7  | 未定義I/Oポート      | 未回答   | IN/OUTの挙動を確定する必要あり       |
| Q8  | ブート方式          | 確定    | 案Aと解釈。原典のブートローダを実行       |
| Q9  | FDCOPの完了条件     | 未回答   | WAIT解除の正確なタイミング          |
| Q10 | 開発ステップ         | 確定扱い  | 前回のStep 0～8をベースとする       |

Q8については、ブートローダの起動を採用するとの回答から、先頭セクタをロードして実行する案Aと解釈しました。

Q10については、ブート工程を追加することは明示的に承認されていますが、全工程の実施順序までは明示的に承認されていません。今回の報告では前回の工程を暫定的なベースラインとします。

## **2. 確定した設計仕様**

### **2.1 Q1：共有制御レジスタの独立配置**

案Aで確定します。

```
uint8_t mem[65536];
volatile uint8_t io_shared[32];

#define IO_VOLATILE(addr) (io_shared[(addr)])
```

Z80の64 KiB主記憶と、RP2350のCore間通信用レジスタを完全に分離します。

独立した2つのC言語配列。Z80のアドレス空間からio_shared[]には直接アクセスできない。

この決定に伴い、既存Core0側の仕様も以下のように変更します。

- CDC/FLP制御レジスタへのアクセスを `MEM_VOLATILE()` から `IO_VOLATILE()` に変更する。
- フロッピーのDMAバッファ検証から、旧制御レジスタ領域との重複検査を削除する。
- Intel HEX / Motorola S-recordのロード処理から、旧制御レジスタ領域の書き込み禁止処理を削除する。
- Core0/Core1間のハンドシェイクおよびメモリバリアの規約は維持する。

従来の `0xE000～0xE01A` は、通常のZ80メモリとして自由に使用できるようになります。

### **2.2 FDCコマンドの変換**

確定です。

| z80pack FDCOP | 操作    | FLP_COMMAND |
| ------------- | ----- | ----------- |
| 0             | READ  | 1           |
| 1             | WRITE | 2           |
| その他           | 未定義   | エラー         |

Core1側で変換し、Core0側の既存コマンド体系は変更しません。

```
switch (command) {
case 0:
    flp_command = 1;  // READ
    break;

case 1:
    flp_command = 2;  // WRITE
    break;

default:
    fdc.last_error = FLP_ERR_COMMAND;
    fdc.status = 1;
    return;
}
```

明示的な `switch` 文を使用することで、未定義コマンドが意図せず既存のFLPコマンドへ変換されることを防ぎます。

### **2.3 Q6：設定系I/Oポートの読み戻し**

案Aで確定します。

以下の5レジスタについて、IN命令で直前に設定した値を返します。

| ポート | 名称   | IN時の返し値   |
| --- | ---- | --------- |
| 10  | FDCD | ドライブ番号    |
| 11  | FDCT | トラック番号    |
| 12  | FDCS | セクタ番号     |
| 15  | DMAL | DMAアドレス下位 |
| 16  | DMAH | DMAアドレス上位 |

Core1内部のレジスタとして保持します。

### **2.4 スキュー変換**

確定です。

CBIOSの `SECTRAN` が変換したセクタ番号を、そのままCore0側へ渡します。

```
lba = track * 26u + (sector - 1u);
```

Core1、Core0、qmi_floppyのいずれにもスキュー変換処理を追加しません。

## **3. 未解決・要検討事項**

### **Q2：コンソール入出力の詳細仕様**

ご指示に従い、前回の案Aを修正します。

#### **Q2-1：CONDAT IN — 非ブロッキングリード**

これは確定とします。

| 状態          | CONSTA IN | CONDAT IN     |
| ----------- | --------- | ------------- |
| 未読データあり     | FFh       | 新しい受信データを返す   |
| 未読データなし     | 00h       | 前回読み出したデータを返す |
| 前回受信のACK処理中 | 00h       | 前回読み出したデータを返す |

Core1は受信待ちを行いません。

実装は以下のようになります。

```
static uint8_t console_last_rx = 0;

static uint8_t console_status(void)
{
    if (IO_VOLATILE(GETCH_ACK) != 0)
        return 0x00;

    __dmb();

    return IO_VOLATILE(GETCH_RXREADY) != 0
           ? 0xff : 0x00;
}

static uint8_t console_read(void)
{
    if (console_status() != 0) {
        __dmb();

        console_last_rx = IO_VOLATILE(GETCH_DATA);

        __dmb();
        IO_VOLATILE(GETCH_ACK) = 1;
    }

    return console_last_rx;
}
```

受信データが存在しない場合は、共有レジスタを変更しません。

初回受信以前の返し値は `0x00` としました。これは今回の実装上の選択であり、CBIOSによる規定ではありません。

なお、原典のCBIOSの `CONIN` 自体には状態確認処理がありません。今回は、BIOS呼び出し側が事前に状態を確認するというご指定の前提を採用します。CP/M標準コマンドやアプリケーションでこの前提が成立するかについては、統合試験で確認します。

#### **Q2-2：CONDAT OUT — ブロッキングライトの完了条件**

ここは確認が必要です。

添付されたCDC設計仕様書では、現在の `putch()` は送信要求を発行した時点で復帰するパイプライン方式です。今回のご指示は、これを同期方式に変更するものと解釈しています。

完了条件として、以下の3段階が考えられます。

| 案 | OUT命令の完了条件                      |
| - | ------------------------------- |
| A | Core0がTinyUSBの送信FIFOにデータを格納した時点 |
| B | Core1が共有レジスタに送信要求を書いた時点         |
| C | USBホストへの転送が完了した時点               |

**案Aを推奨します。**

案Aならば、既存のCore0側の送信処理を変更する必要がありません。Core1側に今回の `PUTCH_TRIGGER` がクリアされるまでの待機処理を追加するだけです。

```
static void console_write(uint8_t data)
{
    // Wait for the previous request.
    while (IO_VOLATILE(PUTCH_TRIGGER) != 0) {
        tight_loop_contents();
    }
    __dmb();

    // Wait until the transmitter is ready.
    while (IO_VOLATILE(PUTCH_TXREADY) == 0) {
        tight_loop_contents();
    }

    // Publish the transmit request.
    IO_VOLATILE(PUTCH_DATA) = data;
    __dmb();
    IO_VOLATILE(PUTCH_TRIGGER) = 1;

    // Wait for TinyUSB FIFO acceptance.
    while (IO_VOLATILE(PUTCH_TRIGGER) != 0) {
        tight_loop_contents();
    }
    __dmb();
}
```

この関数が復帰した後、Z80のWAITを解除します。

USBホストやTera Termへの到達までは保証しません。

### **Q3：プリンタ関連ポートの未実装時の挙動**

原典の `bios.asm` を再確認しました。

CBIOSには以下の仕様があります。

- `LIST`：PRTDATに文字を出力して復帰する。
- `LISTST`：PRTSTAから状態を取得する。00hは受付不能、FFhは受付可能。

LISTにはエラーを返すための規約がありません。

[image](https://www.google.com/s2/favicons?domain=https://raw.githubusercontent.com\&sz=32)

GitHub



したがって、プリンタ未実装を表現する方法として、次の仕様を提案します。

| 操作         | 挙動           |
| ---------- | ------------ |
| IN PRTSTA  | `0x00`（受付不能） |
| OUT PRTSTA | 無視           |
| IN PRTDAT  | `0xFF`       |
| OUT PRTDAT | データを破棄       |

前回はPRTSTA=FFhを推奨しましたが、今回は「未実装デバイスとして扱う」というご指示に従い、00hを推奨します。

ただし、プリンタの準備完了を待つアプリケーションは、永久にポーリングを続ける可能性があります。

#### **Q3の再提案**

- **案A（推奨）**：PRTSTA=00h。プリンタは受付不能。
- 案B：PRTSTA=FFh。出力を破棄するダミープリンタ。

どちらの場合も、CBIOSを変更しない限り、プリンタ出力命令から明示的なエラーを返すことはできません。

### **Q4：AUX関連ポートの未実装時の挙動**

AUXについても原典を再確認しました。

CBIOSのPUNCH、READERには、デバイスの存在確認やエラー通知のためのインタフェースがありません。

READERは受信した1バイトを返すだけなので、特定の値をエラーとして扱わせることはできません。

#### **Q4の再提案**

| 操作         | 挙動     |
| ---------- | ------ |
| IN AUXDAT  | `0x1A` |
| OUT AUXDAT | データを破棄 |

`0x1A` はCP/MのテキストEOFとして慣用的に使用される値です。エラーコードではありません。

- **案A（推奨）**：INは1Ah、OUTは破棄。
- 案B：INはFFh、OUTは破棄。他の未実装ポートと統一する。

いずれもWAITによる待機は行いません。

### **Q5：未実装ドライブの選択時のエラー**

**今回の設計レビューで最も重要な未解決事項です。**

原典の `bios.asm` のSELDSK処理を再確認した結果、以下の動作になっています。

| ドライブ番号 | ドライブ | 原典CBIOSの挙動     |
| ------ | ---- | -------------- |
| 0      | A    | DPHアドレスを返す     |
| 1      | B    | DPHアドレスを返す     |
| 2      | C    | DPHアドレスを返す     |
| 3      | D    | DPHアドレスを返す     |
| 8      | I    | HDD用DPHアドレスを返す |
| 9      | J    | HDD用DPHアドレスを返す |
| その他    | —    | HL=0を返す（選択エラー） |

原典では、ドライブ番号の検証はCBIOS内部で完結しています。FDCDへのOUT後に、ハードウェア側の状態を確認する処理はありません。

[image](https://www.google.com/s2/favicons?domain=https://raw.githubusercontent.com\&sz=32)

GitHub



そのため、Core1だけを変更しても、CBIOSのSELDSKからHL=0を返すことはできません。

Core1がドライブ選択エラーを検出しても、原典CBIOSにはその結果を受け取る処理がない。

#### **案A：CBIOSを変更しない**

Core1はFDCDへのOUT時にドライブ番号を検証し、未実装ドライブであれば直ちにFDCSTを01hに設定します。

```
static void fdc_select_drive(uint8_t drive)
{
    fdc.drive = drive;

    if (drive >= 2u) {
        fdc.status = 1;
        fdc.last_error = FLP_ERR_DRIVE;
    } else {
        fdc.status = 0;
        fdc.last_error = FLP_ERR_OK;
    }
}
```

不正なドライブ番号も保持します。

これによって、後続のFDCOPで誤って直前の正常なドライブにアクセスする事故を防止します。

ただし、CBIOSのSELDSKは成功として復帰するため、CP/Mがエラーを認識するのは実際のセクタアクセス時になります。

#### **案B：CBIOSのSELDSKだけを変更する**

A/B以外のドライブ番号を拒否します。

以下は置き換えコードです。

```
SELDSK: LD      HL,0000H
        LD      A,C
        CP      2
        RET     NC
        JP      SELFD
```

この変更により、C/D/I/Jを含む未実装ドライブの選択時にはHL=0が返ります。

既存のDPH、DPB、その他のCBIOS機能は変更する必要がありません。

ただし、CBIOSの再アセンブルとディスクイメージへの反映が必要です。元の2つのディスクイメージを完全に無変更で使用することはできなくなります。

#### **案C：CBIOSにハードウェアの選択結果確認処理を追加する**

SELDSK内部でFDCDへのOUT後にFDCSTを読み出し、選択の成否を判断する方式です。

将来的にドライブ数を可変にする場合には有効ですが、z80pack独自のI/O仕様を拡張することになります。

#### **Q5の比較**

| 比較項目           | 案A | 案B | 案C |
| -------------- | -- | -- | -- |
| CBIOS無変更       | ○  | ×  | ×  |
| ディスクイメージ無変更    | ○  | ×  | ×  |
| Core1で選択時エラー検出 | ○  | 不要 | ○  |
| CP/Mで選択時エラー検出  | ×  | ○  | ○  |
| 将来のドライブ数変更     | ○  | △  | ○  |
| 実装の容易さ         | ○  | ○  | △  |

**今回の「未実装ドライブは存在しないものとして扱う」という要求を厳密に満たすなら、案Bを推奨します。**

ただし、開発の第一段階では案Aで原典CBIOSの動作確認を行い、その後SELDSKのみを変更するという段階的な進め方も合理的です。

この点は、当初のCBIOS無変更方針との兼ね合いがあるため、ご判断をお願いします。

### **Q7：未定義I/Oポートの挙動**

前回から未回答の項目です。

定義されていないI/Oポートへのアクセスをどう扱うか決定します。

| 操作         | 推奨する挙動        |
| ---------- | ------------- |
| IN 未定義ポート  | `0xFF`        |
| OUT 未定義ポート | 無視            |
| WAIT       | 長時間待機しない      |
| デバッグ       | 必要に応じてアクセスを記録 |

- **案A（推奨）**：上記の仕様を採用する。
- 案B：未定義ポートへのアクセスを検出した場合、Z80を停止する。

通常動作では案Aが適切と考えます。

未定義ポートへのアクセスは、必ずしもプログラムの異常を意味しないためです。

### **Q9：FDCOPの完了条件**

既存のqmi_floppy共有メモリインタフェースには、結果受領後の解放処理があります。

Core1

FLP_TRIGGER = 1

要求発行

Core0

FLP_ACK = 1

受付

Core0

セクタREAD / WRITE

処理実行

Core0

FLP_RESULT = 1

結果公開

Core1

FLP_ERROR取得

結果保持

Core1

FLP_RESULT = 0

結果受領通知

Core0

FLP_ACK = 0

受付状態解除

Core0

FLP_TRIGGER = 0

トランザクション解放

Core1

WAIT解除

OUT命令完了

- **案A（推奨）**：FLP_TRIGGER=0まで待ってからWAITを解除する。
- 案B：FLP_RESULT=1を確認し、結果受領通知を発行した直後にWAITを解除する。

案Aでは、Z80のOUT命令完了とCore間トランザクション完了が一致します。

案Bは若干高速になりますが、次のFDC要求を発行する際に前回処理の解放確認が必要です。

フロッピーアクセス時間に比べれば、解放処理の時間は小さいと推測されます。そのため、今回は性能よりも処理の単純性を優先し、案Aを推奨します。

## **4. 新たに確認すべき設計事項**

Q1～Q10に加えて、実装前に以下の3項目を確定しておくことを提案します。

### **Q11：DMAバッファの64 KiB境界処理**

共有制御レジスタを独立させたため、Z80の64 KiB全域をDMA転送に使用できます。

ただし、128バイトの転送領域が64 KiBの末尾を超える場合の扱いが必要です。

| DMA開始アドレス | 判定           |
| --------- | ------------ |
| `0000h`   | 正常           |
| `0080h`   | 正常           |
| `E000h`   | 正常（今回から使用可能） |
| `FF80h`   | 正常           |
| `FF81h`   | 異常           |
| `FFFFh`   | 異常           |

- **案A（推奨）**：64 KiB境界を超える転送はエラーとする。
- 案B：0000hに折り返して転送する。

案Aは既存のqmi_floppy確定仕様を維持するものです。

```
if ((uint32_t)dma_address + 128u > 65536u) {
    fdc.status = 1;
    fdc.last_error = FLP_ERR_BUFFER;
    return;
}
```

なお、検証処理そのものは既存仕様に従いCore0側に集約しても構いません。

### **Q12：Z80 RESET時のI/Oレジスタ初期化**

Z80のRESET時に、Core1内部のI/Oレジスタも初期化するかを決定します。

推奨初期値は以下のとおりです。

| レジスタ            | 初期値 |
| --------------- | --- |
| FDCD            | 0   |
| FDCT            | 0   |
| FDCS            | 1   |
| FDCST           | 0   |
| DMAL            | 80h |
| DMAH            | 00h |
| console_last_rx | 00h |
| last_error      | 0   |

- **案A（推奨）**：システム初期化時およびモニタによるZ80リセット時に初期化する。
- 案B：RP2350起動時のみ初期化する。

ただし、進行中のフロッピー処理やCDC処理がある場合には、共有レジスタを無条件にクリアしてはいけません。

既存の非常脱出処理との整合性を維持します。

### **Q13：長時間WAIT中の非常脱出**

今回、CONDAT INを非ブロッキングにしたため、キー入力待ちによるCore1の永久停止はなくなりました。

一方、以下の待機は残ります。

| 待機箇所            | 長時間待機の原因        |
| --------------- | --------------- |
| CONDAT OUT      | USB切断、ホスト側受信停止  |
| FDCOP           | Core0異常、QMI処理異常 |
| FLP_TRIGGER解放待ち | ハンドシェイク異常       |

例えば、USB CDCが切断されると、Core1は `PUTCH_TXREADY` 待ちから復帰できなくなる可能性があります。

- **案A（推奨）**：通常動作ではタイムアウトを設けず、Core0からの非常脱出要求を待機ループ内で監視する。
- 案B：通常動作にもタイムアウトを設ける。
- 案C：RP2350全体のリセットによってのみ復旧する。

案Aの場合、概念的には次の処理になります。

```
while (IO_VOLATILE(PUTCH_TXREADY) == 0) {
    if (core1_abort_requested()) {
        // Enter the reset/recovery sequence.
        return;
    }

    tight_loop_contents();
}
```

これは概念コードです。単に関数から復帰してWAITを解除するだけでは不十分であり、Z80 RESET、PIOのバス状態、データバスの方向制御などを含めた復旧手順が必要です。

詳細は現行のPIOプログラムを確認した段階で設計します。

## **5. 開発ステップの再整理**

前回のStep 0～8を基本とし、共有制御レジスタの独立化を明示的な工程として追加します。

| Step | 開発内容           | 完了条件                          |
| ---- | -------------- | ----------------------------- |
| 0    | 基本設計レビュー       | 全設計方針の確定                      |
| 1    | Core1のI/Oバス処理  | IN/OUT実機試験PASS                |
| 2    | CP/M用I/Oレジスタ実装 | 設定・読み戻し・状態確認PASS              |
| 3    | 共有制御レジスタ独立化    | `mem[]` と `io_shared[]` の完全分離 |
| 4    | TinyUSB CDC統合  | Z80からの文字入出力PASS               |
| 5    | ディスクイメージ焼き込み   | 全バイト読み戻し一致                    |
| 6    | qmi_floppy統合   | Z80からの128 BセクタR/W PASS        |
| 7    | CP/Mコールドブート    | `A>` プロンプト表示                  |
| 8    | CP/M基本機能試験     | A/Bドライブ、COM実行、WBOOT           |
| 9    | 異常系・非常脱出試験     | エラー処理、RESET、復旧確認              |

Step 1、2では、Core0側のCDC、qmi_floppyが未接続でもテストできる構成にします。

この順序であれば、PIOの問題、Core1のI/Oサービスの問題、Core間通信の問題、QMI Flashの問題を独立して切り分けられます。

## **6. 今回の設計レビュー回答票**

確定済みの項目を除き、今回ご判断いただきたい項目を以下に集約します。

## **第2回 設計レビュー回答票**

推奨案を初期選択しています。変更する項目だけ選び直してください。

**Q2-2：コンソールOUTの完了条件**

案A：TinyUSB FIFO格納完了（推奨）

案B：共有レジスタへの要求発行

案C：USBホストへの転送完了

**Q3：未実装プリンタ**

案A：PRTSTA=00h（受付不能）（推奨）

案B：PRTSTA=FFh（ダミー）

**Q4：未実装AUX**

案A：IN=1Ah（EOF）（推奨）

案B：IN=FFh

**Q5：未実装ドライブ**

案A：CBIOS無変更・FDCSTでエラー

案B：SELDSKを変更・HL=0で復帰（推奨）

案C：CBIOSに状態確認処理追加

案D：まず案Aで起動し、その後案B

**Q7：未定義I/Oポート**

案A：IN=FFh、OUT無視（推奨）

案B：Z80停止

**Q9：FDCOP完了条件**

案A：TRIGGER=0まで待つ（推奨）

案B：結果受領通知後に復帰

**Q10：開発ステップ**

案A：今回のStep 0～9を採用（推奨）

案B：工程を再検討

**Q11：DMA境界超過**

案A：エラー（推奨）

案B：0000hへ折り返し

**Q12：RESET時のI/O初期化**

案A：Z80リセット時にも初期化（推奨）

案B：RP2350起動時のみ

**Q13：長時間WAITからの復旧**

案A：非常脱出要求を監視（推奨）

案B：タイムアウトを設定

案C：RP2350全体をリセット

補足・変更指示

設計レビュー回答を送信

## **7. 総括**

今回のご回答により、以下の基本方針は確定しました。

- Z80の64 KiB主記憶とCore間共有制御レジスタの完全分離。
- CONDAT INは非ブロッキング、OUTはブロッキング。
- FDCコマンドのCore1側での変換。
- FDC設定レジスタの読み戻し機能。
- IBM-3740形式、2ドライブ構成。
- スキュー変換はCBIOSに一任。
- 原典ブートローダを使用した起動。

残る最も重要な判断は、**Q5のCBIOS無変更方針と未実装ドライブの選択エラーの両立**です。これはCore1の実装だけでは解決できないことが、今回の原典再確認によって明確になりました。

なお、今回提示したコードは設計を具体化するための実装原案であり、まだビルド・実機検証は行っていません。

設計レビュー確定後、まずは確定仕様を整理し、Step 1のCore1無限ループ処理の実装に着手するのが適切と考えます。
----------------------------
> Q2-2：案A（TinyUSB FIFO格納完了）
Q3：案A（PRTSTA=00h（受付不能））
Q4：案A（IN=1Ah（EOF））
Q5：案B（SELDSKを変更・HL=0で復帰）
Q7：案A（IN=FFh、OUT無視）
Q9：案A（TRIGGER=0まで待つ）
Q10：案A（今回のStep 0～9を採用）
Q11：案A（エラー）
Q12：案A（Z80リセット時にも初期化）
Q13：案A（非常脱出要求を監視）
補足：全てご提案通りとします。個別のコメントは、次のメッセージで回答します。
以上を設計方針とします。

-----------------------------
第2回設計レビューの回答を受領しました。全項目について、以下のとおり設計方針を確定します。

## **1. 第2回設計レビュー確定結果**

| 項目   | 採用案 | 確定仕様                                |
| ---- | --- | ----------------------------------- |
| Q2-2 | A   | CONDAT OUTはTinyUSB FIFOへの格納完了までWAIT |
| Q3   | A   | PRTSTA=00h（受付不能）、出力は破棄              |
| Q4   | A   | AUXDAT IN=1Ah（EOF）、出力は破棄            |
| Q5   | B   | CBIOSのSELDSKを変更し、A/B以外はHL=0で復帰      |
| Q7   | A   | 未定義ポートはIN=FFh、OUTは無視                |
| Q9   | A   | FDCOPはFLP_TRIGGER=0まで待ってからWAIT解除    |
| Q10  | A   | 開発Step 0～9を採用                       |
| Q11  | A   | DMAバッファの64 KiB境界超過はエラー              |
| Q12  | A   | Z80リセット時にもI/Oレジスタを初期化               |
| Q13  | A   | 長時間WAIT中は非常脱出要求を監視                  |

## **2. 設計レビュー全体の進捗**

# **13 / 13**

全項目の方針確定

Q1～Q13の基本設計方針について回答済み

現時点で、基本設計上の未回答項目はありません。ただし、実装方法の詳細まで確定したという意味ではありません。

## **3. 今回の重要な設計変更**

特に以下の4点は、当初の設計からの変更として明確に区別しておきます。

- **CBIOS無変更方針の変更**：SELDSKに限り変更を許容し、2ドライブ構成とする。
- **共有メモリ構成の変更**：Z80主記憶とCore間共有制御レジスタを完全に分離する。
- **CDC送信完了条件の変更**：要求発行時点での復帰から、TinyUSB FIFO格納完了まで待機する同期方式に変更する。
- **非常脱出機構の導入**：Core1のブロッキング処理中にも非常脱出要求を監視する。

## **4. 今後の進め方**

個別コメントをいただいた後、以下の順序で進めたいと考えます。

1. 個別コメントに対する検討と回答。
2. 必要に応じて追加設計レビュー。
3. CP/Mシステム設計確定仕様書のMarkdown化。
4. Step 1：Core1のI/Oバス処理の実装と動作確認。

なお、SELDSKの具体的な変更コード、ディスクイメージへの反映方法、長時間WAIT中の非常脱出シーケンスについては、引き続き詳細設計が必要です。

**現段階では実装に着手せず、次のメッセージでいただく個別コメントを踏まえて設計を詰めていきます。**

----------------------------

Q2-2：CONDAT OUT — ブロッキングライトの完了条件
→案Aを採用します。

Q3：プリンタ関連ポートの未実装時の挙動
→ご提案通りで進めます。

Q4：AUX関連ポートの未実装時の挙動
→ご提案通りで進めます。

Q5：未実装ドライブの選択時のエラー
→案B：CBIOSのSELDSKだけを変更する、biosの再アセンブルではなく、
　既存BIOSイメージのバイナリパッチで対応します。この部分のコードが短くなるので、後ろをずらすことなく変更できることを期待します。あとでパッチコードを検討、提案してください。

Q7：未定義I/Oポートの挙動
→案Aで、推奨通りでお願いします。回答漏れて申し訳ありませんでした。

Q9：FDCOPの完了条件
→案A（推奨）：FLP_TRIGGER=0まで待ってからWAITを解除する。で進めます。

Q11：DMAバッファの64 KiB境界処理
→案A（推奨）：64 KiB境界を超える転送はエラーとする、で進めます。

Q12：Z80 RESET時のI/Oレジスタ初期化
→案A（推奨）：システム初期化時およびモニタによるZ80リセット時に初期化する、で進めます。

Q13：長時間WAIT中の非常脱出
→案A（推奨）：通常動作ではタイムアウトを設けず、Core0からの非常脱出要求を待機ループ内で監視する、で進めます。
ここはいろいろ気になるところがありますが、今は上記方針を決めて、先に進んで個別の問題が出た時点で再度検討します。

--------------------------------------

添付ファイル末尾の個別コメントを確認しました。前回までの設計レビュー内容との整合性も確認しました。

今回のコメントで特に重要なのは、以下の2点です。

- **Q5：CBIOSの変更は再アセンブルではなく、既存ディスクイメージへのバイナリパッチで対応する。**
- **Q13：非常脱出機構は基本方針のみ確定し、具体的な問題が発生した段階で詳細を検討する。**

いずれも合理的な進め方と考えます。

# **CP/Mシステム設計レビュー（第3回）**

## **1. 個別コメントに対する回答**

| 項目   | 確定内容                   | 検討結果      |
| ---- | ---------------------- | --------- |
| Q2-2 | TinyUSB FIFO格納完了までWAIT | 問題なし      |
| Q3   | PRTSTA=00h、出力破棄        | 問題なし      |
| Q4   | AUXDAT IN=1Ah、出力破棄     | 問題なし      |
| Q5   | SELDSKのバイナリパッチ         | 実現方法を後述   |
| Q7   | 未定義ポートはIN=FFh、OUT無視    | 問題なし      |
| Q9   | FLP_TRIGGER=0まで待機      | 問題なし      |
| Q11  | DMAの64 KiB境界超過はエラー     | 問題なし      |
| Q12  | Z80 RESET時にもI/O初期化     | 初期化順序に注意  |
| Q13  | 非常脱出要求を監視              | 詳細設計は後工程へ |

Q7については、これで確定です。回答漏れについてはお気になさらないでください。

## **2. Q5：SELDSKのバイナリパッチ方式**

### **2.1 方針について**

ご提案に賛成します。

今回の変更は、CBIOSの機能を追加するものではなく、使用可能なドライブを制限するものです。そのため、既存コードより短いコードで実現できる可能性が高く、バイナリパッチに適した変更と考えます。

再アセンブルを行わないことで、以下の利点があります。

- 原典のディスクイメージを最大限維持できる。
- BIOS内部のコードやデータの配置を変更しなくてよい。
- アセンブラ環境を新たに構築する必要がない。
- 変更箇所をバイト単位で明示できる。
- 原典イメージと変更後イメージの差分を容易に検証できる。

同人誌で開発経緯を説明する際にも、変更内容を明確に示せる方法です。

### **2.2 バイナリパッチの基本構想**

前回提示したコードをベースに検討します。

```
SELDSK:
        LD      HL,0000H
        LD      A,C
        CP      2
        RET     NC
        JP      SELFD
```

このコードの機械語は以下のようになります。

| オフセット | アセンブリ         | 機械語        | サイズ      |
| ----- | ------------- | ---------- | -------- |
| +0    | `LD HL,0000H` | `21 00 00` | 3        |
| +3    | `LD A,C`      | `79`       | 1        |
| +4    | `CP 2`        | `FE 02`    | 2        |
| +6    | `RET NC`      | `D0`       | 1        |
| +7    | `JP SELFD`    | `C3 LL HH` | 3        |
|       | 合計            |            | **10 B** |

`LL HH` は既存のSELFDのアドレスです。

A/Bドライブの場合は既存のフロッピー選択処理へ分岐し、それ以外はHL=0で復帰します。

SELDSK変更案。既存の正常ドライブ選択処理を再利用する。

ただし、これは現段階でのコード候補です。実際のパッチでは、さらに短い変更で済む可能性もあります。

例えば、原典のドライブ番号比較命令や条件分岐命令だけを書き換えることで実現できるならば、そちらを優先します。

### **2.3 パッチ適用時の制約**

以下をバイナリパッチの設計条件とすることを提案します。

- BIOSジャンプテーブルを変更しない。
- 既存コードおよびデータの配置を移動しない。
- SELFD以降の既存処理を可能な限り変更しない。
- DPH、DPB、TRANS、各種作業領域を変更しない。
- ディスクイメージのファイルサイズを変更しない。
- パッチ対象の元バイト列を照合してから書き換える。
- 原典ディスクイメージは上書きせず保存する。

未使用となるC/D/I/J用のDPHや作業領域も、今回はそのまま残します。メモリ節約を目的とした変更は行いません。

### **2.4 ディスクイメージ上のパッチ位置**

前回のブートローダ調査結果に基づけば、以下の対応関係になります。

| 内容                  | 値     |
| ------------------- | ----- |
| CCPのメモリアドレス         | E400h |
| BIOSのメモリアドレス        | FA00h |
| CCPのイメージ内オフセット      | 0080h |
| BIOSのイメージ内オフセット     | 1680h |
| SELDSKジャンプテーブルのアドレス | FA1Bh |
| 同ジャンプ命令のイメージ内オフセット  | 169Bh |

BIOS内のアドレスからディスクイメージ内のオフセットへの変換は、次式で計算できます。

```
image_offset = 0x1680u + (bios_address - 0xFA00u);
```

この対応関係が実際のディスクイメージでも成立することを確認したうえで、SELDSKジャンプテーブルのJP命令から実際のSELDSKのアドレスを取得できます。

**固定アドレスを推測してパッチするのではなく、既存のジャンプ命令と元コードを照合してパッチ位置を決定する方式**を採用したいと考えます。

### **2.5 パッチツールの開発**

Step 5のディスクイメージ焼き込み工程において、Pythonによる専用パッチツールを作成することを提案します。

**原典 cpm22-1.dsk**

変更せず保存

**イメージ検証**

サイズ・ハッシュ・BIOSジャンプテーブル確認

**SELDSKの解析**

実アドレスと元の機械語を確認

**バイナリパッチ**

必要最小限のバイトを書き換え

**変更結果の検証**

サイズ・差分・逆アセンブル確認

**cpm22-1-patched.dsk**

Flash焼き込み用イメージ

パッチツールのファイル名は、例えば `tools/patch_cpm_bios.py` とします。

現時点では、実際のディスクイメージのバイナリ内容を照合していないため、SELDSKの正確なアドレス、上書き可能なバイト数、パッチする機械語の最終確定は行いません。

ご指示どおり、後工程で実際のバイナリを調査して、動作するパッチコードを提示します。

## **3. Q12：Z80 RESET時の初期化**

ご回答どおり進めます。

ただし、実装時には初期化対象を次の3種類に分けます。

| 初期化対象          | 担当          | 初期化条件              |
| -------------- | ----------- | ------------------ |
| Core1内部I/Oレジスタ | Core1       | システム起動時、Z80 RESET時 |
| CDC共有制御レジスタ    | Core0/Core1 | 送受信処理の停止・整理後       |
| FLP共有制御レジスタ    | Core0/Core1 | 進行中のフロッピー処理の完了後    |

Core1内部のFDCレジスタ初期化については、独立した関数を用意します。

```
static void cpm_io_reset(void)
{
    fdc = (cpm_fdc_t) {
        .drive      = 0,
        .track      = 0,
        .sector     = 1,
        .dma_low    = 0x80,
        .dma_high   = 0,
        .status     = 0,
        .last_error = 0
    };

    console_last_rx = 0;
}
```

この関数は `io_shared[]` を操作しません。

Core1内部レジスタの初期化と、Core間通信インタフェースの初期化を分離することで、進行中の通信を不用意に破壊しない設計とします。

## **4. Q13：長時間WAIT中の非常脱出**

ご指示に賛成します。

現段階で、あらゆる異常状態を想定して非常脱出処理を完成させようとすると、まだ動作していないI/O処理やPIOとの組み合わせについて、多くの仮定を置くことになります。

そこで、今回は基本方針を確定するにとどめます。

### **4.1 現時点で確定する仕様**

- Core1の通常の待機ループにはタイムアウトを設けない。
- Core0からの非常脱出要求を監視する。
- 進行中のFlash操作を強制中断しない。
- Core間通信の途中で共有レジスタを無条件に初期化しない。
- 下位層の既存QMIタイムアウト処理は維持する。

最後の項目は重要です。Core1の待機にタイムアウトを設けないことと、QMI Flash操作のタイムアウトを廃止することは別の話です。

### **4.2 後工程に持ち越す検討事項**

| 検討項目               | 検討時期   |
| ------------------ | ------ |
| 非常脱出要求の伝達方法        | Step 1 |
| PIOのWAIT状態からの復旧    | Step 1 |
| Z80 RESETとPIO停止の順序 | Step 1 |
| USB切断時の送信要求の扱い     | Step 4 |
| FLP処理途中での非常脱出      | Step 6 |
| 共有制御レジスタの再初期化手順    | Step 6 |
| 異常系を組み合わせた総合試験     | Step 9 |

ここで注意したいのは、非常脱出機構の総合試験はStep 9ですが、そのための設計をすべてStep 9まで先送りするわけではないという点です。

各機能を実装する段階で、必要な非常脱出処理を順次追加していきます。

## **5. コンソール入力に関する残存リスク**

今回の個別コメントに対する追加質問ではありませんが、設計書に明記しておきたい事項です。

確定仕様では、CONDAT INは非ブロッキングであり、未受信時には直前の値を返します。

一方、CP/MのBIOSインタフェースとしてのCONINは、一般には文字が入力されるまで待機することが期待されます。呼び出し側が必ずCONSTを確認するとは限りません。

したがって、以下を試験項目に追加します。

| 試験項目        | 確認内容                |
| ----------- | ------------------- |
| CCPコマンド入力   | 入力文字がない状態で誤入力が発生しない |
| BDOSコンソール入力 | キー入力待ちが正常に機能する      |
| COMプログラム    | コンソール入力機能が正常に動作する   |
| 連続入力        | 文字の重複や欠落が発生しない      |

現時点では、ご指定の非ブロッキング仕様を変更しません。実際に問題が発生した場合に、CONDAT INまたはCBIOSのCONINについて再検討します。

## **6. 開発ステップの最終整理**

確定済みのStep 0～9を維持します。今回の検討結果を各工程の作業内容に反映します。

| Step | 開発内容          | 今回の追加・明確化事項              |
| ---- | ------------- | ------------------------ |
| 0    | 基本設計の確定       | 第3回設計レビュー結果の反映           |
| 1    | Core1 I/Oバス処理 | PIO、WAIT、RESET、非常脱出の基本機構 |
| 2    | CP/M用I/Oレジスタ  | 読み戻し、初期値、未実装ポート          |
| 3    | 共有制御レジスタ独立化   | `io_shared[32]` への移行     |
| 4    | TinyUSB CDC統合 | FIFO格納完了待ち、USB切断         |
| 5    | ディスクイメージ焼き込み  | SELDSKバイナリパッチツール作成・検証    |
| 6    | qmi_floppy統合  | 128 Bセクタ、DMA境界、非常脱出      |
| 7    | CP/Mコールドブート   | 原典ブートローダの実行              |
| 8    | CP/M基本機能試験    | CONIN互換性、未実装ドライブ拒否       |
| 9    | 異常系・非常脱出試験    | システム全体の復旧確認              |

## **7. 設計レビューの結論**

## **基本設計レビュー完了**

# **13 / 13**

基本設計方針確定

未回答の設計項目

**0件**

追加設計レビュー

**現時点では不要**

今回の個別コメントを受けて、新たにご判断いただく必要のある基本設計項目はありません。

SELDSKの具体的なバイナリパッチ、非常脱出シーケンス、コンソール入力の互換性については、未検証事項として各開発工程へ引き継ぎます。

これでStep 0の基本設計レビューを完了としてよいと考えます。

次は、これまでの3回の設計レビュー結果を統合した **「CP/Mシステム設計確定仕様書」** をMarkdown形式で作成し、今後の実装および同人誌執筆のベースラインとするのがよいでしょう。


> Markdownを作成してください。


これまでの3回の設計レビューを統合し、**「CP/Mシステム設計確定仕様書 Ver.1.0」** として整理します。

今後の実装時に参照する基本設計書であると同時に、同人誌執筆時のベースラインとしても利用できる構成とします。

初回の設計案と最終決定が異なる箇所については、最終決定を優先し、設計変更の経緯と判断根拠も残します。また、確定仕様と未検証事項、後工程に持ち越す詳細設計を明確に区別します。

**CP/Mシステム設計確定仕様書 Ver.1.0⁠**

Markdown形式・UTF-8・434行・約22.5 KB

## **仕様書の章立て**

| 章  | 内容              |
| -- | --------------- |
| 1  | 目的と設計コンセプト      |
| 2  | システム構成          |
| 3  | I/Oポート確定仕様      |
| 4  | 共有メモリインタフェース    |
| 5  | 仮想フロッピー仕様       |
| 6  | CP/Mメモリマップ      |
| 7  | Core1実装設計       |
| 8  | 起動方式            |
| 9  | SELDSKのバイナリパッチ  |
| 10 | RESETと非常脱出      |
| 11 | 開発ステップと完了条件     |
| 12 | 設計レビュー決定記録      |
| 13 | 未検証事項・詳細設計への引継ぎ |
| 14 | 参照資料            |

## **今回の仕様書作成におけるポイント**

- **確定仕様の一本化**：3回のレビューで変更された仕様について、最終決定を反映しました。
- **設計判断の保存**：Q1～Q13の回答結果と採用理由を一覧化しました。
- **実装への接続**：C言語コード断片、共有レジスタ一覧、ハンドシェイク、Mermaidによるシステム構成図を収録しました。
- **開発工程の明確化**：Step 0～9それぞれの目的、実装内容、完了条件を記載しました。
- **未検証事項の明示**：SELDSKの実バイナリ解析、CONINの互換性、非常脱出シーケンスなどを後工程への引継ぎ事項として整理しました。

なお、今回の作業は設計レビュー結果の統合であり、原典ソースの再取得や実バイナリ解析、コードのビルド検証は行っていません。また、実装上の補足として追加した事項についても、確定済みの設計判断と区別して記載しています。

## **現在の開発進捗**

## **CP/Mシステム開発**

Step 0～9

0

1

2

3

4

5

6

7

8

9

Step 0 — 基本設計レビュー・仕様書作成

完了

Step 1 — Core1 I/Oバス処理

次工程

Step 2 — CP/M用I/Oレジスタ実装

Step 3 — 共有制御レジスタ独立化

Step 4 — TinyUSB CDC統合

Step 5 — ディスクイメージ焼き込み

Step 6 — qmi_floppy統合

Step 7 — CP/Mコールドブート

Step 8 — CP/M基本機能試験

Step 9 — 異常系・非常脱出試験

これをもって、**Step 0：基本設計を完了**とします。

今後はこのVer.1.0を設計ベースラインとし、各開発ステップで新たな設計判断や仕様変更が生じた場合には、変更理由とともに追記していく方針がよいと考えます。同人誌の執筆時にも、当初設計と実装後の設計の違いを追跡できるようになります。

