#ifndef RBA_SAVES_H
#define RBA_SAVES_H
#include <stdint.h>
#include <time.h>
#define SLOT_COUNT 10
#define SLOT_TW 160
#define SLOT_TH 112
typedef struct { int used; time_t when; int frame; int island; uint8_t thumb[SLOT_TW * SLOT_TH * 3]; } SlotInfo;
int slot_read_info(int slot, SlotInfo *info);
int slot_save(int slot, const uint8_t *frame_rgb_320x224);
int slot_load(int slot);
#endif
