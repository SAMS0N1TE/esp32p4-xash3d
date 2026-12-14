#include "display.h"
#include "esp_heap_caps.h"
#include "esp_log.h"

// No display DMA reads the RGB565 buffer between frames.
static uint16_t *pixels;

esp_err_t game_display_init(void)
{
    if (pixels) return ESP_OK;
    pixels = heap_caps_calloc(GAME_WIDTH * GAME_HEIGHT, sizeof(*pixels),
                              MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!pixels) return ESP_ERR_NO_MEM;
    ESP_LOGI("game_display", "Headless %dx%d RGB565, no LCD or PPA", GAME_WIDTH, GAME_HEIGHT);
    return ESP_OK;
}

uint16_t *game_display_buffer(void) { return pixels; }
esp_err_t game_display_present(void) { return ESP_OK; }
esp_err_t game_display_wait_visible(void) { return ESP_OK; }
esp_err_t game_display_brightness(unsigned percent) { return ESP_OK; }
esp_err_t game_display_blank_for_restart(void) { return ESP_OK; }
unsigned game_display_scale_us(void) { return 0; }
