/* Headless runner for the arcade board: run frames, save pictures and sound, print state. */
#include "machine.h"
#include "amiga_music.h"
#include "sound.h"
#include "m68k_rt.h"
#include "hdpack.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
extern uint8_t DEBUG_INA, DEBUG_INB, DEBUG_INC, DEBUG_IND;
int main(int argc, char **argv) {
    if (argc < 4) { fprintf(stderr, "usage: %s rbisland.zip cchip_upd78c11.bin cchip_b22-15.53 [--frames N] [--png DIR --every K] [--coin F] [--start F]\n", argv[0]); return 1; }
    char err[400];
    if (!machine_load(argv[1], argv[2], argv[3], err, sizeof err)) { fprintf(stderr, "%s\n", err); return 1; }
    int state_test = -1; int cmd_at[16], cmd_v[16], ncmd = 0;
    int coin2 = 0, hold = 0, hold_from = 0;
    char press_port = 0; int press_bit = 0, press_at = -1;
    int frames = 600, every = 60; const char *png = NULL, *wav = NULL; int coin = -1, start = -1;
    for (int i = 4; i < argc; i++) {
        if (!strcmp(argv[i], "--frames")) frames = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--png")) png = argv[++i];
        else if (!strcmp(argv[i], "--every")) every = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--coin")) coin = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--start")) start = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--coin2")) coin2 = 1;
        else if (!strcmp(argv[i], "--hold")) { sscanf(argv[++i], "%d@%d", &hold, &hold_from); }
        else if (!strcmp(argv[i], "--wav")) wav = argv[++i];
        else if (!strcmp(argv[i], "--amiga-install")) { if (!amusic_install(argv[++i], err, sizeof err)) { fprintf(stderr, "%s\n", err); return 1; } }
        else if (!strcmp(argv[i], "--amiga")) { if (!amusic_load(err, sizeof err)) { fprintf(stderr, "%s\n", err); return 1; } amusic_enable(1); machine_reset(); }
        else if (!strcmp(argv[i], "--cmd")) { int c, f; sscanf(argv[++i], "%x@%d", &c, &f); cmd_at[ncmd] = f; cmd_v[ncmd++] = c; }
        else if (!strcmp(argv[i], "--state-test")) state_test = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--press")) { sscanf(argv[++i], "%c:%d@%d", &press_port, &press_bit, &press_at); }
    }
    static uint8_t rgb[SCREEN_W * SCREEN_H * 3], rgba[SCREEN_W * SCREEN_H * 4];
    FILE *wf = wav ? fopen(wav, "wb") : NULL; long wn = 0;
    if (wf) fseek(wf, 44, SEEK_SET);
    for (int f = 0; f < frames; f++) {
        IO.p1 = 0;
        if (coin >= 0 && ((f >= coin && f < coin + 6) || (coin2 && f >= coin + 30 && f < coin + 36))) IO.p1 |= IN_COIN;
        if (hold) IO.p1 |= (uint8_t)(f >= hold_from ? hold : 0);
        if (start >= 0 && f >= start && f < start + 6) IO.p1 |= IN_START;
        if (press_at >= 0) {
            int len = getenv("RBA_PRESS_LEN") ? atoi(getenv("RBA_PRESS_LEN")) : 6;
            uint8_t m = (f >= press_at && f < press_at + len) ? (uint8_t)(1 << press_bit) : 0;
            if (press_port == 'A') DEBUG_INA = m; else if (press_port == 'B') DEBUG_INB = m; else if (press_port == 'C') DEBUG_INC = m; else if (press_port == 'D') DEBUG_IND = m;
        }
        if (f == state_test) {                  /* save, run 100 frames, load, run again: both must match */
            uint8_t *s1; size_t n = machine_state_save(&s1);
            for (int k = 0; k < 100; k++) { machine_run_frame(); static int16_t a[1470]; machine_audio(a, 735, 44100); }
            uint8_t *s2; size_t n2 = machine_state_save(&s2);
            if (!machine_state_load(s1, n)) { fprintf(stderr, "state load failed\n"); return 1; }
            for (int k = 0; k < 100; k++) { machine_run_frame(); static int16_t a[1470]; machine_audio(a, 735, 44100); }
            uint8_t *s3; size_t n3 = machine_state_save(&s3);
            fprintf(stderr, "state test: %zu bytes, after reload %s\n", n, n2 == n3 && !memcmp(s2, s3, n2) ? "IDENTICAL" : "DIFFERENT");
            free(s1); free(s2); free(s3);
        }
        for (int c = 0; c < ncmd; c++) if (cmd_at[c] == f) { sound_master_port_w(0); sound_master_comm_w((uint8_t)(cmd_v[c] & 15)); sound_master_comm_w((uint8_t)(cmd_v[c] >> 4)); }
        machine_run_frame();
        if (wf) { static int16_t a[2 * 735]; machine_audio(a, 735, 44100); fwrite(a, 4, 735, wf); wn += 735; }
        if (png && f % every == 0) {
            machine_render(rgb);
            for (int i = 0; i < SCREEN_W * SCREEN_H; i++) { memcpy(rgba + 4 * i, rgb + 3 * i, 3); rgba[4 * i + 3] = 255; }
            char p[512]; snprintf(p, sizeof p, "%s/f%05d.png", png, f); png_write_rgba(p, SCREEN_W, SCREEN_H, rgba);
        }
        if (f % every == 0) fprintf(stderr, "frame %d pc %06x sr %04x\n", f, PC, get_sr());
    }
    if (wf) {
        uint32_t data = (uint32_t)wn * 4, riff = 36 + data, fmt = 16, rate = 44100, br = 44100 * 4; uint16_t pcm = 1, ch = 2, al = 4, bits = 16;
        fseek(wf, 0, SEEK_SET); fwrite("RIFF", 1, 4, wf); fwrite(&riff, 4, 1, wf); fwrite("WAVEfmt ", 1, 8, wf); fwrite(&fmt, 4, 1, wf); fwrite(&pcm, 2, 1, wf); fwrite(&ch, 2, 1, wf);
        fwrite(&rate, 4, 1, wf); fwrite(&br, 4, 1, wf); fwrite(&al, 2, 1, wf); fwrite(&bits, 2, 1, wf); fwrite("data", 1, 4, wf); fwrite(&data, 4, 1, wf); fclose(wf);
    }
    return 0;
}
