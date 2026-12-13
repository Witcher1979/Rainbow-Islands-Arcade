/* Rainbow Islands Arcade - Windows/SDL2 front end.
   Settings menu, first-run setup (your own rbisland.zip and the two C-Chip files), game with sound, keyboard and
   gamepad, 60 Hz game shown at any refresh rate, filters, HD art, GPU shaders, widescreen side fills, run-ahead,
   save anywhere in 10 slots. */
#ifdef RI_SDL_STUB
#include "sdl_stub.h"
#else
#include <SDL.h>
#endif
#include "machine.h"
#include "menu.h"
#include "saves.h"
#include "platform.h"
#include "filters.h"
#include "gpu.h"
#include "sound.h"
#include "amiga_music.h"
#include <time.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>

static char SETTINGS_FILE[1100];
#define HS 4
static uint8_t rgb[SCREEN_W * SCREEN_H * 3], rgb_prev[SCREEN_W * SCREEN_H * 3], rgb_out[SCREEN_W * SCREEN_H * 3];
static uint8_t rgb_hi[SCREEN_W * HS * SCREEN_H * HS * 3];
static SDL_AudioDeviceID adev;
static FILE *diag_log;

/* ---- sound: one 60 Hz frame of audio per game frame, gently resampled to keep ~80 ms queued ---- */
#define AUDIO_TARGET (735 * 5)
static double DRC_MAX = 0.005;
static int underruns;
static void queue_audio(const int16_t *lr, int n) {
    if (!adev) return;
    uint32_t q = SDL_GetQueuedAudioSize(adev) / 4;
    if (q == 0) underruns++;
    double err = ((double)AUDIO_TARGET - (double)q) / AUDIO_TARGET, ratio = 1.0 + err * DRC_MAX;
    if (ratio > 1.0 + DRC_MAX) ratio = 1.0 + DRC_MAX;
    if (ratio < 1.0 - DRC_MAX) ratio = 1.0 - DRC_MAX;
    static int16_t out[2 * 2048];
    int m = (int)(n * ratio + 0.5); if (m < 2) m = 2; if (m > 2048) m = 2048;
    for (int i = 0; i < m; i++) {
        double pos = (double)i * (n - 1) / (m - 1); int k = (int)pos; double f = pos - k; int k2 = k + 1 < n ? k + 1 : k;
        out[2 * i] = (int16_t)(lr[2 * k] * (1 - f) + lr[2 * k2] * f);
        out[2 * i + 1] = (int16_t)(lr[2 * k + 1] * (1 - f) + lr[2 * k2 + 1] * f);
    }
    SDL_QueueAudio(adev, out, (uint32_t)m * 4);
}

/* ------------------------------------------------------------------ display setup */
typedef struct { int w, h; } Res;
static Res RES[64]; static int nres;
static void add_res(int w, int h) {
    if (w < 640 || h < 480) return;
    for (int i = 0; i < nres; i++) if (RES[i].w == w && RES[i].h == h) return;
    if (nres < 64) { RES[nres].w = w; RES[nres].h = h; nres++; }
}
static void build_res_list(void) {
    nres = 0;
    add_res(0, 0);                                   /* placeholder for "desktop / default" (index 0) */
    RES[0].w = 0; RES[0].h = 0; nres = 1;
    int n = SDL_GetNumDisplayModes(0);
    for (int i = 0; i < n; i++) { SDL_DisplayMode m; if (SDL_GetDisplayMode(0, i, &m) == 0) add_res(m.w, m.h); }
    static const int common[][2] = {{960, 768}, {1280, 720}, {1280, 1024}, {1600, 900}, {1920, 1080},
                                    {2560, 1080}, {2560, 1440}, {3440, 1440}, {3840, 2160}};
    for (size_t i = 0; i < sizeof common / sizeof common[0]; i++) add_res(common[i][0], common[i][1]);
    /* sort (keep index 0) by width then height */
    for (int i = 1; i < nres; i++) for (int j = i + 1; j < nres; j++)
        if (RES[j].w < RES[i].w || (RES[j].w == RES[i].w && RES[j].h < RES[i].h)) { Res t = RES[i]; RES[i] = RES[j]; RES[j] = t; }
}
static int res_index(const Settings *s) {
    for (int i = 0; i < nres; i++) if (RES[i].w == s->res_w && RES[i].h == s->res_h) return i;
    return 0;
}

static void apply_window(SDL_Window *win, const Settings *s) {
    SDL_DisplayMode desk; SDL_GetDesktopDisplayMode(0, &desk);
    int want_hz = FPS_CHOICES[s->fps];
    if (s->fullscreen) {
        int res_differs = s->res_w && s->res_h && (s->res_w != desk.w || s->res_h != desk.h);
        int hz_differs = want_hz && desk.refresh_rate && want_hz != desk.refresh_rate;
        if (res_differs || hz_differs) {                       /* exclusive fullscreen: ask for size and refresh */
            SDL_DisplayMode m, got; memset(&m, 0, sizeof m);
            m.w = s->res_w ? s->res_w : desk.w; m.h = s->res_h ? s->res_h : desk.h; m.refresh_rate = want_hz;
            if (SDL_GetClosestDisplayMode(0, &m, &got)) m = got;
            SDL_SetWindowDisplayMode(win, &m);
            SDL_SetWindowFullscreen(win, SDL_WINDOW_FULLSCREEN);
        } else SDL_SetWindowFullscreen(win, SDL_WINDOW_FULLSCREEN_DESKTOP);
    } else {
        SDL_SetWindowFullscreen(win, 0);
        int w = s->res_w ? s->res_w : 960, h = s->res_h ? s->res_h : 768;
        if (w > desk.w) w = desk.w; if (h > desk.h) h = desk.h;
        SDL_SetWindowSize(win, w, h);
        SDL_SetWindowPosition(win, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED);
    }
}

/* ---- widescreen side fills. out: (2*sw) x 512 RGB; columns [0,sw) = left side, [sw,2sw) = right side,
   two texture rows per original line. 1 = decorative border (own design), 2 = scenery colours carried
   outwards, 3 = blurred mirror of the playfield edges. */
static void sides_render(int mode, const uint8_t *rgb, int sw, uint8_t *out, double secs) {
    int W = 2 * sw;
    static float acc[SCREEN_H][2][3];
    if (mode == 2 || mode == 3) {
        /* per line: the colour near each edge (extend) or a mirrored strip (mirror), then blurred */
        static float img[SCREEN_H][640][3];
        for (int y = 0; y < SCREEN_H; y++) {
            const uint8_t *L = rgb + (size_t)y * 320 * 3;
            for (int side = 0; side < 2; side++) {
                float a[3] = {0, 0, 0};
                for (int i = 0; i < 6; i++) { int x = side ? 319 - i : i; for (int c = 0; c < 3; c++) a[c] += L[3 * x + c] / 6.0f; }
                for (int c = 0; c < 3; c++) acc[y][side][c] = a[c];
            }
            for (int x = 0; x < W; x++) {
                int side = x >= sw, d = side ? x - sw : sw - 1 - x;      /* distance from the playfield edge */
                float t = (float)d / (float)(sw > 1 ? sw - 1 : 1), *o = img[y][x];
                if (mode == 2) {
                    for (int c = 0; c < 3; c++) o[c] = acc[y][side][c] * (1.0f - 0.45f * t);
                } else {
                    int mx = d % 320; mx = side ? 319 - mx : mx;
                    for (int c = 0; c < 3; c++) o[c] = L[3 * mx + c] * (0.55f - 0.25f * t);
                }
            }
        }
        /* blur: vertical then horizontal box blur (stronger for the mirror) */
        int rv = mode == 2 ? 4 : 6, rh = mode == 2 ? 2 : 6;
        static float tmp[SCREEN_H][640][3];
        for (int x = 0; x < W; x++) for (int y = 0; y < SCREEN_H; y++) {
            float a[3] = {0, 0, 0}; int n = 0;
            for (int k = -rv; k <= rv; k++) { int yy = y + k; if (yy < 0 || yy > SCREEN_H - 1) continue; for (int c = 0; c < 3; c++) a[c] += img[yy][x][c]; n++; }
            for (int c = 0; c < 3; c++) tmp[y][x][c] = a[c] / n;
        }
        for (int y = 0; y < SCREEN_H; y++) for (int x = 0; x < W; x++) {
            int side = x >= sw, lo = side ? sw : 0, hi = side ? W - 1 : sw - 1;
            float a[3] = {0, 0, 0}; int n = 0;
            for (int k = -rh; k <= rh; k++) { int xx = x + k; if (xx < lo || xx > hi) continue; for (int c = 0; c < 3; c++) a[c] += tmp[y][xx][c]; n++; }
            for (int r = 0; r < 2; r++) {
                uint8_t *o = out + ((size_t)(2 * y + r) * W + x) * 3;
                for (int c = 0; c < 3; c++) { float v = a[c] / n; o[c] = (uint8_t)(v > 255 ? 255 : v); }
            }
        }
        return;
    }
    /* decorative border: night-blue gradient, a soft seven-colour band along the playfield edge,
       and slowly drifting sparkles */
    static const uint8_t band[7][3] = {{230,60,60},{240,150,40},{240,220,60},{80,200,80},{70,170,230},{60,90,210},{160,80,200}};
    for (int y = 0; y < 2 * SCREEN_H; y++) for (int x = 0; x < W; x++) {
        int side = x >= sw, d = side ? x - sw : sw - 1 - x;
        uint8_t *o = out + ((size_t)y * W + x) * 3;
        float g = (float)y / (2 * SCREEN_H - 1.0f);
        float r = 10 + 14 * g, gg = 14 + 20 * g, b = 50 + 50 * g;
        int bw = sw / 24 + 1;                                         /* band stripe width */
        if (d < 7 * bw + 2) {
            int i = d / bw; if (i > 6) i = 6;
            float f = d >= 7 * bw ? 0.4f : 0.85f;
            r = r * (1 - f) + band[i][0] * f; gg = gg * (1 - f) + band[i][1] * f; b = b * (1 - f) + band[i][2] * f;
        } else {
            unsigned hsh = (unsigned)(x * 73856093u) ^ (unsigned)(((y + (int)(secs * 12)) / 3) * 19349663u);
            if ((hsh % 997) == 0) { r = 230; gg = 230; b = 255; }
        }
        o[0] = (uint8_t)r; o[1] = (uint8_t)gg; o[2] = (uint8_t)b;
    }
}

/* destination rectangle for the 320x224 arcade picture (a 4:3 monitor) inside the output */
static SDL_Rect game_rect(SDL_Renderer *ren, int aspect) {
    int ow, oh; SDL_GetRendererOutputSize(ren, &ow, &oh);
    SDL_Rect r = {0, 0, ow, oh};
    if (aspect == 1) return r;                                  /* stretch */
    if (aspect == 2) {                                          /* integer scale, square pixels */
        int k = ow / 320 < oh / SCREEN_H ? ow / 320 : oh / SCREEN_H; if (k < 1) k = 1;
        r.w = 320 * k; r.h = SCREEN_H * k;
    } else {                                                    /* original 4:3 display */
        r.h = oh; r.w = oh * 4 / 3;
        if (r.w > ow) { r.w = ow; r.h = ow * 3 / 4; }
    }
    r.x = (ow - r.w) / 2; r.y = (oh - r.h) / 2;
    return r;
}

/* Sharp, even scaling to any screen size (4K included): enlarge by the largest whole number with plain pixel
   copies (every pixel the same size), then smooth only the small remaining step to the exact size. Avoids the
   uneven 2-and-3-pixel-wide pixels of a plain nearest stretch, and the blur of a plain smooth stretch. */
static void present_sharp(SDL_Renderer *ren, SDL_Texture *tex, int tw, int th, SDL_Rect dst, int smooth) {
    static SDL_Texture *mid; static int mw, mh; static SDL_Renderer *mren;
    int k = dst.w / tw < dst.h / th ? dst.w / tw : dst.h / th;
    if (smooth || k < 1 || (k * tw == dst.w && k * th == dst.h) || !SDL_RenderTargetSupported(ren)) {
        SDL_SetTextureScaleMode(tex, smooth ? SDL_ScaleModeLinear : SDL_ScaleModeNearest);
        SDL_RenderCopy(ren, tex, NULL, &dst); return;
    }
    if (k == 1) { SDL_SetTextureScaleMode(tex, SDL_ScaleModeLinear); SDL_RenderCopy(ren, tex, NULL, &dst); return; }
    if (!mid || mw != tw * k || mh != th * k || mren != ren) {
        if (mid && mren == ren) SDL_DestroyTexture(mid);
        mid = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET, tw * k, th * k);
        mw = tw * k; mh = th * k; mren = ren;
        if (!mid) { SDL_RenderCopy(ren, tex, NULL, &dst); return; }
    }
    SDL_SetTextureScaleMode(tex, SDL_ScaleModeNearest);
    SDL_SetRenderTarget(ren, mid); SDL_RenderCopy(ren, tex, NULL, NULL); SDL_SetRenderTarget(ren, NULL);
    SDL_SetTextureScaleMode(mid, SDL_ScaleModeLinear);
    SDL_RenderCopy(ren, mid, NULL, &dst);
}




/* ------------------------------------------------------------------ settings menu */
#define MW 480
#define MH 270
static uint8_t mbuf[MW * MH * 3];

enum { M_DISPLAY, M_RES, M_ASPECT, M_FILTER, M_HDART, M_SHADER, M_FPS, M_MOTION, M_RUNAHEAD, M_WIDE, M_MUSIC, M_JUMP, M_SOUND, M_START, M_QUIT, M_COUNT };

static void menu_value(const Settings *s, int item, char *out, size_t n) {
    switch (item) {
    case M_DISPLAY: snprintf(out, n, "%s", s->fullscreen ? "FULLSCREEN" : "WINDOW"); break;
    case M_RES:
        if (!s->res_w) snprintf(out, n, "%s", s->fullscreen ? "DESKTOP" : "960 X 720");
        else snprintf(out, n, "%d X %d", s->res_w, s->res_h);
        break;
    case M_ASPECT: snprintf(out, n, "%s", s->aspect == 0 ? "ORIGINAL 4:3" : s->aspect == 1 ? "STRETCH TO FILL" : "INTEGER SCALE"); break;
    case M_FILTER: { static const char *F[5] = {"SHARP", "SMOOTH", "PIXEL ART (SCALE4X)", "PIXEL ART (EAGLE)", "CRT SCANLINES"};
                     snprintf(out, n, "%s", F[s->smooth >= 0 && s->smooth < 5 ? s->smooth : 0]); break; }
    case M_HDART: snprintf(out, n, "%s", s->hdart ? "ON" : "OFF"); break;
    case M_SHADER: { static const char *G[4] = {"OFF", "SHARP BILINEAR", "CRT", "CRT CURVED"};
                     snprintf(out, n, "%s", G[s->shader >= 0 && s->shader < 4 ? s->shader : 0]); break; }
    case M_FPS:
        if (FPS_CHOICES[s->fps]) snprintf(out, n, "%d FPS%s", FPS_CHOICES[s->fps], s->fps == 0 ? " (ORIGINAL)" : "");
        else snprintf(out, n, "MATCH MONITOR");
        break;
    case M_MOTION: snprintf(out, n, "%s", s->motion ? "FRAME BLEND" : "OFF"); break;
    case M_RUNAHEAD: snprintf(out, n, "%s", s->runahead ? "ON (1 FRAME LESS LAG)" : "OFF"); break;
    case M_WIDE: { static const char *W[4] = {"OFF", "DECORATIVE BORDER", "EXTENDED SCENERY", "BLURRED MIRROR"};
                   snprintf(out, n, "%s", W[s->widescreen >= 0 && s->widescreen < 4 ? s->widescreen : 0]); break; }
    case M_MUSIC: snprintf(out, n, "%s", s->music ? "AMIGA" : "ARCADE"); break;
    case M_JUMP: snprintf(out, n, "%s", s->jump_up ? "BUTTON OR UP" : "JUMP BUTTON (ARCADE)"); break;
    case M_SOUND: snprintf(out, n, "%s", s->sound ? "ON" : "OFF"); break;
    default: out[0] = 0;
    }
}
static const char *LABELS[M_COUNT] = {"DISPLAY", "RESOLUTION", "PICTURE", "FILTER", "HD ART", "GPU SHADER", "FRAME RATE", "SMOOTH MOTION",
                                      "RUN-AHEAD", "WIDESCREEN PLAYFIELD", "MUSIC", "JUMP", "SOUND", "START GAME", "QUIT"};
static const char *HELP[M_COUNT] = {
    "WINDOWED OR FULLSCREEN", "SCREEN OR WINDOW SIZE", "HOW THE 4:3 PICTURE FILLS THE SCREEN",
    "SCALE4X / EAGLE ROUND EDGES; CRT ADDS SCANLINES; SHARP = SQUARE PIXELS",
    "SMOOTH HD VERSION OF EVERY GRAPHIC (ROUNDED, ANTI-ALIASED EDGES)",
    "DRAWN ON THE GRAPHICS CARD: CLEAN SCALING OR A CRT MONITOR LOOK (OPENGL)",
    "THE GAME RUNS AT 60 HZ; 120 AND 144 HZ SHOW EVERY FRAME EVENLY",
    "FRAME BLEND CROSS-FADES BETWEEN FRAMES AT RATES THAT ARE NOT A MULTIPLE OF 60",
    "SHOWS THE GAME ONE FRAME AHEAD SO CONTROLS RESPOND SOONER", "FILLS THE SIDES OF A WIDE SCREEN",
    "ARCADE TUNES, OR THE AMIGA VERSION'S TUNES (NEEDS YOUR AMIGA .LHA)", "UP CAN ALSO JUMP, LIKE THE HOME VERSIONS", "", "PRESS ENTER OR A TO PLAY", ""};

static void menu_draw(const Settings *s, int sel) {
    for (int y = 0; y < MH; y++) for (int x = 0; x < MW; x++) {
        uint8_t *o = mbuf + (y * MW + x) * 3; o[0] = (uint8_t)(8 + y / 12); o[1] = (uint8_t)(10 + y / 10); o[2] = (uint8_t)(40 + y / 5);
    }
    static const uint8_t band[7][3] = {{230,60,60},{240,150,40},{240,220,60},{80,200,80},{70,170,230},{60,90,210},{160,80,200}};
    for (int i = 0; i < 7; i++) for (int y = 40 + i * 2; y < 42 + i * 2; y++) for (int x = 60; x < MW - 60; x++) {
        uint8_t *o = mbuf + (y * MW + x) * 3; o[0] = band[i][0]; o[1] = band[i][1]; o[2] = band[i][2];
    }
    const char *t1 = "RAINBOW ISLANDS";
    font_draw(mbuf, MW, MH, (MW - font_width(t1, 3)) / 2, 12, t1, 255, 255, 255, 3);
    const char *t2 = "ARCADE - NATIVE PC VERSION - SETTINGS";
    font_draw(mbuf, MW, MH, (MW - font_width(t2, 1)) / 2, 58, t2, 170, 190, 230, 1);
    for (int i = 0; i < M_COUNT; i++) {
        int y = 72 + i * 10 + (i >= M_START ? 4 : 0);
        if (i == sel) for (int yy = y - 2; yy < y + 9 && yy < MH; yy++) for (int x = 40; x < MW - 40; x++) { uint8_t *o = mbuf + (yy * MW + x) * 3; o[0] = 40; o[1] = 70; o[2] = 140; }
        if (i >= M_START) { font_draw(mbuf, MW, MH, (MW - font_width(LABELS[i], 1)) / 2, y, LABELS[i], 235, 235, i == M_START ? 120 : 235, 1); continue; }
        font_draw(mbuf, MW, MH, 56, y, LABELS[i], 235, 235, 235, 1);
        char v[64], shown[80]; menu_value(s, i, v, sizeof v); snprintf(shown, sizeof shown, "< %s >", v);
        font_draw(mbuf, MW, MH, MW - 56 - font_width(shown, 1), y, shown, 255, 230, 120, 1);
    }
    if (HELP[sel][0]) font_draw(mbuf, MW, MH, (MW - font_width(HELP[sel], 1)) / 2, MH - 27, HELP[sel], 150, 170, 210, 1);
    const char *keys = "UP/DOWN SELECT   LEFT/RIGHT CHANGE   ENTER START   ESC QUIT";
    font_draw(mbuf, MW, MH, (MW - font_width(keys, 1)) / 2, MH - 14, keys, 120, 140, 180, 1);
}
static void menu_change(Settings *s, int item, int dir) {
    switch (item) {
    case M_DISPLAY: s->fullscreen = !s->fullscreen; break;
    case M_RES: { int i = res_index(s) + dir; if (i < 0) i = nres - 1; if (i >= nres) i = 0; s->res_w = RES[i].w; s->res_h = RES[i].h; break; }
    case M_ASPECT: s->aspect = (s->aspect + 3 + dir) % 3; break;
    case M_FILTER: s->smooth = (s->smooth + 5 + dir) % 5; break;
    case M_HDART: s->hdart = !s->hdart; break;
    case M_SHADER: s->shader = (s->shader + 4 + dir) % 4; break;
    case M_FPS: s->fps = (s->fps + FPS_COUNT + dir) % FPS_COUNT; break;
    case M_MOTION: s->motion = !s->motion; break;
    case M_RUNAHEAD: s->runahead = !s->runahead; break;
    case M_WIDE: s->widescreen = (s->widescreen + 4 + dir) % 4; break;
    case M_MUSIC: s->music = !s->music; break;
    case M_JUMP: s->jump_up = !s->jump_up; break;
    case M_SOUND: s->sound = !s->sound; break;
    }
}

/* returns 1 = start game, 0 = quit */
static int run_menu(SDL_Window *win, SDL_Renderer *ren, SDL_GameController **pad, Settings *s, const char *shot) {
    SDL_Texture *mt = SDL_CreateTexture(ren, SDL_PIXELFORMAT_RGB24, SDL_TEXTUREACCESS_STREAMING, MW, MH);
    int sel = M_START, prev[6] = {0}, result = -1, repeat = 0;
    SDL_SetWindowTitle(win, "Rainbow Islands Arcade - settings");
    while (result < 0) {
        SDL_Event ev; int move = 0, change = 0, act = 0;
        while (SDL_PollEvent(&ev)) {
            if (ev.type == SDL_QUIT) result = 0;
            else if (ev.type == SDL_CONTROLLERDEVICEADDED && !*pad) *pad = SDL_GameControllerOpen(ev.cdevice.which);
            else if (ev.type == SDL_KEYDOWN) {
                int sc = ev.key.keysym.scancode;
                if (sc == 82 || sc == 26) move = -1;
                else if (sc == 81 || sc == 22) move = 1;
                else if (sc == 80 || sc == 4) change = -1;
                else if (sc == 79 || sc == 7) change = 1;
                else if (sc == 40 || sc == 44 || sc == 88) act = 1;
                else if (sc == 41) result = 0;
            }
        }
        if (*pad) {   /* d-pad / stick with edge detection and auto-repeat */
            int ay = SDL_GameControllerGetAxis(*pad, 1), ax = SDL_GameControllerGetAxis(*pad, 0);
            int st[6] = { SDL_GameControllerGetButton(*pad, 11) || ay < -20000, SDL_GameControllerGetButton(*pad, 12) || ay > 20000,
                          SDL_GameControllerGetButton(*pad, 13) || ax < -20000, SDL_GameControllerGetButton(*pad, 14) || ax > 20000,
                          SDL_GameControllerGetButton(*pad, 0) || SDL_GameControllerGetButton(*pad, 6), SDL_GameControllerGetButton(*pad, 1) };
            int any = 0;
            for (int i = 0; i < 4; i++) if (st[i]) { any = 1; if (!prev[i] || repeat > 18) { if (i == 0) move = -1; if (i == 1) move = 1; if (i == 2) change = -1; if (i == 3) change = 1; if (repeat > 18) repeat = 12; } }
            repeat = any ? repeat + 1 : 0;
            if (st[4] && !prev[4]) act = 1;
            for (int i = 0; i < 6; i++) prev[i] = st[i];
        }
        if (move) { sel = (sel + M_COUNT + move) % M_COUNT; }
        if (change && sel < M_START) menu_change(s, sel, change);
        if (act) {
            if (sel == M_START) result = 1;
            else if (sel == M_QUIT) result = 0;
            else if (sel < M_START) menu_change(s, sel, 1);
        }
        menu_draw(s, sel);
        if (shot) {                              /* test aid: save the menu screen and start */
            FILE *f = fopen(shot, "wb");
            if (f) { fprintf(f, "P6\n%d %d\n255\n", MW, MH); fwrite(mbuf, 1, sizeof mbuf, f); fclose(f); }
            result = 1;
        }
        SDL_UpdateTexture(mt, NULL, mbuf, MW * 3);
        SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
        SDL_RenderClear(ren);
        int ow, oh; SDL_GetRendererOutputSize(ren, &ow, &oh);
        SDL_Rect d; d.w = ow; d.h = ow * MH / MW; if (d.h > oh) { d.h = oh; d.w = oh * MW / MH; }
        d.x = (ow - d.w) / 2; d.y = (oh - d.h) / 2;
        SDL_RenderCopy(ren, mt, NULL, &d);
        SDL_RenderPresent(ren);
        SDL_Delay(16);
    }
    SDL_DestroyTexture(mt);
    settings_save(s, SETTINGS_FILE);
    return result;
}





/* ------------------------------------------------------------------ in-game menu (save / load) */
typedef struct { int up, down, left, right, ok, back, quit; } Nav;
static int nav_prev[7], nav_rep;
static Nav nav_poll(SDL_GameController **pad) {
    Nav n; memset(&n, 0, sizeof n);
    SDL_Event ev;
    while (SDL_PollEvent(&ev)) {
        if (ev.type == SDL_QUIT) n.quit = 1;
        else if (ev.type == SDL_CONTROLLERDEVICEADDED && !*pad) *pad = SDL_GameControllerOpen(ev.cdevice.which);
        else if (ev.type == SDL_KEYDOWN) {
            int sc = ev.key.keysym.scancode;
            if (sc == 82 || sc == 26) n.up = 1; else if (sc == 81 || sc == 22) n.down = 1;
            else if (sc == 80 || sc == 4) n.left = 1; else if (sc == 79 || sc == 7) n.right = 1;
            else if (sc == 40 || sc == 44 || sc == 88) n.ok = 1; else if (sc == 41 || sc == 42) n.back = 1;
        }
    }
    if (*pad) {
        int ay = SDL_GameControllerGetAxis(*pad, 1), ax = SDL_GameControllerGetAxis(*pad, 0);
        int st[7] = { SDL_GameControllerGetButton(*pad, 11) || ay < -20000, SDL_GameControllerGetButton(*pad, 12) || ay > 20000,
                      SDL_GameControllerGetButton(*pad, 13) || ax < -20000, SDL_GameControllerGetButton(*pad, 14) || ax > 20000,
                      SDL_GameControllerGetButton(*pad, 0), SDL_GameControllerGetButton(*pad, 1),
                      SDL_GameControllerGetButton(*pad, 4) || SDL_GameControllerGetButton(*pad, 6) };
        int any = st[0] || st[1] || st[2] || st[3];
        int rep = any && nav_rep > 18;
        if (st[0] && (!nav_prev[0] || rep)) n.up = 1;
        if (st[1] && (!nav_prev[1] || rep)) n.down = 1;
        if (st[2] && (!nav_prev[2] || rep)) n.left = 1;
        if (st[3] && (!nav_prev[3] || rep)) n.right = 1;
        if (rep) nav_rep = 12;
        nav_rep = any ? nav_rep + 1 : 0;
        if (st[4] && !nav_prev[4]) n.ok = 1;
        if ((st[5] && !nav_prev[5]) || (st[6] && !nav_prev[6])) n.back = 1;
        for (int i = 0; i < 7; i++) nav_prev[i] = st[i];
    }
    return n;
}

static void fill(int x0, int y0, int w, int h, uint8_t r, uint8_t g, uint8_t b) {
    for (int y = y0; y < y0 + h; y++) for (int x = x0; x < x0 + w; x++) {
        if (x < 0 || y < 0 || x >= MW || y >= MH) continue;
        uint8_t *o = mbuf + (y * MW + x) * 3; o[0] = r; o[1] = g; o[2] = b;
    }
}
static void text_c(int y, const char *t, uint8_t r, uint8_t g, uint8_t b) { font_draw(mbuf, MW, MH, (MW - font_width(t, 1)) / 2, y, t, r, g, b, 1); }
static void fmt_time(int frames, char *o, size_t n) {
    int s = frames / 60;
    if (s >= 3600) snprintf(o, n, "%d:%02d:%02d", s / 3600, s / 60 % 60, s % 60); else snprintf(o, n, "%d:%02d", s / 60, s % 60);
}

enum { P_RESUME, P_SAVE, P_LOAD, P_SETTINGS, P_QUIT, P_COUNT };
static const char *PITEMS[P_COUNT] = {"RESUME", "SAVE GAME", "LOAD GAME", "QUIT TO SETTINGS", "QUIT GAME"};

static void pm_background(const uint8_t *frame) {
    for (int y = 0; y < MH; y++) for (int x = 0; x < MW; x++) {
        int sx = x * 320 / MW, sy = y * SCREEN_H / MH;
        const uint8_t *s = frame + (sy * 320 + sx) * 3; uint8_t *o = mbuf + (y * MW + x) * 3;
        o[0] = (uint8_t)(s[0] / 4); o[1] = (uint8_t)(s[1] / 4); o[2] = (uint8_t)(s[2] / 4 + 10);
    }
}

static void pm_draw(const uint8_t *frame, int mode, int sel, int slot_sel, SlotInfo *slots, const char *status) {
    pm_background(frame);
    if (mode == 0) {
        fill(150, 60, 180, 150, 16, 24, 60);
        text_c(72, "GAME MENU", 255, 255, 255);
        for (int i = 0; i < P_COUNT; i++) {
            int y = 96 + i * 18;
            if (i == sel) fill(158, y - 4, 164, 15, 40, 70, 140);
            text_c(y, PITEMS[i], 235, 235, i == P_RESUME ? 160 : 235);
        }
        if (status && status[0]) text_c(220, status, 140, 230, 140);
        text_c(MH - 14, "ENTER / A SELECT    ESC / B BACK", 120, 140, 180);
        return;
    }
    /* slot list (mode 1 = save, 2 = load, 3 = confirm overwrite) */
    fill(14, 14, MW - 28, MH - 28, 16, 24, 60);
    text_c(22, mode == 2 ? "LOAD GAME" : "SAVE GAME", 255, 255, 255);
    for (int i = 0; i < SLOT_COUNT; i++) {
        int y = 44 + i * 17;
        if (i == slot_sel) fill(22, y - 4, 262, 15, 40, 70, 140);
        char line[64], when[32] = "", pt[16] = "";
        if (slots[i].used) {
            struct tm *tm = localtime(&slots[i].when);
            if (tm) strftime(when, sizeof when, "%d %b %H:%M", tm);
            fmt_time(slots[i].frame, pt, sizeof pt);
            snprintf(line, sizeof line, "%2d  %s  %s", i + 1, when, pt);
        } else snprintf(line, sizeof line, "%2d  - EMPTY -", i + 1);
        uint8_t c = (mode == 2 && !slots[i].used) ? 110 : 235;
        font_draw(mbuf, MW, MH, 30, y, line, c, c, c, 1);
    }
    SlotInfo *si = &slots[slot_sel];
    fill(296, 44, 164, 116, 8, 10, 24);
    if (si->used) {
        for (int y = 0; y < SLOT_TH; y++) memcpy(mbuf + ((46 + y) * MW + 298) * 3, si->thumb + y * SLOT_TW * 3, SLOT_TW * 3);
        char d[48], pt[16]; fmt_time(si->frame, pt, sizeof pt); snprintf(d, sizeof d, "PLAY TIME %s", pt);
        font_draw(mbuf, MW, MH, 298, 184, d, 200, 210, 235, 1);
    } else font_draw(mbuf, MW, MH, 340, 106, "EMPTY", 110, 110, 110, 1);
    if (mode == 3) {
        fill(110, 104, 260, 52, 70, 20, 30);
        char q[48]; snprintf(q, sizeof q, "OVERWRITE SLOT %d ?", slot_sel + 1);
        text_c(116, q, 255, 255, 255);
        text_c(136, "ENTER / A YES    ESC / B NO", 255, 220, 160);
    } else text_c(MH - 24, mode == 2 ? "ENTER / A LOAD    ESC / B BACK" : "ENTER / A SAVE    ESC / B BACK", 120, 140, 180);
}

static void present_mbuf(SDL_Renderer *ren, SDL_Texture *mt) {
    SDL_UpdateTexture(mt, NULL, mbuf, MW * 3);
    SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
    SDL_RenderClear(ren);
    int ow, oh; SDL_GetRendererOutputSize(ren, &ow, &oh);
    SDL_Rect d; d.w = ow; d.h = ow * MH / MW; if (d.h > oh) { d.h = oh; d.w = oh * MW / MH; }
    d.x = (ow - d.w) / 2; d.y = (oh - d.h) / 2;
    SDL_RenderCopy(ren, mt, NULL, &d);
    SDL_RenderPresent(ren);
}

/* returns 0 = resume, 1 = quit to settings, 2 = quit program. Save/load happen inside. */
static int pause_menu(SDL_Renderer *ren, SDL_GameController **pad, const uint8_t *frame, const char *shot) {
    SDL_Texture *mt = SDL_CreateTexture(ren, SDL_PIXELFORMAT_RGB24, SDL_TEXTUREACCESS_STREAMING, MW, MH);
    SlotInfo *slots = calloc(SLOT_COUNT, sizeof(SlotInfo));
    int mode = 0, sel = 0, slot_sel = 0, result = -1; char status[64] = "";
    if (shot && getenv("RBA_PM_MODE")) {                  /* test aid: open directly on a sub-screen */
        mode = atoi(getenv("RBA_PM_MODE")); slot_sel = getenv("RBA_PM_SLOT") ? atoi(getenv("RBA_PM_SLOT")) : 0;
        for (int i = 0; i < SLOT_COUNT; i++) slot_read_info(i, &slots[i]);
    }
    memset(nav_prev, 1, sizeof nav_prev);                /* ignore the button that opened the menu */
    while (result < 0) {
        Nav n = nav_poll(pad);
        if (n.quit) result = 2;
        if (mode == 0) {
            if (n.up) sel = (sel + P_COUNT - 1) % P_COUNT;
            if (n.down) sel = (sel + 1) % P_COUNT;
            if (n.back) result = 0;
            if (n.ok) {
                if (sel == P_RESUME) result = 0;
                else if (sel == P_SETTINGS) result = 1;
                else if (sel == P_QUIT) result = 2;
                else { mode = sel == P_SAVE ? 1 : 2; for (int i = 0; i < SLOT_COUNT; i++) slot_read_info(i, &slots[i]); status[0] = 0; }
            }
        } else if (mode == 3) {
            if (n.back) mode = 1;
            if (n.ok) {
                snprintf(status, sizeof status, slot_save(slot_sel, frame) ? "SAVED TO SLOT %d" : "COULD NOT SAVE TO SLOT %d", slot_sel + 1);
                mode = 0;
            }
        } else {
            if (n.up) slot_sel = (slot_sel + SLOT_COUNT - 1) % SLOT_COUNT;
            if (n.down) slot_sel = (slot_sel + 1) % SLOT_COUNT;
            if (n.back) mode = 0;
            if (n.ok) {
                if (mode == 1) {
                    if (slots[slot_sel].used) mode = 3;
                    else { snprintf(status, sizeof status, slot_save(slot_sel, frame) ? "SAVED TO SLOT %d" : "COULD NOT SAVE TO SLOT %d", slot_sel + 1); mode = 0; }
                } else if (slots[slot_sel].used) {
                    if (slot_load(slot_sel)) result = 0;
                    else { snprintf(status, sizeof status, "SLOT %d COULD NOT BE LOADED", slot_sel + 1); mode = 0; }
                }
            }
        }
        if (result < 0) {
            pm_draw(frame, mode, sel, slot_sel, slots, status);
            if (shot) {
                FILE *f = fopen(shot, "wb");
                if (f) { fprintf(f, "P6\n%d %d\n255\n", MW, MH); fwrite(mbuf, 1, sizeof mbuf, f); fclose(f); }
                result = 0;
            }
            present_mbuf(ren, mt);
            SDL_Delay(16);
        }
    }
    free(slots);
    SDL_DestroyTexture(mt);
    return result;
}





/* ------------------------------------------------------------------ first-run setup */
static void wrap_lines(const char *msg, int y, uint8_t r, uint8_t g, uint8_t b) {
    char line[80]; const char *p = msg;
    while (*p) {
        int n = (int)strlen(p); if (n > 72) { n = 72; while (n > 0 && p[n] != ' ') n--; if (!n) n = 72; }
        memcpy(line, p, (size_t)n); line[n] = 0;
        font_draw(mbuf, MW, MH, (MW - font_width(line, 1)) / 2, y, line, r, g, b, 1);
        y += 11; p += n; while (*p == ' ') p++;
    }
}

/* the three files the game needs, kept in the install folder's data folder */
static const char *NEED[3] = {"rbisland.zip", "cchip_upd78c11.bin", "cchip_b22-15.53"};
static void data_path(int k, char *out, size_t n) { char r[64]; snprintf(r, sizeof r, "data/%s", NEED[k]); ri_path(out, n, r); }
static int have(int k) { char p[1100]; data_path(k, p, sizeof p); return ri_exists(p); }
static int installed(void) { return have(0) && have(1) && have(2); }
static int write_file(const char *p, const uint8_t *d, size_t n) {
    FILE *f = ri_fopen(p, "wb"); if (!f) return 0;
    int ok = fwrite(d, 1, n, f) == n; return fclose(f) == 0 && ok;
}
static uint8_t *read_file(const char *p, size_t *n) {
    FILE *f = ri_fopen(p, "rb"); if (!f) return NULL;
    fseek(f, 0, SEEK_END); long l = ftell(f); fseek(f, 0, SEEK_SET);
    if (l <= 0 || l > (64L << 20)) { fclose(f); return NULL; }
    uint8_t *d = malloc((size_t)l); *n = fread(d, 1, (size_t)l, f); fclose(f); return d;
}
static int looks_like_bios(const uint8_t *d, size_t n) { return n == 0x1000 && d[0] == 0x54 && d[1] == 0xe5 && d[2] == 0x01; }
static int looks_like_eprom(const uint8_t *d, size_t n) { return n == 0x2000 && d[0] == 0x54 && d[1] == 0x93 && d[2] == 0x20; }
/* take whatever a dropped / picked file provides: the arcade ROM set and/or either C-Chip file (also inside zips) */
static int take_file(const char *src, char *msg, size_t mn) {
    char dir[1100]; ri_path(dir, sizeof dir, "data"); ri_mkdir(dir);
    char p[1100]; int got = 0; size_t n; uint8_t *d;
    const char *ext = strrchr(src, '.');
    if (ext && (!strcmp(ext, ".lha") || !strcmp(ext, ".LHA") || !strcmp(ext, ".1") || !strcmp(ext, ".bin"))) {
        char e[300];                                          /* the Amiga version: for the Amiga music setting */
        if (amusic_install(src, e, sizeof e)) { snprintf(msg, mn, "AMIGA MUSIC IS READY"); return 1; }
        if (strcmp(ext, ".bin")) {
            snprintf(msg, mn, "%s", e); for (char *c = msg; *c; c++) if (*c >= 'a' && *c <= 'z') *c = (char)(*c - 32);
            return 0;
        }
    }
    if (ext && (!strcmp(ext, ".zip") || !strcmp(ext, ".ZIP"))) {
        if ((d = zip_read(src, "b22-10-1.19", &n))) {        /* the arcade ROM set: keep the whole zip */
            free(d);
            size_t zn; uint8_t *z = read_file(src, &zn);
            data_path(0, p, sizeof p); if (z && write_file(p, z, zn)) got++;
            free(z);
        }
        if ((d = zip_read(src, "cchip_upd78c11.bin", &n))) { if (looks_like_bios(d, n)) { data_path(1, p, sizeof p); got += write_file(p, d, n); } free(d); }
        if ((d = zip_read(src, "cchip_b22-15.53", &n))) { if (looks_like_eprom(d, n)) { data_path(2, p, sizeof p); got += write_file(p, d, n); } free(d); }
    } else if ((d = read_file(src, &n))) {
        if (looks_like_bios(d, n)) { data_path(1, p, sizeof p); got += write_file(p, d, n); }
        else if (looks_like_eprom(d, n)) { data_path(2, p, sizeof p); got += write_file(p, d, n); }
        free(d);
    }
    if (!got) snprintf(msg, mn, "THAT FILE IS NOT ONE OF THE FILES THE GAME USES");
    else msg[0] = 0;
    return got;
}
static void install_draw(const char *status, int kind) {
    for (int y = 0; y < MH; y++) for (int x = 0; x < MW; x++) {
        uint8_t *o = mbuf + (y * MW + x) * 3; o[0] = (uint8_t)(8 + y / 12); o[1] = (uint8_t)(10 + y / 10); o[2] = (uint8_t)(40 + y / 5);
    }
    const char *t1 = "RAINBOW ISLANDS";
    font_draw(mbuf, MW, MH, (MW - font_width(t1, 3)) / 2, 14, t1, 255, 255, 255, 3);
    const char *t2 = "ARCADE - FIRST-TIME SETUP";
    font_draw(mbuf, MW, MH, (MW - font_width(t2, 1)) / 2, 52, t2, 170, 190, 230, 1);
    wrap_lines("THIS PROGRAM CONTAINS NO GAME DATA. IT NEEDS YOUR OWN ARCADE FILES:", 74, 220, 225, 240);
    static const char *DESC[3] = {"RBISLAND.ZIP  (THE ARCADE ROM SET)", "CCHIP_UPD78C11.BIN  (C-CHIP START-UP ROM)", "CCHIP_B22-15.53  (C-CHIP PROGRAM)"};
    for (int k = 0; k < 3; k++) {
        char line[96]; snprintf(line, sizeof line, "%s  %s", have(k) ? "FOUND  " : "NEEDED ", DESC[k]);
        font_draw(mbuf, MW, MH, 70, 98 + k * 14, line, have(k) ? 140 : 255, have(k) ? 235 : 230, have(k) ? 140 : 120, 1);
    }
    {
        char line[96]; int ok = amusic_installed();
        snprintf(line, sizeof line, "%s  AMIGA RAINBOW ISLANDS .LHA  (OPTIONAL: AMIGA MUSIC)", ok ? "FOUND  " : "       ");
        font_draw(mbuf, MW, MH, 70, 98 + 3 * 14 + 2, line, ok ? 140 : 160, ok ? 235 : 170, ok ? 140 : 200, 1);
    }
#ifdef _WIN32
    wrap_lines("PRESS ENTER OR A TO CHOOSE A FILE, OR DRAG FILES ONTO THIS WINDOW (ZIPS ARE SEARCHED TOO)", 166, 220, 225, 240);
#else
    wrap_lines("DRAG THE FILES ONTO THIS WINDOW, OR START THE GAME WITH THEIR PATHS", 166, 220, 225, 240);
#endif
    if (status && status[0]) {
        uint8_t r = kind == 1 ? 255 : 140, g = kind == 1 ? 120 : 235, b = kind == 1 ? 120 : 140;
        wrap_lines(status, 196, r, g, b);
    }
    const char *keys = "ESC QUIT";
    font_draw(mbuf, MW, MH, (MW - font_width(keys, 1)) / 2, MH - 14, keys, 120, 140, 180, 1);
}
static int run_installer(SDL_Window *win, SDL_Renderer *ren, SDL_GameController **pad, char **initial, int ninitial, const char *shot) {
    SDL_Texture *mt = SDL_CreateTexture(ren, SDL_PIXELFORMAT_RGB24, SDL_TEXTUREACCESS_STREAMING, MW, MH);
    SDL_SetWindowTitle(win, "Rainbow Islands Arcade - setup");
    char status[300] = ""; int kind = 0, result = -1;
    for (int i = 0; i < ninitial; i++) { char m[200]; take_file(initial[i], m, sizeof m); }
    memset(nav_prev, 1, sizeof nav_prev);
    while (result < 0) {
        if (installed() && !shot) {
            char e[400];
            char p0[1100], p1[1100], p2[1100]; data_path(0, p0, sizeof p0); data_path(1, p1, sizeof p1); data_path(2, p2, sizeof p2);
            if (machine_load(p0, p1, p2, e, sizeof e)) {
                install_draw("ALL FILES FOUND - STARTING THE GAME", 3); present_mbuf(ren, mt);
                if (!shot) SDL_Delay(900);
                result = 1; break;
            }
            snprintf(status, sizeof status, "%s", e); for (char *c = status; *c; c++) if (*c >= 'a' && *c <= 'z') *c = (char)(*c - 32);
            kind = 1;
            for (int k = 0; k < 3; k++) { char p[1100]; data_path(k, p, sizeof p); ri_remove(p); }
        }
        char src[1100] = "";
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            if (ev.type == SDL_QUIT) result = 0;
            else if (ev.type == SDL_DROPFILE) { snprintf(src, sizeof src, "%s", ev.drop.file); SDL_free(ev.drop.file); }
            else if (ev.type == SDL_CONTROLLERDEVICEADDED && !*pad) *pad = SDL_GameControllerOpen(ev.cdevice.which);
            else if (ev.type == SDL_KEYDOWN) {
                int sc = ev.key.keysym.scancode;
                if (sc == 41) result = 0;
                else if (sc == 40 || sc == 44 || sc == 88) { if (!ri_pick_file(src, sizeof src)) src[0] = 0; }
            }
        }
        if (*pad) { int a = SDL_GameControllerGetButton(*pad, 0); if (a && !nav_prev[4] && !ri_pick_file(src, sizeof src)) src[0] = 0; nav_prev[4] = a; }
        if (src[0]) { if (take_file(src, status, sizeof status)) kind = 3; else kind = 1; }
        if (result < 0) {
            install_draw(status, kind);
            if (shot) { FILE *f = fopen(shot, "wb"); if (f) { fprintf(f, "P6\n%d %d\n255\n", MW, MH); fwrite(mbuf, 1, sizeof mbuf, f); fclose(f); } result = 0; }
            present_mbuf(ren, mt);
            SDL_Delay(16);
        }
    }
    SDL_DestroyTexture(mt);
    return result;
}

/* ------------------------------------------------------------------ Amiga music setup (first time MUSIC = AMIGA) */
static void amiga_draw(const char *status, int kind) {
    for (int y = 0; y < MH; y++) for (int x = 0; x < MW; x++) {
        uint8_t *o = mbuf + (y * MW + x) * 3; o[0] = (uint8_t)(8 + y / 12); o[1] = (uint8_t)(10 + y / 10); o[2] = (uint8_t)(40 + y / 5);
    }
    const char *t1 = "AMIGA MUSIC";
    font_draw(mbuf, MW, MH, (MW - font_width(t1, 3)) / 2, 14, t1, 255, 255, 255, 3);
    wrap_lines("THE AMIGA TUNES ARE PLAYED BY THE AMIGA GAME'S OWN MUSIC PLAYER, SO THEY COME FROM YOUR AMIGA RAINBOW ISLANDS: "
               "THE WHDLOAD ARCHIVE (.LHA), THE SAME FILE THE AMIGA PC VERSION USES. IT IS ONLY NEEDED ONCE.", 62, 220, 225, 240);
#ifdef _WIN32
    wrap_lines("PRESS ENTER OR A TO CHOOSE IT, OR DRAG IT ONTO THIS WINDOW", 130, 255, 230, 120);
#else
    wrap_lines("DRAG IT ONTO THIS WINDOW", 130, 255, 230, 120);
#endif
    if (status && status[0]) wrap_lines(status, 170, kind == 1 ? 255 : 140, kind == 1 ? 120 : 235, kind == 1 ? 120 : 140);
    const char *keys = "ESC PLAY WITH THE ARCADE MUSIC";
    font_draw(mbuf, MW, MH, (MW - font_width(keys, 1)) / 2, MH - 14, keys, 120, 140, 180, 1);
}
/* 1 = the Amiga music is set up, 0 = use the arcade music this time */
static int run_amiga_setup(SDL_Window *win, SDL_Renderer *ren, SDL_GameController **pad) {
    SDL_Texture *mt = SDL_CreateTexture(ren, SDL_PIXELFORMAT_RGB24, SDL_TEXTUREACCESS_STREAMING, MW, MH);
    SDL_SetWindowTitle(win, "Rainbow Islands Arcade - Amiga music");
    char status[300] = ""; int kind = 0, result = -1;
    memset(nav_prev, 1, sizeof nav_prev);
    while (result < 0) {
        char src[1100] = ""; SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            if (ev.type == SDL_QUIT) result = 0;
            else if (ev.type == SDL_DROPFILE) { snprintf(src, sizeof src, "%s", ev.drop.file); SDL_free(ev.drop.file); }
            else if (ev.type == SDL_KEYDOWN) {
                int sc = ev.key.keysym.scancode;
                if (sc == 41) result = 0;
                else if (sc == 40 || sc == 44 || sc == 88) { if (!ri_pick_file(src, sizeof src)) src[0] = 0; }
            }
        }
        if (*pad) {
            int a = SDL_GameControllerGetButton(*pad, 0), b = SDL_GameControllerGetButton(*pad, 1);
            if (a && !nav_prev[4] && !ri_pick_file(src, sizeof src)) src[0] = 0;
            if (b && !nav_prev[5]) result = 0;
            nav_prev[4] = a; nav_prev[5] = b;
        }
        if (src[0]) {
            char e[300];
            if (amusic_install(src, e, sizeof e)) {
                amiga_draw("AMIGA MUSIC IS READY", 3); present_mbuf(ren, mt); SDL_Delay(900); result = 1; break;
            }
            snprintf(status, sizeof status, "%s", e); for (char *c = status; *c; c++) if (*c >= 'a' && *c <= 'z') *c = (char)(*c - 32);
            kind = 1;
        }
        if (result < 0) { amiga_draw(status, kind); present_mbuf(ren, mt); SDL_Delay(16); }
    }
    SDL_DestroyTexture(mt);
    SDL_SetWindowTitle(win, "Rainbow Islands Arcade");
    return result;
}
/* the Amiga PC version already installed on this computer: take its copy */
static void amiga_autodetect(void) {
    if (amusic_installed()) return;
    char *pp = SDL_GetPrefPath("RainbowIslandsNative", "RainbowIslands");
    if (pp) {
        char p[1100], e[300]; snprintf(p, sizeof p, "%sdata/game_1000.bin", pp); SDL_free(pp);
        if (ri_exists(p)) amusic_install(p, e, sizeof e);
    }
}

/* ------------------------------------------------------------------ main */
int main(int argc, char **argv) {
    const char *shot = NULL, *install_shot = NULL; char *drop[8]; int ndrop = 0;
    int max_frames = 0, no_menu = 0, reinstall = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--no-menu")) no_menu = 1;
        else if (!strcmp(argv[i], "--reinstall")) reinstall = 1;
        else if (!strcmp(argv[i], "--frames") && i + 1 < argc) max_frames = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--menu-screenshot") && i + 1 < argc) shot = argv[++i];
        else if (!strcmp(argv[i], "--install-screenshot") && i + 1 < argc) install_shot = argv[++i];
        else if (argv[i][0] != '-' && ndrop < 8) drop[ndrop++] = argv[i];      /* files dropped on the exe */
    }
#ifndef _WIN32
    SDL_SetMainReady();
#endif
    SDL_SetHint("SDL_WINDOWS_DPI_AWARENESS", "permonitorv2");
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_TIMER | SDL_INIT_GAMECONTROLLER | SDL_INIT_AUDIO) != 0) { fprintf(stderr, "SDL_Init: %s\n", SDL_GetError()); return 1; }
    {   /* install folder: portable (a data folder next to the exe), developer (./data) or the user's profile */
        char probe[1100]; char *bp = SDL_GetBasePath();
        if (bp) snprintf(probe, sizeof probe, "%sdata/rbisland.zip", bp);
        if (bp && ri_exists(probe)) snprintf(RI_BASE, sizeof RI_BASE, "%s", bp);
        else if (ri_exists("data/rbisland.zip")) RI_BASE[0] = 0;
        else { char *pp = SDL_GetPrefPath("RainbowIslandsArcade", "RainbowIslandsArcade"); if (pp) { snprintf(RI_BASE, sizeof RI_BASE, "%s", pp); SDL_free(pp); } }
        if (bp) SDL_free(bp);
    }
    ri_path(SETTINGS_FILE, sizeof SETTINGS_FILE, "settings.txt");
    Settings S; settings_default(&S); settings_load(&S, SETTINGS_FILE);
    build_res_list();
    SDL_Window *win = SDL_CreateWindow("Rainbow Islands Arcade", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, 960, 720, SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI);
    if (!win) { fprintf(stderr, "SDL_CreateWindow: %s\n", SDL_GetError()); return 1; }
    SDL_Renderer *ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_ACCELERATED);
    if (!ren) ren = SDL_CreateRenderer(win, -1, 0);
    if (!ren) { fprintf(stderr, "SDL_CreateRenderer: %s\n", SDL_GetError()); return 1; }
    SDL_GameController *pad = NULL;
    for (int i = 0; i < SDL_NumJoysticks(); i++) if (SDL_IsGameController(i)) { pad = SDL_GameControllerOpen(i); break; }

    if (reinstall) for (int k = 0; k < 3; k++) { char p[1100]; data_path(k, p, sizeof p); ri_remove(p); }
    {
        char p0[1100], p1[1100], p2[1100], e[400]; data_path(0, p0, sizeof p0); data_path(1, p1, sizeof p1); data_path(2, p2, sizeof p2);
        if (install_shot || ndrop || !installed() || !machine_load(p0, p1, p2, e, sizeof e)) {
            if (!run_installer(win, ren, &pad, drop, ndrop, install_shot)) { SDL_Quit(); return 0; }
        }
    }
    { char p[1100]; ri_path(p, sizeof p, "log.txt"); diag_log = ri_fopen(p, "w"); }

    int running = 1;
    while (running) {
        if (!no_menu && !run_menu(win, ren, &pad, &S, shot)) break;
        no_menu = 0;
        apply_window(win, &S);
        static int gpu_ok = 0; static char gpu_err[512];
        if (S.shader) {
            SDL_RendererInfo ri; SDL_GetRendererInfo(ren, &ri);
            if (strcmp(ri.name, "opengl")) {
                SDL_DestroyRenderer(ren);
                SDL_SetHint("SDL_RENDER_DRIVER", "opengl");
                ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_ACCELERATED);
                if (!ren) { SDL_SetHint("SDL_RENDER_DRIVER", ""); ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_ACCELERATED); }
                if (!ren) ren = SDL_CreateRenderer(win, -1, 0);
                if (!ren) return 1;
            }
            gpu_ok = gpu_init(ren, gpu_err, sizeof gpu_err);
        }
        int hi = S.smooth >= 2 || S.hdart;                           /* the 4x picture */
        int filt = S.hdart ? FILTER_HD : S.smooth >= 2 ? S.smooth : FILTER_NEAREST;
        SDL_Texture *tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_RGB24, SDL_TEXTUREACCESS_STREAMING, hi ? SCREEN_W * HS : SCREEN_W, hi ? SCREEN_H * HS : SCREEN_H);
        SDL_Texture *side_tex = NULL; int side_w = 0;
        if (S.music) {
            amiga_autodetect();
            if (!amusic_installed() && !run_amiga_setup(win, ren, &pad)) S.music = 0;
            char e[300];
            if (S.music && !amusic_load(e, sizeof e)) { if (diag_log) fprintf(diag_log, "amiga music: %s\n", e); S.music = 0; }
        }
        amusic_enable(S.music);
        machine_reset();
        adev = 0;
        if (S.sound) {
            SDL_AudioSpec want, have; memset(&want, 0, sizeof want);
            want.freq = 44100; want.format = AUDIO_S16SYS; want.channels = 2; want.samples = 1024;
            adev = SDL_OpenAudioDevice(NULL, 0, &want, &have, 0);
            if (adev && have.freq == 44100 && have.channels == 2 && have.format == AUDIO_S16SYS) {
                static int16_t silence[AUDIO_TARGET * 2]; SDL_QueueAudio(adev, silence, sizeof silence); SDL_PauseAudioDevice(adev, 0);
            } else { if (adev) SDL_CloseAudioDevice(adev); adev = 0; }
        }
        SDL_DisplayMode cur; int mon_hz = 60;
        if (SDL_GetCurrentDisplayMode(0, &cur) == 0 && cur.refresh_rate > 0) mon_hz = cur.refresh_rate;
        int hz = FPS_CHOICES[S.fps] ? FPS_CHOICES[S.fps] : mon_hz;
        /* a 60, 120, 180 or 240 Hz display: lock the game to the display (exactly one game frame every 1, 2, 3 or 4
           refreshes), so motion is perfectly even; the sound is kept in step by the gentle resampling */
        int lock_k = 0;
        { int k = (mon_hz + 30) / 60; if (k >= 1 && abs(mon_hz - 60 * k) <= 1) lock_k = k; }
        int vsync = lock_k || (hz >= mon_hz - 1 && hz <= mon_hz + 1);
        SDL_RenderSetVSync(ren, vsync);
        uint64_t freq = SDL_GetPerformanceFrequency(), t_last = SDL_GetPerformanceCounter(), t_present = t_last;
        const uint64_t game_ticks = freq / 60, present_ticks = freq / (uint64_t)hz;
        uint64_t acc = 0; int64_t acc_s = 0; int present_n = 0;
        int paused = 0, playing = 1, frames = 0, auto_start = -1;
        uint8_t keys_p1 = 0, keys_sys = 0;
        if (diag_log) { fprintf(diag_log, "start: %dx%d hz %d (monitor %d) vsync %d locked %d hd %d filter %d\n", S.res_w, S.res_h, hz, mon_hz, vsync, lock_k, S.hdart, S.smooth); fflush(diag_log); }
        int need_render = 1;
        while (playing) {
            SDL_Event ev; int open_menu = 0;
            while (SDL_PollEvent(&ev)) {
                if (ev.type == SDL_QUIT) { playing = 0; running = 0; }
                else if (ev.type == SDL_CONTROLLERDEVICEADDED && !pad) pad = SDL_GameControllerOpen(ev.cdevice.which);
                else if (ev.type == SDL_KEYDOWN || ev.type == SDL_KEYUP) {
                    int down = ev.type == SDL_KEYDOWN, sc = ev.key.keysym.scancode; uint8_t bit = 0, sbit = 0;
                    if (down && sc == 41) { open_menu = 1; continue; }
                    if (down && !ev.key.repeat && (sc == 68 || (sc == 40 && (ev.key.keysym.mod & 0x0300)))) {
                        S.fullscreen = !S.fullscreen; apply_window(win, &S); settings_save(&S, SETTINGS_FILE); continue;
                    }
                    if (down && !ev.key.repeat && sc == 19) { paused = !paused; continue; }
                    switch (sc) {
                    case 80: case 4: bit = IN_LEFT; break;            /* left / A */
                    case 79: case 7: bit = IN_RIGHT; break;           /* right / D */
                    case 82: case 26: bit = IN_UP; break;             /* up / W */
                    case 81: case 22: bit = IN_DOWN; break;           /* down / S */
                    case 29: case 224: case 228: bit = IN_FIRE; break;          /* Z, Ctrl: rainbow */
                    case 27: case 44: case 226: case 230: bit = IN_JUMP; break;  /* X, Space, Alt: jump */
                    case 34: case 6: sbit = 1; break;                 /* 5 / C: coin */
                    case 30: sbit = 2; break;                         /* 1: start player 1 */
                    case 31: sbit = 4; break;                         /* 2: start player 2 */
                    case 40: if (down && !ev.key.repeat) auto_start = 0; break;   /* Enter: coin + start */
                    }
                    if (bit) { if (down) keys_p1 |= bit; else keys_p1 &= (uint8_t)~bit; }
                    if (sbit) { if (down) keys_sys |= sbit; else keys_sys &= (uint8_t)~sbit; }
                }
            }
            uint8_t pad_p1 = 0; int pad_start = 0, pad_coin = 0;
            if (pad) {
                int ax = SDL_GameControllerGetAxis(pad, 0), ay = SDL_GameControllerGetAxis(pad, 1);
                if (SDL_GameControllerGetButton(pad, 13) || ax < -16000) pad_p1 |= IN_LEFT;
                if (SDL_GameControllerGetButton(pad, 14) || ax > 16000) pad_p1 |= IN_RIGHT;
                if (SDL_GameControllerGetButton(pad, 11) || ay < -16000) pad_p1 |= IN_UP;
                if (SDL_GameControllerGetButton(pad, 12) || ay > 16000) pad_p1 |= IN_DOWN;
                if (SDL_GameControllerGetButton(pad, 0) || SDL_GameControllerGetButton(pad, 2)) pad_p1 |= IN_FIRE;
                if (SDL_GameControllerGetButton(pad, 1) || SDL_GameControllerGetButton(pad, 3)) pad_p1 |= IN_JUMP;
                static int prev_start; pad_start = SDL_GameControllerGetButton(pad, 6);
                if (pad_start && !prev_start) auto_start = 0;
                prev_start = pad_start;
                pad_coin = SDL_GameControllerGetButton(pad, 4);
                if (SDL_GameControllerGetButton(pad, 4) && SDL_GameControllerGetButton(pad, 6)) open_menu = 1;
                static int prev_back; int back = SDL_GameControllerGetButton(pad, 4);
                if (back && !prev_back && !pad_start) open_menu = 1;
                prev_back = back;
            }
            if (open_menu) {
                if (adev) SDL_PauseAudioDevice(adev, 1);
                int r = pause_menu(ren, &pad, rgb, NULL);
                if (r == 1) playing = 0; else if (r == 2) { playing = 0; running = 0; }
                if (adev) { SDL_ClearQueuedAudio(adev); static int16_t sil[AUDIO_TARGET * 2]; SDL_QueueAudio(adev, sil, sizeof sil); SDL_PauseAudioDevice(adev, 0); }
                t_last = SDL_GetPerformanceCounter(); acc = 0; need_render = 1;
                continue;
            }
            uint8_t p1 = keys_p1 | pad_p1;
            if (S.jump_up && (p1 & IN_UP)) p1 |= IN_JUMP;
            /* Enter / pad Start: a coin, then the 1-player start a moment later */
            if (auto_start >= 0) {
                if (auto_start < 6) p1 |= IN_COIN;
                else if (auto_start >= 20 && auto_start < 26) p1 |= IN_START;
                if (++auto_start > 26) auto_start = -1;
            }
            if (keys_sys & 1 || pad_coin) p1 |= IN_COIN;
            if (keys_sys & 2) p1 |= IN_START;
            IO.p1 = p1; IO.p2 = (keys_sys & 4) ? IN_START : 0;

            uint64_t now = SDL_GetPerformanceCounter();
            int run_n = 0;
            if (!paused) {
                if (lock_k) {
                    const int64_t gt = (int64_t)game_ticks;
                    acc_s += (int64_t)(now - t_last);
                    if (acc_s > 2 * gt) acc_s = 2 * gt;
                    if (++present_n >= lock_k && acc_s >= gt / 2) { present_n = 0; acc_s -= gt; run_n = 1; }
                    if (acc_s < -2 * gt) acc_s = -2 * gt;
                } else {
                    acc += now - t_last;
                    if (acc > game_ticks * 4) acc = game_ticks * 4;
                    while (acc >= game_ticks) { acc -= game_ticks; run_n++; }
                }
                for (int rn = 0; rn < run_n; rn++) {
                    memcpy(rgb_prev, rgb, sizeof rgb);
                    machine_run_frame(); frames++;
                    static int16_t a[2 * 735]; machine_audio(a, 735, 44100); queue_audio(a, 735);
                    if (S.runahead) {                       /* show the next frame with the same input */
                        uint8_t *snap; size_t n = machine_state_save(&snap);
                        machine_run_frame(); machine_render(rgb);
                        machine_state_load(snap, n); free(snap);
                    } else machine_render(rgb);
                    need_render = 1;
                    if (max_frames && frames >= max_frames) { playing = 0; running = 0; }
                }
            }
            t_last = now;
            double t = (paused || lock_k) ? 1.0 : (double)acc / game_ticks;

            /* ---- picture ---- */
            const uint8_t *show = rgb; int show_w = SCREEN_W, show_h = SCREEN_H;
            if (S.motion && !paused) {
                int w = (int)(t * 256);
                for (size_t i = 0; i < sizeof rgb; i++) rgb_out[i] = (uint8_t)((rgb_prev[i] * (256 - w) + rgb[i] * w) >> 8);
                show = rgb_out; need_render = 1;
            }
            if (hi) { if (need_render) filter_4x(filt, show, SCREEN_W, SCREEN_H, rgb_hi); show = rgb_hi; show_w = SCREEN_W * HS; show_h = SCREEN_H * HS; }
            need_render = 0;
            SDL_UpdateTexture(tex, NULL, show, show_w * 3);
            SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
            SDL_RenderClear(ren);
            SDL_Rect dst = game_rect(ren, S.aspect);
            if (S.widescreen && dst.x > 0) {
                int sw = (dst.x * 320 + dst.w - 1) / dst.w + 1; if (sw > 320) sw = 320;
                if (!side_tex || side_w != sw) {
                    if (side_tex) SDL_DestroyTexture(side_tex);
                    SDL_SetHint("SDL_RENDER_SCALE_QUALITY", "1");
                    side_tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_RGB24, SDL_TEXTUREACCESS_STREAMING, sw * 2, SCREEN_H * 2);
                    side_w = sw;
                }
                static uint8_t side_rgb[2 * 320 * 2 * SCREEN_H * 3];
                sides_render(S.widescreen, rgb, sw, side_rgb, (double)SDL_GetPerformanceCounter() / (double)SDL_GetPerformanceFrequency());
                SDL_UpdateTexture(side_tex, NULL, side_rgb, sw * 2 * 3);
                SDL_Rect sl = {0, 0, sw, SCREEN_H * 2}, sr = {sw, 0, sw, SCREEN_H * 2};
                int pxw = dst.w * sw / 320;
                SDL_Rect dl = {dst.x - pxw, dst.y, pxw, dst.h}, dr = {dst.x + dst.w, dst.y, pxw, dst.h};
                SDL_RenderCopy(ren, side_tex, &sl, &dl);
                SDL_RenderCopy(ren, side_tex, &sr, &dr);
            }
            if (!(S.shader && gpu_ok && gpu_draw(ren, tex, show_w, show_h, dst, S.shader)))
                present_sharp(ren, tex, show_w, show_h, dst, S.smooth == 1);
            SDL_RenderPresent(ren);
            if (!vsync) {                                   /* pace to the chosen rate */
                t_present += present_ticks;
                uint64_t n2 = SDL_GetPerformanceCounter();
                if (t_present > n2) { uint64_t wait = (t_present - n2) * 1000 / freq; if (wait > 1) SDL_Delay((uint32_t)(wait - 1)); while (SDL_GetPerformanceCounter() < t_present) {} }
                else t_present = n2;
            }
        }
        if (adev) { SDL_CloseAudioDevice(adev); adev = 0; }
        if (side_tex) SDL_DestroyTexture(side_tex);
        SDL_DestroyTexture(tex);
    }
    if (diag_log) fclose(diag_log);
    SDL_Quit();
    return 0;
}
