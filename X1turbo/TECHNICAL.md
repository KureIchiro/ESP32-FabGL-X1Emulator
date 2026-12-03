# Sharp X1turbo Emulator for ESP32: technical notes

## Display and timing

- 640x400, 16 colours (FabGL VGA16Controller). 400-line (24 kHz) screens are shown line for line; 200-line screens show each line twice. Colours 0–7 are the text colours and 8–15 the graphics colours, so palette changes never redraw the screen.
- 55.5 Hz, the same as an X1turbo at 24 kHz. Each frame starts with a VGA frame, so the picture does not tear. Lines per frame and CPU cycles per line follow the CRTC settings as on the real machine (they decide when PCG is written during the blanking period). When a frame takes too long, the next frame is not drawn (the emulation keeps its speed).

## Emulated

- Z80 (4 MHz), 32 KB IPL ROM, sub-CPU (keyboard, game keys, RTC, interrupt vector), i8255 PPI, Z80 CTC, HD46505 CRTC with text / PCG (PCG access synchronised to the CRTC beam), 640x200 / 320x200 / 400-line 8-colour graphics with palette, priority and simultaneous plane write, AY-3-8910 PSG (2 MHz), MB8877 FDC with D88 images (multi-image files supported) and raw .2D / .FD images (256 bytes x 16 sectors x 2 sides per cylinder, in order), joystick ports.
- Turbo features (behaviour taken from Common Source Project and MAME): screen mode register 1FD0h (high-speed PCG, two graphic pages for display / CPU access, 400-line graphics, ANK 8x16 font), black clip / text key 1FE0h, kanji VRAM (3800h) and kanji display (JIS level 1 / 2, 16-line user-defined characters), kanji ROM read ports (0E80h–0E82h), Z80 DMA (1F80h, used with the FDC), bank memory 0B00h (32 KB x 16), Z80 CTC 1FA0h, Z80 SIO 1F90h, turbo keyboard (changes of CTRL / SHIFT / KANA / CAPS / GRAPH are also sent), DIP switch 1FF0h (fixed: high-resolution monitor, 5-inch 2D drive).
- Option boards: FM sound board CZ-8BS1 (YM2151 4 MHz at 0700h, its own CTC at 0704h; CSM speech supported), mouse board CZ-8BM2 (Z80 SIO at 1F98h). The PS/2 mouse is connected to the Z80 SIO (1F90h for the X1turbo, 1F98h for the mouse board); when software raises RTS of SIO channel B, three bytes (buttons, X movement, Y movement) are received.
- Not emulated: X1turboZ features, VRAM wait states, kanji underline, 2HD disks, cassette tape, RS-232C, printer, YM2151 stereo.
- Disks: if Fd0 is a multi-disk file and Fd1 is empty, the next disk goes to Fd1 automatically. Writing back overwrites only that disk inside a multi-disk file; raw images are written back as raw.

## Sound

- 24000 Hz (`SOUND_RATE` near the top of `X1turbo.ino`). PSG and FM are mixed into the 8-bit DAC with the same balance as Common Source Project (PSG channel = 2/3 of an FM channel).
- `[F8]` PSG→SCC adds SCC preset waveforms played with the PSG's pitch and volume (as in the MSX2 emulator).
- `ym2151.h` `OPM_FB_CLIP_*`: limits the YM2151 operator-1 feedback to what can be reproduced at the output rate (only below 30000 Hz). `X1turbo.ino` `OPM_TREBLE_FIX`: treble correction of the FM output (0 = off).

## Keyboard and joystick

- End = BREAK (alone: 13h; with Shift: 03h). The kana layout is the one printed on the 106 keyboard. Keypad Enter = RETURN. The cursor keys are also the joystick 1 directions. The X1 keypad `=` and `,` are not on the 106 keyboard.
- Joystick: serial `IO39`, 115200 bps, 1 byte per port (b7 = port, b6–b4 = buttons 3–1, b3–b0 = right/left/down/up, active low). Ports 1 and 2 are read by the PSG I/O ports (directions + buttons 1–2).
- JoyToKey: directions = keypad 1–9 (diagonals = 1 / 3 / 7 / 9), buttons 1–3 = the keys in `/X1/JOYKEY.CFG` (default SPACE / RETURN / ESC). While it is ON, controller 1 is not connected to joystick port 1. Not recommended for games that read keys the normal way: the X1 keyboard only reports the last key pressed, so releasing a button while holding a direction stops the direction (games that read the game keys with command E3h are not affected).

---

# シャープ X1turbo エミュレータ for ESP32: 技術的な説明

## 画面とタイミング

- 640×400・16 色（FabGL の VGA16Controller）。400 ライン（24kHz）の画面はそのまま、200 ラインの画面は 1 ラインを 2 回表示します。色 0〜7 がテキスト、8〜15 がグラフィックの色なので、パレットを書き換えても画面は描き直しません。
- 55.5Hz（24kHz の X1turbo と同じ）。フレームの始まりを VGA の画面に合わせるので、絵が裂けません。1 フレームのライン数と 1 ラインの CPU のサイクル数は実機と同じく CRTC の設定で決まります（帰線期間に PCG を書くタイミングがこれで決まるため）。1 フレームの処理が間に合わないときは、次のフレームの描画を省きます（エミュレーションの速さは保ちます）。

## 再現しているもの

- Z80（4MHz）、32KB の IPL ROM、サブ CPU（キーボード・ゲームキー・時計・割込みベクタ）、i8255 PPI、Z80 CTC、HD46505 CRTC とテキスト・PCG（PCG の読み書きは CRTC のビームの位置に合わせる）、640×200 / 320×200 / 400 ライン の 8 色グラフィック（パレット・優先度・同時書き込み）、AY-3-8910 PSG（2MHz）、MB8877 FDC と D88 イメージ（複数枚入りも可）・ベタの .2D / .FD イメージ（1 セクタ 256 バイト × 16 セクタ × 2 面を順に並べたもの）、ジョイスティック端子。
- turbo の機能（Common Source Project と MAME の動作に合わせています）: 画面モード 1FD0h（高速 PCG、表示用 / CPU 用のグラフィック 2 ページ、400 ラインのグラフィック、ANK 8×16 フォント）、ブラッククリップ・テキストキー 1FE0h、漢字 VRAM（3800h）と漢字表示（JIS 第 1・第 2 水準、16 ラインの外字）、漢字 ROM の読み出し（0E80h〜0E82h）、Z80 DMA（1F80h。FDC と組み合わせて使う）、バンクメモリ 0B00h（32KB × 16）、Z80 CTC 1FA0h、Z80 SIO 1F90h、turbo のキーボード（CTRL・SHIFT・カナ・CAPS・GRAPH が変わったときも送る）、DIP スイッチ 1FF0h（高解像度モニタ・5 インチ 2D ドライブに固定）。
- 拡張ボード: FM 音源ボード CZ-8BS1（YM2151 4MHz、0700h。専用の CTC は 0704h。CSM の音声にも対応）、マウスボード CZ-8BM2（Z80 SIO 1F98h）。PS/2 マウスは Z80 SIO（X1turbo の 1F90h、マウスボードの 1F98h）につながり、ソフトが SIO チャンネル B の RTS を上げると、ボタン・X の移動量・Y の移動量の 3 バイトが届きます。
- 再現していないもの: X1turboZ の機能、VRAM アクセスのウエイト、漢字の下線、2HD のディスク、カセットテープ、RS-232C、プリンタ、YM2151 のステレオ。
- ディスク: Fd0 に複数枚入ったファイルを選び Fd1 が空なら、次の 1 枚を自動で Fd1 に入れます。書き戻しは複数枚入りのファイルではその 1 枚だけを上書きし、ベタのイメージはベタのまま書き戻します。

## 音

- 24000Hz（`X1turbo.ino` の先頭近くの `SOUND_RATE`）。PSG と FM は Common Source Project と同じ割合（PSG 1ch = FM 1ch の 2/3）で 8bit DAC に混ぜます。
- `[F8]` の PSG→SCC は、PSG の音程・音量で SCC のプリセット波形を重ねて鳴らします（MSX2 版と同じ）。
- `ym2151.h` の `OPM_FB_CLIP_*`: YM2151 のオペレータ 1 のフィードバックを、出力のサンプリングレートで再現できる範囲に抑えます（30000Hz 未満のときだけ）。`X1turbo.ino` の `OPM_TREBLE_FIX`: FM の出力の高音の補正（0 = なし）。

## キーボードとジョイスティック

- End = BREAK（単独で 13h、Shift と一緒で 03h）。カナの配列は 106 キーボードに印字されたカナと同じです。テンキーの Enter = RETURN。カーソルキーはジョイスティック 1 の方向にもなります。X1 のテンキーの `=`・`,` は 106 キーボードにありません。
- ジョイスティック: シリアル `IO39`、115200bps、ポートごとに 1 バイト（b7 = ポート、b6〜b4 = ボタン 3〜1、b3〜b0 = 右/左/下/上、0 = 押下）。ポート 1・2 は PSG の I/O ポートで読みます（方向とボタン 1・2）。
- JoyToKey: 方向 = テンキー 1〜9（斜め = 1 / 3 / 7 / 9）、ボタン 1〜3 = `/X1/JOYKEY.CFG` のキー（既定は SPACE / RETURN / ESC）。ON のあいだ、コントローラ 1 はジョイスティックポート 1 につながりません。キーを普通に読むゲームには**おすすめしません**: X1 のキーボードは最後に押したキーしか知らせないので、方向を押したままボタンを離すと方向が止まります（ゲームキーをコマンド E3h で読むゲームは問題ありません）。
