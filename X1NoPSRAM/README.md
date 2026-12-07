# Sharp X1 No-PSRAM Edition

ESP32 + FabGL 用の無印 Sharp X1 エミュレータです。PSRAM を使わず、エミュレートする RAM/VRAM を ESP32 の内部 RAM に置き、ディスクイメージは SD カードから直接読み書きします。PSRAM を積んでいない ESP32 でも動きます。
技術的な説明（メモリ配置、ディスクアクセスの作り、ファイル構成）は `TECHNICAL.md` にあります。

## クレジット

- グラフィック/オーディオエンジン: Fabrizio Di Vittorio 氏による FabGL
- Z80 CPU コア: このシリーズのために書いた z80core（MIT ライセンス、Copyright Kure Ichiro）
- 漢字 ROM の字形: 古川泰之氏の東雲フォント 16 ドット・ゴシック（パブリックドメイン）

## ビルド設定

- ESP32 Arduino Core 2.0.5、FabGL 1.0.9、ボード `ESP32 Dev Module`（TTGO VGA32）
- `Tools > PSRAM` は **`Disabled`**
- SD カードのピン: 起動メニューの「SD」で MISO / MOSI のピン番号を選びます（MISO 2・MOSI 12 = TTGO VGA32 など、MISO 35・MOSI 12 = ORANGE ESPer など、MISO 35・MOSI 2 = スイッチサイエンスの FabGL 開発ボードなど。SCLK 14・CS 13 は共通）。ESP32 の中（NVS。全機種共通）に保存し、次のリセットから使います。SD カードが読めないときはピンを選ぶ画面が出ます（キーボードの ←→、Enter = 保存して再起動）。選ぶまでは `X1NoPSRAM.ino` の冒頭のピンを使います。

## SD カード

```text
/X1/IPL.ROM          IPL ROM 4KB（必須）
/X1/FONT.ROM         ANK フォント 2KB（必須）
/X1/<フォルダ>/*.D88 ディスクイメージ（ベタの .2D / .FD も可）
```

## できること

- 無印 X1（Z80 4MHz、640×200・8 色）、PSG、FM 音源（YM2151）、MB8877 FDC と D88（複数イメージ入りも可）。書き込みはセクタごとに SD に書き切ります。
- turbo 用ソフトが使う I/O のうちメモリを使わないもの: 高速 PCG（1FD0h の bit 5）、1FE0h、Z80 DMA、CTC 1FA0h、SIO 1F90h、漢字 ROM（0E80h〜0E82h。非漢字と JIS 第一水準、フラッシュの東雲フォント）。
- テキスト画面の漢字（漢字 VRAM 3800h）。字は上の漢字 ROM と同じで、第二水準は空白になります。

## 操作

- 起動メニュー: Fd0 / Fd1（ディスク）、JoyToKey（コントローラ 1 をキーにする）、Joy B1〜B3、SD（SD カードのピン）、Next（EmuLauncher を使うときだけ。←→ で選び Enter で決める）、Run。
- **F12**: 一時停止 / 再開。**Shift + F12**: リセット（ディスクのファイルを閉じ、SD カードを外してから再起動）。
- **アクセスランプ**: 画面のいちばん下のラインの左端に FD0 / FD1 のマスが出ます（緑 = 読み込み、赤 = 書き込み（SD に書き切るまで）、黄 = 失敗）。消えていれば処理は終わっていますが、突然の電源断まで保証するものではありません。
- **一時停止中に F10 / F11**: FD0 / FD1 のディスクの交換・取り出し。**Shift + F10 / F11**: 書き込みの状態を表示。
- **F8**: PSG→SCC の入/切。

## 対象外

メモリを使うため入れていません: X1turbo IPL、バンク拡張 RAM（0B00h）、2 ページ目の GVRAM（1FD0h の bit 3/4）、turbo 用の画面モード。マウスボード、カセット、プリンタ、RS-232C もありません。
