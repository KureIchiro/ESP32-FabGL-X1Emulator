# Sharp X1turbo Emulator for ESP32

[ [English](#english) | [日本語](#日本語) ]

---

<a id="english"></a>
# English

An emulator for the Sharp X1turbo with a high-resolution (24 kHz) monitor, using ESP32 and the **FabGL** library: VGA output (640x400, 16 colours, 55.5 Hz), PS/2 keyboard and mouse, D88 / raw disk images, kanji, the FM sound board (YM2151) and a serial-connected joystick. For original X1 software (15 kHz, 640x200) use the X1 version (`X1` folder).
Technical notes (what is emulated, sound tuning, joystick protocol) are in `TECHNICAL.md`.

> ⚠️ **Notice Regarding Development**
>
> Most of the main source code is built and modified based on AI-generated code. Therefore, the developer does not completely grasp all internal logic and cannot answer detailed questions regarding source code specifications. Thank you for your understanding.

## 🤝 Credits & Acknowledgments

- **Graphics/Audio Engine**: Uses [FabGL](https://github.com/fdivitto/FabGL) by Fabrizio Di Vittorio.
- **Z80 CPU Core**: z80core, written for this collection (MIT License, Copyright Kure Ichiro; `z80core.c` / `z80core.h`).
- **FM sound (YM2151), video, FDC and the rest**: newly written for this project. The hardware behaviour was studied from the source code of **MAME** and **Common Source Project** (TAKEDA, toshiya) and from X1 technical documents.

### 📜 Core Licenses
The Z80 core (z80core) is under the **MIT License**; FabGL follows its own license.

## 🛠️ Build Settings

- **Board Manager**: ESP32 by Espressif Systems (**v2.0.5 Recommended**). **Library**: FabGL v1.0.9. **Board**: `ESP32 Dev Module` (TTGO VGA32).
- **PSRAM** (ON = `"Enabled"`, OFF = `"Disabled"`): With PSRAM ON, a software workaround for the chip errata is built in, and the speed drops by about 20%. With PSRAM OFF, the sketch enables PSRAM by itself without the workaround; this needs an ESP32 of chip revision 3 or later, so on other revisions a PSRAM OFF build does not start. This project uses frame skipping to keep the feel close to the real machine; turning PSRAM OFF brings it closer to 60/55 FPS.
- **SD card pins**: choose MISO / MOSI with the boot menu item `SD` (MISO 2 / MOSI 12 = TTGO VGA32 and similar boards, MISO 35 / MOSI 12 = ORANGE ESPer and similar, MISO 35 / MOSI 2 = Switch Science FabGL board and similar; SCLK 14 and CS 13 on all). The choice is kept in the ESP32 (NVS, shared by all machines) and used from the next reset. If the SD card cannot be read, a pin selection screen appears (keyboard: Left/Right, Enter = save and restart). Until pins are chosen, the pins near the top of the `.ino` are used (TTGO VGA32). On the FabGL board, add jumpers 16 → 35 and 17 → 2.
- **VGA refresh** (`X1_VGA_HZ` at the top of `X1turbo.ino`): `55` = 55.5 Hz (default). If your monitor does not show it, choose `56`, `57` or `60` (the software then runs 1 %, 3 % or 8 % faster).
- **EmuLauncher** (optional): a ready-built EmuLauncher and the `.BIN` files of all 9 machines are provided as assets on the [Releases](https://github.com/KureIchiro/ESP32-FabGL-EmuLauncher/releases) page, so it can be flashed without building (see the EmuLauncher README). To build it yourself, copy `emu_switch.h` and `partitions.csv` from the `EmuLauncher` folder into this sketch folder (see `EmuLauncher/README.md`).

## 📂 SD Card

```text
/X1/BIOS/IPLROM.X1T  X1turbo IPL ROM 32KB (required)
/X1/BIOS/FNT0808.X1  ANK font 8x8 2KB (required)
/X1/BIOS/FNT0816.X1  ANK font 8x16 4KB (for 8x16 text)
/X1/BIOS/FNT1616.X1  kanji font 306,176 bytes (for kanji)
/X1/<folders>/*.D88  disk images (raw *.2D / *.FD too; shared with the X1 version). The ROM files may also be placed directly in /X1.
```

## 🚀 Boot Menu

| Item | Description |
| :--- | :--- |
| Fd0 / Fd1 | Disk image for each drive (and which disk of a multi-disk file) |
| JoyToKey | ON / OFF: use controller 1 as keys (directions = keypad 1–9, buttons = Joy B1–B3) |
| Joy B1–B3 | Keys for controller buttons 1–3 while JoyToKey is ON (Enter, then the key) |
| SD | SD card pins: MISO / MOSI (Left/Right or Enter changes it; kept in the ESP32 and used from the next reset) |
| Next | Machine to start next (EmuLauncher only): Left/Right = choose, Enter = decide (written to the SD card, shown as "(NEXT AFTER RESET)") |
| Run | Start |

The 1P controller also works in the menus (Up/Down, Left/Right = page, button 1 = Enter, button 2 = ESC).

## 🕹️ Controls

- **`[F12]`**: Pause / Resume. **`[Shift] + [F12]`**: Reset (back to the boot menu).
- **While paused `[F10]` / `[F11]`**: change the disk in FD0 / FD1 (`<NONE>` ejects). **`[Shift] + [F10]` / `[Shift] + [F11]`**: write FD0 / FD1 back to the SD card.
- **`[F8]`**: PSG→SCC on / off.
- **Joystick**: the converter of the MSX / MarkIII / PC-8801 emulators (serial `IO39`), joystick ports 1 and 2. **Mouse**: a PS/2 mouse on the mouse port.

Keys that differ from their keytop (Japanese 106 keyboard):

| PC keyboard | X1 |
| :--- | :--- |
| End | BREAK |
| BackSpace, Delete / Insert / Home | DEL (Shift: INS) / INS / HOME (Shift: CLR) |
| Alt / Muhenkan / Henkan | GRAPH |
| CapsLock / Katakana/Hiragana | CAPS / KANA (lock keys; the LEDs show them) |
| Ro (`\`) | `_` with Shift; ロ in kana mode |
| F1–F5 | X1 F1–F5 (Shift: F6–F10) |
| F6, F7, F9 | nothing |

## Limitations

- No X1turboZ features (4096 colours etc.), 2HD disks, cassette tape, RS-232C, printer or YM2151 stereo. Original X1 software that sets the CRTC for 15 kHz runs about 10 % slower (use the X1 version).

## Disclaimer

IN NO EVENT SHALL FABRIZIO DI VITTORIO OR THE DEVELOPER BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, OR CONSEQUENTIAL DAMAGES ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE. USE AT YOUR OWN RISK.

---

<a id="日本語"></a>
# 日本語

ESP32 と **FabGL** ライブラリを使った、高解像度（24kHz）モニタをつないだ シャープ X1turbo のエミュレータです。VGA 出力（640×400・16 色・55.5Hz）、PS/2 キーボード・マウス、D88 / ベタのディスクイメージ、漢字、FM 音源ボード（YM2151）、シリアル接続のジョイスティックに対応しています。無印用のソフト（15kHz・640×200）は X1 版（`X1` フォルダ）を使ってください。
技術的な説明（再現しているもの、音の調整、ジョイスティックの通信）は `TECHNICAL.md` にあります。

> ⚠️ **開発に関するご注意**
>
> メインソースコードの大部分は AI 生成コードをベースに構築・改変しているため、開発者もすべてのロジックを完全に把握しているわけではありません。そのため、ソースコードの詳細な仕様や内部ロジックに関する質問にはお答えできかねます。あらかじめご了承ください。

## 🤝 クレジットと謝辞

- **グラフィック/オーディオエンジン**: Fabrizio Di Vittorio 氏による [FabGL](https://github.com/fdivitto/FabGL) を使用。
- **Z80 CPU コア**: このシリーズのために書いた z80core（MIT ライセンス、Copyright Kure Ichiro。`z80core.c`・`z80core.h`）。
- **FM 音源（YM2151）、画面、FDC など**: 本プロジェクトで新規に作成。実機の動作は **MAME** と **Common Source Project**（TAKEDA, toshiya 氏）のソースコード、X1 の技術資料で調べました。

### 📜 各コアのライセンスについて
Z80 コア（z80core）は **MIT ライセンス**、FabGL はそのライセンスに従います。

## 🛠️ ビルド設定

- **ボードマネージャ**: ESP32 by Espressif Systems（**v2.0.5 推奨**）。**ライブラリ**: FabGL v1.0.9。**ボード**: `ESP32 Dev Module`（TTGO VGA32）。
- **PSRAM**（ON = `"Enabled"`、OFF = `"Disabled"`）: PSRAMをONにするとソフトでのエラッタ対策が入り、20%程度速度が低下します。PSRAMをOFFにするとソフトでPSRAMを有効にし、エラッタ対策は入りません。但し、ESP32のリビジョンが3以降でないと不具合が発生するため、それ以外のリビジョンでは起動しなくしてあります。本プロジェクトではフレームスキップで実機に近い操作感を実現しており、PSRAMをOFFにすることでより60/55FPSに近くなります。
- **SD カードのピン**: 起動メニューの「SD」で MISO / MOSI のピン番号を選びます（MISO 2・MOSI 12 = TTGO VGA32 など、MISO 35・MOSI 12 = ORANGE ESPer など、MISO 35・MOSI 2 = スイッチサイエンスの FabGL 開発ボードなど。SCLK 14・CS 13 は共通）。ESP32 の中（NVS。全機種共通）に保存し、次のリセットから使います。SD カードが読めないときはピンを選ぶ画面が出ます（キーボードの ←→、Enter = 保存して再起動）。選ぶまでは `.ino` の先頭近くのピン（TTGO VGA32）を使います。FabGL 開発ボードでは 16 → 35、17 → 2 にジャンパしてください。
- **VGA の周波数**（`X1turbo.ino` の先頭の `X1_VGA_HZ`）: `55` = 55.5Hz（既定）。映らないモニタは `56`・`57`・`60`（ソフトがそれぞれ 1%・3%・8% 速くなる）。
- **EmuLauncher**（使うときだけ）: EmuLauncher は[リリース](https://github.com/KureIchiro/ESP32-FabGL-EmuLauncher/releases)にビルド済みのものと 9 機種分の `.BIN`（アセット）を用意しているので、ビルドしなくても書き込めます（手順は EmuLauncher の README）。自分でビルドするときは、`EmuLauncher` のフォルダの `emu_switch.h` と `partitions.csv` を、このスケッチのフォルダにコピーします（`EmuLauncher/README.md`）。

## 📂 SD カード

```text
/X1/BIOS/IPLROM.X1T  X1turbo の IPL ROM 32KB（必須）
/X1/BIOS/FNT0808.X1  ANK フォント 8×8 2KB（必須）
/X1/BIOS/FNT0816.X1  ANK フォント 8×16 4KB（8×16 の文字に必要）
/X1/BIOS/FNT1616.X1  漢字フォント 306,176 バイト（漢字に必要）
/X1/<フォルダ>/*.D88 ディスクイメージ（ベタの *.2D / *.FD も可。X1 版と共用）。ROM のファイルは /X1 に直接置いてもよい
```

## 🚀 起動メニュー

| 項目 | 内容 |
| :--- | :--- |
| Fd0 / Fd1 | 各ドライブのディスクイメージ（複数枚入ったファイルは何枚目か） |
| JoyToKey | ON / OFF: コントローラ 1 をキーとして使う（方向 = テンキー 1〜9、ボタン = Joy B1〜B3） |
| Joy B1〜B3 | JoyToKey が ON のときのボタン 1〜3 のキー（Enter のあとキーを押す） |
| SD | SD カードのピン: MISO / MOSI（←→ か Enter で変える。ESP32 に保存して次のリセットから使う） |
| Next | 次に起動する機種（EmuLauncher を使うときだけ）: ←→ で選び、Enter で決める（このとき SD カードに書き、「(NEXT AFTER RESET)」と出る） |
| Run | 起動 |

メニューは 1P のコントローラでも操作できます（↑↓、←→ = 1画面送り、ボタン 1 = Enter、ボタン 2 = ESC）。

## 🕹️ 操作方法

- **`[F12]`**: 一時停止 / 再開。**`[Shift] + [F12]`**: リセット（起動メニューへ）。
- **一時停止中に `[F10]` / `[F11]`**: FD0 / FD1 のディスクを入れ替え（`<NONE>` で取り出し）。**`[Shift] + [F10]` / `[Shift] + [F11]`**: FD0 / FD1 を SD へ書き戻し。
- **`[F8]`**: PSG→SCC の入/切。
- **ジョイスティック**: MSX・マーク III・PC-8801 版と同じ変換器（シリアル `IO39`）、ジョイスティックポート 1・2。**マウス**: ボードのマウス端子の PS/2 マウス。

印字と機能が違うキー（日本語 106 キーボード）:

| PC のキーボード | X1 |
| :--- | :--- |
| End | BREAK |
| BackSpace・Delete / Insert / Home | DEL（Shift で INS）/ INS / HOME（Shift で CLR） |
| Alt・無変換・変換 | GRAPH |
| CapsLock / カタカナひらがな | CAPS / カナ（ロック式。ランプが連動） |
| ろ（`\`） | Shift で `_`、カナモードで ロ |
| F1〜F5 | X1 の F1〜F5（Shift で F6〜F10） |
| F6・F7・F9 | 何もしません |

## できないこと

- X1turboZ の機能（4096 色など）、2HD のディスク、カセットテープ、RS-232C、プリンタ、YM2151 のステレオはありません。CRTC を 15kHz に設定する無印用のソフトは約 1 割遅くなります（X1 版を使う）。

## 免責事項

本ソフトウェアの使用によって生じたいかなる損害についても、FABRIZIO DI VITTORIO 氏および開発者は一切の責任を負いません。自己責任でご利用ください。
