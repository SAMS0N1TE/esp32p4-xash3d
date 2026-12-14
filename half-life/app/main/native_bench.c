#include "bsp30.h"
#include "display.h"
#include "driver/uart.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "xash_esp32.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *const tag = "native_bench";

typedef struct {
    char map[32];
    float eye[3];
    float pitch, yaw, roll, fov_x, fov_y;
} benchmark_view;

static bool parse_view(const char *line, benchmark_view *view)
{
    int end = 0;
    if (sscanf(line, "%31[a-zA-Z0-9_-] %f %f %f %f %f %f %f %f%n", view->map,
               &view->eye[0], &view->eye[1], &view->eye[2], &view->pitch, &view->yaw,
               &view->roll, &view->fov_x, &view->fov_y, &end) != 9 || line[end]) return false;
    for (int i = 0; i < 3; ++i) if (!isfinite(view->eye[i])) return false;
    return isfinite(view->pitch) && isfinite(view->yaw) && isfinite(view->roll) &&
           view->fov_x > 5 && view->fov_x < 175 && view->fov_y > 5 && view->fov_y < 175;
}

static bsp30_scene *load_scene(const char *map, uint8_t **data)
{
    char path[sizeof(XASH_ASSET_ROOT "/valve/maps/") + 32 + sizeof(".bsp")];
    snprintf(path, sizeof(path), XASH_ASSET_ROOT "/valve/maps/%s.bsp", map);
    FILE *file = fopen(path, "rb");
    if (!file) return NULL;
    long size = fseek(file, 0, SEEK_END) == 0 ? ftell(file) : -1;
    uint8_t *bytes = NULL;
    if (size > 0 && size <= BSP30_FILE_LIMIT && fseek(file, 0, SEEK_SET) == 0)
        bytes = heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    bool read = bytes && fread(bytes, 1, size, file) == (size_t)size;
    fclose(file);
    bsp30_scene *scene = read ? bsp30_open(bytes, size) : NULL;
    if (scene) *data = bytes;
    else free(bytes);
    return scene;
}

static bool set_view(e3d_t *engine, const benchmark_view *request)
{
    const float half_rad = 3.14159265358979323846f / 360;
    float focal_x = GAME_WIDTH * .5f / tanf(request->fov_x * half_rad);
    float focal_y = GAME_HEIGHT * .5f / tanf(request->fov_y * half_rad);
    if (fabsf(focal_x - focal_y) > .025f * focal_x) return false;
    e3d_set_focal(engine, focal_x);
    e3d_camera *camera = e3d_cam(engine);
    camera->pos[0] = request->eye[0] * BSP30_E3D_SCALE;
    camera->pos[1] = request->eye[2] * BSP30_E3D_SCALE;
    camera->pos[2] = -request->eye[1] * BSP30_E3D_SCALE;
    camera->heading = -request->yaw;
    camera->pitch = -request->pitch;
    camera->tilt = request->roll;
    return true;
}

void lakeshark_native_benchmark(void)
{
    if (game_display_init() != ESP_OK) return;
    e3d_t *engine = e3d_create(GAME_WIDTH, GAME_HEIGHT, 2);
    if (!engine) return;
    e3d_params_get(engine)->clear_rgb565 = 0;
    e3d_params_get(engine)->shadows = false;
    bsp30_scene *scene = NULL;
    uint8_t *scene_data = NULL;
    benchmark_view view = {0};
    char line[160];
    size_t length = 0;
    bool reading = false, capture = false, visible = false, quit = false;
    uint64_t render_us = 0, geom_us = 0, raster_us = 0;
    unsigned frames = 0;
    size_t cache_bytes = 0;
    int64_t epoch = 0;
    ESP_LOGI(tag, "ready %dx%d; vMAP X Y Z PITCH YAW ROLL FOVX FOVY, c capture, q quit",
             GAME_WIDTH, GAME_HEIGHT);

    while (!quit) {
        uint8_t bytes[32];
        int count = uart_read_bytes(UART_NUM_0, bytes, sizeof(bytes), scene ? 0 : pdMS_TO_TICKS(30));
        for (int i = 0; i < count && !quit; ++i) {
            uint8_t ch = bytes[i];
            if (!reading) {
                if (ch == 'v') reading = true;
                else if (ch == 'c') capture = true;
                else if (ch == 'q') quit = true;
                else if (ch == 'b' && scene) {
                    int64_t start = esp_timer_get_time();
                    cache_bytes = bsp30_cache_visible_lightmaps(scene, cache_bytes ? 0 : 8 * 1024 * 1024);
                    epoch = esp_timer_get_time();
                    ESP_LOGI(tag, "cache_bytes=%zu setup_us=%u", cache_bytes, (unsigned)(epoch - start));
                    render_us = geom_us = raster_us = frames = 0;
                }
                continue;
            }
            if (ch != '\n') {
                if (length < sizeof(line)) line[length++] = ch;
                continue;
            }
            reading = false;
            benchmark_view request;
            bool ok = length < sizeof(line) && !memchr(line, 0, length);
            if (ok) {
                line[length] = '\0';
                ok = parse_view(line, &request) && set_view(engine, &request);
            }
            length = 0;
            if (!ok) {
                ESP_LOGW(tag, "Invalid camera request");
                continue;
            }
            if (strcmp(request.map, view.map)) {
                uint8_t *data = NULL;
                bsp30_scene *loaded = load_scene(request.map, &data);
                if (!loaded) {
                    ESP_LOGW(tag, "Could not open %s from microSD", request.map);
                    if (scene) set_view(engine, &view);
                    continue;
                }
                bsp30_close(scene);
                free(scene_data);
                scene = loaded;
                scene_data = data;
                cache_bytes = 0;
            }
            view = request;
            bsp30_prepare_world(scene, view.eye);
            bsp30_stats stats = bsp30_get_stats(scene);
            ESP_LOGI(tag, "map=%s eye=%.4f,%.4f,%.4f angles=%.4f,%.4f,%.4f fov=%.4f,%.4f leaf=%d faces=%d/%d textures=%d lightmaps=%d",
                     view.map, view.eye[0], view.eye[1], view.eye[2], view.pitch, view.yaw, view.roll,
                     view.fov_x, view.fov_y, stats.leaf, stats.visible_faces, stats.faces,
                     stats.textured_faces, stats.lightmapped_faces);
            epoch = esp_timer_get_time();
            render_us = geom_us = raster_us = frames = 0;
        }
        if (quit || !scene) continue;
        uint16_t *pixels = game_display_buffer();
        int64_t start = esp_timer_get_time();
        bsp30_prepare_world(scene, view.eye);
        e3d_begin(engine, pixels, GAME_WIDTH);
        bsp30_draw_world(scene, engine);
        e3d_end(engine);
        render_us += esp_timer_get_time() - start;
        const e3d_stats *stats = e3d_get_stats(engine);
        geom_us += stats->t_geom_us;
        raster_us += stats->t_raster_us;
        esp_err_t result = game_display_present();
        if (result != ESP_OK) {
            ESP_LOGE(tag, "Display submission failed: %s", esp_err_to_name(result));
            break;
        }
        if (!visible) {
            if (game_display_wait_visible() != ESP_OK || game_display_brightness(xash_brightness()) != ESP_OK)
                break;
            visible = true;
        }
        ++frames;
        int64_t now = esp_timer_get_time();
        if (now - epoch >= 5000000) {
            ESP_LOGI(tag, "%s fps=%.1f render_us=%u geom_us=%u raster_us=%u input_tris=%d drawn_tris=%d psram=%zu",
                     view.map, 1000000.0 * frames / (now - epoch), (unsigned)(render_us / frames),
                     (unsigned)(geom_us / frames), (unsigned)(raster_us / frames), stats->tris_in,
                     stats->tris_drawn, heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
            epoch = now;
            render_us = geom_us = raster_us = frames = 0;
        }
        if (capture) {
            char header[32];
            int n = snprintf(header, sizeof(header), "RGB565 %d %d\n", GAME_WIDTH, GAME_HEIGHT);
            uart_write_bytes(UART_NUM_0, header, n);
            uart_write_bytes(UART_NUM_0, pixels, GAME_WIDTH * GAME_HEIGHT * sizeof(*pixels));
            capture = false;
            epoch = esp_timer_get_time();
            render_us = geom_us = raster_us = frames = 0;
        }
    }
    e3d_destroy(engine);
    bsp30_close(scene);
    free(scene_data);
    game_display_blank_for_restart();
    ESP_LOGI(tag, "Returning to the LakeShark library");
}
