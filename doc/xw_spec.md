# **xw確定仕様書 Ver.1.0**

**対象プロジェクト：** `z80_pio_core0`\
**開発工程：** Step 7-5-7\
**設計確定日：** 2026年12月18日\
**設計根拠：** Q100～Q113の確定事項

## **1. 目的**

XMODEMによる仮想フロッピーイメージの書き込み機能`xw`を実装する。

既に開発・検証を完了した`xr`（読み出し）、`xv`（比較検証）と合わせ、仮想フロッピーイメージの転送機能を完成させる。

設計にあたっては、既存コードの再利用、SRAM消費量の抑制、Flash寿命の延長、異常終了時の安全性を重視する。

## **2. コマンド仕様**

```
xw a
xw b
xw a raw
xw b raw
```

| 項目        | 通常モード         | RAWモード         |
| --------- | ------------- | -------------- |
| 書き込み開始位置  | 0             | 0              |
| 最大受信サイズ   | 262016 bytes  | 262144 bytes   |
| 受信サイズ     | 128 bytesの整数倍 | 262144 bytes固定 |
| メタデータ     | 自動生成          | 受信データに含む       |
| 受信範囲外     | 保持            | 該当なし           |
| 事前読み出し    | 実施            | 省略             |
| 同一データ書き込み | 省略            | 全ブロック書き込み      |
| 最終CRC32検証 | 実施            | 実施             |

通常モードの最大受信サイズは`0x3FF80`、RAWモードのサイズは`0x40000`とする。

XMODEMのパディングは除去しない。正常受信したペイロードの総バイト数をイメージサイズとして扱う。

## **3. 確定事項一覧**

| No.  | 採用案 | 確定仕様                      |
| ---- | --- | ------------------------- |
| Q100 | A   | 既存の4 KiB raw_bufferを使用    |
| Q101 | A   | 異常時は未書き込みキャッシュを破棄         |
| Q102 | C   | 最初の正常パケット受信時にメタデータ無効化     |
| Q103 | A   | Flash変更処理直前にDrive A起動禁止   |
| Q104 | A   | Drive Aへのxw全処理成功時のみ起動禁止解除 |
| Q105 | A   | 全データ書き込み後にCRC32読み戻し検証     |
| Q106 | B   | RAWモードの事前読み出し省略           |
| Q107 | A   | 簡潔な転送統計・検証結果表示            |
| Q108 | A   | 変更のないブロックへの書き込み省略         |
| Q109 | A   | メタデータ無効化は全FFh             |
| Q110 | A   | 受信範囲外の既存データ保持             |
| Q111 | A   | Flash異常時の独自再試行なし          |
| Q112 | A   | 既存タイムアウト・TeraTerm進捗表示を利用  |
| Q113 | A   | 一時的な障害注入機構を導入             |

## **4. システム構成**

![](img/100-xw-spec-001.svg)

今回の主な実装対象既存機構

XMODEM受信エンジンおよびCore0側のFlashアクセス機構は原則として変更しない。

## **5. Flash領域構成**

<figure>
<img src="img/101-xw-spec-002.svg" />
<figcaption>
Flash物理オフセット。MD（32 bytesのメタデータ領域）は説明のため拡大。
</figcaption>
</figure>

| 項目      | Drive A      | Drive B      |
| ------- | ------------ | ------------ |
| 先頭アドレス  | 0x380000     | 0x3C0000     |
| メタデータ先頭 | 0x3BFFE0     | 0x3FFFE0     |
| 物理容量    | 262144 bytes | 262144 bytes |
| メタデータ容量 | 32 bytes     | 32 bytes     |

通常モードでは128 bytes単位のサイズ制約により、メタデータ直前に96 bytesの非転送領域が残る。この領域も保持する。

## **6. 書き込みキャッシュ仕様**

既存の`raw_buffer`を唯一の4 KiBデータキャッシュとして使用する。新たな4 KiBバッファは確保しない。

通常モードでは、対象ブロックを`raw_read()`で読み出し、受信データとの比較を行う。不一致部分のみをコピーし、`cache_dirty`を設定する。

RAWモードでは事前読み出しを行わず、受信データを順次格納する。

![](img/102-xw-spec-003.svg)

ブロック境界をまたぐパケットは、受信コールバック内で分割処理する。

通常モードの最終部分ブロックは正常受信終了後に確定する。異常終了時は未確定キャッシュを破棄し、既に書き込んだブロックのロールバックは行わない。

## **7. 処理フロー**

```marmaid
flowchart TD
 A[xwコマンド] --> B[引数・実行条件確認]
 B --> C[RAW acquire]
 C --> D[XMODEM受信開始]
 D --> E[正常データパケット]
 E --> F{最初のパケットか}
 F -->|Yes・通常モード| G[メタデータ無効化]
 F -->|その他| H[キャッシュ格納]
 G --> H
 H --> I{ブロック充填完了}
 I -->|Yes| J[必要に応じてraw_write]
 I -->|No| K{受信終了}
 J --> K
 K -->|継続| E
 K -->|正常終了| L[受信サイズ確認]
 L --> M[最終キャッシュ確定]
 M --> N[CRC32読み戻し検証]
 N --> O[通常モードのみメタデータ確定]
 O --> P[RAW release]
 P --> Q{全処理成功}
 Q -->|Yes| R[Verify PASS]
 Q -->|No| S[Verify FAIL]
```


```mermaid
sequenceDiagram
    participant C1 as Core1
    participant C0 as Core0
    participant F as Flash

    C1->>C0: RAW WRITE要求
    C0-->>C1: ACK
    C0->>F: ERASE
    C0->>F: PROGRAM × 16
    C0->>F: READ-back
    C0->>C0: CRC32照合
    C0-->>C1: RESULT
    C1->>C0: RESULTクリア
    C0-->>C1: TRIGGERクリア
```

各処理段階で異常が発生した場合は、それ以降の書き込み・メタデータ確定を行わず、キャッシュ破棄とRAW release処理へ合流する。

## **8. メタデータ管理**

通常モードでは、最初の正常データパケット受信時にメタデータを無効化する。

無効化は32 bytesすべてをFFhとする。既に全FFhの場合は書き込みを省略する。

全データ書き込みとCRC32読み戻し検証が成功した後、以下の内容でメタデータを確定する。

| フィールド    | 設定内容         |
| -------- | ------------ |
| SIZE     | 正常受信データ量     |
| FILENAME | 空文字列         |
| その他      | 既存メタデータ形式に従う |

RAWモードではメタデータの個別操作を行わない。

## **9. Drive A起動禁止管理**

専用のSRAM上のフラグを設ける。

```
static bool drive_a_boot_inhibited = false;
```

Drive Aへの最初のFlash変更処理直前に設定し、`xw a`または`xw a raw`の全処理が正常終了した場合にのみ解除する。

Drive Bへの操作、`r`、HEX転送、`xs`、`xr`、`xv`では解除しない。

起動禁止中の`b`コマンドは拒否する。

```
ERROR: Drive A image write incomplete.
Use xw a or xw a raw to recover.
```

本フラグは不揮発化しない。電源再投入やRP2350リセットをまたいだ起動禁止は保証しない。

既存のHEXローダーの異常管理およびRAW release失敗ラッチは独立して維持する。

## **10. CRC32検証と正常終了条件**

Flashから受信範囲を改めて読み出し、CRC32を計算する。

通常モードでは実受信サイズ、RAWモードでは262144 bytes全体を対象とする。

以下のすべてを満たした場合にのみ正常終了とする。

- XMODEM受信結果がOK。
- 受信サイズが有効。
- 必要なFlash書き込みがすべて成功。
- 読み戻しCRC32と受信CRC32が一致。
- 通常モードでのメタデータ確定が成功。
- RAW releaseが成功。

XMODEMのEOTに対するACKは、最終Flash書き込みや読み戻し検証より先に送信される。したがって、PC側の転送成功表示だけでは`xw`全体の成功を保証しない。

## **11. 結果表示仕様**

通常モードでの正常終了例を示す。数値は表示形式を説明するための例であり、実測値ではない。

```
]xw a
Drive A: 262016 bytes (MAX)
Start XMODEM send (CRC mode).

XMODEM receive: OK
Bytes   : 256256
Packets : 256
Retries : 0
CRC32   : 31AAE789
Elapsed : 18500 ms
Readback CRC32: 31AAE789
Metadata: OK
Verify  : PASS
]
```

RAWモードでは`Metadata: OK`を表示しない。

`Elapsed`はXMODEM受信処理の所要時間とし、受信後の処理時間は含まない。

**最終成功判定は**`Verify : PASS`**とする。**

## **12. 異常処理仕様**

| 異常             | 対応           |
| -------------- | ------------ |
| XMODEM CRC16異常 | 既存の再送処理      |
| パケット重複         | 既存の重複処理      |
| サイズ超過          | 受信中断         |
| RAWサイズ不足       | 未確定キャッシュ破棄   |
| ユーザーキャンセル      | 受信中断・キャッシュ破棄 |
| Flashアクセス異常    | 再試行せず異常終了    |
| CRC32不一致       | メタデータ確定禁止    |
| メタデータ更新失敗      | 異常終了         |
| RAW release失敗  | 既存の異常ラッチ設定   |

XMODEM通信中のテキスト出力は禁止する。独自の進捗表示や全体タイムアウトは追加しない。

## **13. 試験方針**

既存のMODE26を使用する。

一時的な障害注入機構によって、メタデータ無効化、キャッシュ読み出し、ブロック書き込み、最終書き込み、CRC32読み戻し、CRC32不一致、メタデータ確定の各異常処理を検証する。

試験完了後は障害注入コードを完全撤去し、独立したFlash内容比較、バックアップからの復元、CP/M起動を含む回帰試験を実施する。

# **Step 7-5-7-2：4 KiB書き込みキャッシュ実装**

## **1. 最新版ソースコードのレビュー結果**

GitHubの`main`ブランチから関連ソースコードを取得し、確認しました。

| 確認対象             | 結果         |
| ---------------- | ---------- |
| RAW書き込みAPI       | 既存APIを利用可能 |
| raw_bufferの再利用   | 可能         |
| 下位層の同一データ書き込み省略  | 実装されていない   |
| メタデータ無効化API      | 実装済み       |
| メタデータ更新時の既存データ保持 | 実装済み       |
| 4 KiB単位の書き込み検証   | 実装済み       |

### **1.1 raw_service.c**

[raw_service.c — GitHub](https://github.com/tendai22/z80_pio_core0/blob/main/raw_service.c?utm_source=chatgpt.com)

`raw_execute_write()`および`raw_execute_poll()`を確認しました。

4 KiB書き込み時の処理は以下のとおりです。

```
raw_write(offset, 4096)
    ↓
書き込み前CRC32計算
    ↓
4 KiB ERASE
    ↓
256 bytes PROGRAM × 16
    ↓
4 KiB READ-back
    ↓
読み戻しCRC32照合
```

重要な確認結果は、**書き込み後の読み戻しにおいてraw_buffer自体が上書きされる**ことです。

ただし、今回の設計では書き込み完了後にキャッシュを無効化するため、問題ありません。

また、下位層には既存データとの比較による書き込み省略処理がありません。したがって、Q108で決定した`cache_dirty`による管理は有効です。

### **1.2 disk_metadata.c**

[disk_metadata.c — GitHub](https://github.com/tendai22/z80_pio_core0/blob/main/disk_metadata.c?utm_source=chatgpt.com)

以下の関数が既に実装されています。

```
disk_metadata_result_t disk_metadata_invalidate(
    uint32_t drive,
    disk_metadata_error_t *error);
```

内部処理は、今回のQ109の確定仕様にそのまま合致しています。

- 32 bytesの全FFhデータを生成する。
- 最終4 KiBブロックを読み出す。
- 既存メタデータと比較する。
- 一致していれば書き込みを省略する。
- 不一致ならメタデータ部分のみ変更する。
- 4 KiBブロック全体を書き込む。

したがって、**disk_metadata.cの改修は不要です。**

### **1.3 結論**

今回の書き込みキャッシュ実装は、`boot_monitor.c`への追加だけで実現できる見通しです。

| ファイル            | 改修方針 |
| --------------- | ---- |
| boot_monitor.c  | 追加実装 |
| disk_metadata.c | 変更なし |
| raw_service.c   | 変更なし |
| raw_client.c    | 変更なし |
| xmodem.c        | 変更なし |
| CMakeLists.txt  | 変更なし |

既存機能を十分に活用できる構成になっています。

## **2. 実装コード**

今回は段階的に進めるため、まず書き込みキャッシュと受信コールバックを実装します。コマンド統合は次工程とします。

対象ファイルは[boot_monitor.c](https://github.com/tendai22/z80_pio_core0/blob/main/boot_monitor.c?utm_source=chatgpt.com)です。

### **2.1 Drive A起動禁止フラグ**

既存のモニター状態管理変数の定義付近に追加します。

```
static bool drive_a_boot_inhibited = false;
```

### **2.2 xw書き込みコンテキスト**

既存の`bm_xv_execute()`の後、`bm_xw_execute()`を追加する予定の位置に、以下を追加します。

```
//
// XMODEM write destination.
//
// Core1 only.
// Reuse the shared RAW buffer.
// Not reentrant.
//
typedef struct {

    uint32_t drive;
    uint32_t max_size;

    bool raw_mode;
    bool metadata_invalidated;

    uint32_t position;

    bool cache_valid;
    bool cache_dirty;
    uint32_t cache_offset;

    uint32_t raw_error;
    uint32_t raw_detail;

    disk_metadata_result_t metadata_result;
    disk_metadata_error_t metadata_error;

    bool range_error;

} bm_xw_target_t;

static bm_xw_target_t xw_target;
```

`position`は次に受信すべきデータのオフセットです。

RAWモードで未充填のブロックを書き込まないことを保証するためにも使用します。

### **2.3 キャッシュ破棄関数**

```
//
// Discard the current cache.
//
// No Flash access.
// No buffer initialization.
//
static void bm_xw_cache_discard(void) {

    xw_target.cache_valid = false;
    xw_target.cache_dirty = false;
}
```

異常終了時にも使用します。`raw_buffer`の内容自体は変更しません。

### **2.4 キャッシュ書き込み関数**

```
//
// Flush the current RAW block.
//
// RAW mode requires a complete block.
// No console output.
//
static bool bm_xw_cache_flush(void) {

    if (!xw_target.cache_valid)
        return true;

    //
    // RAW mode must never write
    // an incomplete block.
    //
    if (xw_target.raw_mode &&
        xw_target.position -
            xw_target.cache_offset != RAW_BLOCK_SIZE) {

        xw_target.range_error = true;

        bm_xw_cache_discard();

        return false;
    }

    //
    // Skip unchanged blocks.
    //
    if (!xw_target.cache_dirty) {

        bm_xw_cache_discard();

        return true;
    }

    //
    // Inhibit Drive A boot before
    // attempting a Flash modification.
    //
    if (xw_target.drive == 0u)
        drive_a_boot_inhibited = true;

    uint32_t error = raw_write(
        xw_target.cache_offset,
        RAW_BLOCK_SIZE);

    if (error != RAW_ERR_OK) {

        xw_target.raw_error = error;
        xw_target.raw_detail =
            raw_get_detail();

        bm_xw_cache_discard();

        return false;
    }

    //
    // raw_write() uses raw_buffer
    // for read-back verification.
    //
    bm_xw_cache_discard();

    return true;
}
```

通常モードでは`cache_dirty == false`ならFlash書き込みを行いません。

RAWモードでは、4 KiBすべてが充填されていない状態での書き込みを明示的に拒否します。

### **2.5 キャッシュ準備関数**

```
//
// Prepare a new RAW block.
//
// IMAGE mode:
//   Read existing block.
//
// RAW mode:
//   No read and no initialization.
//
static bool bm_xw_cache_prepare(
    uint32_t block_offset) {

    //
    // Reuse the current block.
    //
    if (xw_target.cache_valid &&
        xw_target.cache_offset == block_offset) {

        return true;
    }

    //
    // The previous block must have
    // been flushed already.
    //
    if (xw_target.cache_valid) {

        xw_target.range_error = true;

        return false;
    }

    //
    // Preserve existing data in IMAGE mode.
    //
    if (!xw_target.raw_mode) {

        uint32_t error = raw_read(
            block_offset,
            RAW_BLOCK_SIZE);

        if (error != RAW_ERR_OK) {

            xw_target.raw_error = error;
            xw_target.raw_detail =
                raw_get_detail();

            return false;
        }
    }

    xw_target.cache_offset = block_offset;
    xw_target.cache_dirty = false;
    xw_target.cache_valid = true;

    return true;
}
```

Q106に従い、RAWモードでは`raw_read()`も`memset()`も実行しません。

### **2.6 メタデータ無効化関数**

```
//
// Invalidate metadata before accepting
// the first IMAGE data packet.
//
// Must be called before preparing
// the first RAW cache.
//
static bool bm_xw_invalidate_metadata(void) {

    if (xw_target.raw_mode ||
        xw_target.metadata_invalidated) {

        return true;
    }

    //
    // The metadata operation may modify Flash.
    //
    if (xw_target.drive == 0u)
        drive_a_boot_inhibited = true;

    xw_target.metadata_result =
        disk_metadata_invalidate(
            xw_target.drive,
            &xw_target.metadata_error);

    if (xw_target.metadata_result !=
        DISK_METADATA_OK) {

        return false;
    }

    xw_target.metadata_invalidated = true;

    return true;
}
```

メタデータ無効化処理も`raw_buffer`を使用します。

このため、必ず最初のキャッシュ準備より前に実行します。

### **2.7 XMODEM受信コールバック**

今回の実装の中心部分です。

```
//
// Store received DATA into the RAW cache.
//
// Called only for a new, validated packet.
// Support packets crossing a RAW block boundary.
//
// No console output.
//
static bool bm_xw_write_data(
    uint32_t offset,
    const uint8_t *data,
    size_t length) {

    //
    // Defensive range and sequence check.
    //
    if (data == NULL ||
        length == 0u ||
        offset != xw_target.position ||
        offset >= xw_target.max_size ||
        length > xw_target.max_size - offset) {

        xw_target.range_error = true;

        return false;
    }

    //
    // Invalidate metadata before loading
    // the first IMAGE block.
    //
    if (!bm_xw_invalidate_metadata())
        return false;

    while (length != 0u) {

        uint32_t block_offset =
            (offset / RAW_BLOCK_SIZE) *
            RAW_BLOCK_SIZE;

        uint32_t in_block =
            offset - block_offset;

        size_t count =
            RAW_BLOCK_SIZE - in_block;

        if (count > length)
            count = length;

        //
        // Prepare the containing block.
        //
        if (!bm_xw_cache_prepare(block_offset))
            return false;

        //
        // RAW mode:
        //   Always copy received DATA.
        //
        // IMAGE mode:
        //   Copy only changed DATA.
        //
        if (xw_target.raw_mode ||
            memcmp(
                &raw_buffer[in_block],
                data,
                count) != 0) {

            memcpy(
                &raw_buffer[in_block],
                data,
                count);

            xw_target.cache_dirty = true;
        }

        //
        // Advance the receive position.
        //
        offset += (uint32_t)count;
        data += count;
        length -= count;

        xw_target.position = offset;

        //
        // Flush a complete block immediately.
        //
        if (in_block + count == RAW_BLOCK_SIZE) {

            if (!bm_xw_cache_flush())
                return false;
        }
    }

    return true;
}
```

## **3. コードレビュー上の要点**

### **3.1 パケット境界とブロック境界**

`xv`で検証済みの境界分割処理を踏襲しています。

例えば、4224 bytesをSOH×1、STX×4で受信する場合は、以下のようになります。

| パケット      | 開始位置  | サイズ  | 処理        |
| --------- | ----- | ---- | --------- |
| SOH #1    | 0000h | 128  | キャッシュ格納   |
| STX #2    | 0080h | 1024 | キャッシュ格納   |
| STX #3    | 0480h | 1024 | キャッシュ格納   |
| STX #4    | 0880h | 1024 | キャッシュ格納   |
| STX #5 前半 | 0C80h | 896  | Block 0確定 |
| STX #5 後半 | 1000h | 128  | Block 1格納 |
| EOT後      | —     | —    | Block 1確定 |

### **3.2 Flash寿命への配慮**

通常モードで同一の256256 bytesのイメージを再転送した場合、データが完全に一致していれば、イメージデータ書き込みに伴う4 KiB消去は0回となります。

ただし、メタデータの無効化・再確定による最終ブロックの消去は、既存メタデータの状態に応じて発生します。

これは安全性を優先したQ102の仕様によるものです。

### **3.3 SRAM消費量**

追加するのはコンテキスト構造体と起動禁止フラグのみです。

- 新規4 KiBバッファ：0個
- 新規XMODEMパケットバッファ：0個
- 動的メモリ確保：なし

### **3.4 異常時の安全性**

キャッシュ準備や書き込みに失敗した場合は、コールバックから`false`を返します。

既存のXMODEM受信エンジンに通信中断処理を委ねます。コマンド実行側ではキャッシュ破棄とRAW releaseを必ず実行する構成とします。

## **4. 今回のビルド確認**

まずは上記のコードを`boot_monitor.c`に追加してください。

現時点ではまだ`bm_xw_execute()`と接続していないため、未使用関数に関する警告が発生する可能性があります。

**今回の合格判定基準**

Step 7-5-7-2 基本確認

0 / 5

既存のMODE26でビルド成功

既存のBoot Monitorが正常起動

hコマンドが正常動作

xs a / xs bが正常動作

既存のxr / xv機能に影響なし

まだ`xw`コマンドは実行できない段階ですので、今回のビルド確認ではFlashへの破壊的な試験は不要です。

## **5. 現在の開発進捗**

| 工程                   | 状態       |
| -------------------- | -------- |
| Step 7-5-7-1 詳細設計    | 完了       |
| xw確定仕様書 Ver.1.0      | 完成       |
| 最新版ソースコードレビュー        | 関連箇所確認済み |
| Step 7-5-7-2 キャッシュ実装 | コード提示済み  |
| ビルド・実機確認             | 未実施      |
| Step 7-5-7-3 コマンド統合  | 次工程      |

今回のコードは最新版ソースを参照して作成しましたが、こちらでのコンパイルおよび実機試験は未実施です。GitHubリポジトリにも変更を加えていません。

次工程では`bm_xw_execute()`、CRC32読み戻し検証、メタデータ確定、起動禁止解除、HELPおよびコマンドディスパッチを実装し、`xw`を実行可能な状態にします。