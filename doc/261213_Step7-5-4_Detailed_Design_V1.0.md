# Step 7-5-4 確定詳細設計書 Ver.1.0

対象：z80_pio_core0 / RP2350 / CP/M 2.2  
状態：Q36～Q58 承認済み、実装・実機検証前  
関連文書：Step7-5-4_Implementation_Test_Plan_V1.0.md

## 1. 目的と責任分離

Core1側でディスクイメージの属性を管理し、XMODEM転送の基盤を整備する。Core0のRAWサービスと共有プロトコルは原則変更しない。ディスク内容と属性を分離し、不要なFlash消去を避ける。メタデータはイメージ内容の正しさや起動可能性を保証しない。

## 2. モジュール構成（Q36～Q37、Q52、Q56）

| モジュール | 責任 |
|---|---|
| disk_metadata.c/.h | 検証、符号化、復号、RAW経由の読み書き・無効化 |
| crc16.c/.h | CRC16/XMODEM共通処理 |
| parse_utils.c/.h | ASCII十進数変換 |
| boot_monitor.c | xs引数解析、表示、セッション管理、エラー報告 |
| raw_client.c/.h | 既存同期RAW API、セッション照合追加 |
| pt_qmi_floppy.c | メタデータに重複する論理セクタの排除 |
| conf.h | 物理容量および DISK_METADATA_SIZE の共通定義 |

メタデータ処理はCore1専用、非再入。既存raw_buffer（4096 B）を利用し、追加の4 KiB作業バッファを製品コードに設けない。純粋関数はFlash、CDC、RAWに依存しない。

## 3. 物理配置と定数（Q37、Q56による部分改訂）

`DISK_METADATA_SIZE = 32u` は conf.h に置く。`DISK_IMAGE_SIZE_UNIT = 128u`、`DISK_METADATA_FILENAME_MAX = 15u` は disk_metadata.h に置く。RAW_BLOCK_SIZE、DRIVE_A_SIZE、DRIVE_B_SIZE、NUM_DRIVE は既存定義を再利用する。内部定数は MAGIC=`FD1:`、CRC桁数4、padding=0xFF。

| 項目 | 値（各ドライブ） |
|---|---:|
| 物理容量 | 262144 B (0x40000) |
| 最終ブロック相対位置 | 0x3F000 |
| メタデータ相対位置 | 0x3FFE0 |
| ブロック内位置 | 4064 (0xFE0) |
| 最大イメージSIZE | 262016 (0x3FF80) |
| 最大イメージ末尾とメタデータ間の余白 | 96 B |
| 標準CP/Mイメージ | 256256 B (77×26×128) |

A物理開始0x380000、B物理開始0x3C0000。メタデータ物理位置はA=0x3BFFE0、B=0x3FFFE0。Core1は物理Flashアドレスを直接使用しない。

```c
block_offset = capacity - RAW_BLOCK_SIZE;
metadata_offset = capacity - DISK_METADATA_SIZE;
metadata_pos = RAW_BLOCK_SIZE - DISK_METADATA_SIZE;
max_image_size = ((capacity - DISK_METADATA_SIZE) / DISK_IMAGE_SIZE_UNIT)
                 * DISK_IMAGE_SIZE_UNIT;
```

容量配列はドライブ検証後に参照する。静的検査：各容量がブロック以上かつブロック境界に整列、metadata <= block、blockは128の倍数、最大SIZEは6桁以内、4+6+1+15+1+4+1 <= 32。

## 4. データ形式（Q38～Q43）

```c
typedef struct {
    uint32_t size;
    char filename[DISK_METADATA_FILENAME_MAX + 1u];
} disk_metadata_t;
```

構造体を直接シリアライズしない。格納形式は `FD1:SIZE,FILENAME,CRC16` + NUL + 残り全FF。SIZEはASCII十進数、正の128 B倍数、最大値以下。Encodeは先頭ゼロなし、Decodeは先頭ゼロを許容。FILENAMEはASCII英数字、`.`、`-`、`_` のみ、空文字列可、最大15文字。大文字小文字を保持し、切り詰め・自動置換・拡張子強制はしない。配列内NULを確認する。

CRC16は最後の区切りカンマより前の元のASCII列に対して計算する。最終カンマ、CRC文字列、NUL、FFは含めない。Encodeは4桁大文字16進、Decodeは大小文字を許容。NULは32 B内に必須、以降はすべてFF（余白0 Bも可）。全32 BがFFの場合のみEMPTY。

例：`FD1:256256,drive-a.dsk,XXXX` はASCII 27 B、NUL 1 B、FF 4 B。XXXXは実際のCRC16に置換する。空名の場合のCRC対象は `FD1:256256,`。

### CRC16（Q42）

CRC16/XMODEM：poly=0x1021、init=0、refin/refout=false、xorout=0、123456789→0x31C3、空→0。ビット演算方式、LUTなし、静的状態なし、両コアで再入可能。

```c
uint16_t crc16_init(void);
uint16_t crc16_update(uint16_t crc, const void *buffer, size_t length);
uint16_t crc16_finish(uint16_t crc);
uint16_t crc16_compute(const void *buffer, size_t length);
```

updateは各バイトをCRC上位8ビットにXORし、8回左シフト（旧bit15が1なら0x1021をXOR）、16ビットに切り詰める。finishは恒等変換。computeはinit/update/finishを利用する。NULLは長さ0の場合のみ許容。非整列入力可、入力変更なし。PC側は共通ソース必須ではなく、同一アルゴリズムと独立試験ベクトルを使用する。

### 十進数解析（Q39、Q52）

```c
bool parse_decimal_u32(const char *text, size_t length, uint32_t *value);
```

NULL、長さ0、ASCII数字以外を拒否。各桁で `result > (UINT32_MAX - digit) / 10u` を検査してから積和を行う。失敗時出力保持。SIZEの範囲・倍数検証はdisk_metadata側の責任。明示長により非NUL部分文字列にも対応する。

## 5. 結果コードと純粋API（Q44～Q45）

```c
typedef enum {
    DISK_METADATA_OK = 0,
    DISK_METADATA_EMPTY = 1,
    DISK_METADATA_INVALID = 2,
    DISK_METADATA_ERR_PARAM = 3,
    DISK_METADATA_ERR_READ = 4,
    DISK_METADATA_ERR_WRITE = 5,
    DISK_METADATA_ERR_SESSION = 6
} disk_metadata_result_t;

disk_metadata_result_t disk_metadata_validate(uint32_t drive, const disk_metadata_t *metadata);
disk_metadata_result_t disk_metadata_encode(uint32_t drive, const disk_metadata_t *metadata, uint8_t buffer[DISK_METADATA_SIZE]);
disk_metadata_result_t disk_metadata_decode(uint32_t drive, const uint8_t buffer[DISK_METADATA_SIZE], disk_metadata_t *metadata);
```

不正ドライブ・NULLはERR_PARAM。不正内容はINVALID。Decodeは全FFをEMPTYとする。Encodeはローカル32 B、Decodeはゼロ初期化したローカル構造体に構築し、成功時のみ出力にコピー。失敗時出力保持、入力変更なし。バッファは呼び出し側が32 B以上確保する。xr/xvの全物理容量へのフォールバックはEMPTY/INVALIDのみ、READ失敗では行わない。

## 6. RAWアクセスと所有権（Q46～Q48）

```c
typedef struct {
    uint32_t raw_error;
    uint32_t raw_detail;
} disk_metadata_error_t;

bool raw_session_matches(uint32_t drive);
disk_metadata_result_t disk_metadata_read(uint32_t drive, disk_metadata_t *metadata, disk_metadata_error_t *error);
disk_metadata_result_t disk_metadata_write(uint32_t drive, const disk_metadata_t *metadata, disk_metadata_error_t *error);
disk_metadata_result_t disk_metadata_invalidate(uint32_t drive, disk_metadata_error_t *error);
```

errorは省略可、入口で0/0に初期化。RAW失敗直後に戻り値とraw_get_detail()を保存する。RAW WRITE内部のVerify READ失敗もERR_WRITEとして返す。純粋APIにはerror引数を追加しない。

セッション所有者は呼び出し元（boot_monitorまたはXMODEMモジュール）。メタデータAPIはACQUIRE/RELEASEを行わない。raw_session_matchesは `session_active && session_drive == drive` を返し、状態変更なし。引数検証後、セッション不一致ならERR_SESSION（error=0/0）。xs/xr/xv/xwは必要な一連の処理で所有権を保持する。

ACQUIRE失敗時は未取得セッションをRELEASEしない。操作失敗時も取得済みセッションはRELEASEを試みる。元エラーとRELEASEエラーを別々に保存・表示。RELEASE失敗時はコマンド失敗とし、解放未確認の間は新規Flashアクセス・Z80起動を禁止。強制解放しない。

READは最終4 KiBをraw_readし、raw_buffer+4064から直接Decode。引数・セッションエラーではバッファ不変、RAW READ失敗時バッファ内容は未保証、成功時はDecode結果にかかわらず全ブロックが格納される。

## 7. WRITE・INVALIDATE・省略（Q49～Q51）

WRITEは引数・セッション確認後、ローカル32 BにEncodeしてからFlashへアクセスする。INVALIDATEはローカル32 Bを全FFにする。共通内部関数 `metadata_replace(drive, data, error)` を利用する。dataはraw_bufferと重複しないこと。

1. 最終4 KiBをRAW READ。失敗ならERR_READ、WRITEしない。
2. 末尾32 Bをmemcmp。完全一致ならOK、ERASE/PROGRAM/Verify READなし。
3. 異なる場合のみ末尾32 Bをコピーし、全4096 BをRAW WRITE。
4. RAW内部のCRC32 readback検証結果を利用し、追加READ/Decodeは行わない。失敗ならERR_WRITE。

旧メタデータのDecodeは不要。論理的に同じ値でも表記が違えば正規表記に更新する。INVALIDATE成功はOK（次回READがEMPTY）。正常時は先頭4064 Bを保持。初回READ失敗ではFlash変更なし。WRITE失敗時はブロック全体とraw_bufferの内容を保証しない。自動再試行・復元・強制解放はしない。電源断に対する原子性は保証外。

既存RAW測定からの概算：通常約70 ms、同一内容約10 ms。今回APIの実測値ではない。

## 8. xsコマンド（Q52～Q55）

書式：`xs a/b [SIZE] [FILENAME]`。ドライブ必須。引数0個は表示、1個は全ASCII数字ならSIZE、それ以外はFILENAME候補、2個はSIZE→FILENAMEの位置指定、3個以上は拒否。数字だけの名前はSIZE明示時に指定可能。数値の範囲外・オーバーフローは名前に再解釈しない。`-128`等は単独なら名前候補（許容文字検証を行う）。

内部構造候補：
```c
typedef struct {
    uint32_t drive;
    bool size_specified;
    bool filename_specified;
    uint32_t size;
    const char *filename;
} xs_args_t;
```

filenameは入力バッファへのポインタ。コマンド中のみ有効。`is_decimal_string()` はNULL/空をfalseとする。明らかな引数エラーはACQUIRE前に検出し、共通検証規則を利用する。

| 旧状態 | SIZE省略 | FILENAME省略 |
|---|---|---|
| OK（表示上VALID） | 旧SIZE継承 | 旧名継承 |
| EMPTY/INVALID | 拒否 | 空名（SIZE明示必須） |
| READ等のエラー | 中止 | 中止 |

`*` はFILENAME消去指定（格納する文字ではない）。SIZE省略規則は通常と同じ。旧INVALIDの部分救済、FF走査、標準容量等による自動推定は禁止。両項目明示でもREAD失敗なら中止。

内部 `xs_build_metadata(args, old_result, old_metadata, new_metadata)` はローカル構造体に合成し、明示項目を上書き、最終Validate成功時のみ出力する。Flash操作なし。表示のみはREADで終了し、WRITEしない。設定はACQUIRE→READ→合成→Validate→WRITE→RELEASE。状態（VALID/EMPTY/INVALID）、SIZE、FILENAME、設定前後および成否を表示する。RAW詳細とRELEASE異常を区別する。HELPに書式、許容文字、消去指定を記載する。表示文言の厳密な整形は実装時に確認する。

xsは属性のみを検証し、実イメージサイズ・CRC32・ファイルシステム・起動可否は検証しない。

## 9. FLOPPY領域保護（Q56）

`pt_qmi_floppy_init()` の論理セクタ数を `(capacity[i] - DISK_METADATA_SIZE) / sector_size[i]` に変更する。既存valid_request()でREAD/WRITE双方を拒否する。

| セクタサイズ | セクタ数 | 最大許可LBA | 最初の拒否LBA |
|---|---:|---:|---:|
| 128 | 2047 | 2046 | 2047 |
| 256 | 1023 | 1022 | 1023 |

最終4 KiB全体は禁止しない。既存RMWでメタデータを保持する。物理容量・RAWアクセス範囲・CP/Mジオメトリ（2002セクタ）は変更しない。drive_size[]の全参照箇所とRAW初期化時の容量検証を実装前に調査する。

## 10. HEX互換性（Q57 改訂案A）

既存Drive A専用HEXローダーの256256 B範囲、レコード解析、キャッシュ、WRITE/READ比較を維持する。HEXローダーはSIZE・FILENAME・CRC16に関与せず、開始時・WRITE時・EOF時の無効化、自動生成、自動修正を一切行わない。メタデータ用状態変数やRAW操作を追加しない。

HEX転送中・復旧要求中はxs/xr/xv/xwを禁止する。メタデータの有効性をCP/M起動条件に追加しない。

**HEX転送後の属性と実イメージの整合性管理はユーザー責任とする。** 例えばSIZE=128000 Bのまま256256 BのHEXイメージを書いてもSIZEは128000 Bを保持する。必要なら `xs a 256256` で更新する。この責任を操作説明書にも明記する。

## 11. XMODEMとの接続

本工程ではSOH(128 B)、STX(1024 B)、番号と補数、CRC16、バイナリ透過の基本処理まで。タイムアウト・再送・EOT・CAN・重複処理の詳細は後続工程。通常xwは旧属性を無効化してからイメージを書き、全体検証後に新属性を設定する。無効化失敗時はイメージWRITE禁止。SIZEは受理した一意のペイロード長（パディング含む）、名前なし。rawモードは全物理容量を対象とする。全体CRC32はメタデータに保存しない。

## 12. 承認・残事項

Q36～Q58は承認済み。Q37の定数配置はQ56で部分改訂、Q57は改訂案Aのみ有効。Q58の試験仕様は別冊参照。最新ソースとの依存関係、条件コンパイル、具体的な表示整形・テスト配置は実装時確認。本文は会話で確定した設計の整理であり、最新リポジトリとの再照合、ビルド、実機試験は本書作成時には未実施。
