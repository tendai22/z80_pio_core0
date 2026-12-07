# CP/M Step 2 設計・実装・試験結果報告書

- 日付：2026-12-07
- 対象：z80_pio_core0 / RP2350B / 実Z80 / CP/M 2.2
- 基準：CP/Mシステム設計確定仕様書 Ver.1.1、基準コミット `36c2700` (`refactor-complete`)
- 判定：技術的受け入れ完了。コミット・タグの実施結果は未確認。

## 1. 目的と設計方針

CP/Mに64KiBの連続した主記憶を提供するため、Core0/Core1間の制御レジスタをZ80のアドレス空間から分離する。A15を有効化し、全256 I/Oポートの独立性とWAIT中の安全なRESET・復帰を確認する。PIOバス制御の既存資産を再利用し、変更範囲を最小化する。

```text
Z80 ── PIO ── Core1 ── mem[65536]（Z80主記憶）
                 │
                 ├── io_test[256]（試験用I/O）
                 │
                 └── io_shared[32] ── Core0
                         （将来のCDC/FLP制御）
```

CDC、仮想フロッピーのサービス統合は本工程の対象外。BDOSは原典を維持し、CBIOSを仮想ハードウェアに合わせる方針を継承する。

## 2. 工程と変更内容

| 工程 | 内容 | 判定 |
|---|---|---|
| 2-1 | 現行ソースレビュー | 完了 |
| 2-2 | io_shared独立確保 | 完了 |
| 2-3 | A15有効化 | 完了 |
| 2-4 | 既存機能回帰 | PASS |
| 2-5 | 64KiB・双方向非干渉 | PASS |
| 2-6 | I/Oデコード・WAIT中RESET復帰 | PASS |
| 2-7 | 最終回帰、差分確認、記録、コミット・タグ | 回帰・差分確認済み、Git結果未確認 |

Ver.1.1では旧E000領域保護撤廃を予定していたが、対象リポジトリには旧CDC/FLP統合処理が存在しないとのStep 2レビュー結果により、移行ではなく独立モジュール新設とA15有効化を実施した。HEX/S-recordやDMAに関する統合時の確認は後続工程に残す。

### 2.1 共有レジスタ

`io_shared.c` / `io_shared.h` を新設。CMakeは `add_executable(z80_pio_core0)` と機能別の `target_sources(... PRIVATE ...)` に整理し、共有モジュールを追加した。

```c
#define IO_SHARED_SIZE 32u
extern volatile uint8_t io_shared[IO_SHARED_SIZE];
#define IO_VOLATILE(addr) (io_shared[(addr)])
void io_shared_init(void);
```

| オフセット(hex) | レジスタ |
|---|---|
| 00–02 | PUTCH_TRIGGER, PUTCH_DATA, PUTCH_TXREADY |
| 03–05 | GETCH_ACK, GETCH_DATA, GETCH_RXREADY |
| 10–17 | FLP_TRIGGER, FLP_COMMAND, FLP_DRIVE_NO, FLP_HEAD_NO, FLP_TRACK_NO, FLP_SECTOR_NO, FLP_BUFFER_L, FLP_BUFFER_H |
| 18–1A | FLP_ACK, FLP_RESULT, FLP_ERROR |
| その他 | 予約 |

初期化は全32バイトをゼロ化する。並行アクセス開始前、または両利用者が停止している場合に限る。volatileはアクセスの明示であり、コア間公開順序の保証は後続の各プロトコルでDMB等を使用する。マクロ自体にバリアは含めない。

### 2.2 A15とI/Oアドレス

`Z80_USE_TEST_PIN=0` とし、GP15をTEST出力からA15入力へ変更（ジャンパ接続）。メモリは16ビットアドレス、I/Oは下位8ビットのみで選択する。試験用 `io_test[256]` は維持した。

## 3. MODE 0 / 10：既存機能回帰

MODE 0：メモリライト連続試験PASS。MODE 10（Test 8-8-1）：停止・再起動10回、STOPPED保持100ms、FIFO=0/0/0、メモリ・I/O保持、要求フラグすべて正常。

| 測定 | MIN / MAX / AVG (us) |
|---|---|
| Stop | 1005 / 1005 / 1005 |
| Restart | 1046 / 1046 / 1046 |

## 4. MODE 11：64KiB試験

ホスト側ではZ80起動前に全65536バイトを破壊試験する。パターンは00、FF、55、AA、アドレス上位下位のXOR、その反転の6種。共有領域の番兵も確認する。

Z80自身の試験ではコード・結果領域を避け、0100h–FFFFh（65280バイト）を対象とする。結果通知は00FFh、PASS=A5h。全64KiBをZ80自身が破壊したという意味ではない。

初回はホスト試験成功後にZ80試験がTIMEOUT。最終設定は180秒、成功時実行時間126645451us（約126.65秒）。進捗表示はループ回数依存から5秒間隔へ変更した。

| 試験 | 結果 |
|---|---|
| ホスト6パターン | 全PASS |
| Shared → memory | PASS |
| Z80 memory access | PASS |
| A15分離 | PASS |
| E000–E01F通常メモリ | PASS |
| Memory → shared | PASS |

| 下位アドレス / 値 | 上位アドレス / 値 |
|---|---|
| 2000 / DF | A000 / 5F |
| 4000 / BF | C000 / 3F |
| 6000 / 9F | E000 / 1F |
| 7FFF / 7F | FFFF / FF |

## 5. MODE 12：I/Oデコード

BCを使うOUT/IN命令で上位アドレスを変化させる。ポート10hに対し00、55、AA、FFの上位バイトを使用。全256ポートについてポート番号とその反転を別々に書き込み・読み出す。通常パターンは上位55hで書きAAhで読み、反転は逆とする。Core0でも停止後に全ポートを比較する。

結果：A5h、383210us、256/256一致、エラー0。代表値00=FF、10=EF、7F=80、80=7F、FF=00。Step 2-6-1/2 PASS。

## 6. MODE 13：WAIT中RESET

既存のI/O READ/WRITEテストフック、MODE 10のZ80プログラム、安全停止・再起動APIを再利用。バス制御本体・PIOプログラムは変更しない方針。ポート11hのWRITEまたはREADでWAITを100ms保持し、RESET要求を発行する。中断後にフックを無効化し、再起動して正常実行を確認する。

| 対象 | WRITE中断 | READ中断 | 正常復帰 |
|---|---|---|---|
| MEM4000 | 55 | 55 | 55 |
| MEM4001 | FF | 55 | 55 |
| MEM4002 | FF | FF | AA |
| MEM4003 | FF | FF | A5 |
| IO10 | 55 | 55 | 55 |
| IO11 | FF | AA | AA |

安全停止の設計順序：RESET#アサート → データバス分離・PIO停止（WAIT維持）→ RESET保持 → WAIT解除 → クロック停止 → STOPPED公開。再起動時にPIOを再初期化する。

| 項目 | 結果 |
|---|---|
| WRITE中断・復帰 | 10/10 PASS |
| READ中断・復帰 | 10/10 PASS |
| 停止時間 WRITE | 1009–1010us、平均1009.5us |
| 停止時間 READ | 1009–1010us、平均1009.6us |
| メモリ・I/O保持、要求フラグ | PASS / OK |
| 最終STOPPED | OK |

ロジックアナライザ（20MHz、ch1 OPEN、他は従来接続）でも確認。全体波形は20回の試験と整合。WRITE拡大波形ではWAIT Low、RESET High、WR Low、IORQ Lowの保持が見られる。RESET拡大波形ではRESET LowがWAIT解除に約1ms先行し、再起動後にバス動作が再開する。画像からの概算であり、Hi-ZやFIFO内部状態、厳密な過渡時間までは断定しない。

波形原本：`image(20261207-100151).png`、`image(20261207-100224).png`、`image(20261207-100247).png`（添付原本を別途保存）。

## 7. 最終コードレビュー・回帰

共通テスト関数の条件付きコンパイルを独立させる。

- `test_access_is_armed()`：MODE 1–9 または13。
- `test_access_wait_reset()`：MODE 1–4 または13。
- 後者は到達フラグをreleaseで公開し、RESET要求まで待機する。TEST操作はA15使用時無処理。

一時的に両関数を同じ条件にした修正はMODE 5–9で不要な関数を生成するため撤回。最終修正後、MODE 1–9のビルドとMODE 13の実機試験、git diff確認を実施済み。最終回帰MODE 0/10/11/12/13も全PASSとの報告を受領した。

## 8. Git管理と残事項

予定タグ：`cpm-step2-complete`。コミットメッセージ案：`CP/M Step 2: Complete 64KiB memory and shared I/O separation`。

コミットID、push、タグの実在、working tree cleanは結果未受領のため未確認。記録確定時に追記する。

Step 3ではCP/M向けI/Oサービスとvuartを実装する。CDC統合はStep 4、FLP統合はStep 6。実フラッシュ処理中のRESET、共有プロトコルの並行動作、HEX/S-record、DMA境界、CP/M起動は未検証である。

## 9. 根拠資料

- CP/Mシステム設計確定仕様書 Ver.1.1 (`261207_CPM_system_design_v1.1.md`、会話中に承認済み)。
- `step2-2.zip` の共有モジュール、`mode12.zip` のソース（名称に反し設定はMODE 11）。
- 会話中のMODE 0/10/11/12/13実機ログ、最終修正・回帰報告、波形3枚。
- MODE 12/13最終統合ソースそのものは未再取得。記述は提示コードと実機報告に基づく。
