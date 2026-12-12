# Step 7-5-4 実装・試験計画書 Ver.1.0

対象：z80_pio_core0 / RP2350 / CP/M 2.2  
状態：Q58 案A承認済み、試験未実施  
関連文書：Step7-5-4_Detailed_Design_V1.0.md

## 1. 工程と完了ゲート

| Step | MODE | 実装・検証対象 |
|---|---:|---|
| 7-5-4-1 | — | Q36～Q58詳細設計（完了） |
| 7-5-4-2 | 32 | CRC16、共通十進数解析 |
| 7-5-4-3 | 33 | メタデータValidate/Encode/Decode |
| 7-5-4-4 | 34 | RAWメタデータアクセス、FLOPPY保護 |
| 7-5-4-5 | 35 | xsコマンド |
| 7-5-4-6 | 36 | XMODEMパケット基本処理 |
| 7-5-4-7 | 全関連MODE | 統合回帰、HEX、CP/M実機 |

小単位で実装→ビルド→試験→PASS→コミット。純粋処理、実Flash、UIを分離し、非破壊試験を先行する。MODE/SUBTEST番号と配置は実装時に最新コードを確認する。試験結果は未実施のためすべて未判定。

## 2. MODE 32：CRC16・数値解析

対象：crc16.c/.h、parse_utils.c/.h。Flashアクセスなし。

| ID | 試験 | 合格基準 |
|---|---|---|
| 32-01 | CRC標準文字列、空 | 31C3、0000 |
| 32-02 | 128/1024 B全00・全FF・パターン | PC独立計算値一致 |
| 32-03 | 分割・1 Bずつ・長さ0更新 | 一括結果一致 |
| 32-04 | 非整列入力 | 正常、入力保持 |
| 32-05 | 十進正常、先頭ゼロ、UINT32_MAX | 正しい値 |
| 32-06 | 4294967296以上、長大数字 | 拒否、出力保持 |
| 32-07 | 空、NULL、不正文字、符号、空白 | 拒否、出力保持 |
| 32-08 | 明示長の部分文字列 | 指定範囲のみ変換 |

独立期待値はPython標準ライブラリ `binascii.crc_hqx(data, 0)` を用いる。同一Cアルゴリズムの複製を期待値にしない。CRC32は既存ISO-HDLCとPCのzlib.crc32を利用可能。

## 3. MODE 33：純粋メタデータ処理

| ID | 試験 | 合格基準 |
|---|---|---|
| 33-01 | SIZE 128/256256/262016 | OK |
| 33-02 | SIZE 0/1/129/262144/UINT32_MAX | INVALID |
| 33-03 | 空名、1文字、15文字、全許容文字種 | OK、大小文字保持 |
| 33-04 | 16文字、禁止文字、NULなし | INVALID、切り詰めなし |
| 33-05 | Encode | 独立生成した32 Bと全一致 |
| 33-06 | Decode | 独立生成データから期待SIZE・名前 |
| 33-07 | CRC大小文字、先頭ゼロ | Decode許容、Encode正規化 |
| 33-08 | 全FF | EMPTY |
| 33-09 | MAGIC、区切り、CRC、NUL、FF余白不正 | INVALID |
| 33-10 | 不正ドライブ、NULL | ERR_PARAM |
| 33-11 | 失敗時出力・全入力・周辺番兵 | 保持 |

往復試験のみでは合格としない。独立期待値生成例（正常入力用）：

```python
import binascii

def expected_metadata(size, filename):
    prefix = f'FD1:{size},{filename}'.encode('ascii')
    crc = binascii.crc_hqx(prefix, 0)
    data = prefix + f',{crc:04X}'.encode('ascii') + b'\x00'
    assert len(data) <= 32
    return data.ljust(32, b'\xff')
```

最大長名・空名・余白0のケースを含め、32 B全比較を行う。

## 4. MODE 34：実Flashアクセス

対象：disk_metadata_read/write/invalidate、raw_session_matches、下位FLOPPY保護。既存RAWプロトコルは維持する。

### SUBTEST 1：非破壊

| 試験 | 合格基準 |
|---|---|
| セッションなし・別ドライブ | ERR_SESSION、RAW操作なし |
| 不正ドライブ・NULL | ERR_PARAM |
| 正常READ（OK/EMPTY/INVALID） | 独立READ内容と一致 |
| READ失敗注入 | ERR_READ、raw_error/detail保持 |
| 出力保持 | 失敗時構造体不変 |
| 所有権・入力・主記憶 | 保持 |
| ERASE/PROGRAM | 0回 |

### SUBTEST 2：WRITE・INVALIDATE

| 試験 | 合格基準 |
|---|---|
| EMPTY/INVALID/VALIDから新規設定 | OK、独立READ全一致 |
| SIZE・名前変更、空名、最大長名 | 期待値一致 |
| 同一32 B WRITE | OK、ERASE/PROGRAM/Verify READ 0回 |
| 論理同値・非正規表記 | 正規表記へ更新 |
| VALID/INVALIDからINVALIDATE | OK、全32 B FF、次回EMPTY |
| EMPTYへのINVALIDATE・反復 | OK、書き込み省略 |
| 不正入力・セッション不一致 | Flash操作なし、入力保持 |
| 全正常WRITE | 先頭4064 B保持、独立4096 B比較 |
| 所有権・error出力 | 保持、成功時0/0、NULL error可 |

省略の判定はバイト一致だけでなく実際のRAW WRITE/ERASE/PROGRAM/Verify READ発行回数で確認。時間も記録する（約10/70 msは概算であり合格閾値ではない）。

### SUBTEST 3：FLOPPY領域保護

| セクタサイズ | 正常LBA | 拒否LBA |
|---|---:|---:|
| 128 B | 2046 | 2047 |
| 256 B | 1022 | 1023 |

READ/WRITE双方を試験。正常LBAのWRITE後、独立RAW READで対象セクタの更新とメタデータ32 B保持を確認。拒否LBAでは所有権取得・下位要求・ERASE/PROGRAMなし。FLOPPYとRAWの所有権を同時保持しない。ジオメトリ切替・復元方法は実装時に確認する。

### SUBTEST 4：異常注入

| 注入 | 期待結果 |
|---|---|
| 初回RAW READ | ERR_READ、ERASEなし |
| ERASE | ERR_WRITE、RAW詳細保持 |
| PROGRAM（初期・途中ページ） | ERR_WRITE、RAW詳細保持 |
| Verify READ | ERR_WRITE（下位RAW_ERR_READ） |
| Verify CRC32 | ERR_WRITE（下位RAW_ERR_VERIFY） |

WRITEとINVALIDATEの共通処理を検証する。元エラーはRELEASE前に保存。所有権保持、フラグ正常復帰、独立READによる実際の変更範囲確認、復元を行う。実ハードウェア障害の再現ではなく既存異常注入の再利用を基本とする。MODE31限定の条件コンパイルと破壊防止ガードを事前確認する。

## 5. 破壊試験の安全手順

原則Drive B最終4 KiB（相対0x3F000、物理0x3FF000、末尾メタデータ0x3FFFE0）に限定。製品コードの追加4 KiB禁止とは別に、試験用バックアップを確保する。

- [ ] 対象ドライブ・アドレス・範囲を確認し、許可範囲外の破壊要求を拒否するガードを確認。
- [ ] 元の4096 Bをバックアップし、独立READ・全比較・CRC32を確認。
- [ ] バックアップ確認後にのみ破壊試験開始。
- [ ] 異常注入を解除してから復元WRITE。
- [ ] 独立READで4096 B全一致とCRC32一致を確認。
- [ ] 所有権解放、共有フラグIDLE、下位サービスIDLEを確認。

復元未確認なら試験全体FAIL。可能な限りSRAMバックアップを保持し、安易なリセット・次の破壊試験を行わない。Drive AのHEX試験は例外として、事前に全イメージとメタデータをバックアップする。既存CP/M回帰試験のファイル書き換えは管理された試験操作として実施する。

## 6. MODE 35：xsコマンド

引数解析自動試験とCDC実操作試験を分離する。

| 試験 | 合格基準 |
|---|---|
| 表示のみ、各状態 | VALID/EMPTY/INVALID表示、WRITEなし |
| 0/1/2/3以上の追加引数、ドライブ欠落/c | 仕様通り分類・拒否 |
| SIZE 128/256256/262016、先頭ゼロ | 正常設定 |
| SIZE 0/129/262144/overflow | 拒否、名前に再解釈しない |
| 名前のみ、15/16文字、禁止文字 | 継承または拒否、切り詰めなし |
| 数字だけの名前 | SIZE明示時に設定可能 |
| `*` | 空名設定、SIZE省略規則維持 |
| OKから片方省略 | 旧属性継承 |
| EMPTY/INVALIDからSIZEのみ・両方 | 正常設定、名前省略なら空 |
| EMPTY/INVALIDから名前のみ | 拒否、WRITEなし |
| 旧READ失敗、両方明示 | 中止、WRITEなし |
| 不正引数 | 検出可能なものはACQUIRE前に拒否 |
| 同一内容 | OK、書き込み省略 |
| RAW操作異常・RELEASE異常 | 元エラーと解放エラー区別、解放未確認時起動禁止 |
| HELP、連続操作 | 書式・制約明記、状態持ち越しなし |

実操作例（Drive B、終了後復元）：
```text
]xs b
]xs b 256256 test.dsk
]xs b test2.dsk
]xs b *
]xs b 262016
]xs b 262144
]xs b 129
]xs b 256256 12345
]xs b
```

イメージ本体保持、合成失敗時出力保持、セッション解放を確認する。

## 7. MODE 36：XMODEMパケット基本処理

| 試験 | 合格基準 |
|---|---|
| SOH/STX | 128/1024 Bペイロード |
| 番号・補数 | 正常受理、不一致拒否 |
| CRC生成・検証 | 独立期待値一致、異常拒否 |
| バイナリ透過 | 00～FF完全保持 |
| 番号周回 | 255→0→1 |
| 不正長・境界番兵 | 拒否、範囲外アクセスなし |

転送全体のタイムアウト、再送、EOT、CAN、重複パケット等は後続工程で詳細設計する。本工程で転送全体の完成を要求しない。

## 8. 統合回帰（Step 7-5-4-7）

| MODE | 検証対象 |
|---|---|
| 20 | Core0 FLOPPY READ |
| 21 | FLOPPY共有レジスタ |
| 26 | CP/M実機 |
| 27 | Flash排他 |
| 28 | RAW READ |
| 29 | RAW WRITE・CRC32 |
| 30 | Core1 RAWクライアント |
| 31 | RAW異常系（全関連SUBTEST） |
| 32～36 | 今回の新規試験 |

Q56による論理容量期待値の変更は仕様との対応を記録する。PASSさせる目的だけで判定を緩和しない。

### HEX回帰（Q57改訂案A）

| 試験 | 合格基準 |
|---|---|
| VALIDから部分・全体・同一内容更新 | 32 B完全保持 |
| EMPTY/INVALIDから更新 | 32 B完全保持 |
| 転送途中失敗、r、EOF | 意図的な属性変更・自動生成なし |
| 転送中・復旧要求中のxs/xr/xv/xw | 拒否 |
| 正常EOF後のxs | 正常動作 |
| SIZE=128000で256256 BのHEX転送 | SIZE=128000保持、32 B一致 |
| 上記の後にxs a 256256 | 明示更新成功 |
| HEX後のCP/M起動 | 従来条件で正常起動 |

属性不一致はユーザーが管理する。自動修正されないことがPASS条件。Flash障害・電源断時の保持は保証対象外。

### CP/M実機回帰

CBOOT、DIR A:/B:、STAT A:/B:、PIP A→B（Verify付き）、ERA、Ctrl+CによるWBOOT、WBOOT後DIRを確認。CP/M操作前後でメタデータ32 B完全一致。従来の実機回帰手順を踏襲する。

## 9. 共通合格判定・記録

- [ ] 全試験PASS、予期しないエラー0件。
- [ ] 入力・保持対象バッファ破損なし。
- [ ] 許可範囲外のFlash変更なし。
- [ ] 破壊試験後の復元・全バイト一致。
- [ ] RAW/FLOPPY所有権正常解放。
- [ ] 共有ハンドシェイク・サービスIDLE。
- [ ] デュアルコアのデッドロックなし。
- [ ] 64 KiB主記憶の意図しない変更なし（意図したDMA等を除く）。
- [ ] 既存CP/M機能のデグレードなし。

記録様式（整理上の提案）：試験ID、MODE/SUBTEST、コミットID、期待値、実測値、PASS/FAIL、所要時間、RAWエラー/detail、復元CRC、備考。未実施をPASSとしない。実ハードウェア障害、電源断、コア間通信喪失からの復旧は保証範囲外。

## 10. コミット・タグ

| Step | コミットメッセージ候補（Step番号を付加） |
|---|---|
| 7-5-4-2 | Implement CRC16/XMODEM and decimal parsing utilities |
| 7-5-4-3 | Implement and verify disk metadata encoding and decoding |
| 7-5-4-4 | Implement RAW metadata access and floppy metadata protection |
| 7-5-4-5 | Implement and verify xs metadata command |
| 7-5-4-6 | Implement and verify XMODEM packet primitives |
| 7-5-4-7 | Complete metadata and XMODEM primitive regression tests |

全工程PASS後：
```bash
git tag -a step7-5-4-complete -m "Complete disk metadata and XMODEM primitive tests"
```

## 11. 実装前確認事項

- Step 7-5-4-2：最新CMakeLists.txt、z80_test_config.h、z80_test2.c、MODE配置と共通モジュール追加方法。
- Step 7-5-4-4：drive_size[]全参照箇所、RAW初期化容量検証、既存異常注入の条件コンパイル、破壊防止ガード。
- 各工程：試験配置、実際のAPI名・表示形式、独立期待値とログ記録。

本書の試験ID・記録様式は整理上の追加。最新ソースの再取得・照合、コード変更、ビルド、実機試験は本書作成時には未実施。次工程はStep 7-5-4-2（MODE32）。
