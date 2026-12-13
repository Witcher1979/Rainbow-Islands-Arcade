#ifndef RBA_MENU_H
#define RBA_MENU_H
#include <stdint.h>

typedef struct {
    int fullscreen;      /* 0 window, 1 fullscreen */
    int res_w, res_h;    /* 0,0 = desktop size (fullscreen) / default window size */
    int aspect;          /* 0 original 4:3, 1 stretch to fill, 2 integer scale */
    int smooth;          /* filter: 0 sharp, 1 smooth, 2 Scale4x, 3 Eagle, 4 CRT scanlines */
    int shader;          /* GPU shader: 0 off, 1 sharp bilinear, 2 CRT, 3 CRT curved */
    int fps;             /* index into FPS_CHOICES (last = match monitor) */
    int motion;          /* 1 = frame blend */
    int runahead;        /* 1 = one frame less input lag */
    int widescreen;      /* side fill: 0 off, 1 decorative border, 2 extended scenery, 3 blurred mirror */
    int music;           /* 0 arcade music, 1 Amiga music */
    int sound;
    int jump_up;         /* 1 = up on the stick also jumps */
    int hdart;           /* 1 = HD art (smooth 4x upscale of every graphic) */
} Settings;

#define FPS_COUNT 4
extern const int FPS_CHOICES[FPS_COUNT];   /* 60, 120, 144, 0 (= match monitor) */
void settings_default(Settings *s);
void settings_load(Settings *s, const char *path);
void settings_save(const Settings *s, const char *path);

void font_draw(uint8_t *rgb, int bw, int bh, int x, int y, const char *txt, uint8_t r, uint8_t g, uint8_t b, int scale);
int  font_width(const char *txt, int scale);
#endif
