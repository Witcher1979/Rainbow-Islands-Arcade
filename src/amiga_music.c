/* Amiga music for the arcade game (see amiga_music.h).
   The Amiga program is loaded at $1000 into its own 512 KB of chip memory. Its music player is called the way the
   Amiga game calls it: the 50 Hz routine at $344E (song requests, fades) and the CIA-A timer routine at $34E6
   (about 100 Hz: the sequencer and the voice envelopes). Its writes to the sound chip go to a Paula model. */
#include "amiga_music.h"
#include "platform.h"
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <math.h>
#include <setjmp.h>

/* the second 68000 (am_cpu.c) */
#define CHIP 0x80000u
extern uint32_t AM_D[8], AM_A[8], AM_PC, AM_USP, AM_SSP;
extern int AM_XF, AM_NF, AM_ZF, AM_VF, AM_CF, AM_SF, AM_TF, AM_IPL, AM_STOPPED;
extern uint64_t AM_CYCLES, AM_ICOUNT;
extern uint32_t AM_PCS;
extern uint8_t AM_MEM[CHIP];
extern int AM_BATCH, AM_RT_BATCH;
int am_rt_interpret(void);

uint32_t AM_D[8], AM_A[8], AM_PC, AM_USP, AM_SSP;
int AM_XF, AM_NF, AM_ZF, AM_VF, AM_CF, AM_SF, AM_TF, AM_IPL, AM_STOPPED;
uint64_t AM_CYCLES, AM_ICOUNT;
uint32_t AM_PCS;
uint8_t AM_MEM[CHIP];
int AM_BATCH, AM_RT_BATCH = 1;

#define A5 0x1000u
#define GAME_LEN 227896u
#define RET_ADDR 0x400u          /* calls return here (never executed) */
#define RTE_ADDR 0x402u          /* trap #5 / #6 (interrupts off / on): just return */
#define BAD_ADDR 0x404u          /* any other exception: the call failed */
#define STACK 0x7f000u

static uint8_t *IMG;             /* the Amiga program as installed */
static int loaded, enabled, failed;
static jmp_buf abort_jmp;
static long steps;

/* ---------------- arcade tune -> Amiga song ----------------
   Found by comparing the notes of every tune on both machines (interval sequences per channel): e.g. arcade 06
   (main theme) and Amiga song 1 share 101 intervals in a row; arcade 08 (hurry) is Amiga song 14. */
static const uint8_t ARC2AMI[256] = {
    [0x06] = 1, [0x09] = 2, [0x16] = 3, [0x07] = 4, [0x0e] = 5, [0x18] = 6, [0x1a] = 7, [0x03] = 8,
    [0x0b] = 9, [0x17] = 10, [0x13] = 11, [0x0c] = 12, [0x15] = 13, [0x08] = 14 };
int amusic_song_for(int c) { return c >= 0 && c < 256 ? ARC2AMI[c] : 0; }
static int is_tune(int c) {                /* arcade commands that start a tune (not a sound effect) */
    return (c >= 0x03 && c <= 0x13) || c == 0x15 || c == 0x16 || c == 0x18 || c == 0x1a || c == 0x2e || (c >= 0x36 && c <= 0x38);
}
#define MUSIC_CHANNELS 0x3f            /* the arcade sound program plays its tunes on FM channels 0-5 */

/* game-side state (saved with the machine) */
static struct { int32_t want; uint32_t seq; } G;
/* player-side state (follows G) */
static int playing_song; static uint32_t done_seq;

/* ---------------- Paula ---------------- */
#define PAULA_CLOCK 3546895.0
typedef struct { uint32_t lc, len, per, vol, pt, left; double phase; int on; int8_t s0, s1; int byte; } Voice;
static Voice vc[4]; static int dmacon; static double lp_l, lp_r;
static int8_t voice_fetch(Voice *v) {
    if (v->left == 0) { v->pt = v->lc & 0x7fffe; v->left = v->len ? v->len : 0x10000; }
    int8_t s = (int8_t)AM_MEM[(v->pt + (uint32_t)v->byte) & 0x7ffff];
    if (++v->byte == 2) { v->byte = 0; v->pt += 2; v->left--; }
    return s;
}
static void paula_write(int reg, int val) {
    if (reg == 0x096) {
        int nv = (val & 0x8000) ? (dmacon | (val & 0x7fff)) : (dmacon & ~val);
        for (int ch = 0; ch < 4; ch++) {
            int was = dmacon & (1 << ch), now = nv & (1 << ch);
            if (now && !was) { Voice *v = &vc[ch]; v->on = 1; v->left = 0; v->byte = 0; v->phase = 0; v->s0 = voice_fetch(v); v->s1 = voice_fetch(v); }
            if (!now && was) vc[ch].on = 0;
        }
        dmacon = nv; return;
    }
    if (reg < 0xa0 || reg >= 0xe0) return;
    int ch = (reg - 0xa0) >> 4, r = (reg - 0xa0) & 0xf; Voice *v = &vc[ch];
    switch (r) {
    case 0x0: v->lc = (v->lc & 0xffff) | ((uint32_t)val << 16); break;
    case 0x2: v->lc = (v->lc & 0xffff0000u) | (uint32_t)val; break;
    case 0x4: v->len = (uint32_t)val; break;
    case 0x6: v->per = (uint32_t)val; break;
    case 0x8: v->vol = (uint32_t)(val & 0x7f) > 64 ? 64 : (uint32_t)(val & 0x7f); break;
    }
}

/* ---------------- bus of the second 68000 ---------------- */
static uint32_t rd(uint32_t a) { a &= 0xffffff; return a < CHIP ? AM_MEM[a] : (a >> 16) == 0xbf ? 0xff : 0; }
uint32_t am_bus_rb(uint32_t a) { return rd(a); }
uint32_t am_bus_rw(uint32_t a) { return rd(a) << 8 | rd(a + 1); }
uint32_t am_bus_rl(uint32_t a) { return am_bus_rw(a) << 16 | am_bus_rw(a + 2); }
void am_bus_ww(uint32_t a, uint16_t v) {
    a &= 0xffffff;
    if (a < CHIP - 1) { AM_MEM[a] = (uint8_t)(v >> 8); AM_MEM[a + 1] = (uint8_t)v; return; }
    if ((a & 0xfff000) == 0xdff000) paula_write((int)(a & 0x1fe), v);
}
void am_bus_wb(uint32_t a, uint8_t v) {
    a &= 0xffffff;
    if (a < CHIP) AM_MEM[a] = v;
    else if ((a & 0xfff000) == 0xdff000) paula_write((int)(a & 0x1fe), (a & 1) ? v : v << 8);
}
void am_bus_wl(uint32_t a, uint32_t v) { am_bus_ww(a, (uint16_t)(v >> 16)); am_bus_ww(a + 2, (uint16_t)v); }
void am_rt_fatal(const char *msg, uint32_t a) {
    fprintf(stderr, "Amiga music: %s at %06x (pc %06x)\n", msg, a, AM_PCS);
    longjmp(abort_jmp, 1);
}
int am_rt_end_batch(void) {
    if (AM_PC == RET_ADDR) return 2;
    if (AM_PC == BAD_ADDR || ++steps > 400000) { fprintf(stderr, "Amiga music: player failed (pc %06x)\n", AM_PCS); longjmp(abort_jmp, 1); }
    return 0;
}
/* call a routine of the Amiga program; 0 = it failed (the music is then switched off) */
static int call(uint32_t addr) {
    if (failed) return 0;
    if (setjmp(abort_jmp)) { failed = 1; return 0; }
    AM_A[5] = A5; AM_A[2] = 0xdff000;
    AM_SF = 1; AM_IPL = 7; AM_STOPPED = 0;
    AM_A[7] = STACK; AM_A[7] -= 4;
    AM_MEM[AM_A[7]] = 0; AM_MEM[AM_A[7] + 1] = 0; AM_MEM[AM_A[7] + 2] = RET_ADDR >> 8; AM_MEM[AM_A[7] + 3] = RET_ADDR & 0xff;
    AM_PC = addr; AM_BATCH = 0; steps = 0;
    am_rt_interpret();
    return 1;
}
static void w16(uint32_t a, uint32_t v) { AM_MEM[a] = (uint8_t)(v >> 8); AM_MEM[a + 1] = (uint8_t)v; }
static void w32(uint32_t a, uint32_t v) { w16(a, v >> 16); w16(a + 2, v & 0xffff); }

static void player_reset(void) {
    memset(AM_MEM, 0, sizeof AM_MEM);
    memcpy(AM_MEM + 0x1000, IMG, GAME_LEN);
    for (uint32_t v = 8; v < 0x100; v += 4) w32(v, BAD_ADDR);
    w32(0x94, RTE_ADDR); w32(0x98, RTE_ADDR);
    w16(RTE_ADDR, 0x4e73);                                   /* rte */
    memset(vc, 0, sizeof vc); dmacon = 0; lp_l = lp_r = 0;
    failed = 0; playing_song = 0; done_seq = G.seq;
    call(0x33590);              /* the game's sound setup: song, instrument and wave tables, full volume */
    call(0x33f6);               /* all voices silent */
}

int amusic_load(char *err, size_t errn) {
    if (loaded) return 1;
    char p[1100]; ri_path(p, sizeof p, "data/amiga_game.bin");
    FILE *f = ri_fopen(p, "rb");
    if (!f) { snprintf(err, errn, "the Amiga music is not set up"); return 0; }
    IMG = malloc(GAME_LEN);
    size_t n = fread(IMG, 1, GAME_LEN, f); fclose(f);
    if (n != GAME_LEN) { free(IMG); IMG = NULL; snprintf(err, errn, "data/amiga_game.bin is damaged"); return 0; }
    loaded = 1;
    player_reset();
    if (failed) { snprintf(err, errn, "the Amiga music player did not start"); loaded = 0; return 0; }
    return 1;
}
void amusic_enable(int on) { enabled = on; }
int amusic_active(void) { return enabled && loaded && !failed; }
void amusic_reset(void) { memset(&G, 0, sizeof G); if (loaded) player_reset(); }

void amusic_command(uint8_t c) {
    static int dbg = -1; if (dbg < 0) dbg = getenv("RBA_AMDEBUG") != NULL;
    if (dbg) fprintf(stderr, "sound cmd %02x -> amiga %d\n", c, is_tune(c) ? amusic_song_for(c) : -1);
    if (c >= 0xf4) { if (G.want) { G.want = 0; G.seq++; } return; }          /* the arcade stops all sound */
    if (!is_tune(c)) return;
    G.want = amusic_song_for(c); G.seq++;      /* 0: a tune the Amiga version does not have; the arcade plays it */
}
uint8_t amusic_mute_mask(void) { return amusic_active() && G.want > 0 ? MUSIC_CHANNELS : 0; }

size_t amusic_state_size(void) { return sizeof G; }
void amusic_state_save(uint8_t *p) { memcpy(p, &G, sizeof G); }
void amusic_state_load(const uint8_t *p) { memcpy(&G, p, sizeof G); }

/* ---------------- one block of audio ---------------- */
static double t_vb, t_cia;          /* time to the next 50 Hz call / CIA timer call, in seconds */
#define VB_RATE 50.0
#define CIA_RATE (709379.0 / 7104.0)
static void follow_game(void) {
    if (done_seq == G.seq && playing_song == G.want) return;
    done_seq = G.seq;
    if (G.want != playing_song || G.want) {
        AM_MEM[A5 + 1873] = 0;                       /* forget the old song's priority */
        if (G.want) { w16(A5 + 1870, (uint32_t)G.want); w16(A5 + 1864, 0xff); w16(A5 + 1866, 0xff); }
        else call(0x33f6);
        playing_song = G.want;
    }
}
void amusic_render(int16_t *out, int n, int rate) {
    if (!amusic_active()) return;
    follow_game();
    const double dt = 1.0 / rate, k = 1.0 - exp(-2.0 * 3.14159265 * 4500.0 / rate);   /* A500 output filter */
    for (int i = 0; i < n; i++) {
        t_vb -= dt; t_cia -= dt;
        if (t_vb <= 0) { t_vb += 1.0 / VB_RATE; call(0x344e); }
        if (t_cia <= 0) { t_cia += 1.0 / CIA_RATE; call(0x34e6); }
        if (failed) return;
        double mix[2] = {0, 0};
        for (int ch = 0; ch < 4; ch++) {
            Voice *v = &vc[ch];
            if (!v->on) continue;
            uint32_t per = v->per < 124 ? 124 : v->per;
            double step = PAULA_CLOCK / per / rate;
            double s = v->s0 + (v->s1 - v->s0) * v->phase;
            mix[(ch == 0 || ch == 3) ? 0 : 1] += s * v->vol;
            v->phase += step;
            while (v->phase >= 1.0) { v->phase -= 1.0; v->s0 = v->s1; v->s1 = voice_fetch(v); }
        }
        double l = mix[0] * 0.7 + mix[1] * 0.3, r = mix[1] * 0.7 + mix[0] * 0.3;
        lp_l += (l - lp_l) * k; lp_r += (r - lp_r) * k;
        int L = out[2 * i] + (int)(lp_l * 2.4), R = out[2 * i + 1] + (int)(lp_r * 2.4);
        out[2 * i] = (int16_t)(L > 32767 ? 32767 : L < -32768 ? -32768 : L);
        out[2 * i + 1] = (int16_t)(R > 32767 ? 32767 : R < -32768 ? -32768 : R);
    }
}
