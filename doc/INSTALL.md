# INSTALL.md: install procedure

Windows環境で、VScode からビルドする場合の手順を示す。

あらかじめインストールしておいてほしいもの

* git (Windows用)
* python3

## 手順

### 0. 作業ディレクトリで git bash を実行する。

Explorerで作業ディレクトリを開き、右クリックメニューから"Open Git Bash here"を選択する。

<figure>
<img src="img/150-git-bash-menu.png"/>
</figure>

<figure>
<img src="img/151-git-bask-window.png"/>
</figure>

以後、この上で作業する。

### 1. リポジトリをダウンロードする。

```
$ git clone https://github.com/tendai22/z80_pio_core0.git
```

作業ディレクトリ直下に、ディレクトリ `z80_pio_core0` に移動する。

```
$ cd z80_pio_core0
```

### 2. VScode を起動する。

プロンプトから `code .` コマンドをたたく。

```
$ code .
```

VScode が起動する。

<img src="img/152-starting-vscode.png"/>

### 3. Projectをインポートする。

左端の縦アイコン列の "Raspberry Pi Pico" をクリックする。

<img src="img/153-vscode-pico-extension-icon-anno.png"/>

左側のペインが Pico モードに切り替わる。

Import Projectをクリックする。

<img src="img/154-import-project-menu-item.png"/>

`z80_pim_core0` を指していることを確認して、Selectを押す。

<img src="img/155-import-project-opendialog.png"/>

右下部分がプルプルします。このとき、プルプルの中に赤い窓がでてこなければOKです。

### 4. Configure CMake を実行する。

Configure CMake をクリックする。

<img src="img/155-configure-cmake-menu-item.png"/>

右下に、"Configure success" が出ればOKです。

<img src="img/157-configure-success.png">

### 5. コンパイルする。

Compile Project をクリックする。

<img src="img/158-compile-project-menu-item.png"/>

中央下右側の表示がくるくる変わる。コンパイルが進んでいる。

<img src="img/159-compiling-progress.png"/>

成功すると、[119/119] と分母分子の数が同じになって停止する。

<img src="img/160-compile-result.png"/>

### 6. 基板にファームをロードする。

* USBケーブルを用いてPCと接続する。
* 基板をブートモードにする。
  + BOOTスイッチを押しながらリセットスイッチを押して離す
  + BOOTスイッチを押しながらUSBコネクタを挿す(電源投入する)

* 基板に電源が入り、ブートモードにしたら、

Run Project メニューをクリックする。

<img src="img/161-run-program.png"/>

Loading into Flash プログレスバーが進む。

<img src="img/162-loading-into-flash-progress.png"/>

100%に達した時点で、プログラムがロードされ、実行開始しているはずです。

### 7. TeraTerm を接続する。

TeraTerm を起動し、「設定」-> 「シリアルポート」をクリックし、
「シリアルポート設定と接続」ダイアログで、新たに出現したCOMポートを選択する。

<img src="img/163-teraterm-config-select-com-port.png"/>

COMポートを選択し、「現在の接続を再設定」を押す。

TeraTerm 画面には RP2350ファームの起動メッセージが出ているはずです。

真っ暗でも慌てず、リターンキーを何度かたたいてみてください。
`]` プロンプトが出てくれば成功です。

<img src="img/164-boot-success-with-prompt.png"/>

リセットスイッチがある基板なら、それを押してみてください。
ブートメッセージが出てくるはずです。

<img src="img/165-boot-message.png"/>

### 8. フロッピーイメージを内蔵フラッシュに焼き込む。

xw a コマンドをたたく。

```
]xw a
```

TeraTerm から「ファイル」->「転送」-> 「XMODEM」->「送信」をクリックする。

<img src="img/166-xmodem-send-menu.png"/>

送信ファイル選択ダイアログが出る。

<img src="img/167-send-dialog-select-a-file.png"/>

「cpm」フォルダを選択すると、いくつかファイルが見える。

「cpm22-1a.dsk」を選択して、「開く」を押す。

<img src="img/168-file-select-and-send-button.png"/>

ファイル転送が始まる。256256バイト転送が10秒ぐらいで終わる。

<img src="img/170-file-transfering.png"/>

終了すると、TeraTerm 画面に「XMODEM Receive OK」が出ている。

<img src="img/171-file-transfer-success.png"/>


ファイル転送に失敗した場合は、リセットボタン or 電源OFFONで再起動後、再度 `xw a` コマンドをトライしてください。

<img src="img/169-file-transfer-failure.png"/>

### 9. CP/M 起動

プロンプトから 'b' コマンドをたたく。

```
]b
```

CP/M起動メッセージが出て、最後に 'A>'プロンプトが出る。

<img src="img/172-boot-cpm-success.png"/>

