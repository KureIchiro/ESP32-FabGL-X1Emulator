// ============================================================================
//  X1 machine core: メモリマップ / I/Oディスパッチ / CRTC / パレット / PCG
//  カセットテープには対応しない（ユーザー指示によりスコープ外）。
//  無印X1用。メモリを使う turbo 専用のバンクRAM、追加GVRAMページは実装しない。
//  2026-12-04 漢字 VRAM(3800h〜3FFFh、2KB)を X1 版と同じに受ける(テキスト画面の漢字。字はフラッシュの漢字 ROM)。
//  内部 RAM が取れなかったときは前のとおり無し
//  2026-12-03 漢字ROM(0E80h〜0E82h)を X1turbo 版と同じに受ける。中身はフラッシュ(x1_kanji_rom.h。東雲フォント
//  16 ドットから作った非漢字と JIS 第一水準。ポートの番地で届くのはそこまで。メモリは使わない)
//  2026-12-03 起動時の PPI C ポート bit5 を「L」とみなす(CSP と同じ。互換 IPL が FD から起動しなかった)
//  2026-12-01 turbo 用のソフトが turbo かどうかを調べる I/O のうち、メモリを使わないものは X1 版と同じに受ける:
//  1FD0h(高速 PCG だけ)、1FE0h(ブラッククリップ・テキストキー)、Z80 DMA 1F80h、SIO 1F90h、CTC 1FA0h
// ============================================================================
// 【最適化】Arduinoのesp32コアは既定で -Os。メモリ/IOバス はフレームごとに
// 数万回まわるため、この翻訳単位だけ O3 に引き上げる。
// (X1.ino:20 の #pragma は .ino の翻訳単位にしか効かない)
#pragma GCC optimize("O3")

#include "x1.h"
#include "ym2151.h"
#include <string.h>

X1Memory M;

#if X1_OPM_BOARD
static Ym2151Timer opmTimer;
static uint8_t opmAddr;
#endif

static bool rom_selected;

uint8_t *x1_rd_map[X1_RAM_BLOCKS];
uint8_t *x1_wr_map[X1_RAM_BLOCKS];

static inline uint8_t *ramBlock(int i) {
    return M.ram_block[i];
}

static inline uint8_t packedByte(const uint32_t *data, uint32_t offset) {
    return (uint8_t)(data[offset >> 2] >> ((offset & 3) * 8));
}

static void updateMap() {
    for (int i = 0; i < 16; i++) {
        x1_wr_map[i] = ramBlock(i);
        x1_rd_map[i] = rom_selected ? nullptr : ramBlock(i);
    }
}
static void setRomSelected(bool sel) {
    rom_selected = sel;
    updateMap();
}

bool x1RomSelected() { return rom_selected; }

static void initMemMap() {
    for (int i = 0; i < X1_RAM_BLOCKS; i++) x1_rd_map[i] = x1_wr_map[i] = ramBlock(i);
    updateMap();
}

uint8_t crtc_regs[18];
static uint8_t crtc_index;

static inline int crtc_h_total()   { return crtc_regs[0] + 1; }
static inline int crtc_h_display() { return crtc_regs[1]; }
static inline int crtc_v_display() { return crtc_regs[6]; }
static inline uint16_t crtc_start_addr() {
    return ((crtc_regs[12] << 8) | crtc_regs[13]) & 0x07FF;
}

uint8_t pal_b, pal_r, pal_g;
uint8_t palette_native[8];
uint8_t fixed_palette_native[8];

uint8_t x1_mode2;

static inline uint8_t grb_to_native(uint8_t r, uint8_t g, uint8_t b) {
    return x1MakeBitmapPaletteIndex(r, g, b);
}
static void update_palette() {
    for (int i = 0; i < 8; i++) {
        uint8_t r = (pal_r >> i) & 1;
        uint8_t g = (pal_g >> i) & 1;
        uint8_t b = (pal_b >> i) & 1;
        if ((i == 0 && (x1_mode2 & 0x10)) || (i == 1 && (x1_mode2 & 0x20))) r = g = b = 0;
        palette_native[i] = grb_to_native(r, g, b);
    }
    x1VideoPaletteChanged();
}
static void init_fixed_palette() {
    for (int i = 0; i < 8; i++) {
        fixed_palette_native[i] = (uint8_t)i;
    }
    x1VideoPaletteChanged();
}

uint8_t priority_reg;
static uint8_t x1_mode1;

static bool gvram_ext_mode;
static bool prev_portc_bit5;
bool hres_mode;
static uint8_t *gvAccess[GVRAM_PLANES];
static void setGvAccess() {
    for (int i = 0; i < GVRAM_PLANES; i++) gvAccess[i] = M.gvram[i];
}

void x1SetPortCBits(uint8_t bit5, uint8_t bit6) {
    if (prev_portc_bit5 && !bit5) {
        gvram_ext_mode = true;
    }
    prev_portc_bit5 = bit5;
    hres_mode = (bit6 == 0);
}

#include "x1_kanji_rom.h"
static uint16_t kaddr;
static uint32_t kanjiOfs;
static int kofs, kflag;

static uint16_t jis2sjis(uint16_t jis) {
    if (!jis) return 0;
    int c1 = jis >> 8, c2 = jis & 0xFF;
    if (c1 & 1) { c2 += 0x1F; if (c2 >= 0x7F) c2++; }
    else c2 += 0x7E;
    c1 = (c1 - 0x21) / 2 + 0x81;
    if (c1 >= 0xA0) c1 += 0x40;
    return (uint16_t)((c1 << 8) | c2);
}
static uint32_t jis2knj(uint16_t jis) {
    uint32_t sjis = jis2sjis(jis), o;
    if (sjis >= 0x8140 && sjis < 0x84C0) o = (sjis - 0x8140) * 32;
    else if (sjis >= 0x8890 && sjis < 0xA000) o = 0x07000 + (sjis - 0x8890) * 32;
    else return X1_KANJI_ROM_SIZE;
    return o + 32 <= X1_KANJI_ROM_SIZE ? o : X1_KANJI_ROM_SIZE;
}
static uint16_t jis2adr_x1(uint16_t jis) {
    int jh = jis >> 8, jl = jis & 0xFF;
    int adr = jh > 0x28 ? 0x4000 + (jh - 0x30) * 0x600 : 0x0100 + (jh - 0x21) * 0x600;
    if (jl >= 0x20) adr += (jl - 0x20) * 0x10;
    return (uint16_t)adr;
}
static uint32_t adr2knj_x1(int adr) {
    int jh = adr < 0x4000 ? 0x21 + (adr - 0x100) / 0x600 : 0x30 + (adr - 0x4000) / 0x600;
    if (jh > 0x28) adr -= 0x4000 + (jh - 0x30) * 0x600;
    else adr -= 0x100 + (jh - 0x21) * 0x600;
    int jl = 0x20;
    if (adr) jl += adr / 0x10;
    return jis2knj((uint16_t)((jh << 8) | jl));
}
static uint32_t adr2KnjX1t(uint16_t adr) {
    int rh = (adr >> 8) & 0x1F, rl = adr & 0xFF;
    if (rl == 0 && rh == 0) return X1_KANJI_ROM_SIZE;
    int j2 = rl & 0x1F, j1 = (rl / 0x20) & 7;
    if (rh < 4 || rh > 0x1C) {
        j1 |= rh < 4 ? 0x20 : 0x70;
        switch (rh & 3) {
            case 0: j2 |= 0x20; break;
            case 1: j2 |= 0x60; break;
            case 2: j2 |= 0x40; break;
            default: j1 = j2 = 0; break;
        }
    } else {
        j1 |= (((rh >> 1) + 7) / 3) * 0x10;
        j1 |= (rh & 1) * 8;
        j2 |= ((((rh >> 1) + 1) % 3) + 1) * 0x20;
    }
    return jis2knj((uint16_t)((j1 << 8) | j2));
}
uint8_t x1KanjiVramByte(uint8_t knj, uint8_t code, int line) {
    const uint32_t o = adr2KnjX1t((uint16_t)((knj << 8) | code));
    return o < X1_KANJI_ROM_SIZE ? x1_kanji_rom[o + ((knj & 0x40) ? 16 : 0) + (line & 15)] : 0;
}
static uint8_t kanjiRead(uint16_t port) {
    if (port == 0x0E80 || port == 0x0E81) {
        if (!(kaddr & 0xFF00)) return port == 0x0E80 ? (uint8_t)(jis2adr_x1((uint16_t)(kaddr << 8)) >> 8) : 0;
        const uint8_t v = kanjiOfs < X1_KANJI_ROM_SIZE ? x1_kanji_rom[kanjiOfs + kofs + (port == 0x0E81 ? 16 : 0)] : 0;
        kflag |= port == 0x0E80 ? 1 : 2;
        if (kflag == 3) { kofs = (kofs + 1) & 15; kflag = 0; }
        return v;
    }
    return 0xFF;
}
static void kanjiWrite(uint16_t port, uint8_t val) {
    switch (port) {
        case 0x0E80: kaddr = (kaddr & 0xFF00) | val; break;
        case 0x0E81: kaddr = (kaddr & 0x00FF) | (val << 8); break;
        case 0x0E82: kanjiOfs = adr2knj_x1(kaddr & 0xFFF0); break;
        default: break;
    }
}

void x1Init(const X1Memory &mem) {
    M = mem;
    x1Reset();
}

void x1IrqReset();
void x1Reset() {
    x1IrqReset();
    rom_selected = true;
    x1_mode1 = 0;
    x1_mode2 = 0;
    initMemMap();
    setGvAccess();
    memset(crtc_regs, 0, sizeof(crtc_regs));
    crtc_index = 0;
    crtc_regs[1] = 40;
    crtc_regs[6] = 25;
    crtc_regs[9] = 7;

    pal_b = pal_r = pal_g = 0;
    update_palette();
    init_fixed_palette();

    priority_reg = 0;
    x1VideoUpdatePriority();
    gvram_ext_mode = false;
    if (M.kvram) for (int i = 0; i < 0x800 / 4; i++) M.kvram[i] = 0;
    kaddr = 0; kanjiOfs = 0; kofs = 0; kflag = 0;
    prev_portc_bit5 = false;
    hres_mode = false;

    memset(M.tvram, 0, 0x800);
    memset(M.avram, 0, 0x800);
    for (int plane = 0; plane < 3; plane++)
        for (int i = 0; i < 0x800 / 4; i++) M.pcg[plane][i] = 0;
    for (int i = 0; i < GVRAM_PLANES; i++) memset(M.gvram[i], 0, GVRAM_PLANE_SZ);
    x1VideoInvalidate();
#if X1_OPM_BOARD
    ym2151TimerReset(opmTimer);
    opmAddr = 0;
#endif
    x1SioReset();
    x1DmaReset();
}

extern "C" uint8_t IRAM_ATTR x1ReadByte(uint16_t addr) {
    if (rom_selected && addr < 0x8000)
        return packedByte(M.ipl_rom, addr & (M.ipl_size - 1));
    const uint32_t block = addr >> X1_RAM_BLOCK_SHIFT;
    const uint32_t offset = addr & (X1_RAM_BLOCK_SZ - 1);
    if (block < X1_RAM_IRAM_SHADOW_BLOCKS && M.ram_iram_shadow)
        return x1PackedReadByte(M.ram_iram_shadow, addr);
    return x1_rd_map[block][offset];
}

extern "C" void IRAM_ATTR x1WriteByte(uint16_t addr, uint8_t val) {
    const uint32_t block = addr >> X1_RAM_BLOCK_SHIFT;
    const uint32_t offset = addr & (X1_RAM_BLOCK_SZ - 1);
    if (block < X1_RAM_IRAM_SHADOW_BLOCKS && M.ram_iram_shadow) {
        x1PackedWriteByte(M.ram_iram_shadow, addr, val);
        return;
    }
    x1_wr_map[block][offset] = val;
}

uint8_t IRAM_ATTR x1CgromRead(uint16_t offset) {
    return packedByte(M.cgrom, offset & 0x07FF);
}

static inline int pcgVpos() {
    int vpos = x1_current_scanline + 1;
    return vpos >= X1_LINES_PER_FRAME ? 0 : vpos;
}
static uint16_t pcgBeamAddr(int ysize) {
    int hbeam = x1LineCycle() * (crtc_regs[0] + 1) / X1_CYCLES_PER_LINE;
    int vbeam = pcgVpos() / ysize;
    return (uint16_t)((hbeam + vbeam * crtc_regs[1] + crtc_start_addr()) & 0x7FF);
}
static uint16_t fastAddr(bool pcg) {
    static const uint16_t cand[4] = { 0x7FF, 0x3FF, 0x5FF, 0x1FF };
    for (int i = 0; i < 4; i++)
        if (((M.avram[cand[i]] & 0x20) != 0) == pcg) return cand[i];
    return 0x3FF;
}
static inline uint8_t kvramRead(uint16_t v) { return M.kvram ? x1PackedReadByte(M.kvram, v & 0x7FF) : 0; }
static inline int fastPcgOfs(uint16_t off) {
    uint16_t v = fastAddr(true);
    int code = M.tvram[v];
    if (kvramRead(v) & 0x90) code = (code & 0xFE) + (off & 1);
    return (code * 8 + ((off >> 1) & 7)) & 0x7FF;
}
static uint8_t pcgRead(uint16_t off) {
    int plane = (off >> 8) & 0x03;
    if (x1_mode1 & 0x20) {
        if (plane) return x1PackedReadByte(M.pcg[plane - 1], fastPcgOfs(off));
        uint16_t v = fastAddr(false);
        const uint8_t knj = kvramRead(v);
        if (knj & 0x80) return x1KanjiVramByte(knj, M.tvram[v], off & 15);
        return x1CgromRead((M.tvram[v] << 3) | ((off >> 1) & 7));
    }
    int ysize = crtc_regs[9] + 1 > 8 ? 8 : crtc_regs[9] + 1;
    int ofs = (M.tvram[pcgBeamAddr(ysize)] * 8 + (pcgVpos() & (ysize - 1))) & 0x7FF;
    return plane == 0 ? x1CgromRead(ofs) : x1PackedReadByte(M.pcg[plane - 1], ofs);
}
static void pcgWrite(uint16_t off, uint8_t val) {
    int plane = (off >> 8) & 0x03;
    if (plane == 0) return;
    if (x1_mode1 & 0x20) {
        x1PackedWriteByte(M.pcg[plane - 1], fastPcgOfs(off), val);
        x1_pcg_gen++;
        return;
    }
    int h = crtc_regs[9] + 1;
    int ysize = h > 8 ? h - 8 : h;
    if (ysize < 1) ysize = 1;
    int ofs = (M.tvram[pcgBeamAddr(ysize)] * 8 + (pcgVpos() & (ysize - 1))) & 0x7FF;
    x1PackedWriteByte(M.pcg[plane - 1], ofs, val);
    x1_pcg_gen++;
}

static uint8_t IRAM_ATTR gvramRead(uint16_t addr) {
    switch (addr & 0xC000) {
        case 0x4000: return gvAccess[0][addr & 0x3FFF];
        case 0x8000: return gvAccess[1][addr & 0x3FFF];
        case 0xC000: return gvAccess[2][addr & 0x3FFF];
        default:     return 0xFF;
    }
}

static void IRAM_ATTR gvramWrite(uint16_t addr, uint8_t val) {
    uint16_t ofs = addr & 0x3FFF;
    uint8_t *b = gvAccess[0], *r = gvAccess[1], *g = gvAccess[2];
    x1MarkGv(ofs);
    if (!gvram_ext_mode) {
        switch (addr & 0xC000) {
            case 0x4000: b[ofs] = val; break;
            case 0x8000: r[ofs] = val; break;
            case 0xC000: g[ofs] = val; break;
            default: break;
        }
    } else {
        switch (addr & 0xC000) {
            case 0x0000:
                b[ofs] = val;
                r[ofs] = val;
                g[ofs] = val;
                break;
            case 0x4000:
                r[ofs] = val;
                g[ofs] = val;
                break;
            case 0x8000:
                b[ofs] = val;
                g[ofs] = val;
                break;
            case 0xC000:
                b[ofs] = val;
                r[ofs] = val;
                break;
        }
    }
}

static uint8_t __attribute__((noinline)) x1ReadIOOther(uint16_t port) {
    switch (port & 0xFF00) {
        case 0x0700:
#if X1_OPM_BOARD
            if (port <= 0x0701) return opmTimer.status;
#endif
            if (port >= 0x0702 && port <= 0x0707) return x1CtcRead(port);
            return 0xFF;
        case 0x0E00:
            return kanjiRead(port);
        case 0x0F00:
            if (port >= 0x0FF8 && port <= 0x0FFF) return x1FdcReadIO(port);
            return 0xFF;
        case 0x1400: case 0x1500: case 0x1600: case 0x1700:
            return pcgRead(port & 0x3FF);
        case 0x1800:
            return 0xFF;
        case 0x1900:
            return x1SubIoRead();
        case 0x1B00:
            return x1PsgRead();
        case 0x1A00:
            return x1PpiRead(port);
        case 0x1E00:
            setRomSelected(false);
            return 0xFF;
        case 0x1F00:
            if (port >= 0x1F80 && port <= 0x1F8F) return x1DmaRead();
            if ((port >= 0x1F90 && port <= 0x1F93) || (port >= 0x1F98 && port <= 0x1F9B)) return x1SioRead(port);
            if (port >= 0x1FA0 && port <= 0x1FAB) return x1CtcRead(port);
            if (port == 0x1FF0) return 0x01;
            return 0xFF;
        case 0x3800: case 0x3900: case 0x3A00: case 0x3B00:
        case 0x3C00: case 0x3D00: case 0x3E00: case 0x3F00:
            return M.kvram ? x1PackedReadByte(M.kvram, port & 0x7FF) : 0xFF;
        default:
            return 0xFF;
    }
}

extern "C" uint8_t IRAM_ATTR x1ReadIO(uint16_t port) {
    gvram_ext_mode = false;
    if ((port & 0xF000) == 0x2000) return M.avram[port & 0x7FF];
    if ((port & 0xF800) == 0x3000) return M.tvram[port & 0x7FF];
    return port >= 0x4000 ? gvramRead(port) : x1ReadIOOther(port);
}

extern "C" int IRAM_ATTR x1IoPeek(uint16_t port, uint8_t *v) {
    switch (port & 0xFF00) {
#if X1_OPM_BOARD
        case 0x0700: if (port <= 0x0701) { *v = opmTimer.status; return 1; } return 0;
#endif
        case 0x1A00: if ((port & 3) != 3) { *v = x1PpiRead(port); return 1; } return 0;
    }
    return 0;
}

static void __attribute__((noinline)) x1WriteIOOther(uint16_t port, uint8_t val) {
    switch (port & 0xFF00) {
        case 0x0700:
#if X1_OPM_BOARD
            if (port == 0x0700) opmAddr = val;
            else if (port == 0x0701) {
                ym2151TimerWrite(opmTimer, opmAddr, val);
                if (opmAddr == 0x01 || opmAddr >= 0x08) x1OpmWrite(opmAddr, val);
            }
#endif
            if (port >= 0x0702 && port <= 0x0707) x1CtcWrite(port, val);
            return;
        case 0x0E00:
            kanjiWrite(port, val); return;
        case 0x0F00:
            if (port >= 0x0FF8 && port <= 0x0FFF) x1FdcWriteIO(port, val);
            return;
        case 0x1000:
            if (pal_b != val) { pal_b = val; update_palette(); } return;
        case 0x1100:
            if (pal_r != val) { pal_r = val; update_palette(); } return;
        case 0x1200:
            if (pal_g != val) { pal_g = val; update_palette(); } return;
        case 0x1300:
            if (priority_reg != val) { priority_reg = val; x1VideoUpdatePriority(); }
            return;
        case 0x1400: case 0x1500: case 0x1600: case 0x1700:
            pcgWrite(port & 0x3FF, val); return;
        case 0x1800:
            if ((port & 0x00FF) == 0x00) {
                crtc_index = val & 0x1F;
            } else {
                if (crtc_index < 18) crtc_regs[crtc_index] = val;
            }
            return;
        case 0x1900:
            x1SubIoWrite(val); return;
        case 0x1B00:
            x1PsgWrite(val); return;
        case 0x1C00:
            x1PsgSelectAddr(val); return;
        case 0x1A00:
            x1PpiWrite(port, val); return;
        case 0x1D00:
            setRomSelected(true); return;
        case 0x1E00:
            setRomSelected(false); return;
        case 0x1F00:
            if (port >= 0x1F80 && port <= 0x1F8F) { x1DmaWrite(val); return; }
            if ((port >= 0x1F90 && port <= 0x1F93) || (port >= 0x1F98 && port <= 0x1F9B)) { x1SioWrite(port, val); return; }
            if (port >= 0x1FA0 && port <= 0x1FAB) { x1CtcWrite(port, val); return; }
            if ((port & 0xFFF0) == 0x1FD0) { x1_mode1 = val; return; }
            if ((port & 0xFFF0) == 0x1FE0) {
                if (x1_mode2 != val) {
                    bool key = ((x1_mode2 ^ val) & 0x0F) != 0;
                    x1_mode2 = val;
                    update_palette();
                    if (key) x1VideoUpdatePriority();
                }
                return;
            }
            return;
        case 0x3800: case 0x3900: case 0x3A00: case 0x3B00:
        case 0x3C00: case 0x3D00: case 0x3E00: case 0x3F00:
            if (M.kvram) { x1PackedWriteByte(M.kvram, port & 0x7FF, val); x1MarkTx(port); }
            return;
        default:
            return;
    }
}

extern "C" void IRAM_ATTR x1WriteIO(uint16_t port, uint8_t val) {
    if (port >= 0x4000 || gvram_ext_mode) {
        gvramWrite(port, val);
        return;
    }
    if ((port & 0xF000) == 0x2000) {
        M.avram[port & 0x7FF] = val;
        x1MarkTx(port);
        return;
    }
    if ((port & 0xF800) == 0x3000) {
        M.tvram[port & 0x7FF] = val;
        x1MarkTx(port);
        return;
    }
    x1WriteIOOther(port, val);
}

volatile int x1_current_scanline = 0;

void x1ScanlineTick(int line) {
    x1_current_scanline = line;
#if X1_OPM_BOARD
    ym2151TimerAdvance(opmTimer, X1_CYCLES_PER_LINE, x1OpmCsm);
#endif
    x1SubScanlineTick();
    x1SioScanlineTick();
    x1FdcScanlineTick();
    x1DmaRdy(true);

    static int key_poll_div = 0;
    if (++key_poll_div >= 63) {
        key_poll_div = 0;
        x1KeyPollTick();
    }

    if (line < X1_DISPLAY_LINES) {
        x1RenderLine(line);
    }
}

static uint8_t irq_vector = 0xFF;
static uint16_t irq_ius;
static uint16_t irqSources() {
    uint16_t m = x1SubIrqSources();
    if (x1DmaIrqPending()) m |= 0x0002;
    const uint16_t top = (uint16_t)(irq_ius & (uint16_t)-irq_ius);
    return top ? (uint16_t)(m & (top - 1)) : m;
}
bool x1IrqPending() { return irqSources() != 0; }
void x1IrqAck() {
    const uint16_t m = irqSources();
    if (!m) { irq_vector = 0xFF; return; }
    int src = 0;
    while (!((m >> src) & 1)) src++;
    irq_vector = (src == 1) ? x1DmaIrqAck() : x1SubIrqAckSource(src);
    if (src != 2) irq_ius |= (uint16_t)(1 << src);
}
extern "C" void x1Reti(void) { irq_ius &= (uint16_t)(irq_ius - 1); }
void x1IrqReset() { irq_ius = 0; }
uint8_t x1IrqVector() { return irq_vector; }

uint32_t x1_frame_count;

void x1FrameTick() {
    x1_frame_count++;
    static int sec_cnt = 0;
    if (++sec_cnt >= 60) {
        sec_cnt = 0;
        x1RtcTick();
    }
}
