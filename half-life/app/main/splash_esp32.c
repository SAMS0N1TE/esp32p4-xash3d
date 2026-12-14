#include "display.h"
#include "e3d.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "xash_esp32.h"
#include <string.h>

static void draw_text(uint16_t *frame, int y, const char *label, uint16_t ink, int size)
{
    const int x = (GAME_WIDTH - 6 * size * (int)strlen(label)) / 2;
    e3d_text(frame, GAME_WIDTH, GAME_WIDTH, GAME_HEIGHT, x, y, label, ink, size);
}

void xash_splash(void)
{
    static const char *const shark[] = {
        "          /\\           . .",
        "   ____  /  \\__        .  ",
        "_ / __ \\/      \\___       ",
        " /_/  \\__  o      _>  .  ",
        "     /___/`------'     . ",
    };
    const int center = GAME_HEIGHT / 2;
    if (game_display_init() != ESP_OK) return;
    for (unsigned phase = 0; phase < 8; ++phase) {
        uint16_t *frame = game_display_buffer();
        for (int i = 0; i < GAME_WIDTH * GAME_HEIGHT; ++i) frame[i] = 0x00e4;
        for (unsigned row = 0; row < sizeof(shark) / sizeof(*shark); ++row)
            draw_text(frame, center - 46 + 7 * (int)row, shark[row], row == phase % 6 ? 0xafff : 0x1577, 1);
        draw_text(frame, center - 3, "LAKESHARK", 0x97ff, 3);
        draw_text(frame, center + 24, "HALF-LIFE", 0xfd65, 1);
        const int left = GAME_WIDTH / 2 - 62;
        for (int x = 0; x < 124; ++x) {
            int distance = x - 18 * (int)phase;
            frame[(center + 43) * GAME_WIDTH + left + x] =
                distance >= -12 && distance <= 12 ? 0x6ffe : 0x19a9;
        }
        if (game_display_present() != ESP_OK) return;
        if (phase == 0 && (game_display_wait_visible() != ESP_OK ||
                           game_display_brightness(xash_brightness()) != ESP_OK)) return;
        vTaskDelay(pdMS_TO_TICKS(38));
    }
    ESP_LOGI("xash_title", "LakeShark splash presented");
}
