#include "ui_draw.h"
#include "display.h"
#include <string.h>

/* LakeShark house-style drawing on the app's framebuffer (GAME_WIDTH x GAME_HEIGHT):
   box-drawn frames, ASCII meters, lamps and button chips, shared by the library
   and Half-Life's overlays. */

const uint16_t *ui_pal;

void ui_rect(uint16_t *f, int x, int y, int w, int h, uint16_t c)
{
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > GAME_WIDTH) w = GAME_WIDTH - x;
    if (y + h > GAME_HEIGHT) h = GAME_HEIGHT - y;
    for (int row = y; row < y + h; ++row)
        for (int col = x; col < x + w; ++col) f[row * GAME_WIDTH + col] = c;
}

void ui_hline(uint16_t *f, int x0, int x1, int y, uint16_t c) { ui_rect(f, x0, y, x1 - x0 + 1, 1, c); }
void ui_vline(uint16_t *f, int x, int y0, int y1, uint16_t c) { ui_rect(f, x, y0, 1, y1 - y0 + 1, c); }

void ui_dotted(uint16_t *f, int x0, int x1, int y, uint16_t c)
{
    for (int x = x0; x <= x1; x += 3) ui_rect(f, x, y, 1, 1, c);
}

void ui_dotted_v(uint16_t *f, int x, int y0, int y1, uint16_t c)
{
    for (int y = y0; y <= y1; y += 3) ui_rect(f, x, y, 1, 1, c);
}

/* A box-drawing frame: single line, with doubled corner ticks. */
void ui_frame_box(uint16_t *f, int x, int y, int w, int h, uint16_t c)
{
    ui_hline(f, x, x + w - 1, y, c);
    ui_hline(f, x, x + w - 1, y + h - 1, c);
    ui_vline(f, x, y, y + h - 1, c);
    ui_vline(f, x + w - 1, y, y + h - 1, c);
    ui_hline(f, x + 2, x + 5, y + 2, c);
    ui_vline(f, x + 2, y + 2, y + 5, c);
    ui_hline(f, x + w - 6, x + w - 3, y + 2, c);
    ui_vline(f, x + w - 3, y + 2, y + 5, c);
    ui_hline(f, x + 2, x + 5, y + h - 3, c);
    ui_vline(f, x + 2, y + h - 6, y + h - 3, c);
    ui_hline(f, x + w - 6, x + w - 3, y + h - 3, c);
    ui_vline(f, x + w - 3, y + h - 6, y + h - 3, c);
}

/* Corner brackets around a selected row. */
void ui_brackets(uint16_t *f, int x, int y, int w, int h, uint16_t c)
{
    ui_hline(f, x, x + 4, y, c); ui_vline(f, x, y, y + 3, c);
    ui_hline(f, x + w - 5, x + w - 1, y, c); ui_vline(f, x + w - 1, y, y + 3, c);
    ui_hline(f, x, x + 4, y + h - 1, c); ui_vline(f, x, y + h - 4, y + h - 1, c);
    ui_hline(f, x + w - 5, x + w - 1, y + h - 1, c); ui_vline(f, x + w - 1, y + h - 4, y + h - 1, c);
}

int ui_draw_text(uint16_t *f, const ls_font_t *font, int x, int y, const char *text, uint16_t c)
{
    for (; *text; ++text, x += font->cell_w) {
        if (x >= GAME_WIDTH) continue;
        const ls_font_glyph_t *g = ls_font_glyph(font, *text);
        if (!g) continue;
        const uint8_t *bitmap = font->bitmap + g->bitmap_index;
        int gx = x + g->ofs_x, gy = y + font->cell_h - font->base_line - g->box_h - g->ofs_y;
        for (int row = 0; row < g->box_h; ++row)
            for (int col = 0; col < g->box_w; ++col) {
                int k = row * g->box_w + col;
                unsigned coverage = (k & 1) ? bitmap[k / 2] & 15 : bitmap[k / 2] >> 4;
                if (coverage >= 6 && (unsigned)(gx + col) < GAME_WIDTH && (unsigned)(gy + row) < GAME_HEIGHT)
                    f[(gy + row) * GAME_WIDTH + gx + col] = c;
            }
    }
    return x;
}

int ui_t11(uint16_t *f, int x, int y, const char *text, uint16_t c)
{
    return ui_draw_text(f, &ls_font_mono_11, x, y, text, c);
}

int ui_t13(uint16_t *f, int x, int y, const char *text, uint16_t c)
{
    return ui_draw_text(f, &ls_font_mono_13, x, y, text, c);
}

uint16_t ui_dim(uint16_t color, unsigned gain)
{
    unsigned r = ((color >> 11) & 31) * gain / 16, g = ((color >> 5) & 63) * gain / 16, b = (color & 31) * gain / 16;
    return (uint16_t)((r << 11) | (g << 5) | b);
}

/* ASCII meter: [=======-----] with the filled part in the hue. */
void ui_meter(uint16_t *f, int x, int y, int cells, int value, int lo, int hi, uint16_t hue)
{
    int filled = hi > lo ? (value - lo) * cells / (hi - lo) : 0;
    if (value > lo && filled == 0) filled = 1;
    x = ui_t11(f, x, y, "[", ui_pal[8]);
    for (int i = 0; i < cells; ++i) x = ui_t11(f, x, y, i < filled ? "=" : "-", i < filled ? hue : ui_pal[8]);
    ui_t11(f, x, y, "]", ui_pal[8]);
}

/* A small round lamp: ring always, centre lit when on. */
void ui_lamp(uint16_t *f, int cx, int cy, bool on, uint16_t c)
{
    const int8_t ring[][2] = {{-1,-2},{0,-2},{1,-2},{-2,-1},{2,-1},{-2,0},{2,0},{-2,1},{2,1},{-1,2},{0,2},{1,2}};
    for (size_t i = 0; i < sizeof(ring) / sizeof(*ring); ++i)
        ui_rect(f, cx + ring[i][0], cy + ring[i][1], 1, 1, on ? c : ui_pal[8]);
    if (on) ui_rect(f, cx - 1, cy - 1, 3, 3, c);
}

/* A hint chip: (A) LABEL in the button's colour. */
int ui_chip(uint16_t *f, int x, int y, const char *button, const char *label, uint16_t c)
{
    x = ui_t11(f, x, y, "(", ui_pal[8]);
    x = ui_t11(f, x, y, button, c);
    x = ui_t11(f, x, y, ")", ui_pal[8]);
    x = ui_t11(f, x + 3, y, label, ui_pal[7]);
    return x + 12;
}

uint16_t ui_button_color(char button)
{
    switch (button) {
    case 'A': return ui_pal[10];
    case 'B': return ui_pal[9];
    case 'X': return ui_pal[12];
    case 'Y': return ui_pal[11];
    default: return ui_pal[7];
    }
}
