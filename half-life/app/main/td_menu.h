#pragma once
#include <stdbool.h>
#include <stdint.h>

enum { TD_LIGHTS=1, TD_CULL=2, TD_HANDS=4, TD_DITHER=8, TD_LIFT=16 };
typedef struct { uint8_t flags, detail, fps; } td_options;
extern td_options td_video;
extern bool td_options_open;
void td_load_options(void);
void td_open_options(void);
void td_edit_options(unsigned keys, bool tap, int x, int y);
void td_draw_options(uint16_t *pixels);
uint16_t *td_background(void);
void td_draw_title(uint16_t *pixels, const uint16_t *background, bool saved, int selected);
