/* ============================================================================
 *  Sharp X1 (CZ-800C, 無印) Emulator for ESP32
 * ============================================================================
 *
 * 【クレジットと謝辞】
 *  - グラフィック/オーディオエンジン: Fabrizio Di Vittorio氏による FabGL
 *  - Z80 CPUコア: このシリーズのために書いた z80core(MIT ライセンス。待ちループの早送りは x1_spin.c)
 *  - 漢字 ROM(0E80h〜0E82h。2026-12-03)の字形: 古川泰之氏の東雲フォント 16 ドット・ゴシック(パブリックドメイン)。
 *    X1turbo の漢字 ROM の並びに直してフラッシュに置く(x1_kanji_rom.h)。2026-12-04 漢字 VRAM(3800h)の漢字もこの字で描く
 *
 * 【必要なファイル（SDカード）】
 *  /X1/IPL.ROM     : IPL ROM (4KB)
 *  /X1/FONT.ROM    : ANKフォント (2KB, 8x8x256文字)
 *  /X1/のD88ファイル : ディスクイメージ（サブフォルダにも配置可。起動メニューで選択）
 *
 *  カセットテープは対応しない。
 * ============================================================================
 */

#pragma GCC optimize("O3")

#include <ctype.h>
#include <string.h>
#include <strings.h>
#include <stdlib.h>
#include <SPI.h>
#include <SD.h>
#if __has_include("emu_switch.h")
#include "emu_switch.h"
#define EMU_SWITCH 1
#else
#define EMU_SWITCH 0
#endif
#include <fabgl.h>
#include <algorithm>
#include "soc/rtc_wdt.h"
#include "esp_task_wdt.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "z80core.h"
#include "x1.h"
#include "d88_image.h"
#include "ym2151.h"

// TTGO VGA32
// #define SD_SCLK 14
// #define SD_MISO 2
// #define SD_MOSI 12
// #define SD_CS   13

// ORANGE ESPer
// #define SD_SCLK 14
// #define SD_MISO 35
// #define SD_MOSI 12
// #define SD_CS   13

// Switch Science FabGL
#define SD_SCLK 14
#define SD_MISO 35
#define SD_MOSI 2
#define SD_CS   13

#define SOUND_RATE 32768

#define CPU_CYCLES_PER_LINE X1_CYCLES_PER_LINE

static const int D88_MAX_IMAGES = 16;

extern "C" {
  extern z80_t cpu;
  uint8_t InZ80(uint16_t Port);
  void OutZ80(uint16_t Port, uint8_t Value);
  int x1Z80Run(z80_t *z, int cycles);
}

z80_t cpu;

uint8_t IRAM_ATTR InZ80(uint16_t Port) { return x1ReadIO(Port); }
void IRAM_ATTR OutZ80(uint16_t Port, uint8_t Value) {
  x1WriteIO(Port, Value);
  cpu.icount -= x1DmaTakeCycles();
}

int x1LineCycle() {
  int c = CPU_CYCLES_PER_LINE - cpu.icount;
  return c < 0 ? 0 : c >= CPU_CYCLES_PER_LINE ? CPU_CYCLES_PER_LINE - 1 : c;
}

class X1VGA16 : public fabgl::VGA16Controller {
public:
  uint8_t **rowTable() { return (uint8_t **)m_viewPort; }
};

X1VGA16 DisplayController;
fabgl::Canvas* canvas;
fabgl::SoundGenerator soundGenerator(SOUND_RATE);
fabgl::PS2Controller PS2Controller;

volatile bool frameReady = false;
static volatile bool resetRequest = false;
static volatile bool isPaused = false;
static TaskHandle_t cpuTaskHandle = nullptr;

uint8_t **x1_scanline_rows = nullptr;

uint8_t x1MakeBitmapPaletteIndex(uint8_t r, uint8_t g, uint8_t b) {
  return (uint8_t)((b ? 1 : 0) | (r ? 2 : 0) | (g ? 4 : 0));
}

void x1SetPaletteEntry(int index, uint8_t r, uint8_t g, uint8_t b) {
  DisplayController.setPaletteItem(index, fabgl::RGB888(r, g, b));
}

static volatile uint8_t joyMsx[2] = { 0x3F, 0x3F };

static void updateJoystick(bool hold) {
  uint8_t j[2] = { 0x3F, 0x3F };
  if (hold) { j[0] = joyMsx[0]; j[1] = joyMsx[1]; }
  while (Serial1.available() > 0) {
    uint8_t b = Serial1.read();
    j[(b & 0x80) ? 1 : 0] = b & 0x3F;
  }
  joyMsx[0] = j[0];
  joyMsx[1] = j[1];
}

static int joyMenuPoll() {
  static uint8_t state = 0x7F, last = 0x7F;
  static uint32_t lastRx = 0, repeatAt = 0;
  uint32_t now = millis();
  while (Serial1.available() > 0) {
    uint8_t b = Serial1.read();
    if (!(b & 0x80)) { state = b & 0x7F; lastRx = now; }
  }
  if (now - lastRx > 100) state = 0x7F;
  uint8_t pressed = (uint8_t)(~state & 0x7F), prev = (uint8_t)(~last & 0x7F);
  uint8_t edge = pressed & ~prev;
  last = state;
  if (edge & 0x10) return 'A';
  if (edge & 0x20) return 'B';
  static const char dirs[4] = { 'U', 'D', 'L', 'R' };
  for (int i = 0; i < 4; i++) {
    if (!(pressed & (1 << i))) continue;
    if (edge & (1 << i)) { repeatAt = now + 400; return dirs[i]; }
    if ((int32_t)(now - repeatAt) >= 0) { repeatAt = now + 120; return dirs[i]; }
  }
  return 0;
}
static int joyMenuScancode(bool *e0) {
  *e0 = true;
  switch (joyMenuPoll()) {
    case 'U': return 0x75;
    case 'D': return 0x72;
    case 'L': return 0x7D;
    case 'R': return 0x7A;
    case 'A': *e0 = false; return 0x5A;
    case 'B': *e0 = false; return 0x76;
    default: return 0;
  }
}

static volatile uint8_t kbdJoy = 0x3F;

static volatile uint8_t kbdMatrix[X1_KEY_ROWS] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
                                                   0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };
static bool joyToKeyOn = false;
static uint8_t joyButtonKey[3] = { 0x20, 0x0D, 0x1B };
static const char *JOYKEY_FILE = "/X1/JOYKEY.CFG";

static inline uint8_t x1JoyPort(int n) {
  uint8_t j = (n == 0 && joyToKeyOn) ? 0x3F : joyMsx[n];
  uint8_t m = j & (n == 0 ? kbdJoy : 0x3F);
  return 0x90 | (m & 0x0F) | ((m & 0x30) << 1);
}

static void joyToKeys() {
  uint8_t joy[X1_KEY_ROWS];
  memset(joy, 0xFF, sizeof(joy));
  if (joyToKeyOn) {
    uint8_t m = joyMsx[0];
    bool up = !(m & 1), dn = !(m & 2), lt = !(m & 4), rt = !(m & 8);
    int ten = -1;
    if (up) ten = lt ? 7 : rt ? 9 : 8;
    else if (dn) ten = lt ? 1 : rt ? 3 : 2;
    else if (lt) ten = 4;
    else if (rt) ten = 6;
    if (ten >= 0) { int k = X1K_TEN0 + ten; joy[k >> 3] &= (uint8_t)~(1 << (k & 7)); }
    for (int b = 0; b < 3; b++)
      if (!(m & (0x10 << b))) joy[joyButtonKey[b] >> 3] &= (uint8_t)~(1 << (joyButtonKey[b] & 7));
  }
  for (int r = 0; r < X1_KEY_ROWS; r++) x1_key_matrix[r] = kbdMatrix[r] & joy[r];
}

static const char *x1KeyName(uint8_t k) {
  static char buf[8];
  switch (k) {
    case 0x03: return "BREAK"; case 0x08: return "DEL"; case 0x09: return "TAB"; case 0x0B: return "HOME";
    case 0x0D: return "RETURN"; case 0x12: return "INS"; case 0x1B: return "ESC"; case 0x1C: return "RIGHT";
    case 0x1D: return "LEFT"; case 0x1E: return "UP"; case 0x1F: return "DOWN"; case 0x20: return "SPACE";
    case X1K_CTRL: return "CTRL"; case X1K_SHIFT: return "SHIFT"; case X1K_KANA: return "KANA";
    case X1K_CAPS: return "CAPS"; case X1K_GRAPH: return "GRAPH"; case X1K_TENCOMMA: return "NUM,";
    default: break;
  }
  if (k >= X1K_TEN0 && k <= X1K_TEN0 + 15) {
    static const char *ten = "0123456789-+*/.=";
    snprintf(buf, sizeof(buf), "NUM%c", ten[k - X1K_TEN0]);
    return buf;
  }
  if (k >= X1K_F1 && k <= X1K_F1 + 4) { snprintf(buf, sizeof(buf), "F%d", k - X1K_F1 + 1); return buf; }
  if (k > 0x20 && k < 0x60) { snprintf(buf, sizeof(buf), "%c", k); return buf; }
  return "?";
}

static void loadJoyKeys() {
  File f = SD.open(JOYKEY_FILE, FILE_READ);
  if (!f) return;
  uint8_t b[4];
  if (f.read(b, 4) == 4) {
    joyToKeyOn = b[0] != 0;
    for (int i = 0; i < 3; i++) if (b[i + 1] < 0x80) joyButtonKey[i] = b[i + 1];
  }
  f.close();
}
static void saveJoyKeys() {
  File f = SD.open(JOYKEY_FILE, FILE_WRITE);
  if (!f) return;
  uint8_t b[4] = { (uint8_t)(joyToKeyOn ? 1 : 0), joyButtonKey[0], joyButtonKey[1], joyButtonKey[2] };
  f.write(b, 4);
  f.close();
}

static const int AY_BUFFER_SIZE = 512;

#if X1_OPM_BOARD
static const int OPM_QUEUE = 1024;
static volatile uint32_t *opmQueue = nullptr;
static volatile int opmQHead = 0, opmQTail = 0;
static volatile uint32_t opmEmuClock = 0;
static volatile bool opmQueueOverflow = false;
static volatile bool opmResetRequest = false;
static volatile bool opmAvailable = false;
#define OPM_TREBLE_FIX 320

static void opmQueuePush(uint32_t t, uint8_t reg, uint8_t val) {
  if (!opmAvailable || !opmQueue) return;
  int next = (opmQHead + 1) % OPM_QUEUE;
  if (next == opmQTail) {
    opmQueueOverflow = true;
    return;
  }
  opmQueue[opmQHead] = ((t >> 5) << 16) | ((uint32_t)reg << 8) | val;
  opmQHead = next;
}

void x1OpmWrite(uint8_t reg, uint8_t val) {
  opmQueuePush(opmEmuClock + (uint32_t)x1LineCycle(), reg, val);
}

void x1OpmCsm(uint32_t at) {
  opmQueuePush(opmEmuClock + at, 0x02, 0);
}
#endif

static volatile bool psg2scc = false;
static const int8_t SCC_PRESET[3][32] = {
  { 0x00, 0x13, 0x26, 0x39, 0x4A, 0x60, 0x76, 0x5D, 0x00, (int8_t)0xA3, (int8_t)0x8A, (int8_t)0xA0, (int8_t)0xB6, (int8_t)0xC7, (int8_t)0xDA, (int8_t)0xED,
    0x00, 0x13, 0x26, 0x39, 0x4A, 0x60, 0x76, 0x5D, 0x00, (int8_t)0xA3, (int8_t)0x8A, (int8_t)0xA0, (int8_t)0xB6, (int8_t)0xC7, (int8_t)0xDA, (int8_t)0xED },
  { 0x29, 0x6D, 0x7C, 0x79, 0x7B, 0x79, 0x7C, 0x6D, 0x29, (int8_t)0xE5, (int8_t)0xD5, (int8_t)0xD8, (int8_t)0xD7, (int8_t)0xD8, (int8_t)0xD7, (int8_t)0xD7,
    (int8_t)0xD7, (int8_t)0xD7, (int8_t)0xD7, (int8_t)0xD7, (int8_t)0xD7, (int8_t)0xD7, (int8_t)0xD7, (int8_t)0xD7, (int8_t)0xD7, (int8_t)0xD7, (int8_t)0xD7, (int8_t)0xD8, (int8_t)0xD7, (int8_t)0xD8, (int8_t)0xD5, (int8_t)0xE5 },
  { 0x00, 0x1A, 0x34, 0x50, 0x69, 0x76, 0x6A, 0x40, 0x00, (int8_t)0xC0, (int8_t)0x96, (int8_t)0x8A, (int8_t)0x97, (int8_t)0xB0, (int8_t)0xCC, (int8_t)0xE6,
    0x00, 0x1A, 0x34, 0x50, 0x69, 0x76, 0x6A, 0x40, 0x00, (int8_t)0xC0, (int8_t)0x96, (int8_t)0x8A, (int8_t)0x97, (int8_t)0xB0, (int8_t)0xCC, (int8_t)0xE6 } };
static const uint8_t SCC_VOL_TABLE[16] = { 0, 2, 4, 7, 10, 15, 21, 26, 33, 39, 47, 54, 62, 68, 73, 75 };

class AY8910Generator : public fabgl::WaveformGenerator {
private:
  uint32_t sccPhase[3] = { 0, 0, 0 };
  volatile uint32_t sccInc[3] = { 0, 0, 0 };
#if X1_OPM_BOARD
  Ym2151 *opm = nullptr;
  int32_t opmBuf[64];
  int32_t fmLp = 0;
  uint32_t sndClock = 0, sndFrac = 0, clkPerSampleQ16 = 0;

  void applyQueued() {
    uint32_t e = opmQueue[opmQTail];
    opmQTail = (opmQTail + 1) % OPM_QUEUE;
    if (((e >> 8) & 0xFF) == 0x02) ym2151CsmKeyOn(opm);
    else ym2151WriteReg(opm, (e >> 8) & 0xFF, e & 0xFF);
  }

  void advanceClock(int n, uint32_t emu) {
    uint32_t f = sndFrac + (uint32_t)n * (clkPerSampleQ16 & 0xFFFF);
    sndClock += (uint32_t)n * (clkPerSampleQ16 >> 16) + (f >> 16);
    sndFrac = f & 0xFFFF;
    if ((int32_t)(sndClock - emu) > 0) { sndClock = emu; sndFrac = 0; }
  }
#endif
  const uint32_t psgClock = 2000000 / 16;
  uint32_t tickAccum = 0, tickStep = 0;
  uint8_t  addrLatch = 0;
  volatile uint32_t tonePeriod[3] = { 1, 1, 1 };
  volatile uint32_t noisePeriod = 1, envPeriod = 1;
  volatile uint8_t regs[16] = { 0 };
  volatile bool holding = true;
  volatile bool cont = false, alt = false, hold = false, att = false;
  volatile uint32_t envCounter = 0, envStep = 0, envVol = 0;
  uint32_t toneCounter[3] = { 0, 0, 0 };
  uint32_t toneOut = 0, noiseCounter = 0, lfsr = 1, noiseOut = 0;
  int16_t volTable[16] = { 0, 1, 1, 2, 3, 4, 6, 8, 11, 16, 22, 32, 45, 64, 90, 127 };
  int32_t dcPrev = 0, dcOut = 0;
  static const int DC_SHIFT = SOUND_RATE >= 32768 ? 9 : 8;
  int16_t sampleBuffer[AY_BUFFER_SIZE];
  volatile int head = 0, tail = 0;
  int lastSample = 0;

public:
  void selectAddr(uint8_t a) { addrLatch = a & 0x0F; }

  void writeData(uint8_t val) {
    uint8_t reg = addrLatch;
    regs[reg] = val;
    switch (reg) {
      case 0: case 1: case 2: case 3: case 4: case 5: {
        int ch = reg >> 1;
        uint32_t p = regs[ch * 2] | ((regs[ch * 2 + 1] & 0x0F) << 8);
        tonePeriod[ch] = p ? p : 1;
        sccInc[ch] = p > 10 ? (uint32_t)(((uint64_t)psgClock << 32) / ((uint64_t)SOUND_RATE * p)) : 0;
        break;
      }
      case 6: noisePeriod = (regs[6] & 0x1F) ? (regs[6] & 0x1F) : 1; break;
      case 11: case 12: { uint32_t p = regs[11] | (regs[12] << 8); envPeriod = p ? p : 1; break; }
      case 13: {
        uint8_t shape = val & 0x0F;
        envStep = 0; envCounter = 0;
        cont = shape & 0x08; att = shape & 0x04; alt = shape & 0x02; hold = shape & 0x01;
        envVol = att ? 0 : 15;
        holding = false;
        break;
      }
    }
  }
  uint8_t readData() {
    if (addrLatch == 14) return x1JoyPort(0);
    if (addrLatch == 15) return x1JoyPort(1);
    return regs[addrLatch];
  }

#if X1_OPM_BOARD
  void initializeOPM() {
    if (!opmAvailable || !opmQueue) return;
    opm = ym2151Create(X1_OPM_CLOCK, SOUND_RATE);
    if (!opm) {
      opmAvailable = false;
      free(const_cast<uint32_t *>(opmQueue));
      opmQueue = nullptr;
      Serial.println("[OPM] initialization failed; continuing with PSG only");
      return;
    }
  }
#endif

  void fillBuffer() {
    if (tickStep == 0) {
      int rate = sampleRate();
      if (rate > 0) setSampleRate(rate); else return;
    }
    if (isPaused) {
      int space = (tail - head - 1 + AY_BUFFER_SIZE) % AY_BUFFER_SIZE;
      while (space-- > 0) { sampleBuffer[head] = 0; head = (head + 1) % AY_BUFFER_SIZE; }
      return;
    }
#if X1_OPM_BOARD
    const uint32_t emu = opmEmuClock;
    if (opm) {
      if (opmResetRequest) {
        opmResetRequest = false;
        opmQTail = opmQHead;
        ym2151Reset(opm);
        sndClock = emu;
        sndFrac = 0;
      }
      const uint32_t frameClk = X1_CYCLES_PER_LINE * X1_LINES_PER_FRAME;
      if ((int32_t)(emu - sndClock) > (int32_t)(frameClk + frameClk / 4)) {
        while (opmQTail != opmQHead) applyQueued();
        sndClock = emu - frameClk;
        sndFrac = 0;
      }
    }
#endif
    int space = (tail - head - 1 + AY_BUFFER_SIZE) % AY_BUFFER_SIZE;
    while (space > 0) {
      int n = space > 64 ? 64 : space;
#if X1_OPM_BOARD
      if (opm) {
        while (opmQTail != opmQHead) {
          uint32_t t16 = opmQueue[opmQTail] >> 16;
          int32_t d = (int16_t)(t16 - (sndClock >> 5));
          if (d > 0) {
            if ((int16_t)(t16 - (emu >> 5)) <= 0) {
              uint32_t per = (clkPerSampleQ16 >> 16) + 1;
              int m = (int)((((uint32_t)d << 5) + per - 1) / per);
              if (m < n) n = m;
            }
            break;
          }
          applyQueued();
        }
        advanceClock(n, emu);
        ym2151Generate(opm, opmBuf, n);
      }
#endif
      for (int i = 0; i < n; i++) {
        int32_t x = calculateNextSample();
#if X1_OPM_BOARD
        if (opm) {
#if OPM_TREBLE_FIX
          fmLp += ((opmBuf[i] - fmLp) * OPM_TREBLE_FIX) >> 8;
#else
          fmLp = opmBuf[i];
#endif
          x += fmLp >> 7;
        }
#endif
        x <<= 8;
        dcOut = x - dcPrev + dcOut - (dcOut >> DC_SHIFT);
        dcPrev = x;
        int32_t s = dcOut >> 8;
        if (s > 96) s = 96 + (s - 96) / 3; else if (s < -96) s = -96 + (s + 96) / 3;
        if (s > 127) s = 127; else if (s < -128) s = -128;
        sampleBuffer[head] = (int16_t)s;
        head = (head + 1) % AY_BUFFER_SIZE;
      }
      space -= n;
    }
  }
  void setSampleRate(int rate) {
    this->fabgl::WaveformGenerator::setSampleRate(rate);
    tickStep = (uint32_t)(((uint64_t)psgClock << 16) / (rate > 0 ? rate : 16384));
#if X1_OPM_BOARD
    const uint64_t cpuHz = (uint64_t)X1_CYCLES_PER_LINE * X1_LINES_PER_FRAME * 60;
    clkPerSampleQ16 = (uint32_t)((cpuHz << 16) / (rate > 0 ? rate : 16384));
#endif
  }

private:
  inline int calculateNextSample() {
    uint32_t r7 = regs[7], r8 = regs[8], r9 = regs[9], r10 = regs[10];
    uint32_t tp0 = tonePeriod[0], tp1 = tonePeriod[1], tp2 = tonePeriod[2], np = noisePeriod;
    tickAccum += tickStep;
    uint32_t ticks = tickAccum >> 16;
    tickAccum &= 0xFFFF;
    while (ticks--) {
      toneCounter[0] += 2; while (toneCounter[0] >= tp0) { toneCounter[0] -= tp0; toneOut ^= 1; }
      toneCounter[1] += 2; while (toneCounter[1] >= tp1) { toneCounter[1] -= tp1; toneOut ^= 2; }
      toneCounter[2] += 2; while (toneCounter[2] >= tp2) { toneCounter[2] -= tp2; toneOut ^= 4; }
      if (++noiseCounter >= np) {
        noiseCounter = 0;
        lfsr = (lfsr >> 1) | (((lfsr & 1) ^ ((lfsr >> 3) & 1)) << 16);
        noiseOut = lfsr & 1;
      }
      if (!holding && ++envCounter >= envPeriod) { envCounter = 0; stepEnvelope(); }
    }
    uint32_t mix = (toneOut | r7) & ((noiseOut ? 0x07 : 0) | (r7 >> 3));
    int volA = volTable[(r8 & 0x10) ? envVol : (r8 & 0x0F)];
    int volB = volTable[(r9 & 0x10) ? envVol : (r9 & 0x0F)];
    int volC = volTable[(r10 & 0x10) ? envVol : (r10 & 0x0F)];
    if ((r7 & 0x09) == 0x01) volA >>= 1;
    if ((r7 & 0x12) == 0x02) volB >>= 1;
    if ((r7 & 0x24) == 0x04) volC >>= 1;
    int s = 0;
    if (mix & 1) s += volA;
    if (mix & 2) s += volB;
    if (mix & 4) s += volC;
    int scc = 0;
    if (psg2scc) {
      uint32_t en = ~r7 & 7;
      for (int c = 0; c < 3; c++) {
        uint32_t inc = sccInc[c];
        if (!((en >> c) & 1) || !inc) continue;
        scc += (SCC_PRESET[c][(sccPhase[c] >> 27) & 31] * SCC_VOL_TABLE[regs[8 + c] & 0x0F]) >> 8;
        sccPhase[c] += inc;
      }
    }
    return ((s * 171) >> 8) + ((scc * 4) / 3);
  }
  int getSample() override {
    if (head == tail) return lastSample;
    lastSample = sampleBuffer[tail];
    tail = (tail + 1) % AY_BUFFER_SIZE;
    return lastSample;
  }
  inline void stepEnvelope() {
    if (envStep < 15) {
      envStep++;
      envVol = att ? envStep : (15 - envStep);
    } else if (!cont) {
      holding = true; envVol = 0;
    } else if (hold) {
      holding = true;
      if (alt) att = !att;
      envVol = att ? 15 : 0;
    } else {
      envStep = 0;
      if (alt) att = !att;
      envVol = att ? 0 : 15;
    }
  }
  void setFrequency(int value) override {}
};

AY8910Generator psgGen;

void x1PsgSelectAddr(uint8_t addr) { psgGen.selectAddr(addr); }
void x1PsgWrite(uint8_t val) { psgGen.writeData(val); }
uint8_t x1PsgRead() { return psgGen.readData(); }

static uint8_t *x1_ram_block[X1_RAM_BLOCKS];
static uint32_t *x1_ram_iram_shadow;
static uint32_t *x1_ipl_rom;
static uint32_t *x1_cgrom;
static uint8_t *x1_tvram;
static uint8_t *x1_avram;
static uint32_t *x1_kvram;
static uint32_t *x1_pcg[3];
static uint32_t *x1_fdc_track_buf;
static uint8_t *x1_gvram[GVRAM_PLANES];

#define NUM_DRIVES 2
struct DriveFile {
  File file;
  uint32_t imageOffset;
  uint32_t imageSize;
  bool writable;
};
static DriveFile driveFiles[NUM_DRIVES];
static X1Drive x1_drives[NUM_DRIVES];
static String  drive_path[NUM_DRIVES];
static uint32_t driveOfs[NUM_DRIVES];

static bool driveRead(void *context, uint32_t offset, uint8_t *dst, size_t size) {
  DriveFile *drive = static_cast<DriveFile *>(context);
  if (!drive || !drive->file) {
    Serial.println("SD read failed: disk handle is closed");
    return false;
  }
  if (offset > drive->imageSize || size > drive->imageSize - offset) {
    Serial.printf("SD read rejected: offset=%lu size=%u image=%lu\n",
                  (unsigned long)offset, (unsigned)size, (unsigned long)drive->imageSize);
    return false;
  }
  if (!drive->file.seek(drive->imageOffset + offset)) {
    Serial.printf("SD seek failed for read at %lu\n", (unsigned long)(drive->imageOffset + offset));
    return false;
  }
  size_t done = drive->file.read(dst, size);
  if (done != size) Serial.printf("SD read failed at %lu (%u/%u)\n",
                                  (unsigned long)(drive->imageOffset + offset),
                                  (unsigned)done, (unsigned)size);
  return done == size;
}

static bool driveWrite(void *context, uint32_t offset, const uint8_t *src, size_t size) {
  DriveFile *drive = static_cast<DriveFile *>(context);
  if (!drive || !drive->writable || !drive->file) {
    Serial.println("SD write failed: disk is not writable");
    return false;
  }
  if (offset > drive->imageSize || size > drive->imageSize - offset) {
    Serial.printf("SD write rejected: offset=%lu size=%u image=%lu\n",
                  (unsigned long)offset, (unsigned)size, (unsigned long)drive->imageSize);
    return false;
  }
  if (!drive->file.seek(drive->imageOffset + offset)) {
    Serial.printf("SD seek failed for write at %lu\n", (unsigned long)(drive->imageOffset + offset));
    return false;
  }
  size_t done = drive->file.write(src, size);
  drive->file.flush();
  if (done != size) Serial.printf("SD write failed at %lu (%u/%u)\n",
                                  (unsigned long)(drive->imageOffset + offset),
                                  (unsigned)done, (unsigned)size);
  return done == size;
}

static bool isRawImage(const String &path) {
  String u = path; u.toUpperCase();
  return u.endsWith(".2D") || u.endsWith(".FD");
}

char msgBuf[64];

static void flashStatus(const char *msg, int waitMs = 0) {
  Serial.println(msg);
}

struct X1KeyMap {
  uint8_t ps2;
  bool    ext;
  uint8_t key;
};

static const X1KeyMap keyMapTable[] = {
  { 0x76, false, 0x1B }, { 0x0D, false, 0x09 }, { 0x5A, false, 0x0D }, { 0x29, false, 0x20 },
  { 0x66, false, 0x08 },
  { 0x16, false, '1' }, { 0x1E, false, '2' }, { 0x26, false, '3' }, { 0x25, false, '4' }, { 0x2E, false, '5' },
  { 0x36, false, '6' }, { 0x3D, false, '7' }, { 0x3E, false, '8' }, { 0x46, false, '9' }, { 0x45, false, '0' },
  { 0x4E, false, '-' }, { 0x55, false, '^' }, { 0x6A, false, 0x5C },
  { 0x15, false, 'Q' }, { 0x1D, false, 'W' }, { 0x24, false, 'E' }, { 0x2D, false, 'R' }, { 0x2C, false, 'T' },
  { 0x35, false, 'Y' }, { 0x3C, false, 'U' }, { 0x43, false, 'I' }, { 0x44, false, 'O' }, { 0x4D, false, 'P' },
  { 0x54, false, '@' }, { 0x5B, false, '[' },
  { 0x1C, false, 'A' }, { 0x1B, false, 'S' }, { 0x23, false, 'D' }, { 0x2B, false, 'F' }, { 0x34, false, 'G' },
  { 0x33, false, 'H' }, { 0x3B, false, 'J' }, { 0x42, false, 'K' }, { 0x4B, false, 'L' },
  { 0x4C, false, ';' }, { 0x52, false, ':' }, { 0x5D, false, ']' },
  { 0x1A, false, 'Z' }, { 0x22, false, 'X' }, { 0x21, false, 'C' }, { 0x2A, false, 'V' }, { 0x32, false, 'B' },
  { 0x31, false, 'N' }, { 0x3A, false, 'M' }, { 0x41, false, ',' }, { 0x49, false, '.' }, { 0x4A, false, '/' },
  { 0x51, false, '_' },
  { 0x74, true, 0x1C }, { 0x6B, true, 0x1D }, { 0x75, true, 0x1E }, { 0x72, true, 0x1F },
  { 0x6C, true, 0x0B }, { 0x70, true, 0x12 }, { 0x71, true, 0x08 }, { 0x69, true, 0x03 },
  { 0x70, false, X1K_TEN0 + 0 }, { 0x69, false, X1K_TEN0 + 1 }, { 0x72, false, X1K_TEN0 + 2 }, { 0x7A, false, X1K_TEN0 + 3 },
  { 0x6B, false, X1K_TEN0 + 4 }, { 0x73, false, X1K_TEN0 + 5 }, { 0x74, false, X1K_TEN0 + 6 }, { 0x6C, false, X1K_TEN0 + 7 },
  { 0x75, false, X1K_TEN0 + 8 }, { 0x7D, false, X1K_TEN0 + 9 }, { 0x7B, false, X1K_TEN0 + 10 }, { 0x79, false, X1K_TEN0 + 11 },
  { 0x7C, false, X1K_TEN0 + 12 }, { 0x4A, true, X1K_TEN0 + 13 }, { 0x71, false, X1K_TEN0 + 14 },
  { 0x5A, true, 0x0D },
  { 0x05, false, X1K_F1 + 0 }, { 0x06, false, X1K_F1 + 1 }, { 0x04, false, X1K_F1 + 2 }, { 0x0C, false, X1K_F1 + 3 },
  { 0x03, false, X1K_F1 + 4 },
  { 0x12, false, X1K_SHIFT }, { 0x59, false, X1K_SHIFT }, { 0x14, false, X1K_CTRL }, { 0x14, true, X1K_CTRL },
  { 0x11, false, X1K_GRAPH }, { 0x11, true, X1K_GRAPH }, { 0x64, false, X1K_GRAPH }, { 0x67, false, X1K_GRAPH },
};
static const int keyMapCount = sizeof(keyMapTable) / sizeof(keyMapTable[0]);
static bool capsLock = false, kanaLock = false;

static void showDriveWriteStatus(int driveNo);
static void swapDisk(int d);
static void showStatus(const char *msg);
static const char *PAUSE_MSG = "PAUSED  F12:RESUME  F10/F11:FD0/FD1  SHIFT+F10/F11:WRITE STATUS  SHIFT+F12:RESET";

static uint8_t kbdKept[32];
static int kbdKeptHead = 0, kbdKeptCount = 0;
static bool kbdLedByte(uint8_t b) {
  fabgl::PS2Controller::sendData(b, 0);
  for (uint32_t t0 = millis(); millis() - t0 < 500; ) {
    int r = fabgl::PS2Controller::getData(0, 10);
    if (r == 0xFA) return true;
    if (r >= 0 && r != 0xFE && kbdKeptCount < (int)sizeof(kbdKept)) kbdKept[(kbdKeptHead + kbdKeptCount++) % sizeof(kbdKept)] = (uint8_t)r;
  }
  return false;
}
static void kbdSetLeds(bool capsLock, bool scrollLock) {
  fabgl::PS2Controller::lock(0, -1);
  {
    fabgl::PS2PortAutoDisableRX mouseOff(1);
    if (kbdLedByte(0xED)) kbdLedByte((scrollLock ? 1 : 0) | (capsLock ? 4 : 0));
  }
  fabgl::PS2Controller::unlock(0);
}
static int kbdAvailable(fabgl::Keyboard *kb) { return kbdKeptCount + kb->scancodeAvailable(); }
static int kbdNextScancode(fabgl::Keyboard *kb) {
  if (kbdKeptCount > 0) {
    uint8_t b = kbdKept[kbdKeptHead];
    kbdKeptHead = (kbdKeptHead + 1) % (int)sizeof(kbdKept);
    kbdKeptCount--;
    return b;
  }
  return kb->getNextScancode(0);
}

static uint8_t hostDown[64];
static void hostKeySet(uint8_t ps2, bool ext, bool down) {
  const int h = (ext ? 256 : 0) | ps2;
  if (down) hostDown[h >> 3] |= (uint8_t)(1 << (h & 7));
  else      hostDown[h >> 3] &= (uint8_t)~(1 << (h & 7));
}
static bool hostKeyAny(uint8_t key) {
  for (int i = 0; i < keyMapCount; i++) {
    const int h = (keyMapTable[i].ext ? 256 : 0) | keyMapTable[i].ps2;
    if (keyMapTable[i].key == key && ((hostDown[h >> 3] >> (h & 7)) & 1)) return true;
  }
  return false;
}
void updateKeyboard() {
  static bool isBreak = false;
  static bool isE0 = false;
  static bool isShift = false;
  static bool f8_held = false;
  static bool f12_held = false;
  static bool f10_held = false, f11_held = false;

  static uint8_t deferRel[X1_KEY_ROWS];
  for (int r = 0; r < X1_KEY_ROWS; r++) if (deferRel[r]) { kbdMatrix[r] |= deferRel[r]; deferRel[r] = 0; }
  uint8_t pressedNow[X1_KEY_ROWS] = { 0 };

  auto kb = PS2Controller.keyboard();
  if (!kb) return;
  int count = kbdAvailable(kb);
  if (count <= 0) return;

  while (count--) {
    int sc = kbdNextScancode(kb);
    if (sc == -1) break;
    if (sc == 0xF0) { isBreak = true; continue; }
    if (sc == 0xE0) { isE0 = true; continue; }
    if (sc == 0x12 || sc == 0x59) { isShift = !isBreak; }

    if (sc == 0x07 && !isE0) {
      if (!isBreak && !f12_held) {
        f12_held = true;
        if (isShift) esp_restart();
        isPaused = !isPaused;
        if (isPaused) { vTaskDelay(pdMS_TO_TICKS(40)); showStatus(PAUSE_MSG); }
        else x1VideoInvalidate();
      } else if (isBreak) f12_held = false;
      isBreak = false; isE0 = false;
      continue;
    }

    if ((sc == 0x09 || sc == 0x78) && !isE0) {
      bool &held = (sc == 0x09) ? f10_held : f11_held;
      int d = (sc == 0x09) ? 0 : 1;
      if (!isBreak && !held) {
        held = true;
        if (isPaused) {
          if (isShift) showDriveWriteStatus(d);
          else {
            swapDisk(d);
            memset(hostDown, 0, sizeof(hostDown));
          }
        }
      } else if (isBreak) held = false;
      isBreak = false; isE0 = false;
      continue;
    }
    if (sc == 0x0A && !isE0) {
      if (!isBreak && !f8_held) {
        f8_held = true;
        psg2scc = !psg2scc;
        flashStatus(psg2scc ? "SCC ON" : "SCC OFF");
      } else if (isBreak) f8_held = false;
      isBreak = false; isE0 = false;
      continue;
    }

    if (sc == 0x58 && !isE0) {
      if (!isBreak) {
        capsLock = !capsLock;
        if (capsLock) kbdMatrix[X1K_CAPS >> 3] &= (uint8_t)~(1 << (X1K_CAPS & 7));
        else          kbdMatrix[X1K_CAPS >> 3] |= (uint8_t)(1 << (X1K_CAPS & 7));
        kbdSetLeds(capsLock, kanaLock);
      }
      isBreak = false; isE0 = false;
      continue;
    }

    if (sc == 0x13 && !isE0) {
      static bool kanaHeld = false;
      if (!isBreak && !kanaHeld) {
        kanaLock = !kanaLock;
        if (kanaLock) kbdMatrix[X1K_KANA >> 3] &= (uint8_t)~(1 << (X1K_KANA & 7));
        else          kbdMatrix[X1K_KANA >> 3] |= (uint8_t)(1 << (X1K_KANA & 7));
        kbdSetLeds(capsLock, kanaLock);
      }
      kanaHeld = !isBreak;
      isBreak = false; isE0 = false;
      continue;
    }

    if (isE0 && (sc == 0x75 || sc == 0x72 || sc == 0x6B || sc == 0x74)) {
      uint8_t jb = sc == 0x75 ? 0x01 : sc == 0x72 ? 0x02 : sc == 0x6B ? 0x04 : 0x08;
      if (isBreak) kbdJoy |= jb; else kbdJoy &= (uint8_t)~jb;
    }

    for (int i = 0; i < keyMapCount; i++) {
      if (keyMapTable[i].ps2 == sc && keyMapTable[i].ext == isE0) {
        uint8_t k = keyMapTable[i].key, mask = (uint8_t)(1 << (k & 7));
        hostKeySet(sc, isE0, !isBreak);
        if (isBreak) {
          if (hostKeyAny(k)) break;
          if (pressedNow[k >> 3] & mask) deferRel[k >> 3] |= mask;
          else kbdMatrix[k >> 3] |= mask;
        } else {
          kbdMatrix[k >> 3] &= (uint8_t)~mask;
          pressedNow[k >> 3] |= mask;
          deferRel[k >> 3] &= (uint8_t)~mask;
        }
        break;
      }
    }
    isBreak = false; isE0 = false;
  }
}

static bool loadFileToPackedBuf(const char *path, uint32_t *buf, uint32_t maxSize, uint8_t fillByte) {
  if ((maxSize & 3) != 0) {
    Serial.printf("ROM buffer size must be 32-bit aligned: %u\n", (unsigned)maxSize);
    return false;
  }
  const uint32_t fillWord = (uint32_t)fillByte * 0x01010101u;
  for (uint32_t i = 0; i < maxSize / sizeof(uint32_t); i++) buf[i] = fillWord;

  File f = SD.open(path, FILE_READ);
  if (!f) {
    return false;
  }
  uint32_t sz = f.size();
  if (sz > maxSize) sz = maxSize;
  uint32_t done = 0;
  uint32_t word = fillWord;
  uint32_t wordIndex = 0;
  uint8_t lane = 0;
  uint8_t scratch[256];
  while (done < sz) {
    size_t chunk = min(sizeof(scratch), (size_t)(sz - done));
    size_t n = f.read(scratch, chunk);
    if (n == 0) break;
    for (size_t i = 0; i < n; i++) {
      const uint32_t shift = (uint32_t)lane * 8;
      word = (word & ~(0xFFu << shift)) | ((uint32_t)scratch[i] << shift);
      if (++lane == 4) {
        buf[wordIndex++] = word;
        word = fillWord;
        lane = 0;
      }
    }
    done += n;
  }
  if (lane) buf[wordIndex] = word;
  f.close();
  if (done == 0) Serial.printf("ROM read failed: %s\n", path);
  return done > 0;
}

static const int MAX_D88_ITEMS = 16;
struct D88Item { char name[128]; int kind; };
static D88Item d88Items[MAX_D88_ITEMS];
static int d88ItemCount;
static bool d88HasPrevious;
static bool d88HasNext;
static const char *ITEM_NONE = "<NONE>";

static int compareD88Items(const char *aName, int aKind, const char *bName, int bKind) {
  int aGroup = aKind == 0 || aKind == 3 ? 0 : aKind;
  int bGroup = bKind == 0 || bKind == 3 ? 0 : bKind;
  if (aGroup != bGroup) return aGroup < bGroup ? -1 : 1;
  int byName = strcasecmp(aName, bName);
  if (byName) return byName;
  return aKind < bKind ? -1 : aKind > bKind ? 1 : 0;
}

static void insertD88Item(const char *name, int kind, int direction) {
  D88Item item = {};
  strncpy(item.name, name, sizeof(item.name) - 1);
  item.kind = kind;
  int pos = 0;
  while (pos < d88ItemCount && compareD88Items(d88Items[pos].name, d88Items[pos].kind, item.name, item.kind) < 0) pos++;
  if (d88ItemCount < MAX_D88_ITEMS) {
    for (int i = d88ItemCount; i > pos; i--) d88Items[i] = d88Items[i - 1];
    d88Items[pos] = item;
    d88ItemCount++;
    return;
  }
  if (direction < 0) {
    if (pos == 0) return;
    for (int i = 1; i < MAX_D88_ITEMS; i++) d88Items[i - 1] = d88Items[i];
    d88ItemCount--;
    pos = 0;
    while (pos < d88ItemCount && compareD88Items(d88Items[pos].name, d88Items[pos].kind, item.name, item.kind) < 0) pos++;
    for (int i = d88ItemCount; i > pos; i--) d88Items[i] = d88Items[i - 1];
    d88Items[pos] = item;
    d88ItemCount++;
  } else if (pos < MAX_D88_ITEMS) {
    for (int i = MAX_D88_ITEMS - 1; i > pos; i--) d88Items[i] = d88Items[i - 1];
    d88Items[pos] = item;
  }
}

static void listD88Files(const String &path, bool canGoUp, int direction,
                         const char *anchorName, int anchorKind,
                         const char *targetName, int *targetKind) {
  d88ItemCount = 0;
  d88HasPrevious = false;
  d88HasNext = false;
  if (targetKind) *targetKind = -1;
  D88Item anchor = {};
  bool hasAnchor = anchorName && anchorKind >= 0;
  if (hasAnchor) {
    strncpy(anchor.name, anchorName, sizeof(anchor.name) - 1);
    anchor.kind = anchorKind;
  }
  int eligibleCount = 0;
  bool itemsBeforeAnchor = false;
  bool itemsAfterAnchor = false;
  auto consider = [&](const char *name, int kind) {
    if (targetName && targetName[0] && strcasecmp(name, targetName) == 0 && targetKind)
      *targetKind = kind;
    D88Item item = {};
    strncpy(item.name, name, sizeof(item.name) - 1);
    item.kind = kind;
    int relation = hasAnchor ? compareD88Items(item.name, item.kind, anchor.name, anchor.kind) : 0;
    if (relation < 0) itemsBeforeAnchor = true;
    if (relation > 0) itemsAfterAnchor = true;
    if (hasAnchor && ((direction > 0 && relation < 0) || (direction < 0 && relation > 0))) return;
    eligibleCount++;
    insertD88Item(item.name, item.kind, direction);
  };
  if (canGoUp) consider("..", 0);
  else consider(ITEM_NONE, 3);

  File dir = SD.open(path.c_str());
  if (!dir) {
    Serial.printf("SD directory open failed: %s\n", path.c_str());
  } else {
    bool nameTruncated = false;
    File e;
    while ((e = dir.openNextFile())) {
      String name = e.name();
      int s = name.lastIndexOf('/');
      if (s >= 0) name = name.substring(s + 1);
      if (name.length() && name[0] != '.' && name != "System Volume Information") {
        int kind = 0;
        if (e.isDirectory()) kind = 1;
        else {
          String upper = name; upper.toUpperCase();
          if (upper.endsWith(".D88") || isRawImage(upper)) kind = 2;
        }
        if (kind) {
          if (name.length() >= sizeof(d88Items[0].name)) {
            nameTruncated = true;
          } else {
            consider(name.c_str(), kind);
          }
        }
      }
      e.close();
    }
    dir.close();
    if (nameTruncated && direction == 0)
      Serial.printf("SD skipped filename longer than %u bytes: %s\n",
                    (unsigned)sizeof(d88Items[0].name) - 1, path.c_str());
  }
  if (direction < 0) {
    d88HasPrevious = eligibleCount > d88ItemCount;
    d88HasNext = itemsAfterAnchor;
  } else {
    d88HasPrevious = itemsBeforeAnchor;
    d88HasNext = eligibleCount > d88ItemCount;
  }
}

static int listD88Images(const String &path, D88Image *out, int max) {
  File f = SD.open(path.c_str(), FILE_READ);
  if (!f) return 0;
  if (isRawImage(path)) {
    out[0].ofs = 0; out[0].size = f.size(); out[0].name[0] = 0;
    f.close();
    return max > 0 ? 1 : 0;
  }
  uint32_t total = f.size(), o = 0;
  int n = 0;
  uint8_t h[0x20];
  while (n < max && o + 0x2B0 <= total) {
    if (!f.seek(o) || f.read(h, 0x20) != 0x20) break;
    uint32_t sz = h[0x1C] | (h[0x1D] << 8) | (h[0x1E] << 16) | ((uint32_t)h[0x1F] << 24);
    if (sz < 0x2B0 || o + sz > total) {
      if (n > 0) break;
      sz = total - o;
    }
    out[n].ofs = o;
    out[n].size = sz;
    for (int i = 0; i < 17; i++) out[n].name[i] = (h[i] >= 0x20 && h[i] < 0x7F) ? (char)h[i] : (h[i] ? '?' : 0);
    out[n].name[17] = 0;
    n++;
    o += sz;
  }
  f.close();
  return n;
}

static bool loadD88ToDrive(int driveNo, const String &path, int image) {
  X1Drive &drv = x1_drives[driveNo];
  DriveFile &drive = driveFiles[driveNo];
  D88Image imgs[D88_MAX_IMAGES];
  int n = listD88Images(path, imgs, D88_MAX_IMAGES);
  if (image < 0 || image >= n) return false;
  const bool raw = isRawImage(path);
  if (drive.file) drive.file.close();
  x1FdcEject(drv);
  drive.file = SD.open(path.c_str(), "r+");
  drive.writable = (bool)drive.file;
  if (!drive.file) drive.file = SD.open(path.c_str(), FILE_READ);
  if (!drive.file) {
    Serial.printf("disk open failed: %s\n", path.c_str());
    drive_path[driveNo] = "";
    return false;
  }
  drive.imageOffset = imgs[image].ofs;
  drive.imageSize = imgs[image].size;
  drv.context = &drive;
  drv.read = driveRead;
  drv.write = drive.writable ? driveWrite : nullptr;
  bool ok = raw ? x1FdcMountRaw(drv, drive.imageSize) : x1FdcMountD88(drv, drive.imageSize);
  if (ok) {
    drive_path[driveNo] = path;
    driveOfs[driveNo] = imgs[image].ofs;
    Serial.printf("Disk loaded: %s%s\n", path.c_str(), drv.protect ? " (write protected)" : "");
  } else {
    Serial.printf("disk image is invalid or unsupported: %s\n", path.c_str());
    drive.file.close();
    x1FdcEject(drv);
    drive_path[driveNo] = "";
  }
  return ok;
}

static void showDriveWriteStatus(int driveNo) {
  bool inserted = x1_drives[driveNo].inserted;
  const char *msg = inserted ? "DISK WRITES DIRECTLY TO SD" : "NO DISK LOADED";
  flashStatus(msg, 1500);
  if (isPaused) showStatus(msg);
}
static String selectD88File(const char *title, const String &current) {
  const String base = "/X1";
  String sub = "", want = current;
  int slash = current.lastIndexOf('/');
  if (current != ITEM_NONE && slash >= 0) { sub = current.substring(0, slash); want = current.substring(slash + 1); }
  canvas->selectFont(&fabgl::FONT_8x8);
  auto kb = PS2Controller.keyboard();
  const int visible = MAX_D88_ITEMS;

  for (;;) {
    String path = base + (sub == "" ? "" : "/" + sub);
    int targetKind = -1;
    listD88Files(path, sub != "", 0, nullptr, -1, want.c_str(), &targetKind);
    int cursor = 0;
    auto findWantedItem = [&]() {
      for (int i = 0; i < d88ItemCount; i++) {
        if (want.equals(d88Items[i].name)) { cursor = i; return true; }
      }
      return false;
    };
    if (want.length() && !findWantedItem() && targetKind >= 0) {
      listD88Files(path, sub != "", 1, want.c_str(), targetKind, nullptr, nullptr);
      cursor = 0;
      findWantedItem();
    }
    bool isBreak = false, isE0 = false, changeDir = false;

    int shownTop = -1, shownCursor = -1;
    auto drawItem = [&](int idx, int top) {
      int y = 36 + (idx - top) * 8;
      canvas->setBrushColor(fabgl::Color::BrightBlue);
      canvas->fillRectangle(8, y, 639, y + 7);
      if (idx < 0 || idx >= d88ItemCount) return;
      const D88Item &it = d88Items[idx];
      String label = it.name;
      if (it.kind != 2 && it.kind != 3) label += "/";
      canvas->setPenColor(idx == cursor ? fabgl::Color::BrightYellow
                          : (it.kind == 2 || it.kind == 3) ? fabgl::Color::BrightWhite : fabgl::Color::BrightCyan);
      canvas->drawText(16, y, label.c_str());
    };
    int listTop = 0;
    auto draw = [&]() {
      if (cursor < listTop) listTop = cursor;
      if (cursor >= listTop + visible) listTop = cursor - visible + 1;
      int top = listTop;
      if (shownTop < 0) {
        canvas->setBrushColor(fabgl::Color::BrightBlue);
        canvas->clear();
        canvas->setPenColor(fabgl::Color::BrightWhite);
        canvas->drawText(8, 8, title);
        canvas->drawText(8, 16, "UP/DOWN:SELECT EDGE:PAGE ENTER:OK BS:UP ESC:CANCEL");
        String shown = path + "/";
        if (shown.length() > 76) shown = "..." + shown.substring(shown.length() - 73);
        canvas->setPenColor(fabgl::Color::BrightCyan);
        canvas->drawText(8, 24, shown.c_str());
      }
      if (shownTop < 0 || top != shownTop) {
        for (int i = 0; i < visible; i++) drawItem(top + i, top);
      } else if (cursor != shownCursor) {
        drawItem(shownCursor, top);
        drawItem(cursor, top);
      }
      shownTop = top;
      shownCursor = cursor;
    };
    auto loadNextPage = [&](int anchorIndex) {
      if (!d88HasNext || anchorIndex < 0 || anchorIndex >= d88ItemCount) return false;
      D88Item anchor = d88Items[anchorIndex];
      listD88Files(path, sub != "", 1, anchor.name, anchor.kind, nullptr, nullptr);
      cursor = 0;
      shownTop = shownCursor = -1;
      return true;
    };
    auto loadPreviousPage = [&](int anchorIndex) {
      if (!d88HasPrevious || anchorIndex < 0 || anchorIndex >= d88ItemCount) return false;
      D88Item anchor = d88Items[anchorIndex];
      listD88Files(path, sub != "", -1, anchor.name, anchor.kind, nullptr, nullptr);
      cursor = d88ItemCount - 1;
      shownTop = shownCursor = -1;
      return true;
    };
    draw();

    while (!changeDir) {
      int jsc = 0;
      if (!kb->scancodeAvailable() && (jsc = joyMenuScancode(&isE0)) != 0) isBreak = false;
      if (jsc || kb->scancodeAvailable()) {
        int sc = jsc ? jsc : kb->getNextScancode(0);
        if (sc == 0xF0) { isBreak = true; continue; }
        if (sc == 0xE0) { isE0 = true; continue; }
        if (!isBreak) {
          if (sc == 0x75 && isE0) {
            if (cursor > 0) { cursor--; draw(); }
            else if (d88HasPrevious && loadPreviousPage(cursor)) draw();
          } else if (sc == 0x72 && isE0) {
            if (cursor < d88ItemCount - 1) { cursor++; draw(); }
            else if (d88HasNext && loadNextPage(cursor)) draw();
          }
          else if ((sc == 0x66 && sub != "") || (sc == 0x5A && d88Items[cursor].kind == 0)) {
            int p = sub.lastIndexOf('/');
            want = p >= 0 ? sub.substring(p + 1) : sub;
            sub = p >= 0 ? sub.substring(0, p) : "";
            changeDir = true;
          } else if (sc == 0x5A && d88Items[cursor].kind == 1) {
            sub = sub == "" ? String(d88Items[cursor].name) : sub + "/" + d88Items[cursor].name;
            want = "";
            changeDir = true;
          } else if (sc == 0x5A) {
            const D88Item &it = d88Items[cursor];
            return (it.kind == 3 || sub == "") ? String(it.name) : sub + "/" + it.name;
          } else if (sc == 0x76) {
            return "";
          }
        }
        isBreak = false; isE0 = false;
      }
      vTaskDelay(1);
    }
  }
}

static int selectD88Image(const char *title, const D88Image *imgs, int n, int current) {
  auto kb = PS2Controller.keyboard();
  int cursor = current < 0 || current >= n ? 0 : current;
  bool isBreak = false, isE0 = false, redraw = true;
  int shownCursor = -1;
  canvas->selectFont(&fabgl::FONT_8x8);
  auto drawLine = [&](int i) {
    char line[48];
    snprintf(line, sizeof(line), "%2d: %s", i + 1, imgs[i].name[0] ? imgs[i].name : "(NO NAME)");
    canvas->setBrushColor(fabgl::Color::BrightBlue);
    canvas->fillRectangle(8, 36 + i * 8, 639, 36 + i * 8 + 7);
    canvas->setPenColor(i == cursor ? fabgl::Color::BrightYellow : fabgl::Color::BrightWhite);
    canvas->drawText(16, 36 + i * 8, line);
  };
  for (;;) {
    if (redraw) {
      if (shownCursor < 0) {
        canvas->setBrushColor(fabgl::Color::BrightBlue);
        canvas->clear();
        canvas->setPenColor(fabgl::Color::BrightWhite);
        canvas->drawText(8, 8, title);
        canvas->drawText(8, 16, "THIS FILE HAS SEVERAL DISKS. UP/DOWN:SELECT ENTER:OK ESC:CANCEL");
        for (int i = 0; i < n; i++) drawLine(i);
      } else if (shownCursor != cursor) {
        drawLine(shownCursor);
        drawLine(cursor);
      }
      shownCursor = cursor;
      redraw = false;
    }
    int jsc = 0;
    if (!kb->scancodeAvailable() && (jsc = joyMenuScancode(&isE0)) != 0) isBreak = false;
    if (jsc || kb->scancodeAvailable()) {
      int sc = jsc ? jsc : kb->getNextScancode(0);
      if (sc == 0xF0) { isBreak = true; continue; }
      if (sc == 0xE0) { isE0 = true; continue; }
      if (!isBreak) {
        if (sc == 0x75 && isE0) { if (cursor > 0) cursor--; redraw = true; }
        else if (sc == 0x72 && isE0) { if (cursor < n - 1) cursor++; redraw = true; }
        else if (sc == 0x5A) return cursor;
        else if (sc == 0x76) return -1;
      }
      isBreak = false; isE0 = false;
    }
    vTaskDelay(1);
  }
}

static String bootDisk[NUM_DRIVES];
static int bootImage[NUM_DRIVES];
static String lastChosen;
static String dirOf(const String &f) { int s = f.lastIndexOf('/'); return s >= 0 ? f.substring(0, s) : String(""); }

static bool chooseDisk(int d, String &file, int &image, const String &otherFile, int otherImage) {
  String recent = lastChosen != "" ? lastChosen : otherFile;
  String start = file;
  if (recent != "" && (file == "" || dirOf(file) != dirOf(recent))) start = recent;
  String sel = selectD88File(d ? "X1  SELECT DISK FOR FD1" : "X1  SELECT DISK FOR FD0",
                             start == "" ? String(ITEM_NONE) : start);
  if (sel == "") return false;
  if (sel == ITEM_NONE) { file = ""; image = 0; return true; }
  D88Image imgs[D88_MAX_IMAGES];
  int n = listD88Images("/X1/" + sel, imgs, D88_MAX_IMAGES);
  int img = 0;
  if (n > 1) {
    int def = (sel == file) ? image : (sel == otherFile) ? otherImage + (d == 1 ? 1 : -1) : (d == 1 ? 1 : 0);
    if (def < 0) def = 0;
    if (def >= n) def = n - 1;
    img = selectD88Image(sel.c_str(), imgs, n, def);
    if (img < 0) return false;
  }
  file = sel;
  image = img;
  lastChosen = sel;
  return true;
}

#if EMU_SWITCH
static const int MENU_NEXT = 6, MENU_RUN = 7;
static int emuNext = -1;
#else
static const int MENU_RUN = 6;
#endif
static char menuShown[MENU_RUN + 3][100];
static bool menuValid = false;
static void bootMenuInvalidate() { menuValid = false; }

static void bootMenuDraw(int cursor, const char *msg, int capture = -1) {
  const int X0 = 40, X1 = 599, Y0 = 36, DY = 13;
  canvas->selectFont(&fabgl::FONT_8x8);
  if (!menuValid) {
    canvas->setBrushColor(fabgl::Color::BrightBlue);
    canvas->clear();
    canvas->setPenColor(fabgl::Color::BrightWhite);
    canvas->drawText(X0, 14, "SHARP X1 BOOT MENU");
    memset(menuShown, 0, sizeof(menuShown));
    menuValid = true;
  }
  for (int i = 0; i <= MENU_RUN; i++) {
    char line[96];
    switch (i) {
      case 0: case 1: {
        D88Image imgs[D88_MAX_IMAGES];
        int n = bootDisk[i] == "" ? 0 : listD88Images("/X1/" + bootDisk[i], imgs, D88_MAX_IMAGES);
        if (n > 1) snprintf(line, sizeof(line), "Fd%d     : %.50s [%d/%d]", i, bootDisk[i].c_str(), bootImage[i] + 1, n);
        else snprintf(line, sizeof(line), "Fd%d     : %.60s", i, bootDisk[i].c_str());
        break;
      }
      case 2: snprintf(line, sizeof(line), "JoyToKey: %s", joyToKeyOn ? "ON" : "OFF"); break;
      case 3: case 4: case 5:
        if (i == capture) snprintf(line, sizeof(line), "Joy B%d  : PRESS A KEY...", i - 2);
        else snprintf(line, sizeof(line), "Joy B%d  : %s", i - 2, x1KeyName(joyButtonKey[i - 3]));
        break;
#if EMU_SWITCH
      case MENU_NEXT: { char m[48]; emuNextLabel(emuNext, "X1", m, sizeof(m)); snprintf(line, sizeof(line), "Next    : %s", m); break; }
#endif
      default: snprintf(line, sizeof(line), "Run"); break;
    }
    bool sel = (i == cursor);
    char shown[100];
    snprintf(shown, sizeof(shown), "%c%s", sel ? (i == capture ? 'C' : 'S') : 'N', line);
    if (strcmp(shown, menuShown[i]) == 0) continue;
    strcpy(menuShown[i], shown);
    int y = Y0 + i * DY;
    canvas->setBrushColor(!sel ? fabgl::Color::BrightBlue : i == capture ? fabgl::Color::BrightYellow : fabgl::Color::BrightWhite);
    canvas->fillRectangle(X0 - 4, y - 3, X1, y + 9);
    canvas->setPenColor(sel ? fabgl::Color::BrightBlue : fabgl::Color::BrightWhite);
    canvas->drawText(X0, y, line);
  }
  const char *help = capture >= 0 ? "PRESS THE KEY FOR THIS JOYSTICK BUTTON (F6-F12: CANCEL)"
                                  : "UP/DOWN: SELECT   ENTER: CHANGE / RUN   (JOYTOKEY: NUMPAD 1-9)";
  const char *texts[2] = { help, msg ? msg : "" };
  for (int k = 0; k < 2; k++) {
    if (strcmp(texts[k], menuShown[MENU_RUN + 1 + k]) == 0) continue;
    snprintf(menuShown[MENU_RUN + 1 + k], sizeof(menuShown[0]), "%s", texts[k]);
    int y = k ? 200 - 20 : 200 - 34;
    canvas->setBrushColor(fabgl::Color::BrightBlue);
    canvas->fillRectangle(X0 - 4, y - 1, 639, y + 8);
    canvas->setPenColor(k ? fabgl::Color::BrightWhite : fabgl::Color::BrightCyan);
    canvas->drawText(X0, y, texts[k]);
  }
}

static void x1BootMenu() {
  auto kb = PS2Controller.keyboard();
  const int NITEMS = MENU_RUN + 1;
  int pos = 0, capture = -1;
  const char *msg = nullptr;
  bool isBreak = false, isE0 = false, redraw = true, joyChanged = false;
#if EMU_SWITCH
  emuNext = emuNextInit("X1");
#endif
  bootMenuInvalidate();
  for (;;) {
    if (redraw) { bootMenuDraw(pos, msg, capture); redraw = false; }
    int jsc = 0;
    if (capture < 0 && !kb->scancodeAvailable() && (jsc = joyMenuScancode(&isE0)) != 0) isBreak = false;
    if (jsc || kb->scancodeAvailable()) {
      int sc = jsc ? jsc : kb->getNextScancode(0);
      if (sc == 0xF0) { isBreak = true; continue; }
      if (sc == 0xE0) { isE0 = true; continue; }
      if (!isBreak && capture >= 0) {
        for (int i = 0; i < keyMapCount; i++)
          if (keyMapTable[i].ps2 == sc && keyMapTable[i].ext == isE0) {
            joyButtonKey[capture - 3] = keyMapTable[i].key;
            joyChanged = true;
            break;
          }
        capture = -1;
        redraw = true;
      } else if (!isBreak) {
        if (sc == 0x75 && isE0)      { pos = (pos + NITEMS - 1) % NITEMS; redraw = true; }
        else if (sc == 0x72 && isE0) { pos = (pos + 1) % NITEMS; redraw = true; }
        else if (sc == 0x5A && pos >= 3 && pos <= 5) { capture = pos; redraw = true; }
        else if (sc == 0x5A && pos == 2) { joyToKeyOn = !joyToKeyOn; joyChanged = true; redraw = true; }
#if EMU_SWITCH
        else if (sc == 0x5A && pos == MENU_NEXT) { emuNext = emuNextCycle(emuNext, "X1"); redraw = true; }
#endif
        else if (sc == 0x5A) {
          msg = nullptr;
          if (pos == 0 || pos == 1) {
            bootMenuInvalidate();
            if (chooseDisk(pos, bootDisk[pos], bootImage[pos], bootDisk[pos ^ 1], bootImage[pos ^ 1]) && pos == 0 && bootDisk[0] != "" && bootDisk[1] == "") {
              D88Image imgs[D88_MAX_IMAGES];
              if (bootImage[0] + 1 < listD88Images("/X1/" + bootDisk[0], imgs, D88_MAX_IMAGES)) {
                bootDisk[1] = bootDisk[0];
                bootImage[1] = bootImage[0] + 1;
              }
            }
          } else {
            bootMenuDraw(pos, "LOADING...");
            for (int d = 0; d < NUM_DRIVES && !msg; d++)
              if (bootDisk[d] != "" && !loadD88ToDrive(d, "/X1/" + bootDisk[d], bootImage[d])) msg = d ? "FD1 LOAD ERROR" : "FD0 LOAD ERROR";
            if (!msg) break;
          }
          redraw = true;
        }
      }
      isBreak = false; isE0 = false;
    }
    vTaskDelay(1);
  }
  if (joyChanged) saveJoyKeys();
  canvas->setBrushColor(fabgl::Color::Black);
  canvas->clear();
}
static void showStatus(const char *msg) {
  canvas->selectFont(&fabgl::FONT_8x8);
  canvas->setBrushColor(fabgl::Color::Black);
  canvas->fillRectangle(0, 190, 639, 199);
  canvas->setPenColor(fabgl::Color::BrightWhite);
  canvas->drawText(4, 191, msg);
  canvas->waitCompletion();
}

static void driveDisk(int d, String &file, int &image) {
  file = drive_path[d].startsWith("/X1/") ? drive_path[d].substring(4) : String("");
  image = 0;
  if (file != "") {
    D88Image imgs[D88_MAX_IMAGES];
    int n = listD88Images(drive_path[d], imgs, D88_MAX_IMAGES);
    for (int i = 0; i < n; i++) if (imgs[i].ofs == driveOfs[d]) image = i;
  }
}

static void swapDisk(int d) {
  String file, other;
  int image, otherImage;
  driveDisk(d, file, image);
  driveDisk(d ^ 1, other, otherImage);
  bool err = false;
  if (chooseDisk(d, file, image, other, otherImage)) {
    if (file == "") {
      if (driveFiles[d].file) driveFiles[d].file.close();
      driveFiles[d].writable = false;
      driveFiles[d].imageOffset = 0;
      driveFiles[d].imageSize = 0;
      x1FdcEject(x1_drives[d]);
      drive_path[d] = "";
      driveOfs[d] = 0;
    }
    else if (!loadD88ToDrive(d, "/X1/" + file, image)) err = true;
  }
  canvas->setBrushColor(fabgl::Color::Black);
  canvas->clear();
  showStatus(err ? "D88 LOAD ERROR" : PAUSE_MSG);
}
void cpuTask(void *pvParameters) {
  ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
  const int64_t frameTimeUs = 16667;
  int64_t nextFrameTime = esp_timer_get_time();
  int msAccum = 0;
  int cpuDebt = 0;
  bool noWait = false, prevNoWait = false;

  while (1) {
    if (isPaused) {
      vTaskDelay(pdMS_TO_TICKS(10));
      nextFrameTime = esp_timer_get_time();
      continue;
    }
    nextFrameTime += frameTimeUs;
    if (resetRequest) {
      resetRequest = false;
      x1Reset();
      z80core_reset(&cpu);
#if X1_OPM_BOARD
      opmResetRequest = true;
#endif
    }

    updateJoystick(prevNoWait);
    joyToKeys();
    prevNoWait = noWait;
    for (int i = 0; i < X1_LINES_PER_FRAME; i++) {
      int run = CPU_CYCLES_PER_LINE - cpuDebt - x1DmaTakeCycles();
      if (run > 0) cpuDebt = -x1Z80Run(&cpu, run); else cpuDebt = -run;
      x1ScanlineTick(i);
#if X1_OPM_BOARD
      opmEmuClock += CPU_CYCLES_PER_LINE;
#endif
      if (i == X1_DISPLAY_LINES) {
        frameReady = true;
      }
      if (x1IrqPending() && cpu.iff1) {
        x1IrqAck();
        z80core_int(&cpu, x1IrqVector());
      }
    }
    x1FrameTick();

    msAccum += 17;
    while (msAccum > 0) { x1FdcTick1ms(); msAccum -= 1; }

    int64_t now = esp_timer_get_time();
    int64_t waitTime = nextFrameTime - now;
    noWait = waitTime <= 0;
    if (waitTime > 0) {
      if (waitTime >= 1000) vTaskDelay(pdMS_TO_TICKS(waitTime / 1000));
      while (esp_timer_get_time() < nextFrameTime) asm volatile("nop");
    } else {
      nextFrameTime = now;
    }
  }
}

void setup() {
  Serial.begin(115200);
  delay(100);
  setCpuFrequencyMhz(240);

  disableCore0WDT();
  disableCore1WDT();
  rtc_wdt_protect_off();
  rtc_wdt_disable();
  esp_task_wdt_delete(NULL);
  delay(100);

  PS2Controller.begin(PS2Preset::KeyboardPort0_MousePort1, fabgl::KbdMode::NoVirtualKeys);
  PS2Controller.keyboard()->begin(GPIO_NUM_33, GPIO_NUM_32, false, false);
  PS2Controller.keyboard()->setLEDs(false, false, false);
  Serial1.begin(115200, SERIAL_8N1, 39, -1);

  DisplayController.begin();
  DisplayController.setResolution("\"640x200@60Hz\" 25.175 640 656 752 800 200 225 226 262 -HSync -VSync DoubleScan",
                                  -1, -1, false);

  SPI.begin(SD_SCLK, SD_MISO, SD_MOSI, SD_CS);
  bool romOK = false;
  bool sdOK = SD.begin(SD_CS, SPI, 4000000, "/sd", NUM_DRIVES);

#if X1_OPM_BOARD
  opmQueue = (volatile uint32_t *)heap_caps_malloc(sizeof(uint32_t) * OPM_QUEUE,
                                                    MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  opmAvailable = opmQueue != nullptr;
  if (!opmAvailable) Serial.println("[OPM] event queue allocation failed; continuing with PSG only");
#endif

  const uint32_t iramCaps = MALLOC_CAP_EXEC | MALLOC_CAP_32BIT | MALLOC_CAP_INTERNAL;
  x1_ipl_rom = (uint32_t*)heap_caps_malloc(0x1000, iramCaps);
  x1_cgrom = (uint32_t*)heap_caps_malloc(0x800, iramCaps);
  x1_fdc_track_buf = (uint32_t*)heap_caps_malloc(6400, iramCaps);

  x1_tvram = (uint8_t*)heap_caps_malloc(0x800, MALLOC_CAP_8BIT | MALLOC_CAP_INTERNAL);
  x1_avram = (uint8_t*)heap_caps_malloc(0x800, MALLOC_CAP_8BIT | MALLOC_CAP_INTERNAL);

  bool gvramOK = true;
  for (int i = 0; i < GVRAM_PLANES; i++) {
    x1_gvram[i] = (uint8_t*)heap_caps_malloc(GVRAM_PLANE_SZ, MALLOC_CAP_8BIT | MALLOC_CAP_INTERNAL);
    if (!x1_gvram[i]) gvramOK = false;
  }

  bool ramOK = true;
  for (int i = 0; i < X1_RAM_BLOCKS; i++) {
    if (i < X1_RAM_IRAM_SHADOW_BLOCKS) {
      continue;
    }
    x1_ram_block[i] = (uint8_t*)heap_caps_malloc(X1_RAM_BLOCK_SZ, MALLOC_CAP_8BIT | MALLOC_CAP_INTERNAL);
    if (!x1_ram_block[i]) ramOK = false;
  }

  bool pcgOK = true;
  for (int i = 0; i < 3; i++) {
    x1_pcg[i] = (uint32_t*)heap_caps_malloc(0x800, iramCaps);
    if (!x1_pcg[i]) pcgOK = false;
  }

  if (!ramOK || !x1_ipl_rom || !x1_cgrom || !x1_fdc_track_buf || !x1_tvram || !x1_avram || !pcgOK || !gvramOK) {
    if (!x1_ipl_rom) Serial.println("Allocation failed: IPL ROM");
    if (!x1_cgrom) Serial.println("Allocation failed: CG ROM");
    if (!x1_fdc_track_buf) Serial.println("Allocation failed: FDC track buffer");
    if (!x1_tvram) Serial.println("Allocation failed: TVRAM");
    if (!x1_avram) Serial.println("Allocation failed: AVRAM");
    for (int i = 0; i < GVRAM_PLANES; i++)
      if (!x1_gvram[i]) Serial.printf("Allocation failed: GVRAM[%d]\n", i);
    for (int i = X1_RAM_IRAM_SHADOW_BLOCKS; i < X1_RAM_BLOCKS; i++) {
      if (!x1_ram_block[i]) {
        Serial.printf("Allocation failed: RAM block[%d]\n", i);
      }
    }
    for (int i = 0; i < 3; i++)
      if (!x1_pcg[i]) Serial.printf("Allocation failed: PCG[%d]\n", i);
    while (1) delay(1000);
  }

  const uint32_t cpuTaskStack = 2048;
  BaseType_t taskResult = xTaskCreatePinnedToCore(cpuTask, "cpuTask", cpuTaskStack,
                                                  NULL, 24, &cpuTaskHandle, 0);
  if (taskResult != pdPASS) {
    Serial.println("CPU task creation failed");
    while (1) delay(1000);
  }

  bool lowRamFast = true;
  for (int i = 0; i < X1_RAM_IRAM_SHADOW_BLOCKS; i++) {
    x1_ram_block[i] = (uint8_t*)heap_caps_malloc(X1_RAM_BLOCK_SZ, MALLOC_CAP_8BIT | MALLOC_CAP_INTERNAL);
    if (!x1_ram_block[i]) lowRamFast = false;
  }
  if (!lowRamFast) {
    for (int i = 0; i < X1_RAM_IRAM_SHADOW_BLOCKS; i++) { heap_caps_free(x1_ram_block[i]); x1_ram_block[i] = nullptr; }
    x1_ram_iram_shadow = (uint32_t*)heap_caps_malloc(X1_RAM_IRAM_SHADOW_SZ, iramCaps);
    if (!x1_ram_iram_shadow) {
      Serial.println("Allocation failed: RAM 0000h-0FFFh");
      while (1) delay(1000);
    }
    for (int i = 0; i < X1_RAM_IRAM_SHADOW_SZ / sizeof(uint32_t); i++) x1_ram_iram_shadow[i] = 0;
  }
  x1_kvram = nullptr;
  for (int i = 0; i < X1_RAM_BLOCKS; i++) if (x1_ram_block[i]) memset(x1_ram_block[i], 0, X1_RAM_BLOCK_SZ);

  for (int i = 0; i < NUM_DRIVES; i++) {
    memset(&x1_drives[i], 0, sizeof(x1_drives[i]));
  }
  x1FdcInit(x1_drives, NUM_DRIVES, x1_fdc_track_buf);

  canvas = new fabgl::Canvas(&DisplayController);
  canvas->setBrushColor(fabgl::Color::Black);
  canvas->clear();

  soundGenerator.attach(&psgGen);
  psgGen.enable(true);
  soundGenerator.setVolume(100);
#if X1_OPM_BOARD
  psgGen.initializeOPM();
#endif

  if (sdOK) {
#if EMU_SWITCH
    emuSwitchCheck("X1");
#endif
    romOK = loadFileToPackedBuf("/X1/IPL.ROM", x1_ipl_rom, 0x1000, 0xFF) || loadFileToPackedBuf("/X1/BIOS/IPL.ROM", x1_ipl_rom, 0x1000, 0xFF)
         || loadFileToPackedBuf("/X1/IPLROM.X1", x1_ipl_rom, 0x1000, 0xFF) || loadFileToPackedBuf("/X1/BIOS/IPLROM.X1", x1_ipl_rom, 0x1000, 0xFF);
    bool fontOK = loadFileToPackedBuf("/X1/FONT.ROM", x1_cgrom, 0x800, 0x00) || loadFileToPackedBuf("/X1/BIOS/FONT.ROM", x1_cgrom, 0x800, 0x00)
               || loadFileToPackedBuf("/X1/FNT0808.X1", x1_cgrom, 0x800, 0x00) || loadFileToPackedBuf("/X1/BIOS/FNT0808.X1", x1_cgrom, 0x800, 0x00);
    if (!romOK) Serial.println("IPL.ROM not found!");
    if (!fontOK) Serial.println("FONT.ROM not found!");
    romOK = romOK && fontOK;

    if (romOK) {
      loadJoyKeys();
      x1BootMenu();
    }
  } else {
    Serial.println("SD init failed; ROM and disk menu unavailable");
  }

  if (!romOK) {
    canvas->selectFont(&fabgl::FONT_8x8);
    canvas->setPenColor(fabgl::Color::BrightRed);
    canvas->drawText(8, 8, "IPL.ROM / FONT.ROM NOT FOUND");
    canvas->drawText(8, 24, "PUT ROMS IN /X1/ ON SD CARD");
    while (1) delay(1000);
  }

  // Disk browsing needs a contiguous heap block; allocate Kanji VRAM after the boot menu.
  const char *kvramWhere = "IRAM";
  x1_kvram = (uint32_t*)heap_caps_malloc(0x800, iramCaps);
  if (!x1_kvram) {
    x1_kvram = (uint32_t*)heap_caps_malloc(0x800, MALLOC_CAP_8BIT | MALLOC_CAP_INTERNAL);
    kvramWhere = x1_kvram ? "internal RAM fallback" : "none";
  }
  Serial.printf("RAM 0000h-0FFFh: %s | kanji VRAM: %s | internal RAM free: %u (largest %u)\n",
                lowRamFast ? "internal RAM" : "IRAM (32-bit)", kvramWhere,
                (unsigned)heap_caps_get_free_size(MALLOC_CAP_8BIT | MALLOC_CAP_INTERNAL),
                (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT | MALLOC_CAP_INTERNAL));

  soundGenerator.play(true);

  DisplayController.processPrimitives();
  x1_scanline_rows = DisplayController.rowTable();
  if (!x1_scanline_rows) {
    Serial.println("Video scanline table is unavailable");
    while (1) delay(1000);
  }
  for (int y = 0; y < X1_SCREEN_H; y++) {
    if (!x1_scanline_rows[y] || ((uintptr_t)x1_scanline_rows[y] & 3)) {
      Serial.printf("Invalid video scanline %d\n", y);
      while (1) delay(1000);
    }
  }
  x1VideoBuildTables();

  X1Memory mem;
  for (int i = 0; i < X1_RAM_BLOCKS; i++) mem.ram_block[i] = x1_ram_block[i];
  mem.ram_iram_shadow = x1_ram_iram_shadow;
  mem.ipl_rom = x1_ipl_rom;
  mem.ipl_size = 0x1000;
  mem.cgrom = x1_cgrom;
  mem.tvram = x1_tvram;
  mem.avram = x1_avram;
  mem.kvram = x1_kvram;
  mem.pcg[0] = x1_pcg[0]; mem.pcg[1] = x1_pcg[1]; mem.pcg[2] = x1_pcg[2];
  for (int i = 0; i < GVRAM_PLANES; i++) mem.gvram[i] = x1_gvram[i];
  mem.framebuf = nullptr;
  x1Init(mem);

  z80core_init(&cpu);

  xTaskNotifyGive(cpuTaskHandle);
  Serial.println("X1 Booting...");
}

static void updateMouse() {
  auto m = PS2Controller.mouse();
  if (!m) return;
  while (m->deltaAvailable()) {
    MouseDelta d;
    if (!m->getNextDelta(&d, 0)) break;
    x1_mouse_dx += d.deltaX;
    x1_mouse_dy -= d.deltaY;
    x1_mouse_buttons = (d.buttons.left ? 1 : 0) | (d.buttons.right ? 2 : 0);
  }
}

void loop() {
  psgGen.fillBuffer();
#if X1_OPM_BOARD
  static bool opmOverflowReported = false;
  if (opmQueueOverflow && !opmOverflowReported) {
    Serial.println("[OPM] event queue full; register write dropped");
    opmOverflowReported = true;
  }
#endif
  if (isPaused) {
    updateKeyboard();
    vTaskDelay(pdMS_TO_TICKS(10));
    return;
  }

  if (frameReady) {
    frameReady = false;
    updateKeyboard();
    updateMouse();

  } else {
    vTaskDelay(1);
  }
}
