# フロッピーインタフェースの同人誌原稿

> 最後の大物。フロッピーインタフェースの原稿案を作成してくれますか？

いよいよ最後の大物ですね。

フロッピーインタフェースについては、これまで説明してきたQMIによるFlashアクセス、Protothreadによる非同期処理、Core間インタフェース、Z80のI/Oアクセス処理を統合する部分となります。

したがって、単なるフロッピーディスクのエミュレーションの説明にとどまらず、**物理的な記憶デバイスと論理的な記憶デバイスとの間の差異を、どのようにソフトウェアによって吸収するか**という観点で説明すると、これまでの章とのつながりもよくなると思います。

章立てとしては、以下の構成を提案します。

| 節  | 内容                     |
| -- | ---------------------- |
| 1  | 仮想フロッピーディスクの概要         |
| 2  | フロッピーディスクの仕様とジオメトリ     |
| 3  | Flash上の記憶領域の割り当て       |
| 4  | フロッピーインタフェースの階層構造      |
| 5  | 論理セクタと物理セクタの変換         |
| 6  | フロッピーRead処理            |
| 7  | フロッピーWrite処理           |
| 8  | Protothreadによる非同期処理の実装 |
| 9  | 上位層とのインタフェース           |
| 10 | 排他制御と処理完了通知            |
| 11 | 異常処理とデータ保護             |
| 12 | 性能と設計上のトレードオフ          |

以下、同人誌向けの原稿案です。添付された `pt_qmi_floppy.c` および `pt_qmi_floppy.h` を実装の根拠とし、これまでの章で説明済みの内容については、なるべく重複を避けています。

# フロッピーインタフェースの実装

## 仮想フロッピーディスクの概要{id=1}

CP/Mは、プログラムやデータを格納するための外部記憶装置として、フロッピーディスクを使用することを前提としている。

本システムでは、実際のフロッピーディスクドライブを接続する代わりに、RP2350に接続されたシリアルFlashメモリの一部をフロッピーディスクの記憶領域として使用する。

Z80上で動作するCP/Mからは、通常のフロッピーディスクと同様に、ドライブ、トラック、セクタを指定してデータの読み出しおよび書き込みを行うことができる。

一方、RP2350側では、これらのアクセス要求をシリアルFlashメモリに対するRead、Erase、Program操作に変換する。

本書では、このように実際のフロッピーディスクを使用することなく、別の記憶デバイスによってフロッピーディスクの機能を実現したものを、仮想フロッピーディスクと呼ぶこととする。

<figire>
<img src="img2/030-virtual-floppy-on-serial-flash.svg"/>
<figcaption>
図1　シリアルFlashメモリによる仮想フロッピーディスクの実現
</figcaption>
</figure>

フロッピーインタフェースの主な役割は、以下のとおりである。

- 複数の仮想フロッピーディスクの管理
- 論理セクタ番号からFlashアドレスへの変換
- Flashの消去単位とフロッピーディスクのアクセス単位の差異の吸収
- Read、Erase、Program操作の組み合わせによるセクタ書き込みの実現
- Flashアクセス処理の非同期化
- アクセス範囲の検査、排他制御および異常処理

これらの機能を、`pt_qmi_floppy.c` を中心とするフロッピーアクセス層によって実現している。

## フロッピーディスクの仕様とジオメトリ{id=2}

### フロッピーディスクの記憶構造{id=2-1}

一般的なフロッピーディスクでは、記憶領域はトラック、ヘッドおよびセクタによって構成される。

このような記憶領域の構成を、ディスクジオメトリ（Disk Geometry）と呼ぶ。

<figure>
<img src="img2/031-floppy-physical-structure.svg"/>
<figcaption>
図2　フロッピーディスクの物理的な記憶構造（トラック数、セクタ数は説明用）
</figcaption>
</figure>

本システムで使用するシリアルFlashメモリには、物理的なトラックやヘッドという概念は存在しない。

そこで、上位層でトラック番号およびセクタ番号を論理ブロック番号（LBA：Logical Block Address）に変換し、フロッピーアクセス層ではLBAによって記憶領域を指定する方式を採用した。

例えば、IBM 3740形式に相当するフロッピーディスクのジオメトリは以下のとおりである。

| 項目            | 仕様         |
| ------------- | ---------- |
| トラック数         | 77         |
| ヘッド数          | 1          |
| 1トラック当たりのセクタ数 | 26         |
| 1セクタ当たりのバイト数  | 128        |
| 総セクタ数         | 2,002      |
| 総記憶容量         | 256,256バイト |

この形式は、CP/Mで広く使用されてきた8インチフロッピーディスクの形式の一つである。

### LBAによるセクタの指定{id=2-2}

トラック番号を0から、セクタ番号を1から始まるものとすると、LBAは以下の式によって求められる。

\\[ LBA=Track\times SPT+(Sector-1) \\]

ここで、SPTは1トラック当たりのセクタ数（Sectors Per Track）である。

例えば、1トラック当たり26セクタの場合は以下のようになる。

| Track | Sector | LBA  |
| ----- | ------ | ---- |
| 0     | 1      | 0    |
| 0     | 2      | 1    |
| 0     | 26     | 25   |
| 1     | 1      | 26   |
| 1     | 26     | 51   |
| 76    | 26     | 2001 |

フロッピーアクセス層では、トラック数や1トラック当たりのセクタ数を意識する必要はない。

この層が管理するのは、ドライブ番号、論理セクタサイズおよびLBAである。

これによって、CP/M固有のディスクジオメトリに依存しないフロッピーアクセス機能を実現している。

なお、CP/Mのセクタスキューによるセクタ番号の変換はCBIOS側の役割であり、この層では変換後のセクタ番号をもとに算出されたLBAを扱う。

## Flash上の記憶領域の割り当て{id=3}

### ドライブの記憶領域{id=3-1}

本システムでは、4MiBのシリアルFlashメモリの上位アドレス領域に、仮想フロッピーディスクの記憶領域を割り当てている。

Drive AおよびDrive Bの領域をそれぞれ256KiBとする。

<figure>
<img src="img2/032-flash-memory-map.svg"/>
<figcaption>
図3　Flashメモリ上の仮想フロッピー領域（領域の高さは容量に比例しない）
</figcaption>
</figure>


| 領域      | 開始アドレス   | 最終アドレス   | 容量     |
| ------- | -------- | -------- | ------ |
| Drive A | 0x380000 | 0x3BFFFF | 256KiB |
| Drive B | 0x3C0000 | 0x3FFFFF | 256KiB |

各ドライブの開始アドレスは固定値として直接記述するのではなく、Flashメモリの全容量および各ドライブに割り当てる容量から、初期化時に算出する。

これによって、Flash容量やドライブ容量の変更に対応しやすい構成としている。

### ディスク管理情報の格納{id=3-2}

仮想フロッピーディスクでは、ディスクイメージのデータだけでなく、ディスクイメージの有効性やファイルサイズ、ファイル名などを管理するための情報が必要となる。

そこで、各ドライブの記憶領域の末尾にディスク管理情報（Disk Metadata）を格納する領域を確保している。

管理情報の領域は32バイトである。

<figure>
<img src="img2/033-disc-management-info.svg"/>
<figcaption>
図4　ディスク管理情報の配置（論理セクタサイズ128バイトの場合、模式図）
</figcaption>
</figure>

フロッピーアクセス層では、管理情報と重複する論理セクタをアクセス可能な領域から除外する。

アクセス可能な論理セクタ数は以下の式によって求める。

\\[ N\_{\mathrm{sector}}= \left\lfloor \frac{C\_{\mathrm{drive}}-C\_{\mathrm{metadata}}} {S\_{\mathrm{sector}}} \right\rfloor \\]

各ドライブの容量を256KiBとした場合、アクセス可能な容量は以下のようになる。

| 項目         | 128Bセクタ   | 256Bセクタ   |
| ---------- | --------- | --------- |
| ドライブ割り当て容量 | 262,144 B | 262,144 B |
| 管理情報       | 32 B      | 32 B      |
| アクセス可能セクタ数 | 2,047     | 1,023     |
| 最大LBA      | 2,046     | 1,022     |
| アクセス可能容量   | 262,016 B | 261,888 B |
| 未使用領域      | 96 B      | 224 B     |

128バイトセクタの場合、CP/Mの256,256バイトのディスクイメージを格納するために必要な2,002セクタを十分に確保できる。

なお、ここで算出している容量はフロッピーアクセス層が提供できる最大容量であり、CP/Mが実際に使用するディスク容量とは区別される。

## フロッピーインタフェースの階層構造{id=4}

### 機能の階層化{id=4-1}

フロッピーディスクへのアクセス処理を、以下のように階層化している。

<figure>
<img src="img2/034-floppy-access-structure.svg"/>
<figcaption>
図5　仮想フロッピーアクセス処理の階層構造（要求・応答の経路）
</figcaption>
</figure>

各階層の役割を以下に示す。

| 階層           | 主な役割               | アドレスの表現            |
| ------------ | ------------------ | ------------------ |
| CP/M CBIOS   | CP/Mのディスクアクセス要求の処理 | Track、Sector       |
| FDCエミュレーション  | Z80のI/Oポートアクセスの処理  | Drive、Track、Sector |
| Core間インタフェース | 処理要求と処理結果の受け渡し     | Drive、LBA、Buffer   |
| フロッピーアクセス層   | 論理セクタの読み書き         | Drive、LBA          |
| Flashアクセス層   | Flashの物理的な操作       | Flashアドレス          |
| QMI          | SPI通信の実行           | コマンド、アドレス、データ      |

フロッピーアクセス層では、上位層に対して論理セクタ単位のRead／Write機能を提供し、下位層に対してはFlashのRead／Erase／Program機能を使用する。

上位層はFlashの消去単位やページサイズを意識する必要がなく、下位層はCP/Mのディスクジオメトリを意識する必要がない。

このように、**フロッピーアクセス層は、論理的な記憶装置と物理的な記憶デバイスとの間の変換を担当する層である。**

### フロッピーアクセス層の独立性{id=4-2}

フロッピーアクセス層のインタフェースをDrive、LBA、Bufferという形式にしたことによって、この機能はCP/Mからのアクセスだけでなく、他の用途にも利用することができる。

本システムでは、ブートモニタによるディスクイメージの転送や、仮想フロッピーディスクの動作確認にも論理セクタアクセス機能を利用できる構成としている。

CP/M固有の処理をフロッピーアクセス層に持ち込まないことが、機能の再利用性を高めるうえで重要となる。

## 論理セクタと物理セクタの変換{id=5}

### アクセス単位の違い{id=5-1}

フロッピーディスクとシリアルFlashメモリとでは、データをアクセスする際の単位が異なる。

| 記憶デバイス    | 操作      | アクセス単位        |
| --------- | ------- | ------------- |
| 仮想フロッピー   | Read    | 128 Bまたは256 B |
| 仮想フロッピー   | Write   | 128 Bまたは256 B |
| シリアルFlash | Read    | バイト単位         |
| シリアルFlash | Erase   | 4 KiB         |
| シリアルFlash | Program | 最大256 B／ページ   |

特に問題となるのは、フロッピーディスクのWrite単位とFlashのErase単位の違いである。

フロッピーディスクでは128バイトのデータを自由に書き換えることができる。

一方、Flashメモリでは、Program操作によってビットを1から0に変更することはできるが、0から1に変更するためにはErase操作が必要となる。

しかも、Erase操作は4KiB単位で行われる。

したがって、128バイトの論理セクタを書き換える場合であっても、その論理セクタが含まれる4KiBの記憶領域全体を考慮しなければならない。

本書では、両者を区別するために、以下の用語を使用する。

| 用語            | 意味                        |
| ------------- | ------------------------- |
| 論理セクタ         | 仮想フロッピーディスクのアクセス単位        |
| 物理セクタ（消去ブロック） | Flashメモリの4KiBの消去単位        |
| ページ           | Flashメモリの256バイトのProgram単位 |

<figure>
<img src="img2/035-flash-sector-page-and-floppy-logical-sector.svg"/>
<figcaption>
図6　Flash物理セクタ、ページおよびフロッピー論理セクタの関係
</figcaption>
</figure>

128バイトセクタの場合、1個のFlash物理セクタには32個の論理セクタが含まれる。

256バイトセクタの場合には、16個の論理セクタが含まれる。

### Flashアドレスの算出{id=5-2}

フロッピーアクセス層では、ドライブ番号およびLBAから、アクセス対象となるFlashアドレスを算出する。

\\[ Address=DriveBase+LBA\times SectorSize \\]

さらに、このアドレスから以下の二つの値を算出する。

- アクセス対象の論理セクタを含む物理セクタの先頭アドレス
- 物理セクタ内における論理セクタのオフセット

物理セクタのサイズは4096バイトであり、2のべき乗であるため、ビット演算によって物理セクタの先頭アドレスを算出することができる。

```c
pt->address = drive_base[drive] + lba * sector_size[drive];
pt->erase_address = pt->address & ~(SECTOR_SIZE - 1u);
pt->offset = pt->address - pt->erase_address;
```

これらの値は、フロッピーアクセス要求を受け付ける際に算出し、Protothreadのコンテキストに保持しておく。

pt_qmi_floppy(3).c



### アドレス変換の具体例

ドライブ

Drive ADrive B

論理セクタサイズ

128 B256 B

LBA（0～2046）

Drive Base

**0x380000**

Flash Address

**0x381580**

Erase Address

**0x381000**

Offset

**0x580（1408 B）**

例えば、Drive AのLBA=43、論理セクタサイズ128バイトの場合、アクセス対象のFlashアドレスは0x381580となる。

この論理セクタを含む物理セクタの先頭アドレスは0x381000であり、物理セクタ内のオフセットは0x580となる。

### ワークバッファ{id=5-3}

論理セクタと物理セクタとのアクセス単位の差異を吸収するために、RP2350の内部SRAM上に4KiBのワークバッファを用意する。

```c
static uint8_t work_buffer[SECTOR_SIZE];
```

このワークバッファには、Flashの物理セクタ1個分のデータを格納することができる。

Read処理およびWrite処理は、このワークバッファを介して行う。

本システムでは、ワークバッファをドライブごとに用意するのではなく、二つのドライブで共用している。

フロッピーアクセス要求を同時に一つだけ受け付ける構成としているため、一つのワークバッファで処理することが可能である。

## フロッピーRead処理{id=6}

### Read処理の基本原理{id=6-1}

フロッピーディスクのRead要求を受け付けると、対象となる論理セクタを含むFlash物理セクタ全体をワークバッファに読み出す。

次に、ワークバッファから対象となる論理セクタのデータを取り出し、上位層から指定されたバッファにコピーする。

<figure>
<img src="img2/037-floppy-read-data-flow.svg"/>
<figcaption>
図7　フロッピーRead処理におけるデータの流れ
</figcaption>
</figure>

Read処理は、FlashのRead操作とSRAM上でのデータコピーによって実現することができる。

Erase操作やProgram操作は必要ない。

### Read処理の実装{id=6-2}

ProtothreadによるRead処理の本体を以下に示す。

```c
static void pt_qmi_floppy_read_poll_body(void) {
    PT_BEGIN(pt);

    if (load_command() != FLOPPY_CMD_READ)
        return;

    pt->error = 0;

    PT_WAIT_UNTIL_L(pt, lower_read(pt->erase_address), FLOPPY_READ_4K);

    if (pt->error)
        goto finalize;

    memcpy(pt->buffer, &work_buffer[pt->offset], sector_size[pt->drive]);

finalize:
    finish();
    PT_END(pt);
}
```

リスト1　フロッピーRead処理の実装（pt_qmi_floppy.c）

`lower_read()` によって、Flashアクセス層に4KiBのRead要求を発行する。

Read処理が終了するまで、Protothreadは実行を中断する。

Read処理が正常に終了すると、`memcpy()` によって必要な論理セクタのデータを上位層から指定されたバッファにコピーする。

Read処理中にエラーが発生した場合には、データコピーを行うことなく完了処理に移行する。

pt_qmi_floppy(3).c



### Read処理の最適化の余地{id=6-3}

シリアルFlashメモリのRead操作は、Erase操作とは異なり、4KiB単位で行う必要はない。

したがって、Read処理については、対象となる論理セクタの128バイトまたは256バイトだけをFlashから直接読み出すことも可能である。

本実装では、Read処理とWrite処理で下位層のRead処理およびワークバッファを共通化し、4KiB単位の読み出しを行っている。

処理構造を単純化できる一方で、必要以上のデータをFlashから読み出すことになる。

これは、今後Read性能を改善する際の検討項目の一つである。

## フロッピーWrite処理{id=7}

### Read-Modify-Write方式{id=7-1}

フロッピーディスクのWrite処理では、対象となる論理セクタのデータだけを書き換え、他の論理セクタのデータを保持する必要がある。

しかし、FlashメモリのErase操作を実行すると、対象となる4KiBの物理セクタのデータはすべて消去される。

そこで、以下の手順によってWrite処理を実現する。

1. 対象となる物理セクタの4KiBのデータをワークバッファに読み出す。
2. ワークバッファ内の対象となる論理セクタのデータを書き換える。
3. Flashの物理セクタをEraseする。
4. ワークバッファの4KiBのデータをFlashに書き戻す。

このような処理方式をRead-Modify-Write（RMW）方式と呼ぶ。

<figure>
<img src="img2/038-read-modify-write-in-virtual-floppy.svg"/>
<figcaption>
図8　Read-Modify-Writeによる論理セクタの書き換え（ブロックの分割数は模式的なもの）
</figcaption>
</figure>

この方式では、対象となる論理セクタ以外のデータをワークバッファに保持しておき、Erase操作後に対象論理セクタの新しいデータとともにFlashに書き戻す。

これによって、FlashのErase単位よりも小さい論理セクタ単位の書き換えを実現することができる。

### Program処理の分割{id=7-2}

Flashメモリの物理セクタは4KiBであるが、1回のPage Program操作で書き込むことのできるデータ量は最大256バイトである。

したがって、4KiBのデータを書き戻すためには、16回のPage Program操作を実行する必要がある。

$$ 4096\div256=16 $$

<figure>
<img src="img2/039-4kb-writeback-with-16-time-page-program.svg"/>
<figcaption>
図9　16回のPage Program操作による4KiBの書き戻し
</figcaption>
</figure>

各Page Program操作の終了を確認してから、次のPage Program操作を開始する。

この処理は、Protothreadの中で繰り返し処理として記述することができる。

### Write処理の実装{id=7-3}

Write処理の本体を以下に示す。

```c
static void pt_qmi_floppy_write_poll_body(void) {
    PT_BEGIN(pt);

    if (load_command() != FLOPPY_CMD_WRITE)
        return;

    pt->error = 0;

    PT_WAIT_UNTIL_L(pt, lower_read(pt->erase_address), FLOPPY_WRITE_READ_4K);

    if (pt->error)
        goto finalize;

    memcpy(&work_buffer[pt->offset], pt->buffer, sector_size[pt->drive]);

    PT_WAIT_UNTIL_L(pt, lower_erase(pt->erase_address), FLOPPY_WRITE_ERASE_4K);

    if (pt->error)
        goto finalize;

    pt->page_offset = 0;

    while (pt->page_offset < SECTOR_SIZE) {
        PT_WAIT_UNTIL_L(pt, lower_program(pt->erase_address, pt->page_offset), FLOPPY_WRITE_PROGRAM_PAGE);

        if (pt->error)
            goto finalize;

        pt->page_offset += PAGE_SIZE;
    }

finalize:
    finish();
    PT_END(pt);
}
```

リスト2　フロッピーWrite処理の実装（pt_qmi_floppy.c）

このコードは、先に説明したRead-Modify-Writeの処理手順を、そのままC言語のプログラムとして記述したような構造となっている。

FlashのRead、EraseおよびProgram操作のそれぞれにおいて、`PT_WAIT_UNTIL_L()` によって処理の完了を待つ。

いずれかの処理でエラーが発生した場合には、それ以降の処理を行わず、共通の完了処理に移行する。

pt_qmi_floppy(3).c



## Protothreadによる非同期処理の実装{id=8}

### Protothreadの階層化{id=8-1}

前章では、FlashのRead、Erase、Program操作をProtothreadによって非同期化した。

フロッピーアクセス層では、これらの非同期処理を組み合わせることによって、さらに上位の非同期処理を構成している。

<figure>
<img src="img2/040-two-layer-protothread-collaboration.svg"/>
<figcaption>
図10　上下二階層のProtothreadによる協調動作（メインループの概念図）
</figcaption>
</figure>

フロッピーアクセス層のProtothreadは、Flashアクセス層に処理要求を発行し、その処理が終了するまで実行を中断する。

一方、Flashアクセス層のProtothreadは、QMIやFlashメモリの状態に応じて実行を中断する。

どちらのProtothreadも、待ち時間中にCPUを占有しない。

Core0のメインループは、それぞれのpoll関数を繰り返し呼び出すことによって、両方の処理を進行させる。

この間、USB CDCのサービス処理なども継続して実行することができる。

### 下位層とのインタフェース{id=8-2}

Flashアクセス層への要求発行および処理完了の確認を行うために、以下の補助関数を用意している。

| 補助関数              | 下位層の操作       |
| ----------------- | ------------ |
| `lower_read()`    | 4KiBのRead    |
| `lower_erase()`   | 4KiBのErase   |
| `lower_program()` | 256BのProgram |

これらの補助関数は、下位層の非同期インタフェースと上位層のProtothreadとの間を接続する役割を持つ。

`lower_read()` の実装を以下に示す。

```c
static bool lower_read(uint32_t address) {
    if (!pt->lower_issued) {
        if (!pt_issue_ready())
            return false;

        if (!pt_issue_read(address, work_buffer, SECTOR_SIZE)) {
            pt->error = PT_FLOPPY_RESULT_ISSUE;
            return true;
        }

        pt->lower_issued = 1;
        return false;
    }

    if (!pt_is_done())
        return false;

    if (pt_error_code())
        pt->error = PT_FLOPPY_RESULT_FLASH;

    pt->lower_issued = 0;
    return true;
}
```

リスト3　下位Flashアクセス層とのインタフェース

`PT_WAIT_UNTIL_L()` の条件式は、Protothreadが再開されるたびに評価される。

したがって、条件式に記述された `lower_read()` は繰り返し呼び出されることになる。

ここで、単純に下位層へのRead要求を発行すると、同一の要求が何度も発行されてしまう。

そこで、`lower_issued` という状態変数を使用し、要求を発行済みであるか否かを管理している。

<figure>
<img src="img2/041-state-transition-in-lower_read.svg"/>
<figcaption>
図11　lower_read()による要求発行と完了待ちの状態遷移
</figcaption>
</figure>

`lower_read()` の戻り値は、Read処理の成功または失敗を表すものではない。

| 戻り値   | 意味           |
| ----- | ------------ |
| false | 処理を継続する必要がある |
| true  | 待機を終了してよい    |

処理の成功または失敗は、別途 `pt->error` によって判断する。

この点は、Protothreadの条件式として補助関数を使用する際の重要なポイントである。

エラーが発生した場合に `false` を返してしまうと、Protothreadはその条件が成立するまで待機し続けることになる。

したがって、エラーが発生した場合も `true` を返し、Protothreadを待機状態から復帰させる。その後、エラー情報を確認して共通の完了処理に移行する。

pt_qmi_floppy(3).c



### Protothreadによって隠蔽される状態遷移{id=8-3}

Write処理を、Protothreadを使用せずに状態遷移として記述した場合、少なくとも以下のような状態を管理する必要がある。

<figure>
<img src="img2/042-two-type-of-implementations.svg"/>
<figcaption>
図12　状態遷移による実装とProtothreadによる実装の対応（異常系省略）
</figcaption>
</figure>

実際には、これらの状態に加えて、異常処理への遷移や下位層の要求受付待ちなども必要となる。

Protothreadを使用することによって、処理の本体をRead-Modify-Writeの手順に沿って記述することができる。

状態遷移そのものがなくなったわけではない。

状態遷移の管理をProtothreadのマクロおよび補助関数の内部に隠蔽することによって、プログラムの記述を単純化している。

特に、16回のPage Program操作を通常の `while` 文によって記述できる点は、Protothreadの利点がよく現れている部分である。

### コンテキストの管理{id=8-4}

Protothreadでは、処理を中断して呼び出し元に戻るため、通常の関数のローカル変数によって中断前の状態を保持することはできない。

そこで、フロッピーアクセス処理に必要な情報をコンテキスト構造体に保持する。

```c
struct pt_context {
    int line;
    int command;
    int error;
    int done;

    int drive;
    uint32_t lba;
    uint8_t *buffer;

    uint32_t address;
    uint32_t erase_address;
    uint32_t offset;

    uint32_t page_offset;
    int lower_issued;
};
```

リスト4　フロッピーアクセス層のコンテキスト構造体

| メンバ           | 役割               |
| ------------- | ---------------- |
| line          | Protothreadの再開位置 |
| command       | 実行中のコマンド         |
| error         | エラー情報            |
| done          | 処理完了フラグ          |
| drive         | 対象ドライブ           |
| lba           | 論理セクタ番号          |
| buffer        | 上位層のデータバッファ      |
| address       | 論理セクタのFlashアドレス  |
| erase_address | 物理セクタの先頭アドレス     |
| offset        | 物理セクタ内のオフセット     |
| page_offset   | Program処理中のページ位置 |
| lower_issued  | 下位層への要求発行状態      |

例えば、Write処理における `page_offset` は、Page Program操作の完了待ちによって処理が中断されても、その値を保持しておく必要がある。

このため、通常のローカル変数ではなく、コンテキスト構造体のメンバとして定義している。

pt_qmi_floppy(3).c



## 上位層とのインタフェース{id=9}

### APIの構成{id=9-1}

フロッピーアクセス層は、上位層に対して以下のAPIを提供している。

```c
bool pt_qmi_floppy_init(void);

bool pt_issue_floppy_read(int drive, uint32_t lba, uint8_t *buffer);
bool pt_issue_floppy_write(int drive, uint32_t lba, uint8_t *buffer);

bool pt_floppy_issue_ready(void);
bool pt_floppy_is_done(void);
int pt_floppy_error_code(void);

void pt_qmi_floppy_read_poll(void);
void pt_qmi_floppy_write_poll(void);
void pt_qmi_floppy_poll(void);
```

リスト5　フロッピーアクセス層のAPI（pt_qmi_floppy.h）

| API                          | 機能                    |
| ---------------------------- | --------------------- |
| `pt_qmi_floppy_init()`       | ドライブ構成の初期化            |
| `pt_issue_floppy_read()`     | Read要求の発行             |
| `pt_issue_floppy_write()`    | Write要求の発行            |
| `pt_floppy_issue_ready()`    | 新規要求の受付可能状態の確認        |
| `pt_floppy_is_done()`        | 処理完了状態の確認             |
| `pt_floppy_error_code()`     | エラー情報の取得およびクリア        |
| `pt_qmi_floppy_read_poll()`  | Read処理の進行             |
| `pt_qmi_floppy_write_poll()` | Write処理の進行            |
| `pt_qmi_floppy_poll()`       | 実行中の処理に応じたpoll関数の呼び出し |

これらのAPIは、前章で説明したFlashアクセス層のAPIとほぼ同じ構成となっている。

要求の発行と処理の進行、処理結果の取得を分離した非同期型のインタフェースである。

pt_qmi_floppy.h



### 初期化処理{id=9-2}

初期化処理では、各ドライブについて以下の情報を確定する。

- 論理セクタサイズ
- アクセス可能な論理セクタ数
- Flash上のドライブ開始アドレス
- 初期化時の論理セクタサイズ

ここで、`drive_size[]` はドライブのバイト容量ではなく、アクセス可能な論理セクタ数を表していることに注意する。

初期化時には、ドライブ容量および論理セクタサイズの整合性、Flashの物理セクタ境界との整合性、Flashの有効アドレス範囲などを検査する。

また、初期化時の論理セクタサイズを別途保存し、初期化後に論理セクタサイズだけが変更された状態でアクセス要求が発行されることを防いでいる。

pt_qmi_floppy(3).c



### 要求発行時の処理{id=9-3}

Read要求およびWrite要求は、共通の `issue()` 関数によって受け付ける。

この関数では、アクセス要求の妥当性を確認した後、処理に必要な情報をコンテキストに設定する。

その後、処理開始を示すコマンドを公開する。

```c
pt->drive = drive;
pt->lba = lba;
pt->buffer = buffer;

pt->address = drive_base[drive] + lba * sector_size[drive];
pt->erase_address = pt->address & ~(SECTOR_SIZE - 1u);
pt->offset = pt->address - pt->erase_address;

pt->page_offset = 0;
pt->lower_issued = 0;
pt->line = 0;

__atomic_store_n(&pt->error, 0, __ATOMIC_RELAXED);
__atomic_store_n(&pt->done, 0, __ATOMIC_RELEASE);

store_command(command);
```

重要な点は、処理に必要な情報をすべて設定した後、最後に `command` を設定していることである。

この処理順序によって、要求を受け付ける側が、コンテキストの設定途中の状態で処理を開始することを防いでいる。

これは、先に説明したCore間インタフェースにおけるイベント変数の公開順序と同じ考え方である。

### poll関数{id=9-4}

Core0のメインループからは、以下の関数を繰り返し呼び出す。

```c
void pt_qmi_floppy_poll(void) {
    switch (load_command()) {
    case FLOPPY_CMD_READ:
        pt_qmi_floppy_read_poll();
        break;

    case FLOPPY_CMD_WRITE:
        pt_qmi_floppy_write_poll();
        break;

    default:
        break;
    }
}
```

この関数は、現在実行中のコマンドに応じてRead処理またはWrite処理を進行させる。

要求が発行されていない場合には、何も処理を行わずに呼び出し元に戻る。

また、処理中であっても、下位層の処理完了待ちなどが発生した場合には、Protothreadによって呼び出し元に戻る。

したがって、Core0のメインループはフロッピーアクセス処理の終了を待つ必要がない。

## 排他制御と処理完了通知{id=10}

### Flashアクセスの所有権{id=10-1}

本システムでは、フロッピーアクセス機能以外にも、Flashメモリに直接アクセスするRaw Flashサービスが存在する。

両方のサービスから同時にFlashアクセス要求が発行されると、下位層の処理が競合する可能性がある。

特にフロッピーWrite処理は、Read、Erase、16回のProgramという複数のFlash操作から構成される。

個々のFlash操作だけを排他制御しても、Read-Modify-Write処理全体の整合性を保証することはできない。

例えば、フロッピーアクセス層が物理セクタのデータを読み出した後、別のサービスが同じ物理セクタを書き換えた場合、その変更内容はワークバッファに反映されない。

その後、フロッピーアクセス層がワークバッファの内容を書き戻すと、別のサービスによる変更が失われる。

<figure>
<img src="img2/043-flash-access-ownership.svg"/>
<figcaption>
図13　Flash操作単位の排他制御とフロッピーアクセス単位の排他制御の違い
</figcaption>
</figure>

そこで、本システムではFlashアクセスの所有権（Ownership）という概念を導入している。

フロッピーアクセス要求を受け付ける際に、Flashアクセスの所有権を取得する。

```c
if (!flash_owner_try_acquire(FLASH_OWNER_FLOPPY))
    return false;
```

所有権を取得できなかった場合には、要求を受け付けない。

所有権を取得した場合には、フロッピーアクセス処理全体が終了するまで、その所有権を保持する。

この間、他のサービスからのFlashアクセス要求は受け付けない。

これによって、Read-Modify-Write処理全体の排他性を保証する。

### 二つの完了状態{id=10-2}

フロッピーアクセス層では、処理完了を表す状態と、新しい要求を受け付けることのできる状態を区別している。

```c
bool pt_floppy_issue_ready(void) {
    return load_command() == FLOPPY_CMD_NONE;
}

bool pt_floppy_is_done(void) {
    return __atomic_load_n(&pt->done, __ATOMIC_ACQUIRE) != 0;
}
```

`done` は、データ転送およびエラー情報の確定が終了したことを示す。

一方、`command == FLOPPY_CMD_NONE` は、Protothreadの終了処理やFlashアクセスの所有権の解放も含めて、コンテキストを再利用できる状態になったことを示す。

この二つの状態は、厳密には同じタイミングで成立するわけではない。

<figure>
<img src="img2/044-finish-notification-and-reuse-timing.svg"/>
<figcaption>
図14　処理完了通知とコンテキスト再利用許可のタイミング（概念図）
</figcaption>
</figure>

上位層が `done` の設定だけを確認して新しい要求を発行すると、前回のProtothreadの終了処理が残っている状態でコンテキストを上書きしてしまう可能性がある。

この問題を防ぐために、処理完了と要求受付可能状態を区別している。

### 処理完了の公開順序{id=10-3}

Protothreadの本体では、以下の関数によって処理完了を通知する。

```c
static void finish(void) {
    __atomic_store_n(&pt->done, 1, __ATOMIC_RELEASE);
}
```

しかし、この時点ではまだ `PT_END()` による終了処理や、poll関数のラッパーによる統計情報の更新処理などが残っている。

そこで、poll関数のラッパーにおいて、これらの処理がすべて終了した後、以下の処理を実行する。

```c
if (__atomic_load_n(&pt->done, __ATOMIC_ACQUIRE)) {
    if (!flash_owner_release(FLASH_OWNER_FLOPPY)) {
        panic("Floppy owner release failed");
    }

    store_command(FLOPPY_CMD_NONE);
}
```

Flashアクセスの所有権を解放した後、最後に `command` をクリアする。

これによって、新しい要求の受付を許可する。

**処理の完了を通知することと、処理に使用した資源を再利用可能にすることとは、区別して考える必要がある。**

これは、非同期処理の実装において重要な設計上のポイントである。

pt_qmi_floppy(3).c

pt_qmi_floppy(3).c



## 異常処理とデータ保護{id=11}

### アクセス要求の妥当性検査{id=11-1}

Flashメモリに対するErase操作やProgram操作は、誤ったアドレスに対して実行すると、他のドライブのデータやRP2350のプログラムを破壊する可能性がある。

したがって、アクセス要求を受け付ける際に、その妥当性を検査することが重要となる。

本システムでは、以下の関数によってアクセス要求の妥当性を検査している。

```c
static bool valid_request(int drive, uint32_t lba, const uint8_t *buffer) {
    return __atomic_load_n(&initialized, __ATOMIC_ACQUIRE) && buffer &&
           drive >= 0 && drive < NUM_DRIVE &&
           sector_size[drive] == initialized_sector_size[drive] &&
           lba < drive_size[drive];
}
```

検査内容は以下のとおりである。

| 検査項目               | 目的                   |
| ------------------ | -------------------- |
| 初期化済みであること         | 未確定のドライブ構成によるアクセスの防止 |
| バッファがNULLでないこと     | 無効なポインタによるアクセスの防止    |
| ドライブ番号が有効であること     | 配列の範囲外アクセスの防止        |
| セクタサイズが初期化時と一致すること | アドレス変換の不整合の防止        |
| LBAが有効範囲内であること     | ドライブ領域外へのアクセスの防止     |

なお、この関数では、バッファがNULLでないことは検査しているが、バッファの実際の容量や有効なメモリ領域に含まれるかどうかまでは検査していない。

これらについては、上位層が保証する必要がある。

### エラー処理の共通化{id=11-2}

フロッピーアクセス層では、以下の結果コードを定義している。

```c
typedef enum {
    PT_FLOPPY_RESULT_OK      = 0,
    PT_FLOPPY_RESULT_INVALID = 1,
    PT_FLOPPY_RESULT_ISSUE   = 2,
    PT_FLOPPY_RESULT_FLASH   = 3
} pt_floppy_result_t;
```

| 結果コード   | 意味                 |
| ------- | ------------------ |
| OK      | 正常終了               |
| INVALID | 無効な要求を表すための定義      |
| ISSUE   | 下位層への要求発行失敗        |
| FLASH   | 下位Flashアクセス処理でのエラー |

本実装では、無効なアクセス要求や所有権取得の失敗など、要求受付時に検出した異常については、要求発行関数が `false` を返すことによって通知する。

一方、要求受付後に発生した異常については、コンテキストのエラー情報に記録する。

Read処理およびWrite処理では、エラーを検出した場合、共通の完了処理に移行する。

```c
if (pt->error)
    goto finalize;
```

正常終了の場合も異常終了の場合も、同じ完了通知および資源解放の処理を実行する。

これによって、異常終了時にFlashアクセスの所有権が解放されないなどの問題を防いでいる。

### ディスク管理情報の保護{id=11-3}

各ドライブの末尾にはディスク管理情報が格納されている。

この管理情報を含む物理セクタ内には、アクセス可能な論理セクタも存在する。

例えば、Drive Bの論理セクタサイズが128バイトの場合、最終物理セクタの構成は以下のようになる。

<figure>
<img src="img2/045-disk-management-info-protection.svg"/>
<figcaption>
図15　最終物理セクタにおける論理セクタとディスク管理情報の共存
</figcaption>
</figure>

最終有効論理セクタを書き換える場合、Erase操作によってディスク管理情報も一時的に消去される。

しかし、Read-Modify-Write方式では、ディスク管理情報を含む4KiBのデータ全体をワークバッファに保持している。

ワークバッファのうち、対象となる論理セクタの部分だけを書き換え、その他の部分をそのままFlashに書き戻す。

したがって、処理が正常に終了すれば、ディスク管理情報は保持される。

開発時には、この境界部分の動作を確認するために、128バイトセクタおよび256バイトセクタのそれぞれについて、最終有効論理セクタへのWrite処理を対象とする回帰テスト用の保護機構を実装している。

このテストでは、要求受付時だけでなく、実際にErase操作およびProgram操作を発行する直前にも、対象アドレスを独立して検査する。

誤ったテストコードによって、他の記憶領域が破壊されることを防ぐためである。

pt_qmi_floppy(3).c



### Write処理の途中で異常が発生した場合{id=11-4}

Read-Modify-Write方式には、注意すべき点がある。

Read処理中に異常が発生した場合には、Flashの内容は変更されていない。

一方、Erase操作を開始した後に異常が発生した場合には、Flashの内容が失われている可能性がある。

| 異常発生箇所      | Flash上のデータへの影響     |
| ----------- | ------------------ |
| 要求受付時       | 変更なし               |
| Read処理中     | 変更なし               |
| ワークバッファの更新時 | 変更なし               |
| Erase処理中    | データが不定となる可能性       |
| Program処理中  | 一部のみ書き戻された状態となる可能性 |

特にErase操作後に電源が遮断された場合、SRAM上のワークバッファの内容も失われるため、元のデータを復元することはできない。

また、書き換え対象の論理セクタだけでなく、同じ物理セクタに含まれる他の論理セクタやディスク管理情報にも影響が及ぶ可能性がある。

本システムのRead-Modify-Write方式は、正常な処理において他の論理セクタのデータを保持するものであり、電源遮断時のデータ保護や書き込みの原子性を保証するものではない。

これらを保証するためには、予備領域を使用した書き込み方式、ジャーナリング、コピーオンライトなどの仕組みが別途必要となる。

## 性能と設計上のトレードオフ{id=12}

### フロッピーアクセスに要する時間{id=12-1}

前章で説明したFlashアクセスの実測時間をもとに、フロッピーアクセスに要する時間を見積もる。

| Flash操作 | 処理単位         | 所要時間     |
| ------- | ------------ | -------- |
| Read    | 4 KiB        | 約8.8 ms  |
| Erase   | 4 KiB        | 約53 ms   |
| Program | 256 B        | 約1.31 ms |
| Program | 4 KiB（16ページ） | 約21 ms   |

Read処理では、4KiBのFlash Read操作と、論理セクタ分のデータコピーを行う。

Write処理では、4KiBのFlash Read操作、Erase操作および16回のPage Program操作を行う。

したがって、Write処理に要する時間は概ね以下のようになる。

\\[ T\_{\mathrm{write}}=8.8+53+21 \\]

\\[ =82.8\ \mathrm{ms} \\]

### フロッピーアクセス時間の内訳

Read

8.8 ms

Write

53 ms

21 ms

合計 約82.8 ms

Read 8.8 ms

Erase 53 ms

Program 21 ms

<figure>
<img src="img2/046-floppy-access-time-analysis.png"/>
<figcaption>
図16　Flashアクセスの実測値から算出したフロッピーアクセス時間。上位層の処理時間などは含まない。
</figcaption>
</figure>

Write処理に要する時間のうち、最も大きな割合を占めるのはErase操作である。

Erase操作中は、Flashメモリ内部で消去処理が行われているため、CPUが処理を実行し続ける必要はない。

Protothreadによる非同期処理を採用したことによって、この時間をUSB CDCなどの他の処理に使用することができる。

ここで注意すべきことは、非同期処理によってFlashのErase時間そのものが短縮されるわけではないことである。

**処理の所要時間を短縮するのではなく、処理の待ち時間によるCPUの占有をなくすことが、非同期化の目的である。**

### 書き込み増幅{id=12-2}

本システムのRead-Modify-Write方式では、128バイトの論理セクタを書き換える場合であっても、4KiBのデータをFlashに書き戻す。

上位層から要求された書き込み量に対して、実際に記憶デバイスに書き込まれるデータ量が増加する現象を、書き込み増幅（Write Amplification）と呼ぶ。

本システムの書き込み増幅率は、以下のようになる。

\\[ WA=\frac{4096}{SectorSize} \\]

| 論理セクタサイズ | Flashへの書き込み量 | 書き込み増幅率 |
| -------- | ------------ | ------- |
| 128 B    | 4096 B       | 32倍     |
| 256 B    | 4096 B       | 16倍     |

また、同じ物理セクタ内の複数の論理セクタを連続して書き換える場合であっても、現在の実装では、論理セクタのWrite要求ごとにErase操作を行う。

これは、書き込み性能だけでなく、Flashメモリの消去回数にも影響する。

### キャッシュ方式との比較{id=12-3}

書き込み性能を改善する方法として、4KiBのワークバッファをキャッシュとして使用することが考えられる。

同じ物理セクタに対する複数のWrite要求をワークバッファに反映し、まとめてFlashに書き戻す方式である。

<figure>
<img src="img2/047-writeback-vs-caching.svg"/>
<figcaption>
図17　同一物理セクタに対する3回のWrite要求の処理方法の比較（時間軸は模式的）
</figcaption>
</figure>

キャッシュ方式を採用すると、FlashのErase回数およびProgram回数を削減できる可能性がある。

一方、以下のような新たな管理が必要となる。

| 比較項目        | 本実装             | ライトバックキャッシュ方式           |
| ----------- | --------------- | ----------------------- |
| Flashへの書き戻し | Write要求ごと       | 複数の要求をまとめて実行            |
| Erase回数     | 多い              | 削減可能                    |
| キャッシュ管理     | 不要              | 必要                      |
| 更新済みデータの管理  | 不要              | Dirty状態の管理が必要           |
| ドライブ切り替え    | 単純              | 書き戻しの判断が必要              |
| Write完了の意味  | Flashへの書き込み処理終了 | キャッシュ更新またはFlashへの書き戻し終了 |
| 電源遮断時       | 書き込み途中のデータ消失リスク | 未書き戻しデータの消失リスクも存在       |
| 実装の複雑さ      | 比較的単純           | 高い                      |

本システムでは、論理セクタごとにRead-Modify-Write処理を実行する方式を採用している。

この方式は、性能面では必ずしも最適ではないが、処理要求とFlashへの書き込み完了との対応関係が明確であり、動作確認や異常処理を比較的単純にできる。

キャッシュ方式は、今後の性能改善のための拡張項目とすることができる。

## 本節のまとめ{id=13}

本システムでは、シリアルFlashメモリの一部を使用して、二つの仮想フロッピーディスクを実現した。

フロッピーアクセス層では、論理セクタ番号からFlashアドレスへの変換を行い、Flashの物理的なアクセス単位とフロッピーディスクの論理的なアクセス単位の差異を吸収している。

Write処理については、Read-Modify-Write方式によって、Flashの消去単位よりも小さい論理セクタ単位の書き換えを実現した。

また、Flashアクセス層で実現した非同期処理を、フロッピーアクセス層のProtothreadから利用することによって、非同期処理を階層的に構成している。

この構成によって、フロッピーアクセス処理中も、Core0はUSB CDCなどの他のサービス処理を継続することができる。

さらに、Flashアクセスの所有権管理、アクセス要求の妥当性検査、処理完了通知と資源解放の分離などを導入することによって、複数のサービスが共存するシステムにおける安全性を高めている。

本システムのフロッピーインタフェースは、これまで説明してきた以下の技術を組み合わせたものである。

<figure>
<img src="img2/048-technology-elements-in-virtual-floppy.svg"/>
<figcaption>
図18　仮想フロッピーインタフェースを構成する技術要素
</figcaption>
</figure>

個々の技術を独立した機能として実装し、それらを組み合わせることによって、CP/Mから利用可能な外部記憶装置を構成することができた。

## 編集者としてのコメント

今回、添付いただいた `pt_qmi_floppy.c` を見て、同人誌の中で特に取り上げる価値があると考えたのは、次の五つです。

| 技術的な見せ場                | 読者に伝えたいこと                       |
| ---------------------- | ------------------------------- |
| Read-Modify-Write      | 物理デバイスと論理デバイスの仕様の差異を吸収する方法      |
| Protothreadの階層化        | 非同期処理を組み合わせて、より大きな非同期処理を構成する方法  |
| `lower_issued`         | 繰り返し評価される条件式から要求を一度だけ発行する方法     |
| Flash Ownership        | 個々の操作ではなく、意味のある処理単位全体を排他制御する必要性 |
| `done` と `command` の分離 | 処理完了と資源の再利用許可は異なるという考え方         |

特に、**リスト2のWrite処理本体は、このプロジェクトにおけるProtothread採用の成果を示す、非常によいコード例**だと思います。

4KiBのRead、データの書き換え、Erase、16回のProgramという、内部的には複雑な状態遷移を必要とする処理が、アルゴリズム本来の手順に沿って記述されています。

前章でProtothreadの原理を説明し、本章でその実用的な応用例を示すという構成にすると、読者にも採用理由が伝わりやすくなると思います。

### 原稿作成に当たっての確認事項

今回の原稿では、添付されたソースコードに基づいて、フロッピーアクセス層の実装を説明しました。ただし、以下については最終統合時に確認してください。

- `conf.h` の通常運用時の設定値は、これまでの設計内容を前提としました。
- CBIOS、FDCエミュレーション、Core間インタフェースの詳細は、今回添付された2ファイルの範囲外です。
- 約82.8msというWrite時間は、以前のFlashアクセス実測値からの見積もりであり、最終版フロッピーWrite処理そのものの実測値ではありません。
- Read処理で4KiBを読み出す設計の採用理由については、コードの共通化という観点から説明しましたが、設計者としての実際の採用理由に合わせて修正してください。
- 図は原稿構成を検討するための概念図です。掲載用の独立したSVGファイルにはまだしていません。

これで、Z80バスアクセス、Core間インタフェース、USB CDC、QMI Flash、Protothread、仮想フロッピーという一連の技術がつながりました。

フロッピーインタフェースの章は、個別技術の解説からシステム全体の実現へとつなぐ、技術解説部分の総仕上げに位置付けるのがよいと思います。
