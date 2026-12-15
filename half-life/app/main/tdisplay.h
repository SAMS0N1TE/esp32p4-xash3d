#pragma once
#include "esp_lcd_panel_ops.h"
#include "pad.h"

enum { TD_W = 1232, TD_H = 568, TD_SIDE = 166, TD_TOP = 14,
       TD_VIEW_W = 900, TD_VIEW_H = 540 };
int td_title(char *save, size_t size);
esp_err_t td_power(void);
esp_err_t td_panel(esp_lcd_panel_handle_t *panel);
esp_err_t td_brightness(unsigned percent);
esp_err_t td_touch_init(void);
void td_poll(void);
void td_finish_poll(void);
void td_label(int x, int y, const char *s, int scale, uint16_t color);
void td_clear_text(void);
void td_set_shadow_lift(bool lift);
void td_submit_text(unsigned slot);
void td_draw_text(uint16_t *frame, unsigned slot);
int td_glyph(int x, int y, int ch, int r, int g, int b, int width, int height);
void td_keyboard_init(void);
pad_state td_input(bool menu, bool title, float *yaw, float *pitch);
bool td_pointer(int *x, int *y);
#ifdef LAKESHARK_XASH_DIAGNOSTICS
void td_test_contact(int id, int x, int y);
void td_test_key(unsigned event);
void td_capture_scanout(void);
#endif
