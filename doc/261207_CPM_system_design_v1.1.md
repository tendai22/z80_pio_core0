# CP/Mシステム設計確定仕様書

| 項目 | 内容 |
|---|---|
| 対象 | z80_pio_core0 / RP2350B / Z80 / CP/M 2.2 |
| 版 | Ver.1.1 |
| 日付 | 2026-12-07 |
| 状態 | Step 0 追加レビュー完了・本版承認待ち |
| 適用範囲 | Ver.1.0およびQ14～Q40追加レビューの統合 |

## 1. 目的と設計コンセプト

実Z80上で64 KiB CP/M 2.2を動作させる。RP2350BのPIOとCore1でメモリおよびI/Oバスを処理し、Core0でTinyUSB CDCとQMI Flash上の仮想フロッピーを提供する。既存開発資産を最大限再利用し、早期立ち上げを優先する。

**基本設計原則**

- BDOSは原典を維持し、CBIOSは仮想ハードウェアに合わせて構築する。RP2350は仮想ハードウェアとしての機能提供に徹する。
- CCP・BDOSの機能は変更しない。MOVCPMによるメモリ配置に応じた正規の生成・再配置のみ許容する。
- デバイスの処理能力に起因する待機は、Z80のソフトウェア側で処理し、バスサイクルのWAITはI/Oアクセス処理そのものに必要な期間に限定する。
- ただしFDCOP OUTは今回の明示的な例外とし、既存の同期WAIT方式を維持する。非同期化は将来課題とする。
- Digital Research『CP/M 2.2 Alteration Guide』（1979年）を最優先の規範資料とする。z80packは参考実装および既存イメージとの整合性確認に用いる。
- CBIOSはソースから再アセンブルする。コンソールは8251Aの最小サブセットとし、CBIOS内で送受信状態をポーリングする。
- Z80主記憶64 KiBを全域利用可能とし、Core間制御レジスタを独立配置する。Core1はTinyUSBやQMIを直接操作せず、Core0の非ブロッキングpollを維持する。
- スキュー変換はCBIOSの責務とし、下位層では行わない。

本書は設計決定の記録であり、実装済み・実機検証済みを意味しない。原典由来の配置・数値は実バイナリおよび一次資料との詳細照合をStep 5で行う。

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
| USART_STATUS | 0 | 00 | D0=TxRDY、D1=RxRDY、他0 | 無視 |
| USART_DATA | 1 | 01 | 新規受信値、なければ00h | 受付可能なら要求公開、不可なら無視 |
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

長時間WAITを使用するのはFDCOP OUTのみ。その他は通常のバス応答時間内に終了する。未定義ポートは必要に応じてデバッグ記録するが、Z80を停止しない。

### 3.1 仮想USART仕様・入力

8251Aの完全互換ではなく、CP/Mに必要なTxRDY/RxRDYのみ実装する。STATUSは読み出し専用、DATAは読み書き可能。モード・コマンド設定、TxEMPTY、PE、OE、FE、SYNDET、DSRは実装せず、D2～D7は0固定。エラーフラグ・カウンタは設けない。

| ビット | 名称 | 成立条件 |
|---|---|---|
| D0 | TxRDY | PUTCH_TRIGGER=0 かつ PUTCH_TXREADY!=0 |
| D1 | RxRDY | GETCH_ACK=0 かつ GETCH_RXREADY!=0 |
| D2～D7 | 未実装 | 0 |

STATUS読み出しは非消費。DATA INは新規データ取得時のみACK=1を公開し、未読なし・ACK処理中は00hを返す。前回値保持は廃止する。CBIOS CONINはRxRDYをポーリングするため、通常は未読なしのDATA INを行わない。

BDOSソース調査ではCONSTを先行しないCONIN呼び出し（通常入力、Ctrl+S後の入力等）が存在する。従って旧仕様の非ブロッキングCONIN互換性への依存を廃止する。実イメージのBDOSとの照合は未実施。

### 3.2 コンソール出力

CBIOS CONOUTがTxRDYをポーリングする。DATA OUTは受付可能ならDATA→DMB→TRIGGER=1を公開して直ちにバス処理を完了する。受付不可なら新規データを破棄し、既存要求を変更しない。FIFO受理を待つWAITは使用しない。

PUTCH_TXREADYはCore0が発行する取り消しのない1バイト受付許可である。USB切断でも発行済み許可と未処理要求を保持する。RP2350B自体のリセット時は保持不要。保証範囲は共有送信保持レジスタからTinyUSB FIFOへの受け渡しまでで、ホストへの到達は保証しない。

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
| 02 | PUTCH_TXREADY | Core0送信受付許可（取り消しなし） |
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

送信状態（TXREADY, TRIGGER）は通常 00→10→11→01→00 の順で遷移する。

| 状態 | 処理 |
|---|---|
| 00 | Core0が接続・受付条件を確認してTXREADY=1を発行 |
| 10 | Core1がTRIGGER=0確認→DMB→TXREADY確認、DATA→DMB→TRIGGER=1 |
| 11 | Core0がTRIGGER確認→DMB→DATA取得、FIFOが受理できるまで非ブロッキングpoll |
| 01 | FIFOが1バイト受理した後、Core0がTXREADY=0→DMB→TRIGGER=0 |

Core1はTRIGGER公開後に待機しない。Core0は通常動作中に発行済み許可を撤回しない。次の許可は前回要求解放後に発行する。FIFO受付条件・切断判定・flushの具体的なAPIはStep 4で検証する。

受信：Core0がACK=0かつ未読なしのときDATA→DMB→RXREADY=1。Core1がACK=0確認→DMB→RXREADY確認→DMB→DATA取得→DMB→ACK=1。Core0がACK確認後RXREADY=0→DMB→ACK=0。ACK処理中は新規文字なしとする。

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

### 6.2 参考：変更前z80pack BIOS内部データ（旧版算出値、実バイナリ未照合）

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

作業領域：DIRBF 128 B、ALL00～03各31 B、ALLHD1/2各255 B、CHK00～03各16 B、合計826 B（レビュー算出値）。BEGDAT/ENDDATおよび64 KiBへの収まりは未確認。BIOSロード長768 Bは未初期化領域込みの使用量ではない。Core1はこれらの内部構造を参照しない。再アセンブル後の内部アドレスは固定しない。旧作業領域は参考値であり、A/B専用化による削減は必要時に別途レビューする。

A/B用に必要な最小構成の設計見積りは、個別DPH（各16 B）、共通DPB（15 B）、共通XLT（26 B）、共通DIRBUF（128 B）、個別CSV（各16 B）、個別ALV（各31 B）。作業領域の小計は222 B。これは旧z80packの全作業領域826 Bを置き換える確定配置ではない。DPH内のスクラッチ領域はドライブ別とする。原典第10章に照らしてDPB、XLT、各ポインタ、作業領域の配置を確認する。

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

static void cpm_io_reset(void) {
    fdc = (cpm_fdc_t){ .drive=0, .track=0, .sector=1,
        .dma_low=0x80, .dma_high=0, .status=0, .last_error=0 };
}
```

Core1専用状態は通常volatile不要。Core0から診断参照する場合は同期規約を別途設ける。

### 7.1 仮想USART実装原案

独立モジュールとし、公開関数名はvuart_XXXとする。ファイル名はvuart.c / vuart.hを提案名とする。ポートデコードはcpm_io側の責務。

```c
#define USART_STATUS 0x00u
#define USART_DATA   0x01u
#define USART_TXRDY  0x01u
#define USART_RXRDY  0x02u

uint8_t vuart_read_status(void);
uint8_t vuart_read_data(void);
void vuart_write_data(uint8_t data);
```

各関数は第3章・第4章の条件と公開順序に従い、待機ループを持たない。実装コードはStep 4で確定する。

### 7.2 FDC同期サービス

FDCOP：コマンド・ドライブ検証→前回TRIGGER解放待ち→DMB→パラメータ設定（HEAD=0）→DMB→TRIGGER=1→ACK待ち→DMB→RESULT待ち→DMB→ERROR取得・FDCST変換→DMB→RESULT=0→TRIGGER解放待ち→DMB→正常復帰。CHS/DMA検証はCore0側に集約可能。

全待機ループで非常脱出要求を監視する。非常脱出時は正常復帰と区別し、単純にWAITを解除しない。現行PIOコード確認後に具体的なCコードを確定する。提示コードは未ビルド。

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

## 9. CBIOS構築・検証

バイナリパッチ方式は撤回し、ユーザーがZ80アセンブラでソースを構築する。助手はソースレビュー、HEX/LST解析、原典との整合性・配置確認を担当する。変更範囲は原則CONST、CONIN、CONOUT、SELDSKの4ルーチンと必要な定数・付随変更に限定する。容量超過時は再レビューする。

### 9.1 コンソールルーチン案（Z80記法、未アセンブル）

```asm
CONST:  IN A,(USART_STATUS)
        AND USART_RXRDY
        RET Z
        LD A,0FFH
        RET
CONIN:  IN A,(USART_STATUS)
        AND USART_RXRDY
        JR Z,CONIN
        IN A,(USART_DATA)
        RET
CONOUT: IN A,(USART_STATUS)
        AND USART_TXRDY
        JR Z,CONOUT
        LD A,C
        OUT (USART_DATA),A
        RET
```

SELDSKはC=0/1を正常選択し、対応するDPHアドレスをHLに返す。他のドライブはHL=0で復帰する。既存の正常選択処理および原典のレジスタ規約を維持する。

### 9.2 構築手順

1. z80pack原典のアセンブラとビルド手順を調査する。
2. ユーザーの実行環境でアセンブラを動作させる。
3. 無変更bios.asmをアセンブルする。
4. 原典ディスクイメージからCBIOSバイナリを抽出する。
5. バイト単位で比較する。
6. 不一致があればソース版、アセンブラ仕様、未初期化領域等を調査する。
7. CONST、CONIN、CONOUT、SELDSKを変更する。
8. 再アセンブルし、コードサイズ・メモリ配置を検証する。

ソース、HEX、LST、BIN、可能ならシンボル一覧、ツール版・コマンド、比較記録を保存する。MOVCPMによる64 KiB構成の生成結果と第6章の配置を照合する。CCP/BDOSの機能変更はしない。

### 9.3 イメージ生成・受入条件

GETSYS/PUTSYS相当の処理はPC上のディスクイメージ抽出・組み込みで実現する方針。原典ブートローダを維持し、初期化済みCBIOSをFA00h～FCFFh（768 B）、作業領域を含む全体をFA00h～FFFFh（1536 B）に収める。ジャンプテーブルは維持する。DS領域を含む配置はLST等で確認する。

イメージ内BIOS先頭1680hは連続ロードを前提とする旧版算出値。実イメージで照合後に組み込み範囲を確定する。A/Bのシステム領域の有無を調査し、必要な対象のみ更新する。原典保存、ハッシュ、変更範囲、Flash読み戻し全バイト比較を記録する。

## 10. RESETと非常脱出

通常のCore1待機にはタイムアウトを設けず、Core0からの非常脱出要求を監視する。下位QMIの既存タイムアウトは維持する。

システム起動時およびモニタによるZ80 RESET時にCore1内部レジスタを初期化する。初期値は第7章のとおり。共有レジスタは進行中の処理を整理してから初期化する。Flash操作を強制中断しない。

非常脱出要求の伝達、RESETとPIO停止の順序、WAITとデータバス方向の復旧はStep 2で残項目を確認する。USB切断時の送信整理はStep 4、FLP完了・共有レジスタ再初期化はStep 6で検討する。総合試験はStep 9。具体的な問題が発生した時点で再レビューし、現段階では詳細を固定しない。

## 11. 改訂開発ステップと完了条件

| Step | 目的・アプローチ | 完了条件 |
|---:|---|---|
| 0 | 基本設計・追加レビュー統合 | Ver.1.1確認・承認 |
| 1 | Z80 I/Oバス基盤 | 概ね完了。残項目はStep 2で確認 |
| 2 | io_shared独立化、旧E000保護削除 | 64 KiB全域と制御領域の非干渉、回帰PASS |
| 3 | CP/M I/Oサービス、設定読み戻し、初期値、未実装ポート | 全ポート単体試験PASS（ダミー可） |
| 4 | 仮想USART・TinyUSB CDC統合 | 連続送受信・過負荷・切断復帰PASS、長大WAITなし |
| 5 | CBIOS構築、MOVCPM照合、イメージ生成、Flash格納 | 配置・原典整合性・全バイト読み戻し確認 |
| 6 | qmi_floppy統合、128 Bセクタ、CHS/DMA、復旧 | A/B READ/WRITE、50セクタ連続ロード比較PASS |
| 7 | LBA 0ロード、原典ブートローダ実行、BIOS起動 | A>表示 |
| 8 | DIR/TYPE/STAT/PIP/COM、WBOOT、コンソール制御 | A/B基本機能PASS |
| 9 | 不正CHS/DMA、USB切断、RESET、Flash異常、連続WRITE | 異常系と復旧・総合回帰PASS |

基準コミット36c2700、タグrefactor-complete。R1～R7回帰試験済みとの報告を継承する。最新ソースの再確認はStep 2で実施する。各工程の完了タグはcpm-stepN-completeとする。Step 5のPC作業はStep 2～4と並行可能。

### 11.1 Step 2詳細

| Substep | 作業 |
|---|---|
| 2-1 | 現行ソースレビュー、変更箇所抽出 |
| 2-2 | io_shared独立確保・共有レジスタ移行 |
| 2-3 | 旧共有領域の保護・ロード除外・DMA重複検査撤廃 |
| 2-4 | ビルド、既存機能回帰 |
| 2-5 | 64 KiB全域、E000h、双方向非干渉試験 |
| 2-6 | 下位8ビットデコード、複数ポート、RESET/WAIT復帰確認 |
| 2-7 | コミット、cpm-step2-completeタグ、開発記録 |

全域破壊試験はZ80 RESET保持中に実施し、Z80自身の試験コード・結果領域を破壊しない別試験も行う。ダミーレジスタ10,11,12,15,16（10進）に1,76,26,34h,12hを書き読み戻す旧試験案を利用可能。0100hにコード、0200hにPASS=A5h/FAIL=FFhを置く場合は起動JP・初期化を用意する。

### 11.2 Step 5詳細

5-1 原典・ソース・イメージ保存、5-2 構造・ハッシュ・配置確認、5-3 アセンブラ環境、5-4 無変更版比較、5-5 コンソール変更、5-6 SELDSK・DPH/DPB検証、5-7 再アセンブル・配置確認、5-8 イメージ生成、5-9 Flash格納・全バイト比較。第9章の手順を適用する。

### 11.3 重点試験

- Step 2：旧E000h台の通常メモリ読み書き、HEX/S-recordロード、制御領域との双方向非干渉。
- Step 3：全ポート、未定義IN=FF/OUT無視、初期値、FDCST非破壊読み出し。
- Step 4：STATUS非消費、D2～7=0、未読なし00h、ACK処理中、連続受信、TxRDY=0のOUT無視、CDC過負荷時の欠落・重複・順序（接続中）、受付許可の切断時保持、再接続、RESET。ロジアナでIORQ/RD/WR/WAITを確認し長大WAITがないこと。
- Step 6：A/B先頭・最終セクタ、4 KiB境界、128 B更新時の隣接保持、不正コマンド・ドライブ・CHS・DMA FF80h/FF81h、E000h DMA、50セクタ連続読み出しのバイト比較。
- Step 7～8：コールドブート50セクタ、WBOOT 44セクタ、SELDSK A/B成功・他HL=0、DIR/TYPE/SAVE/ERA/REN/STAT/PIP/COM、行編集、Ctrl+C、Ctrl+S/Ctrl+Q、長時間入力待ち。
- Step 9：USB切断、Flash処理中RESET、非常脱出、長時間連続動作、既存Z80バス/QMI/FLP回帰。

## 12. 設計レビュー決定記録

| 項目 | 最終決定 | 判断根拠 |
|---|---|---|
| Q1 | A: io_shared独立 | TPA衝突解消 |
| Q2-1 | 非ブロッキングIN | 旧決定：未読なし前回値 → Q15/Q16で改訂 |
| Q2-2 | 旧決定：FIFO格納完了 | Q24～Q26/Q40で改訂 |
| Q3 | A（第2回）: PRTSTA=00 | 未実装を表現 |
| Q4 | A: AUX IN=1A | EOF相当 |
| Q5 | 旧決定：SELDSKバイナリパッチ（Q14/Q17で撤回） | 選択時エラーと最小変更の両立 |
| Q6 | A: 読み戻し | 単体試験容易化 |
| Q7 | A: FF/無視 | 未定義アクセスで停止しない |
| Q8 | A: 原典ブートローダ | システム全体の動作検証 |
| Q9 | A: TRIGGER=0待ち（FDCのみ維持） | USARTはQ25で改訂 |
| Q10 | A: Step 0～9 | 段階的切り分け |
| Q11 | A: 境界超過エラー | 折り返しによる破壊防止 |
| Q12 | A: Z80 RESET時も初期化 | 再起動時の状態明確化 |
| Q13 | A: 非常脱出監視 | 通常タイムアウトなし、詳細は後工程 |

第1回：システム構成、ポート、メモリマップ、ディスク仕様を整理。共有領域衝突と未実装ドライブの課題を抽出。

第2回：共有領域独立、非ブロッキングIN、同期OUT、未実装ポート、SELDSK変更、DMA境界、RESET、非常脱出を決定。工程を0～9に再編。

第3回：SELDSKは再アセンブルでなくバイナリパッチとする。非常脱出は方針のみ固定し、個別問題発生時に詳細検討。CONIN互換性を試験に引き継ぐ。

### 12.1 追加レビュー Q14～Q40（全項目合意）

| No. | 確定内容 |
|---|---|
| Q14 | CBIOSソース変更・再アセンブル |
| Q15 | CONINでRxRDYポーリング |
| Q16 | 未読なしDATA IN=00h、前回値廃止 |
| Q17 | SELDSKソース変更 |
| Q18 | 原則4ルーチンに変更限定 |
| Q19 | 無変更版アセンブル・原典比較 |
| Q20 | 原典ブートローダ維持、超過時再検討 |
| Q21 | 送受信状態を統合 |
| Q22 | D0=TxRDY、D1=RxRDY |
| Q23 | CONSTは00h/FFhを返す |
| Q24 | CONOUTでTxRDYポーリング |
| Q25 | DATA OUTは要求公開で完了 |
| Q26 | TRIGGER=0かつTXREADY!=0（Q40に従う） |
| Q27 | 受付不可OUT無視、エラーフラグ不要 |
| Q28 | USB切断時の許可・要求保持、RP2350B RESET例外、FIFOまで保証 |
| Q29 | FDC同期WAIT維持（早期立ち上げ優先） |
| Q30 | 8251A最小サブセット |
| Q31 | 00h STATUS、01h DATA |
| Q32 | TxRDY/RxRDYビット配置は8251Aと同じ |
| Q33 | STATUS OUT無視 |
| Q34 | PE/OE/FE/SYNDET未実装、0 |
| Q35 | DSR未実装、0 |
| Q36 | TxEMPTY未実装、0 |
| Q37 | モード・コマンド設定なし |
| Q38 | 独立モジュール、vuart_XXX関数名 |
| Q39 | USART_STATUS、USART_DATA名称 |
| Q40 | 案C：取り消しのない1バイト送信受付許可 |

追加決定：Digital Research原典最優先、CCP/BDOS原典維持・MOVCPMによる配置調整、ユーザー自身がアセンブルする。旧Q26のTRIGGER単独判定は撤回。Q28重複回答の後者をQ29、関数名指定をQ38として整理した。

## 13. 未検証事項・詳細設計への引継ぎ

| 項目 | 状態・対応工程 |
|---|---|
| 最新PIO/Core1ソース、独立化済み範囲 | Step 2で確認 |
| 非常脱出伝達・PIO復旧 | Step 2以降 |
| USB FIFO受理・切断・受付許可の具体条件 | Step 4 |
| 実Flash容量・予約領域 | Step 5 |
| イメージ実サイズ、ハッシュ、システム領域 | Step 5 |
| MOVCPM生成結果、原典との配置一致 | Step 5 |
| 原典BIOS規約、DPH/DPB/XLT、作業領域 | Step 5 |
| アセンブラ・無変更版比較・変更版HEX/LST | Step 5（ユーザー実行） |
| BEGDAT/ENDDAT、BIOS全体の収まり | Step 5 |
| BDOS実イメージと調査ソースの一致 | Step 5 |
| FLP非常脱出・再初期化 | Step 6 |
| 提示コード | 未ビルド・未実機検証 |

旧版のメモリ配置・ディスク形式は継承した設計値であり、本版作成時に外部資料の再取得・実バイナリ照合はしていない。ファイル名vuart.c/hは関数名に合わせた提案であり、実装時に確定する。

## 14. 参照資料

- **最優先規範資料：** [Digital Research, CP/M 2.2 Alteration Guide (1979)](https://bitsavers.trailing-edge.com/pdf/digitalResearch/cpm/2.2/CPM_2.2_Alteration_Guide_1979.pdf) — BIOSエントリ、ディスクパラメータ、GETSYS/PUTSYS、ブートローダ、システム生成。
- [CP/M 2.2 BDOSソース（参考）](https://github.com/brouhaha/cpm22/blob/master/bdos.asm)
- [z80packホストI/O（参考）](https://github.com/udo-munk/z80pack/blob/master/cpmsim/srcsim/simio.c)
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

## 15. 変更履歴・承認

| 版 | 日付 | 内容 |
|---|---|---|
| 1.0 | 2026-12-05 | 第1～3回レビュー統合 |
| 1.1 | 2026-12-07 | Q14～Q40、原典優先、MOVCPM、CBIOS再構築、仮想USART、送信受付許可、Step 2/3入替・Step 5詳細化 |

変更理由：BDOSがCONSTなしでCONINを呼ぶ経路を確認したため、入力待ちをCBIOSへ移した。送信も同様にCBIOSポーリングとし、CDC過負荷時の長大WAITを排除する。FDCは既存資産活用のため例外として同期方式を維持する。バイナリパッチを撤回し、原典規約に従う再アセンブル方式に変更した。

承認状態：未承認。本版の内容確認・承認後にStep 0を完了し、Step 2-1へ進む。
