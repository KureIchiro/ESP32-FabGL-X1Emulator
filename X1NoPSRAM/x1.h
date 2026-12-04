#pragma once
#include <Arduino.h>

#define X1_SCREEN_W 640
#define X1_SCREEN_H 200
#define X1_CHAR_H   8

#define X1_CPU_CLOCK       4000000
#define X1_LINES_PER_FRAME 262
#define X1_DISPLAY_LINES   200
#define X1_CYCLES_PER_LINE 250

#define X1_KEY_POLL_HZ     250

#define GVRAM_PLANE_SZ 0x4000
#define GVRAM_PLANES   3
#define X1_RAM_PAGE_SHIFT 14
#define X1_RAM_PAGE_SZ    (1u << X1_RAM_PAGE_SHIFT)
#define X1_RAM_PAGE_MASK  (X1_RAM_PAGE_SZ - 1)
#define X1_RAM_PAGES      4
#define X1_RAM_BLOCK_SHIFT 11
#define X1_RAM_BLOCK_SZ    (1u << X1_RAM_BLOCK_SHIFT)
#define X1_RAM_BLOCKS      (X1_RAM_PAGES * X1_RAM_PAGE_SZ / X1_RAM_BLOCK_SZ)
#define X1_RAM_IRAM_SHADOW_SZ 0x1000
#define X1_RAM_IRAM_SHADOW_BLOCKS (X1_RAM_IRAM_SHADOW_SZ / X1_RAM_BLOCK_SZ)

struct X1Memory {
    uint8_t *ram_block[X1_RAM_BLOCKS];
    uint32_t *ram_iram_shadow;
    const uint32_t *ipl_rom;
    uint32_t ipl_size;
    const uint32_t *cgrom;
    uint8_t *tvram;
    uint8_t *avram;
    uint32_t *kvram;
    uint32_t *pcg[3];
    uint8_t *gvram[GVRAM_PLANES];
    uint8_t *framebuf;
};

static inline uint8_t x1PackedReadByte(const uint32_t *buffer, uint32_t offset) {
    return (uint8_t)(buffer[offset >> 2] >> ((offset & 3) * 8));
}

static inline void x1PackedWriteByte(uint32_t *buffer, uint32_t offset, uint8_t value) {
    const uint32_t shift = (offset & 3) * 8;
    const uint32_t mask = 0xFFu << shift;
    uint32_t word = buffer[offset >> 2];
    buffer[offset >> 2] = (word & ~mask) | ((uint32_t)value << shift);
}

extern "C" {
extern uint8_t *x1_rd_map[X1_RAM_BLOCKS];
extern uint8_t *x1_wr_map[X1_RAM_BLOCKS];
}

void x1Init(const X1Memory &mem);
void x1Reset();
extern X1Memory M;
uint8_t x1KanjiVramByte(uint8_t knj, uint8_t code, int line);

extern "C" {
    uint8_t x1ReadByte(uint16_t addr);
    void    x1WriteByte(uint16_t addr, uint8_t val);
    uint8_t x1CgromRead(uint16_t offset);
    uint8_t x1ReadIO(uint16_t port);
    void    x1WriteIO(uint16_t port, uint8_t val);
}

void x1ScanlineTick(int line);
bool x1IrqPending();
void x1IrqAck();
uint8_t x1IrqVector();
void x1FrameTick();

uint8_t x1SubIoRead();
void    x1SubIoWrite(uint8_t data);
uint8_t x1PpiRead(uint16_t port);
void    x1PpiWrite(uint16_t port, uint8_t val);
uint8_t x1CtcRead(uint16_t port);
void    x1CtcWrite(uint16_t port, uint8_t val);
void    x1SubScanlineTick();
uint16_t x1SubIrqSources();
uint8_t  x1SubIrqAckSource(int src);
void    x1KeyPollTick();
void    x1RtcTick();

#define X1_KEY_ROWS  16
#define X1K_TEN0     0x60
#define X1K_CTRL     0x70
#define X1K_SHIFT    0x71
#define X1K_KANA     0x72
#define X1K_CAPS     0x73
#define X1K_GRAPH    0x74
#define X1K_F1       0x78
#define X1K_TENCOMMA 0x7D
extern volatile uint8_t x1_key_matrix[X1_KEY_ROWS];

void x1PsgWrite(uint8_t val);
void x1PsgSelectAddr(uint8_t addr);
uint8_t x1PsgRead();
#ifndef X1_OPM_BOARD
#define X1_OPM_BOARD 1
#endif
#define X1_OPM_CLOCK 4000000
void x1OpmWrite(uint8_t reg, uint8_t val);
void x1OpmCsm(uint32_t at);
extern volatile int32_t x1_mouse_dx, x1_mouse_dy;
extern volatile uint8_t x1_mouse_buttons;
void    x1DmaReset();
uint8_t x1DmaRead();
void    x1DmaWrite(uint8_t val);
void    x1DmaRdy(bool ready);
bool    x1DmaIrqPending();
uint8_t x1DmaIrqAck();
int     x1DmaTakeCycles();
extern "C" unsigned long x1_ext_wr;
extern "C" int x1IoPeek(uint16_t port, uint8_t *v);
void    x1SioReset();
void    x1SioScanlineTick();
uint8_t x1SioRead(uint16_t port);
void    x1SioWrite(uint16_t port, uint8_t val);
bool    x1SioIrqPending();
uint8_t x1SioIrqAck();

#define X1_FDC_TRACKS       40
#define X1_FDC_SIDES        2
#define X1_FDC_SECTORS      16
#define X1_FDC_SECTOR_SIZE  256
#define X1_D88_TRACKS       164
#define X1_FDC_SECTOR_MAX   1024

typedef bool (*X1DiskRead)(void *context, uint32_t offset, uint8_t *dst, size_t size);
typedef bool (*X1DiskWrite)(void *context, uint32_t offset, const uint8_t *src, size_t size);

struct X1Drive {
    void *context;
    X1DiskRead read;
    X1DiskWrite write;
    uint32_t size;
    bool     inserted;
    bool     raw;
    bool     has_d88_header;
    bool     protect;
    uint32_t trk_ofs[X1_D88_TRACKS];
    uint32_t trk_end[X1_D88_TRACKS];
    uint8_t  trk_nsec[X1_D88_TRACKS];
};

void x1FdcInit(X1Drive *drives, int numDrives, uint32_t *trackBuffer);
void x1FdcReset();
uint8_t x1FdcReadIO(uint16_t port);
void x1FdcWriteIO(uint16_t port, uint8_t val);
void x1FdcTick1ms();
void x1FdcScanlineTick();
bool x1FdcDrq();

bool x1FdcMountD88(X1Drive &drv, uint32_t fileSize);
bool x1FdcMountRaw(X1Drive &drv, uint32_t fileSize);
void x1FdcEject(X1Drive &drv);
void x1FdcDebugDump(char *buf, int bufSize);

extern volatile int x1_current_scanline;

int x1LineCycle();
extern uint32_t x1_frame_count;

extern uint8_t crtc_regs[18];
extern uint8_t pal_b, pal_r, pal_g;
extern uint8_t palette_native[8];
extern uint8_t fixed_palette_native[8];
extern uint8_t priority_reg;
extern uint8_t x1_mode2;
extern bool hres_mode;

void x1SetPortCBits(uint8_t bit5, uint8_t bit6);

void x1RenderLine(int y);
void x1VideoBuildTables();
void x1VideoUpdatePriority();
void x1VideoPaletteChanged();
extern uint32_t x1_vram_gen;
extern uint32_t x1_gv_gen[8][128];
extern uint32_t x1_tx_gen[128];
extern uint32_t x1_pcg_gen;
static inline void x1MarkGv(uint16_t ofs) { x1_gv_gen[(ofs >> 11) & 7][(ofs >> 4) & 127] = ++x1_vram_gen; }
static inline void x1MarkTx(uint16_t ofs) { x1_tx_gen[(ofs >> 4) & 127] = ++x1_vram_gen; }
void x1VideoInvalidate();

extern uint8_t **x1_scanline_rows;

uint8_t x1MakeBitmapPaletteIndex(uint8_t r, uint8_t g, uint8_t b);
void x1SetPaletteEntry(int index, uint8_t r, uint8_t g, uint8_t b);
