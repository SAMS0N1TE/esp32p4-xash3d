#pragma once
#include "ls_font.h"
#include <stdbool.h>
#include <stdint.h>

/* Active theme palette (16 TUI colours). Set before drawing. */
extern const uint16_t *ui_pal;

void ui_rect(uint16_t *f, int x, int y, int w, int h, uint16_t c);
void ui_hline(uint16_t *f, int x0, int x1, int y, uint16_t c);
void ui_vline(uint16_t *f, int x, int y0, int y1, uint16_t c);
void ui_dotted(uint16_t *f, int x0, int x1, int y, uint16_t c);
void ui_dotted_v(uint16_t *f, int x, int y0, int y1, uint16_t c);
/* Single-line frame with doubled corner ticks. */
void ui_frame_box(uint16_t *f, int x, int y, int w, int h, uint16_t c);
/* Corner brackets around a selected row. */
void ui_brackets(uint16_t *f, int x, int y, int w, int h, uint16_t c);
/* Returns the x after the text. */
int ui_draw_text(uint16_t *f, const ls_font_t *font, int x, int y, const char *text, uint16_t c);
int ui_t11(uint16_t *f, int x, int y, const char *text, uint16_t c);
int ui_t13(uint16_t *f, int x, int y, const char *text, uint16_t c);
uint16_t ui_dim(uint16_t color, unsigned gain);
/* [=======-----] meter, filled cells in the hue. */
void ui_meter(uint16_t *f, int x, int y, int cells, int value, int lo, int hi, uint16_t hue);
void ui_lamp(uint16_t *f, int cx, int cy, bool on, uint16_t c);
/* (A) LABEL chip; returns the x after it. */
int ui_chip(uint16_t *f, int x, int y, const char *button, const char *label, uint16_t c);
/* Xbox face colours: A green, B red, X blue, Y yellow, others neutral. */
uint16_t ui_button_color(char button);
