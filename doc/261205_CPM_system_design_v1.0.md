# CP/Mシステム設計確定仕様書

| 項目 | 内容 |
|---|---|
| 対象 | z80_pio_core0 / RP2350B / Z80 / CP/M 2.2 |
| 版 | Ver.1.0 |
| 日付 | 2026-12-05 |
| 状態 | Step 0 基本設計レビュー完了・実装前 |
| 適用範囲 | 第1～3回設計レビューの統合 |

## 1. 目的と設計コンセプト

実Z80上で64 KiB CP/Mを動作させる。RP2350のPIOとCore1でメモリおよびI/Oバスを処理し、Core0でTinyUSB CDCとQMI Flash上の仮想フロッピーを提供する。既存のCDC、qmi_flash、pt_qmi_floppyの成果を再利用する。

- z80packのI/O仕様を再現し、CBIOSの変更を最小限とする。唯一の予定変更はSELDSKの2ドライブ化であり、再アセンブルではなくバイナリパッチを使用する。
- Z80主記憶64 KiBを全域利用可能とし、Core間制御レジスタは独立配置する。
- Core1はTinyUSBやQMIを直接操作しない。Core0の非ブロッキングpollを維持する。
- FDCOPおよびCONDAT OUTはWAITによる同期処理とする。CONDAT INは非ブロッキングとする。
- スキュー変換はCBIOSの責務とし、下位層では行わない。
- 原典ブートローダを実行し、段階的な単体・統合試験で故障箇所を切り分ける。

本書は設計決定の記録であり、実装済み・実機検証済みを意味しない。原典由来の数値は過去のレビューでの調査結果を継承し、実バイナリとの照合は後工程で行う。

## 2. システム構成

```mermaid
flowchart TD
 Z[Z80: CCP / BDOS / CBIOS] <--> P[PIO: バス・WAIT]
 P <--> C1[Core1: MEM RD/WR・IO RD/WR]
 C1 <--> M[64 KiB mem]
 C1 <--> S[io_shared 32 B]
 S <--> C0[Core0: CDC・FLP poll・モニタ]
 C0 <--> M
 C0 <--> U[TinyUSB CDC]
 C0 <--> F[pt_qmi_floppy / pt_qmi_flash]
 F <--> D[Flash: A/Bドライブ]
```

| 要素 | 責務 |
|---|---|
| Z80 | CP/Mとアプリケーションの実行 |
| PIO | バスサイクル検出、データ転送、WAIT制御 |
| Core1 | メモリアクセス、I/Oデコード、サービス要求発行 |
| Core0 | CDC、仮想フロッピー、QMI、モニタ、ブート準備 |
| SRAM | 主記憶および独立した共有制御領域 |
| Flash | 2台分のディスクイメージ |

## 3. I/Oポート確定仕様

すべて8ビット。I/Oアドレスは下位8ビットのみデコードする。Z80の即値IN/OUTでは上位アドレスにも値が出るためである。メモリアクセスは16ビット全体を使用する。

| 名称 | DEC | HEX | IN | OUT |
|---|---:|---:|---|---|
| CONSTA | 0 | 00 | FF=未読あり、00=なし | 無視 |
| CONDAT | 1 | 01 | 新規受信値、なければ前回値 | FIFO格納完了までWAIT |
| PRTSTA | 2 | 02 | 00（受付不能） | 無視 |
| PRTDAT | 3 | 03 | FF | 破棄 |
| AUXDAT | 5 | 05 | 1A（テキストEOF） | 破棄 |
| FDCD | 10 | 0A | 保持値 | ドライブ設定・検証 |
| FDCT | 11 | 0B | 保持値 | トラック設定 |
| FDCS | 12 | 0C | 保持値 | セクタ設定 |
| FDCOP | 13 | 0D | FF | READ/WRITE実行、完了までWAIT |
| FDCST | 14 | 0E | 00=成功、01=エラー | 無視 |
| DMAL | 15 | 0F | 保持値 | DMA下位設定 |
| DMAH | 16 | 10 | 保持値 | DMA上位設定 |
| その他 | — | — | FF | 無視 |

長時間WAITを使用するのはCONDAT OUTとFDCOP OUT。その他は通常のバス応答時間内に終了する。未定義ポートは必要に応じてデバッグ記録するが、Z80を停止しない。

### 3.1 コンソール入力

GETCH_ACK=0かつGETCH_RXREADY!=0の場合に限り新規文字ありとする。CONSTAはデータを消費しない。CONDATは新規データを取得した場合のみGETCH_ACK=1を公開する。未読なし・ACK処理中は前回値を返し、共有レジスタを変更しない。初回値は00h。

注意：原典CONINは状態ポーリングを行わないとのレビュー結果であり、呼び出し側が必ずCONSTを確認する保証は未検証。CP/Mの入力待ち互換性をStep 8で確認し、問題があれば再レビューする。現時点では非ブロッキング仕様を維持する。

### 3.2 コンソール出力

前回PUTCH_TRIGGER=0、PUTCH_TXREADY!=0を待ち、DATAを書き、メモリバリア後にTRIGGER=1を公開する。今回のTRIGGER=0を待ってWAITを解除する。Core0はTinyUSB FIFOが1バイトを実際に受理した場合にのみ完了通知する。USBホストへの到達は完了条件ではない。

### 3.3 未実装装置

プリンタは受付不能とする。LISTに明示的なエラー返却規約がないため出力は破棄する。状態ポーリングが永久に続く可能性を許容する。AUXの1AhはEOFの慣用値であり、エラーコードではない。

### 3.4 FDC

FDCDは0=A、1=Bのみ有効。不正値も保持し、FDCST=1、詳細エラー=DRIVEとする。正常な選択では状態を正常に戻す（第2回の実装案を継承）。FDCOPでも不正ドライブを拒否し、直前の正常ドライブへの誤アクセスを防止する。

FDCTは0～76、FDCSは1～26。設定値は保持し、実行時に範囲検証する。DMAは `(uint16_t)dma_high << 8 | dma_low` で構成する。FDCOPは0=READ、1=WRITEをFLP_COMMANDの1、2へ変換し、その他はエラー。FDCSTは読み出しでクリアしない。詳細エラーはCore1内部に保持する。

## 4. 共有メモリインタフェース

```c
uint8_t mem[65536];
volatile uint8_t io_shared[32];
#define IO_VOLATILE(addr) (io_shared[(addr)])
```

旧E000h台はTPAと衝突するため廃止する。CDC/FLP制御アクセスをIO_VOLATILEに変更し、HEX/S-recordロードの旧制御領域保護とDMAの旧領域重複検査を削除する。Z80はio_sharedへ直接アクセスできない。既存のハンドシェイクとメモリバリアを維持する。

| オフセット | 名称 | 主な書き込み主体・用途 |
|---|---|---|
| 00 | PUTCH_TRIGGER | Core1要求1 / Core0完了0 |
| 01 | PUTCH_DATA | Core1送信値 |
| 02 | PUTCH_TXREADY | Core0送信受付状態 |
| 03 | GETCH_ACK | Core1受領1 / Core0解放0 |
| 04 | GETCH_DATA | Core0受信値 |
| 05 | GETCH_RXREADY | Core0未読状態 |
| 10 | FLP_TRIGGER | Core1要求1 / Core0解放0 |
| 11 | FLP_COMMAND | Core1 READ=1 / WRITE=2 |
| 12 | FLP_DRIVE_NO | Core1ドライブ |
| 13 | FLP_HEAD_NO | Core1ヘッド0 |
| 14 | FLP_TRACK_NO | Core1トラック |
| 15 | FLP_SECTOR_NO | Core1セクタ |
| 16 | FLP_BUFFER_L | Core1 DMA下位 |
| 17 | FLP_BUFFER_H | Core1 DMA上位 |
| 18 | FLP_ACK | Core0受付状態 |
| 19 | FLP_RESULT | Core0完了1 / Core1受領0 |
| 1A | FLP_ERROR | Core0詳細結果 |

オフセットは16進数。未使用領域は予約。Z80向けバッファアドレスはリトルエンディアンとする。

### 4.1 CDCハンドシェイク

送信：Core1がDATA→DMB→TRIGGER=1。Core0がFIFO受理後TXREADY=0→DMB→TRIGGER=0。Core1が解放を確認して復帰する。

受信：Core0がACK=0かつ未読なしのときDATA→DMB→RXREADY=1。Core1が状態確認→DMB→DATA取得→DMB→ACK=1。Core0がRXREADY=0→DMB→ACK=0。ACK処理中は新規文字なしとする。

### 4.2 FLPハンドシェイク

```mermaid
sequenceDiagram
 participant C1 as Core1
 participant C0 as Core0
 C1->>C0: パラメータ設定、DMB、TRIGGER=1
 C0->>C1: RESULT/ERROR初期化、ACK=1
 Note over C0: 検証、READ/WRITE実行
 C0->>C1: データ・ERROR公開、DMB、RESULT=1
 C1->>C0: ERROR取得、DMB、RESULT=0
 C0->>C1: ACK=0、DMB、TRIGGER=0
 Note over C1: DMB、WAIT解除
```

Core0はIDLE、ACCEPT、EXECUTE、WAIT_RESULT_ACK、RELEASEの既存5状態を維持する。WRITEは入力バッファを取り込み、READは成功時にmemへコピーしてからRESULTを公開する。異常系も通常の完了ハンドシェイクに合流する。1要求=1セクタ、キューなし。

| FLP_ERROR | 意味 |
|---:|---|
| 0 | OK |
| 1 | COMMAND |
| 2 | DRIVE |
| 3 | CHS |
| 4 | BUFFER |
| 5 | READ |
| 6 | WRITE |
| 7 | TIMEOUT |
| 8 | INTERNAL |

CBIOSには0または1へ変換して返す。詳細コードは診断用に保持する。

## 5. 仮想フロッピー仕様

| 項目 | 値 |
|---|---|
| 形式 | IBM-3740 |
| ドライブ | A/Bの2台 |
| ヘッド | 1（番号0） |
| トラック | 77（0～76） |
| セクタ/トラック | 26（1～26） |
| セクタサイズ | 128 B |
| ブロックサイズ | 1024 B |
| ディレクトリエントリ | 64 |
| 予約トラック | 2 |
| スキュー | データ6、システム1 |
| diskdef os | p2dos |
| 総セクタ数 | 2002 |
| イメージサイズ | 256256 B = 0x3E900 |
| 割当容量 | 256 KiB = 0x40000 / 台 |
| 余り | 5888 B = 0x1700 / 台 |

4 MiB Flash末尾512 KiBを使用する場合の配置（実基板容量はStep 5で確認）：

| ドライブ | 先頭 | イメージ末尾 | 割当末尾 |
|---|---|---|---|
| A | 380000h | 3BE8FFh | 3BFFFFh |
| B | 3C0000h | 3FE8FFh | 3FFFFFh |

CHSを検証後、`lba = track * 26u + (sector - 1u)` とする。オフセットはLBA×128。余剰領域はCP/Mからアクセスさせない。

| Track | Sector | LBA | Offset(hex) |
|---:|---:|---:|---:|
| 0 | 1 | 0 | 00000 |
| 0 | 26 | 25 | 00C80 |
| 1 | 1 | 26 | 00D00 |
| 2 | 1 | 52 | 01A00 |
| 76 | 26 | 2001 | 3E880 |

BDOS→CBIOS SECTRAN→FDCS→Core0 CHS/LBA→qmi_floppyの順。下位層で再スキューしない。128 B WRITEは既存の4 KiB読み出し・部分更新・消去・ページ書き戻し方式を再利用する。

DMA境界は32ビット演算で検証する。`(uint32_t)dma_address + 128u > 65536u` ならエラー。FF80hは有効、FF81hは無効。折り返しなし。E000hも有効。

## 6. CP/Mメモリマップ

原典レビューの定義：MSIZE=64、BIAS=B000h、CCP=E400h、BDOS=EC06h、BIOS=FA00h、NSECTS=44。

| 開始 | 終了 | サイズ | 用途 |
|---|---|---:|---|
| 0000 | 00FF | 256 | Page Zero |
| 0100 | E3FF | 58112 | TPA（CCP保持時） |
| E400 | EBFF | 2048 | CCP |
| EC00 | F9FF | 3584 | BDOS（入口EC06） |
| FA00 | FFFF | 1536 | CBIOS |

CCPは一時的に上書き可能でWBOOT時に再ロードされる。Page Zeroの0000はJP FA03、0005はJP EC06、0003はIOBYTE、0004は現在のディスク等、005C/006CはデフォルトFCB先頭、0080～00FFはデフォルトDMA・コマンドテール。COM開始は0100h。

### 6.1 BIOSジャンプテーブル

| アドレス | エントリ | アドレス | エントリ |
|---|---|---|---|
| FA00 | BOOT | FA03 | WBOOT |
| FA06 | CONST | FA09 | CONIN |
| FA0C | CONOUT | FA0F | LIST |
| FA12 | PUNCH | FA15 | READER |
| FA18 | HOME | FA1B | SELDSK |
| FA1E | SETTRK | FA21 | SETSEC |
| FA24 | SETDMA | FA27 | READ |
| FA2A | WRITE | FA2D | LISTST |
| FA30 | SECTRAN | | |

### 6.2 BIOS内部データ（原典レビューからの算出値、実バイナリ未照合）

| アドレス | 内容 |
|---|---|
| FA33～FA42 | DPH A |
| FA43～FA52 | DPH B |
| FA53～FA62 | DPH C |
| FA63～FA72 | DPH D |
| FA73～FA8C | TRANS |
| FA8D～FA9B | DPBLK |
| FA9C～FAAB | HDB1 |
| FAAC～FABB | HDB2 |
| FABC～FACA | HDBLK |
| FACB以降 | SIGNON・実行コード |

DPB: SPT=26, BSH=3, BLM=7, EXM=0, DSM=242, DRM=63, AL0=C0h, AL1=00h, CKS=16, OFF=2。

作業領域：DIRBF 128 B、ALL00～03各31 B、ALLHD1/2各255 B、CHK00～03各16 B、合計826 B（レビュー算出値）。BEGDAT/ENDDATおよび64 KiBへの収まりは未確認。BIOSロード長768 Bは未初期化領域込みの使用量ではない。Core1はこれらの内部構造を参照しない。

## 7. Core1実装設計

既存MEM RD/WRを維持し、I/O RD/WR分岐を追加する。PIO操作とI/Oサービスを分離する。

```c
uint8_t cpm_io_read(uint8_t port);
void cpm_io_write(uint8_t port, uint8_t data);

typedef struct {
    uint8_t drive, track, sector;
    uint8_t dma_low, dma_high;
    uint8_t status, last_error;
} cpm_fdc_t;
static cpm_fdc_t fdc;
static uint8_t console_last_rx;

static void cpm_io_reset(void) {
    fdc = (cpm_fdc_t){ .drive=0, .track=0, .sector=1,
        .dma_low=0x80, .dma_high=0, .status=0, .last_error=0 };
    console_last_rx = 0;
}
```

Core1専用状態は通常volatile不要。Core0から診断参照する場合は同期規約を別途設ける。

### 7.1 入力サービス実装原案

```c
static uint8_t console_status(void) {
    if (IO_VOLATILE(GETCH_ACK) != 0) return 0;
    __dmb();
    return IO_VOLATILE(GETCH_RXREADY) ? 0xff : 0;
}
static uint8_t console_read(void) {
    if (console_status()) {
        __dmb();
        console_last_rx = IO_VOLATILE(GETCH_DATA);
        __dmb();
        IO_VOLATILE(GETCH_ACK) = 1;
    }
    return console_last_rx;
}
```

### 7.2 ブロッキングサービスの実装手順

CONDAT OUT：前回TRIGGER解放待ち→DMB→TXREADY待ち→DATA設定→DMB→TRIGGER公開→今回TRIGGER解放待ち→DMB→正常復帰。

FDCOP：コマンド・ドライブ検証→前回TRIGGER解放待ち→DMB→パラメータ設定（HEAD=0）→DMB→TRIGGER=1→ACK待ち→DMB→RESULT待ち→DMB→ERROR取得・FDCST変換→DMB→RESULT=0→TRIGGER解放待ち→DMB→正常復帰。CHS/DMA検証はCore0側に集約可能。

全待機ループで非常脱出要求を監視する。非常脱出時は正常復帰と区別し、単純にWAITを解除しない。現行PIOコード確認後に具体的なCコードを確定する。上記コードは未ビルド。

## 8. 起動方式

### 8.1 コールドブート

1. Z80をRESET状態に保持する。
2. Core0がドライブAのLBA 0をmem[0000h～007Fh]へロードする。
3. 読み出し成功を確認し、バス・I/O初期化後RESET解除する。
4. Z80が原典ブートローダを実行し、LBA 1～50をE400h～FCFFhへロードする。
5. FA00hへ分岐し、CBIOSがPage Zero等を設定してCP/Mを起動する。

ロード長6400 B（1900h）、うちBIOSロード長768 B（300h）。これは過去のboot.asm調査結果であり、実イメージと照合する。ブートセクタ読み出し失敗時の具体的なモニタ通知は後工程で決める。

### 8.2 ウォームブート

LBA 1～44をE400h～F9FFhへロードする。5632 B。BIOSは再ロードしない。Ctrl+C、COMからの復帰を独立試験とする。

## 9. SELDSKのバイナリパッチ

原典CBIOSはA/B/C/D/I/Jを認識し、FDCDへのOUT後にFDCSTを確認しないとのレビュー結果である。Core1のみの変更ではSELDSKのHL=0返却を実現できないため、SELDSKだけを変更する。

- A/Bは既存の正常選択処理を維持する。
- その他はHL=0で復帰する。
- 再アセンブル、後続コードの移動、DPH/DPB/TRANS変更は行わない。
- 原典ファイルを保存し、変更前バイト照合、サイズ・ハッシュ・差分・逆アセンブル検証を行う。

候補コード（分岐先の前提条件は未確認）：

```asm
        LD HL,0000H  ; 21 00 00
        LD A,C       ; 79
        CP 2         ; FE 02
        RET NC       ; D0
        JP SELFD     ; C3 LL HH
```

10 Bの候補。実際には比較・分岐の最小変更を優先する。SELFDのアドレス、レジスタ前提、上書き可能範囲は実バイナリから確定する。この候補をそのまま適用してはならない。

イメージ内BIOS先頭=1680h、SELDSKジャンプ命令=169Bh（連続ロードを前提とする算出値）。`image_offset = 0x1680u + (bios_address - 0xFA00u)`。JPの実ターゲットを解析してパッチ位置を決める。Step 5でPythonツール `tools/patch_cpm_bios.py` を作成する。Aの起動イメージを対象とし、Bについてもシステム領域の有無を調査して必要性を判断する。

## 10. RESETと非常脱出

通常のCore1待機にはタイムアウトを設けず、Core0からの非常脱出要求を監視する。下位QMIの既存タイムアウトは維持する。

システム起動時およびモニタによるZ80 RESET時にCore1内部レジスタを初期化する。初期値は第7章のとおり。共有レジスタは進行中の処理を整理してから初期化する。Flash操作を強制中断しない。

非常脱出要求の伝達、RESETとPIO停止の順序、WAITとデータバス方向の復旧はStep 1で検討する。USB切断時の送信整理はStep 4、FLP完了・共有レジスタ再初期化はStep 6で検討する。総合試験はStep 9。具体的な問題が発生した時点で再レビューし、現段階では詳細を固定しない。

## 11. 開発ステップと完了条件

| Step | 目的・アプローチ | 完了条件 |
|---:|---|---|
| 0 | 基本設計、3回のレビュー統合 | 本書による方針確定 |
| 1 | Core1 I/Oバス、ダミーレジスタ、既存MEM RD/WR維持、RESET/WAIT基本機構 | IN/OUT実機PASS、メモリ回帰試験PASS |
| 2 | CP/M I/Oサービス、設定読み戻し、初期値、未実装ポート | 単体試験PASS |
| 3 | io_shared独立化、旧E000保護削除 | 64 KiB全域と制御領域の非干渉 |
| 4 | TinyUSB CDC統合、FIFO受理待ち、USB切断検討 | エコー・連続入出力PASS |
| 5 | イメージ取得、サイズ/ハッシュ確認、SELDSKパッチ、Flash焼き込み | 焼き込み対象との全バイト一致 |
| 6 | qmi_floppy統合、128 Bセクタ、CHS/DMA、復旧 | A/BセクタREAD/WRITE PASS |
| 7 | LBA 0ロード、原典ブートローダ実行、BIOS起動 | A>表示 |
| 8 | DIR/TYPE/STAT/PIP/COM、WBOOT、CONIN互換性、未実装ドライブ | A/B基本機能PASS |
| 9 | 不正CHS/DMA、USB切断、RESET、Flash異常、連続WRITE | 異常系と復旧の総合試験PASS |

### 11.1 Step 1 テスト原案

ダミーレジスタ10,11,12,15,16（10進）に1,76,26,34h,12hを書き、読み戻して比較する。全一致ならmem[0200h]=A5h、不一致ならFFhとしHALTする。テストコードは0100hに置く。RESETからの起動用JP設定とPASS/FAIL領域初期化は実装時に用意する。上位I/Oアドレスが異なる場合も同じポートにアクセスすることを確認する。

### 11.2 重点試験

- E000h台の通常メモリ読み書きと制御領域の非干渉。
- CONSTAの非消費性、未読なしの前回値、ACK処理中、連続受信、FIFO満杯時のWAIT。
- A/Bの先頭・最終セクタ、4 KiB境界、128 B更新時の隣接データ保持。
- 不正コマンド、ドライブ、CHS、DMA FF80h/FF81h、FDCST非破壊読み出し。
- SELDSK A/B成功、C/D/I/J等のHL=0復帰。
- ブートローダによる50セクタロードとWBOOTの44セクタロード。
- 長時間入力待ち時の誤入力・重複・欠落、USB切断、Flash処理中RESET。

## 12. 設計レビュー決定記録

| 項目 | 最終決定 | 判断根拠 |
|---|---|---|
| Q1 | A: io_shared独立 | TPA衝突解消 |
| Q2-1 | 非ブロッキングIN | 呼び出し側ポーリングを前提、未読なしは前回値 |
| Q2-2 | A: FIFO格納完了 | 同期OUT、既存Core0処理再利用 |
| Q3 | A（第2回）: PRTSTA=00 | 未実装を表現 |
| Q4 | A: AUX IN=1A | EOF相当 |
| Q5 | B: SELDSK変更、バイナリパッチ | 選択時エラーと最小変更の両立 |
| Q6 | A: 読み戻し | 単体試験容易化 |
| Q7 | A: FF/無視 | 未定義アクセスで停止しない |
| Q8 | A: 原典ブートローダ | システム全体の動作検証 |
| Q9 | A: TRIGGER=0待ち | トランザクション完了とOUT完了の一致 |
| Q10 | A: Step 0～9 | 段階的切り分け |
| Q11 | A: 境界超過エラー | 折り返しによる破壊防止 |
| Q12 | A: Z80 RESET時も初期化 | 再起動時の状態明確化 |
| Q13 | A: 非常脱出監視 | 通常タイムアウトなし、詳細は後工程 |

第1回：システム構成、ポート、メモリマップ、ディスク仕様を整理。共有領域衝突と未実装ドライブの課題を抽出。

第2回：共有領域独立、非ブロッキングIN、同期OUT、未実装ポート、SELDSK変更、DMA境界、RESET、非常脱出を決定。工程を0～9に再編。

第3回：SELDSKは再アセンブルでなくバイナリパッチとする。非常脱出は方針のみ固定し、個別問題発生時に詳細検討。CONIN互換性を試験に引き継ぐ。

## 13. 未検証事項・詳細設計への引継ぎ

| 項目 | 状態・対応工程 |
|---|---|
| 最新PIO/Core1ソース | Step 1で確認、具体コード作成 |
| 非常脱出伝達・PIO復旧 | Step 1以降 |
| USB FIFO受理・切断時の動作 | Step 4 |
| 実Flash容量・予約領域 | Step 5 |
| イメージの実サイズ、ハッシュ、システム領域 | Step 5 |
| SELDSK機械語・分岐先・パッチ範囲 | Step 5 |
| BEGDAT/ENDDAT、BIOS全体の収まり | 実バイナリ・シンボル等で確認 |
| z80packホスト側I/O実装 | 過去レビューで取得未完了 |
| FLP非常脱出・再初期化 | Step 6 |
| CONIN非ブロッキング互換性 | Step 8、必要なら再レビュー |
| 提示コード | 未ビルド・未実機検証 |

本書では、FDCD正常選択時の状態クリア、初回受信値00h、Bイメージのパッチ必要性調査、Step 1起動用JP等を実装上の補足として明記した。これらは新たな独立レビューを経た決定ではなく、既存案の具体化または確認事項である。

## 14. 参照資料

- [z80pack](https://github.com/udo-munk/z80pack)
- [bios.asm](https://github.com/udo-munk/z80pack/blob/master/cpmsim/srccpm2/bios.asm)
- [boot.asm](https://github.com/udo-munk/z80pack/blob/master/cpmsim/srccpm2/boot.asm)
- [z80pack ディスク仕様](https://www.icl1900.co.uk/unix4fun/z80pack/)
- [cpm22-1.dsk](https://github.com/udo-munk/z80pack/blob/master/cpmsim/disks/library/cpm22-1.dsk)
- [cpm22-2.dsk](https://github.com/udo-munk/z80pack/blob/master/cpmsim/disks/library/cpm22-2.dsk)
- 261123_qmi_floppy_memory_interface_final_design(1).md
- cdc_test_design_note_2026-11-15.md
- 第1～3回CP/Mシステム設計レビューおよび個別回答（2026-12-05、添付テキストを含む）

本版はレビュー記録の統合であり、外部原典の再取得・実バイナリ解析は行っていない。参照URLはレビュー時の資料を継承した。

---

以上。Step 0完了時点の基本設計ベースラインとする。
