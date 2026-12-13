/* Taito Rainbow Islands arcade board (see machine.h). */
#include "machine.h"
#include "m68k_rt.h"
#include "upd7810.h"
#include "sound.h"
#include "amiga_music.h"
#include "platform.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- 68000 state (used by interp.c / m68k_rt.h) ---- */
uint32_t D[8], A[8], PC, USP, SSP;
int XF, NF, ZF, VF, CF, SF, TF, IPL, STOPPED;
uint64_t CYCLES, ICOUNT;
uint32_t PCS;
uint8_t MEM[CHIP];                 /* program ROM */
int BATCH, RT_BATCH = 64;

MachineIO IO = {0, 0, 0, 0, 0, 0xfe, 0xbf};

/* ---- board memory ---- */
static uint8_t RAM1[0x4000];       /* $10C000-$10FFFF */
static uint8_t RAM2[0x3000];       /* $201000-$203FFF */
uint16_t VID_PAL[0x800];           /* $200000-$200FFF xBGR 555 */
uint16_t VID_BG[0x8000];           /* $C00000-$C0FFFF PC080SN */
uint16_t VID_SPR[0x2000];          /* $D00000-$D03FFF PC090OJ */
int16_t VID_SCRX[2], VID_SCRY[2]; uint16_t VID_CTRL[2];
static uint8_t SPR_CTRL;
int SPR_COLOR_SHIFT = 1;           /* sprite palette bank = control bits 5-7 */           /* PC090OJ control (colour bank etc.) from the C-Chip's port B */

/* ---- C-Chip ---- */
static uint8_t CC_BIOS[0x1000], CC_EPROM[0x2000], CC_IRAM[0x100];
uint8_t CC_RAM[0x2000];            /* the 8 KB shared SRAM */
static uint8_t cc_asic[4], cc_bank, cc_bank68;
static UPD7810 ccpu;
static long cc_due;                /* C-Chip states owed to catch up with the 68000 */
static int cc_int_frames;          /* INT1 held for a short time after vblank */

static uint8_t cc_rd(void *c, uint16_t a) {
    (void)c;
    if (a < 0x1000) return CC_BIOS[a];
    if (a < 0x1400) return CC_RAM[cc_bank * 0x400 + (a & 0x3ff)];
    if (a < 0x1800) { int o = a & 0x3ff; return o < 0x200 ? cc_asic[o & 3] : 0; }
    if (a >= 0x2000 && a < 0x4000) return CC_EPROM[a - 0x2000];
    if (a >= 0xff00) return CC_IRAM[a & 0xff];
    return 0xff;
}
static void cc_wr(void *c, uint16_t a, uint8_t v) {
    (void)c;
    if (a >= 0x1000 && a < 0x1400) { CC_RAM[cc_bank * 0x400 + (a & 0x3ff)] = v; return; }
    if (a >= 0x1400 && a < 0x1800) { int o = a & 0x3ff; if (o == 0x200) cc_bank = v & 7; else { cc_asic[o & 3] = v; if (getenv("RBA_CCLOG")) fprintf(stderr, "cchip pc %04x asic[%d]=%02x (68k pc %06x)\n", ccpu.pc, o & 3, v, PCS); } return; }
    if (a >= 0xff00) CC_IRAM[a & 0xff] = v;
}
/* Inputs as the board wires them to the C-Chip, worked out from the game's own input code:
   port A ($800007): bit 7 service coin, bit 6 start 1, bit 5 start 2 (active low)
   port B ($800009): bit 0 coin 1, bit 1 coin 2 (active high)
   port C ($80000B): bit 0 tilt (active low), bits 2-7 player 1 (active low)
   A/D    ($80000D): bits 1-6 player 2 (active low)
   DEBUG_IN* let the headless tester force raw bits while mapping the controls. */
uint8_t P2_START_BIT = 0x20;
uint8_t DEBUG_INA = 0, DEBUG_INB = 0, DEBUG_INC = 0, DEBUG_IND = 0;    /* bits to pull low (A, C, D) / set (B) */
static const uint8_t P1BIT[6] = {0x10, 0x20, 0x04, 0x08, 0x40, 0x80};   /* port C: left right up down fire jump */
static const uint8_t P2BIT[6] = {0x08, 0x10, 0x02, 0x04, 0x20, 0x40};   /* A/D: left right up down fire jump */
static uint8_t ctl_bits(uint8_t in, const uint8_t *map) {              /* IN_* -> bits to pull low */
    uint8_t v = 0;
    if (in & IN_LEFT) v |= map[0];
    if (in & IN_RIGHT) v |= map[1];
    if (in & IN_UP) v |= map[2];
    if (in & IN_DOWN) v |= map[3];
    if (in & IN_FIRE) v |= map[4];
    if (in & IN_JUMP) v |= map[5];
    return v;
}
static uint8_t in_800007(void) {
    uint8_t v = 0xff;
    if (IO.service) v &= ~0x80;
    if (IO.p1 & IN_START) v &= ~0x40;
    if (IO.p2 & IN_START) v &= ~P2_START_BIT;
    return (uint8_t)(v & ~DEBUG_INA);
}
static uint8_t in_800009(void) {
    uint8_t v = 0;
    if (IO.p1 & IN_COIN) v |= 0x01;
    if (IO.p2 & IN_COIN) v |= 0x02;
    return (uint8_t)(v | DEBUG_INB);
}
static uint8_t in_80000b(void) {
    uint8_t v = (uint8_t)(0xff & ~ctl_bits(IO.p1, P1BIT));
    if (IO.tilt) v &= ~0x01;
    return (uint8_t)(v & ~DEBUG_INC);
}
static uint8_t in_80000d(void) { return (uint8_t)(0xff & ~ctl_bits(IO.p2, P2BIT) & ~DEBUG_IND); }
static uint8_t cc_port_in(void *c, int p) {
    (void)c;
    switch (p) { case 0: return in_800007(); case 1: return in_800009(); case 2: return in_80000b(); }
    return 0xff;
}
static void cc_port_out(void *c, int p, uint8_t v) { (void)c; (void)p; (void)v; }   /* coin counters / lockout */
static uint8_t cc_an(void *c, int ch) { (void)c; return (in_80000d() >> ch & 1) ? 0xff : 0x00; }

/* ---- 68000 bus ---- */
static inline uint8_t rd_byte(uint32_t a) {
    a &= 0xffffff;
    if (a < CHIP) return MEM[a];
    if (a >= 0x10c000 && a < 0x110000) return RAM1[a - 0x10c000];
    if (a >= 0x200000 && a < 0x201000) { uint16_t w = VID_PAL[(a - 0x200000) >> 1]; return (uint8_t)(a & 1 ? w : w >> 8); }
    if (a >= 0x201000 && a < 0x204000) return RAM2[a - 0x201000];
    if (a >= 0x390000 && a < 0x390004) return IO.dswa;
    if (a >= 0x3b0000 && a < 0x3b0004) return IO.dswb;
    if (a == 0x3e0003) return sound_master_comm_r();
    if (a >= 0x800000 && a < 0x801000) {
        if (!(a & 1)) return 0;
        uint32_t o = (a - 0x800000) >> 1;
        if (o < 0x400) return CC_RAM[cc_bank68 * 0x400 + o];
        o -= 0x400;
        return o < 0x200 ? cc_asic[o & 3] : 0;
    }
    if (a >= 0xc00000 && a < 0xc10000) { uint16_t w = VID_BG[(a - 0xc00000) >> 1]; return (uint8_t)(a & 1 ? w : w >> 8); }
    if (a >= 0xd00000 && a < 0xd04000) { uint16_t w = VID_SPR[(a - 0xd00000) >> 1]; return (uint8_t)(a & 1 ? w : w >> 8); }
    return 0xff;
}
static inline void wr_byte(uint32_t a, uint8_t v) {
    a &= 0xffffff;
    if (a >= 0x10c000 && a < 0x110000) { RAM1[a - 0x10c000] = v; return; }
    if (a >= 0x201000 && a < 0x204000) { RAM2[a - 0x201000] = v; return; }
    if (a == 0x3a0001) { SPR_CTRL = v; return; }                 /* PC090OJ sprite control */
    if (a == 0x3e0001) { sound_master_port_w(v); return; }
    if (a == 0x3e0003) { sound_master_comm_w(v); return; }
    if (a >= 0x800000 && a < 0x801000) {
        if (!(a & 1)) return;
        uint32_t o = (a - 0x800000) >> 1;
        if (o < 0x400) { CC_RAM[cc_bank68 * 0x400 + o] = v; return; }
        o -= 0x400;
        if (o == 0x200) cc_bank68 = v & 7; else if (o < 0x200) { cc_asic[o & 3] = v; if (getenv("RBA_CCLOG")) fprintf(stderr, "68k pc %06x asic[%d]=%02x\n", PCS, o & 3, v); }
        return;
    }
}
static inline void wr_word(uint32_t a, uint16_t v) {
    a &= 0xffffff;
    if (a >= 0x200000 && a < 0x201000) { VID_PAL[(a - 0x200000) >> 1] = v; return; }
    if (a >= 0xc00000 && a < 0xc10000) { VID_BG[(a - 0xc00000) >> 1] = v; return; }
    if (a >= 0xc20000 && a < 0xc20004) { VID_SCRY[(a >> 1) & 1] = (int16_t)-(int16_t)v; return; }
    if (a >= 0xc40000 && a < 0xc40004) { VID_SCRX[(a >> 1) & 1] = (int16_t)-(int16_t)v; return; }
    if (a >= 0xc50000 && a < 0xc50004) { VID_CTRL[(a >> 1) & 1] = v; return; }
    if (a >= 0xd00000 && a < 0xd04000) { VID_SPR[(a - 0xd00000) >> 1] = v; return; }
    wr_byte(a, (uint8_t)(v >> 8)); wr_byte(a + 1, (uint8_t)v);
}
static inline uint16_t rd_word(uint32_t a) { return (uint16_t)(rd_byte(a) << 8 | rd_byte(a + 1)); }

uint32_t bus_rb(uint32_t a) { return rd_byte(a); }
uint32_t bus_rw(uint32_t a) { return rd_word(a); }
uint32_t bus_rl(uint32_t a) { return (uint32_t)rd_word(a) << 16 | rd_word(a + 2); }
void bus_wb(uint32_t a, uint8_t v) {
    a &= 0xffffff;
    if ((a >= 0x200000 && a < 0x201000) || (a >= 0xc00000 && a < 0xc60000) || (a >= 0xd00000 && a < 0xd04000)) {
        uint16_t w = rd_word(a & ~1u);                 /* byte write into word-wide video memory */
        wr_word(a & ~1u, (uint16_t)(a & 1 ? (w & 0xff00) | v : (w & 0xff) | v << 8));
        return;
    }
    wr_byte(a, v);
}
void bus_ww(uint32_t a, uint16_t v) { wr_word(a, v); }
void bus_wl(uint32_t a, uint32_t v) { wr_word(a, (uint16_t)(v >> 16)); wr_word(a + 2, (uint16_t)v); }

static int fatal_count;
void rt_fatal(const char *msg, uint32_t a) {
    if (fatal_count++ < 20) fprintf(stderr, "68000: %s at %06x (pc %06x)\n", msg, a, PCS);
}

/* ---- timing ---- */
#define FRAME_CYCLES (CPU_HZ / FRAME_HZ)
static uint64_t next_vbl, frame_end;
static int irq4;
int rt_end_batch(void) {
    /* C-Chip: 12 MHz crystal, one state = 3 clocks -> 4 M states/s = half the 68000 cycle rate */
    cc_due = (long)(CYCLES / 2) - ccpu.cycles;
    if (cc_due > 0) upd7810_run(&ccpu, cc_due);
    if (CYCLES >= next_vbl) {
        /* vblank: the frame ends here and the picture is taken now, before the game's vblank routine runs (it
           updates sprites and scroll for the next frame). The interrupt is taken at the start of the next frame. */
        next_vbl += FRAME_CYCLES;
        irq4 = 1;
        upd7810_set_irq(&ccpu, UPD_IRQ_F2);              /* the board also interrupts the C-Chip at vblank (INT2) */
        return 2;
    }
    if (irq4 && 4 > IPL) { irq4 = 0; STOPPED = 0; exception(24 + 4, PC); IPL = 4; return 1; }
    return 0;
}
int cpu_run(void) {
    for (;;) {
        while (STOPPED) {
            if (BATCH >= RT_BATCH) { int r = rt_end_batch(); BATCH = 0; if (r == 2) return 0; if (r == 1) break; }
            BATCH++; CYCLES += 4;
        }
        if (rt_interpret() == 2) return 0;
    }
}

void machine_run_frame(void) {
    frame_end = CYCLES + FRAME_CYCLES;
    cpu_run();
    IO.frame++;
    (void)cc_int_frames;
}

/* ---- loading ---- */
static uint8_t GFX_TILE_ROM[0x80000], GFX_SPR_ROM[0xa0000];
static uint8_t *load_file(const char *p, size_t *n) {
    FILE *f = ri_fopen(p, "rb"); if (!f) return NULL;
    fseek(f, 0, SEEK_END); long l = ftell(f); fseek(f, 0, SEEK_SET);
    uint8_t *d = malloc((size_t)(l > 0 ? l : 1)); *n = fread(d, 1, (size_t)l, f); fclose(f); return d;
}
static int zget(const char *zip, const char *name, uint8_t *dst, size_t want, int stride, int offset, char *err, size_t errn) {
    size_t n; uint8_t *d = zip_read(zip, name, &n);
    if (!d || n != want) { snprintf(err, errn, "%s: %s missing or wrong size", zip, name); free(d); return 0; }
    for (size_t i = 0; i < n; i++) dst[i * (size_t)stride + (size_t)offset] = d[i];
    free(d); return 1;
}
int machine_load(const char *zip, const char *bios, const char *eprom, char *err, size_t errn) {
    if (!zget(zip, "b22-10-1.19", MEM, 0x10000, 2, 0x00000, err, errn) || !zget(zip, "b22-11-1.20", MEM, 0x10000, 2, 0x00001, err, errn) ||
        !zget(zip, "b22-08-1.21", MEM + 0x20000, 0x10000, 2, 0, err, errn) || !zget(zip, "b22-09-1.22", MEM + 0x20000, 0x10000, 2, 1, err, errn) ||
        !zget(zip, "b22-03.23", MEM + 0x40000, 0x20000, 2, 0, err, errn) || !zget(zip, "b22-04.24", MEM + 0x40000, 0x20000, 2, 1, err, errn) ||
        !zget(zip, "b22-01.2", GFX_TILE_ROM, 0x80000, 1, 0, err, errn) || !zget(zip, "b22-02.5", GFX_SPR_ROM, 0x80000, 1, 0, err, errn) ||
        !zget(zip, "b22-12.7", GFX_SPR_ROM + 0x80000, 0x10000, 2, 0, err, errn) || !zget(zip, "b22-13.6", GFX_SPR_ROM + 0x80000, 0x10000, 2, 1, err, errn))
        return 0;
    char e2[300];
    if (!arcade_load_zip(zip, e2, sizeof e2)) { snprintf(err, errn, "%s", e2); return 0; }
    size_t n; uint8_t *d = load_file(bios, &n);
    if (!d || n != 0x1000) { snprintf(err, errn, "C-Chip start-up ROM %s missing or wrong size", bios); free(d); return 0; }
    memcpy(CC_BIOS, d, 0x1000); free(d);
    d = load_file(eprom, &n);
    if (!d || n != 0x2000) { snprintf(err, errn, "C-Chip program %s missing or wrong size", eprom); free(d); return 0; }
    memcpy(CC_EPROM, d, 0x2000); free(d);
    machine_reset();
    return 1;
}
void machine_reset(void) {
    memset(RAM1, 0, sizeof RAM1); memset(RAM2, 0, sizeof RAM2); memset(VID_PAL, 0, sizeof VID_PAL);
    memset(VID_BG, 0, sizeof VID_BG); memset(VID_SPR, 0, sizeof VID_SPR); memset(CC_RAM, 0, sizeof CC_RAM);
    memset(CC_IRAM, 0, sizeof CC_IRAM); memset(cc_asic, 0, 4); cc_bank = cc_bank68 = 0;
    memset(&ccpu, 0, sizeof ccpu);
    ccpu.rd = cc_rd; ccpu.wr = cc_wr; ccpu.port_in = cc_port_in; ccpu.port_out = cc_port_out; ccpu.an_in = cc_an;
    upd7810_reset(&ccpu);
    memset(D, 0, sizeof D); memset(A, 0, sizeof A);
    XF = NF = ZF = VF = CF = TF = STOPPED = 0; SF = 1; IPL = 7;
    CYCLES = ICOUNT = 0; BATCH = 0; irq4 = 0;
    SSP = A[7] = (uint32_t)MEM[0] << 24 | MEM[1] << 16 | MEM[2] << 8 | MEM[3];
    PC = (uint32_t)MEM[4] << 24 | MEM[5] << 16 | MEM[6] << 8 | MEM[7];
    next_vbl = FRAME_CYCLES; IO.frame = 0;
    arcade_reset(); arcade_command(0xef);
    amusic_reset();
}

/* ---- video ---- */
static uint8_t tile_pix(int code, int x, int y) {            /* 8x8 4bpp packed, 32 bytes per tile */
    const uint8_t *p = GFX_TILE_ROM + ((size_t)(code & 0x3fff) * 32 + (size_t)y * 4 + (size_t)((x >> 1) ^ 1));   /* 16-bit words, high byte second */
    return (uint8_t)((x & 1) ? (*p & 15) : (*p >> 4));
}
static uint8_t spr_pix(int code, int x, int y) {             /* 16x16 4bpp packed, 128 bytes per sprite */
    if (code >= 0x1400) return 0;
    const uint8_t *p = GFX_SPR_ROM + ((size_t)code * 128 + (size_t)y * 8 + (size_t)((x >> 1) ^ 1));
    return (uint8_t)((x & 1) ? (*p & 15) : (*p >> 4));
}
static void pal_rgb(int i, uint8_t *o) {
    uint16_t c = VID_PAL[i & 0x7ff];
    int r = c & 31, g = (c >> 5) & 31, b = (c >> 10) & 31;
    o[0] = (uint8_t)(r << 3 | r >> 2); o[1] = (uint8_t)(g << 3 | g >> 2); o[2] = (uint8_t)(b << 3 | b >> 2);
}
int VID_XOFS = 16, VID_YOFS = 16;   /* PC080SN picture origin relative to the visible screen */
static void draw_bg(uint8_t *rgb, int layer, int opaque) {
    const uint16_t *ram = VID_BG + (layer ? 0x4000 : 0);
    for (int sy = 0; sy < SCREEN_H; sy++) {
        int y = (sy + VID_YOFS + VID_SCRY[layer]) & 511;
        for (int sx = 0; sx < SCREEN_W; sx++) {
            int x = (sx + VID_XOFS + VID_SCRX[layer]) & 511;
            int ti = (y >> 3) * 64 + (x >> 3);
            uint16_t attr = ram[ti * 2], code = ram[ti * 2 + 1];
            int px = x & 7, py = y & 7;
            if (attr & 0x4000) px = 7 - px;
            if (attr & 0x8000) py = 7 - py;
            uint8_t c = tile_pix(code, px, py);
            if (!c && !opaque) continue;
            pal_rgb((attr & 0x7f) * 16 + c, rgb + ((size_t)sy * SCREEN_W + sx) * 3);
        }
    }
}
static void draw_sprites(uint8_t *rgb) {
    for (int i = 0x7fc; i >= 0; i -= 4) {                    /* 512 entries of 4 words; first has priority */
        uint16_t attr = VID_SPR[i], w1 = VID_SPR[i + 1], w2 = VID_SPR[i + 2], w3 = VID_SPR[i + 3];
        int y = w1 & 0x1ff, code = w2 & 0x1fff, x = w3 & 0x1ff;    /* entry: attributes, y, code, x */
        int color = (attr & 0x0f) | ((SPR_CTRL & 0xe0) >> SPR_COLOR_SHIFT);
        int fx = attr & 0x4000, fy = attr & 0x8000;
        if (x > 0x140) x -= 0x200;
        if (y > 0x140) y -= 0x200;
        y -= VID_YOFS;
        for (int yy = 0; yy < 16; yy++) {
            int sy = y + yy; if (sy < 0 || sy >= SCREEN_H) continue;
            for (int xx = 0; xx < 16; xx++) {
                int sx = x + xx; if (sx < 0 || sx >= SCREEN_W) continue;
                uint8_t c = spr_pix(code, fx ? 15 - xx : xx, fy ? 15 - yy : yy);
                if (!c) continue;
                pal_rgb(color * 16 + c, rgb + ((size_t)sy * SCREEN_W + sx) * 3);
            }
        }
    }
}
void machine_render(uint8_t *rgb) {
    draw_bg(rgb, 0, 1);
    draw_sprites(rgb);
    draw_bg(rgb, 1, 0);
}
void machine_audio(int16_t *lr, int n, int rate) {
    memset(lr, 0, (size_t)n * 4);
    arcade_render(lr, n, rate, 0.9f);
    amusic_render(lr, n, rate);
}

/* ---- state: everything on the board, for save games and run-ahead ---- */
#define PUT(x) do { memcpy(p, &(x), sizeof(x)); p += sizeof(x); } while (0)
#define GET(x) do { memcpy(&(x), p, sizeof(x)); p += sizeof(x); } while (0)
static const char STATE_MAGIC[8] = {'R', 'B', 'A', 'S', 'T', 'A', 'T', '2'};
static size_t core_size(void) {
    return 8 + sizeof D + sizeof A + sizeof PC + sizeof USP + sizeof SSP + 10 * sizeof(int) + sizeof CYCLES + sizeof ICOUNT +
           sizeof irq4 + sizeof next_vbl + sizeof frame_end + sizeof RAM1 + sizeof RAM2 + sizeof VID_PAL + sizeof VID_BG +
           sizeof VID_SPR + sizeof VID_SCRX + sizeof VID_SCRY + sizeof VID_CTRL + sizeof SPR_CTRL + sizeof CC_RAM + sizeof CC_IRAM +
           sizeof cc_asic + sizeof cc_bank + sizeof cc_bank68 + sizeof ccpu + sizeof IO.frame;
}
size_t machine_state_save(uint8_t **out) {
    size_t n = core_size() + sound_state_size() + amusic_state_size();
    uint8_t *buf = malloc(n), *p = buf;
    memcpy(p, STATE_MAGIC, 8); p += 8;
    PUT(D); PUT(A); PUT(PC); PUT(USP); PUT(SSP); PUT(XF); PUT(NF); PUT(ZF); PUT(VF); PUT(CF); PUT(SF); PUT(TF); PUT(IPL); PUT(STOPPED); PUT(BATCH);
    PUT(CYCLES); PUT(ICOUNT); PUT(irq4); PUT(next_vbl); PUT(frame_end);
    PUT(RAM1); PUT(RAM2); PUT(VID_PAL); PUT(VID_BG); PUT(VID_SPR); PUT(VID_SCRX); PUT(VID_SCRY); PUT(VID_CTRL); PUT(SPR_CTRL);
    PUT(CC_RAM); PUT(CC_IRAM); PUT(cc_asic); PUT(cc_bank); PUT(cc_bank68); PUT(ccpu); PUT(IO.frame);
    sound_state_save(p); p += sound_state_size();
    amusic_state_save(p);
    *out = buf; return n;
}
int machine_state_load(const uint8_t *d, size_t n) {
    if (n != core_size() + sound_state_size() + amusic_state_size() || memcmp(d, STATE_MAGIC, 8)) return 0;
    const uint8_t *p = d + 8;
    UPD7810 keep = ccpu;
    GET(D); GET(A); GET(PC); GET(USP); GET(SSP); GET(XF); GET(NF); GET(ZF); GET(VF); GET(CF); GET(SF); GET(TF); GET(IPL); GET(STOPPED); GET(BATCH);
    GET(CYCLES); GET(ICOUNT); GET(irq4); GET(next_vbl); GET(frame_end);
    GET(RAM1); GET(RAM2); GET(VID_PAL); GET(VID_BG); GET(VID_SPR); GET(VID_SCRX); GET(VID_SCRY); GET(VID_CTRL); GET(SPR_CTRL);
    GET(CC_RAM); GET(CC_IRAM); GET(cc_asic); GET(cc_bank); GET(cc_bank68); GET(ccpu); GET(IO.frame);
    ccpu.rd = keep.rd; ccpu.wr = keep.wr; ccpu.port_in = keep.port_in; ccpu.port_out = keep.port_out; ccpu.an_in = keep.an_in; ccpu.ctx = keep.ctx;
    sound_state_load(p); p += sound_state_size();
    amusic_state_load(p);
    return 1;
}
