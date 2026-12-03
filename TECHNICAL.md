# Sharp X1 Emulator for ESP32: technical notes

## Emulated

- 60 Hz (262 lines per frame, 200 displayed); VGA 640x480 @ 60 Hz (each X1 line shown twice).
- Z80 (4 MHz), IPL ROM, sub-CPU (keyboard, game keys, RTC, interrupt vector), i8255 PPI, Z80 CTC, HD46505 CRTC with text / PCG (PCG access synchronised to the CRTC beam, as on the real machine), 640x200 / 320x200 8-colour graphics with palette, priority and simultaneous plane write, AY-3-8910 PSG (2 MHz), MB8877 FDC with D88 images (multi-image files supported) and raw .2D / .FD images (256 bytes x 16 sectors x 2 sides per cylinder, in order), joystick ports.
- Option boards: FM sound board CZ-8BS1 (YM2151 4 MHz at 0700h, its CTC at 0704h), mouse board CZ-8BM2 (Z80 SIO at 1F98h; when software raises RTS of SIO channel B, three bytes are received: buttons, X movement, Y movement).
- X1turbo I/O (for turbo software that uses only 200-line screens): screen mode 1FD0h (high-speed PCG, two graphic pages), black clip / text key 1FE0h, bank memory 0B00h, kanji ROM (JIS level 1) and kanji VRAM, Z80 DMA, Z80 SIO 1F90h, DIP switch 1FF0h (standard 15 kHz monitor). With `IPLROM.X1T` it boots as an X1turbo.
- Disks: if Fd0 is a multi-disk file and Fd1 is empty, the next disk goes to Fd1 automatically. Writing back overwrites only that disk inside a multi-disk file; raw images are written back as raw.

## Sound

- 32768 Hz (`SOUND_RATE` near the top of `X1.ino`). PSG and FM are mixed into the 8-bit DAC with the same balance as Common Source Project (PSG channel = 2/3 of an FM channel).
- `[F8]` PSG→SCC adds SCC preset waveforms played with the PSG's pitch and volume (as in the MSX2 emulator).
- `ym2151.h` `OPM_FB_CLIP_*`: limits the YM2151 operator-1 feedback to what can be reproduced at the output rate (only below 30000 Hz). `X1.ino` `OPM_TREBLE_FIX`: treble correction of the FM output (0 = off). YM2151 CSM (each timer A overflow re-keys all channels, as in fmgen; used for speech) is supported. `x1.h` `X1_OPM_BOARD`: 0 = no FM sound board.

## Keyboard and joystick

- End = BREAK (alone: 13h; with Shift: 03h). The kana layout is the one printed on the 106 keyboard. Keypad Enter = RETURN. The cursor keys are also the joystick 1 directions (for games that read only the joystick for movement). The X1 keypad `=` and `,` are not on the 106 keyboard.
- Joystick: serial `IO39`, 115200 bps, 1 byte per port (b7 = port, b6–b4 = buttons 3–1, b3–b0 = right/left/down/up, active low). Ports 1 and 2 are read by the PSG I/O ports (directions + buttons 1–2), as on the real machine.
- JoyToKey: directions = keypad 1–9 (diagonals = 1 / 3 / 7 / 9), buttons 1–3 = the keys in `/X1/JOYKEY.CFG` (default SPACE / RETURN / ESC). While it is ON, controller 1 is not connected to joystick port 1. Not recommended for games that read keys the normal way: the X1 keyboard only reports the last key pressed, so releasing a button while holding a direction stops the direction (games that read the game keys with command E3h are not affected).

---

# シャープ X1 エミュレータ for ESP32: 技術的な説明

## 再現しているもの

- 60Hz（1 フレーム 262 ライン、表示 200 ライン）。VGA は 640×480・60Hz（X1 の 1 ラインを 2 回表示）。
- Z80（4MHz）、IPL ROM、サブ CPU（キーボード、ゲームキー、時計、割り込みベクタ）、i8255 PPI、Z80 CTC、HD46505 CRTC とテキスト・PCG（PCG のアクセスは実機と同じく CRTC のビームに合わせる）、640×200 / 320×200 8 色グラフィックとパレット・プライオリティ・同時書き込み、AY-3-8910 PSG（2MHz）、MB8877 FDC と D88 イメージ（複数枚入りも可）・ベタのイメージ .2D / .FD（1 セクタ 256 バイト × 16 セクタ × 2 面を順に並べたもの）、ジョイスティックポート。
- 拡張ボード: FM 音源ボード CZ-8BS1（YM2151 4MHz、0700h。CTC は 0704h）、マウスボード CZ-8BM2（Z80 SIO 1F98h。ソフトが SIO チャンネル B の RTS を上げると、ボタン・X の移動量・Y の移動量の 3 バイトが届く）。
- X1turbo の I/O（200 ラインの画面だけを使う turbo 用のソフト向け）: 画面モード 1FD0h（高速 PCG、グラフィック 2 ページ）、ブラッククリップ・テキストキー 1FE0h、バンクメモリ 0B00h、漢字 ROM（JIS 第 1 水準）と漢字 VRAM、Z80 DMA、Z80 SIO 1F90h、DIP スイッチ 1FF0h（標準の 15kHz モニタ）。`IPLROM.X1T` があれば X1turbo として起動します。
- ディスク: Fd0 に複数枚入ったファイルを選び Fd1 が空なら、次の 1 枚を自動で Fd1 に入れます。書き戻しは複数枚入りのファイルではその 1 枚だけを上書きし、ベタのイメージはベタのまま書き戻します。

## 音

- 32768Hz（`X1.ino` の先頭近くの `SOUND_RATE`）。PSG と FM は Common Source Project と同じ割合（PSG の 1 チャンネル = FM の 1 チャンネルの 2/3）で 8bit DAC に混ぜます。
- `[F8]` の PSG→SCC は、PSG の音程・音量で SCC のプリセット波形を重ねて鳴らします（MSX2 版と同じ）。
- `ym2151.h` の `OPM_FB_CLIP_*`: YM2151 のオペレータ 1 のフィードバックを、出力のサンプリングレートで再現できる範囲に抑えます（30000Hz 未満のときだけ）。`X1.ino` の `OPM_TREBLE_FIX`: FM の出力の高音の補正（0 = なし）。YM2151 の CSM（タイマー A があふれるたびに全チャンネルをキーオンし直す。fmgen と同じ。音声合成に使う）に対応しています。`x1.h` の `X1_OPM_BOARD`: 0 = FM 音源ボードなし。

## キーボードとジョイスティック

- End = BREAK（単独で 13h、Shift と一緒で 03h）。カナの配列は 106 キーボードに印字されたカナと同じです。テンキーの Enter = RETURN。カーソルキーはジョイスティック 1 の方向にもなります（移動をジョイスティックだけで読むゲーム向け）。X1 のテンキーの `=`・`,` は 106 キーボードにありません。
- ジョイスティック: シリアル `IO39`、115200bps、ポートごとに 1 バイト（b7 = ポート、b6〜b4 = ボタン 3〜1、b3〜b0 = 右/左/下/上、0 = 押下）。ポート 1・2 は実機と同じく PSG の I/O ポートで読みます（方向とボタン 1・2）。
- JoyToKey: 方向 = テンキー 1〜9（斜め = 1 / 3 / 7 / 9）、ボタン 1〜3 = `/X1/JOYKEY.CFG` のキー（既定は SPACE / RETURN / ESC）。ON のあいだ、コントローラ 1 はジョイスティックポート 1 につながりません。キーを普通に読むゲームには**おすすめしません**: X1 のキーボードは最後に押したキーしか知らせないので、方向を押したままボタンを離すと方向が止まります（ゲームキーをコマンド E3h で読むゲームは問題ありません）。
