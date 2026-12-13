#ifndef RBA_AMIGA_MUSIC_H
#define RBA_AMIGA_MUSIC_H
/* "Amiga music" setting: the arcade game keeps its own sound effects, and its tunes are replaced by the matching
   tunes of the Amiga version, played by the Amiga game's own music player (its 68000 code, run on a second 68000)
   through an emulated Amiga sound chip (Paula). Needs the player's own Amiga Rainbow Islands (WHDLoad archive). */
#include <stdint.h>
#include <stddef.h>

int  amusic_installed(void);                                   /* data/amiga_game.bin present */
int  amusic_install(const char *lha_or_disk, char *err, size_t errn);   /* 1 = done; else err set */
int  amusic_load(char *err, size_t errn);                      /* load the Amiga program; 1 = ready */
void amusic_enable(int on);                                    /* the MUSIC setting (Amiga = 1) */
int  amusic_active(void);                                      /* enabled and loaded */

void amusic_command(uint8_t arcade_cmd);    /* every sound command the arcade program sends */
uint8_t amusic_mute_mask(void);             /* arcade FM channels to silence (its music channels) */
void amusic_render(int16_t *lr, int n, int rate);   /* add the Amiga music to n stereo samples */
void amusic_reset(void);

/* the part of the state that belongs to the game (which tune it asked for), saved with the machine */
size_t amusic_state_size(void);
void amusic_state_save(uint8_t *p);
void amusic_state_load(const uint8_t *p);

int amusic_song_for(int arcade_cmd);        /* Amiga song number for an arcade tune (0 = none) */
#endif
