#ifndef RBA_MACHINE_H
#define RBA_MACHINE_H
/* Taito Rainbow Islands arcade board (1987): 68000 @ 8 MHz, C-Chip (uPD78C11 @ 12 MHz), PC080SN background
   tilemaps, PC090OJ sprites, Z80 + YM2151 sound with the PC060HA command latch. */
#include <stdint.h>
#include <stddef.h>

#define SCREEN_W 320
#define SCREEN_H 224
#define CPU_HZ 8000000
#define FRAME_HZ 60

/* player controls, active high bits (mapped onto the board's active-low inputs) */
enum { IN_LEFT = 1, IN_RIGHT = 2, IN_UP = 4, IN_DOWN = 8, IN_FIRE = 16, IN_JUMP = 32, IN_START = 64, IN_COIN = 128 };

typedef struct {
    int frame;
    uint8_t p1, p2;            /* IN_* bits */
    uint8_t service, tilt;
    uint8_t dswa, dswb;        /* DIP switches as on the board (active low) */
} MachineIO;
extern MachineIO IO;

int  machine_load(const char *rbisland_zip, const char *cchip_bios, const char *cchip_eprom, char *err, size_t errn);
void machine_reset(void);
void machine_run_frame(void);                       /* one 60 Hz frame */
void machine_render(uint8_t *rgb);                  /* SCREEN_W x SCREEN_H RGB24 of the current frame */
void machine_audio(int16_t *lr, int n, int rate);   /* sound for the frame just run */

/* state for analysis / saves */
extern uint16_t VID_PAL[0x800], VID_BG[0x8000], VID_SPR[0x2000];
extern int16_t VID_SCRX[2], VID_SCRY[2]; extern uint16_t VID_CTRL[2];
extern uint8_t CC_RAM[0x2000];
size_t machine_state_save(uint8_t **out);
int    machine_state_load(const uint8_t *d, size_t n);
#endif
