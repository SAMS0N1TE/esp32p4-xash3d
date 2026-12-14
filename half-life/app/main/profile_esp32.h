#pragma once

#include <stdint.h>

int xash_surface_cache_can_grow(int current, int target);
// Runs fn over [0, count) on both cores, `chunk` items at a time (game task only).
typedef void (*xash_range_fn)(void *context, int begin, int end);
void xash_parallel_for(xash_range_fn fn, void *context, int count, int chunk);
// dst[x] = major[src[x] >> 8] | minor[src[x] & 255] for each row; strides in pixels.
void xash_convert_screen(uint16_t *dst, int dst_stride, const uint16_t *src, int src_stride,
                         int width, int height, const uint16_t *major, const uint16_t *minor);

#ifdef LAKESHARK_XASH_DIAGNOSTICS
#include <stddef.h>
#include <stdint.h>

enum xash_phase {
    PROFILE_SERVER, PROFILE_VIEW, PROFILE_AUDIO, PROFILE_MIX, PROFILE_DISPLAY,
    PROFILE_WORLD, PROFILE_ENTITIES, PROFILE_BLIT,
    PROFILE_SERVER_READ, PROFILE_SERVER_SIMULATION, PROFILE_SERVER_SEND,
    PROFILE_STUDIO_BONES, PROFILE_STUDIO_LIGHT, PROFILE_STUDIO_DRAW, PROFILE_STUDIO_CLIENT,
    PROFILE_PREDICT, PROFILE_RECEIVE, PROFILE_CLIENT_DLL, PROFILE_MUSIC,
    PROFILE_PHASES,
};
// Predicted commands and client player-move calls since the last report.
extern unsigned xash_predicted_commands, xash_client_player_moves;
// Player-move trace work: skipped brush entities, brush hull and hitbox hull traces.
extern unsigned xash_pm_skipped, xash_pm_brush, xash_pm_hitbox;

int64_t xash_profile_now(void);
void xash_profile_sample(enum xash_phase phase, int64_t elapsed);
void xash_profile_memory(unsigned char mode);
void *xash_profile_alloc_buffer(size_t size, int depth);
int xash_profile_surface_cache_size(int size);
void xash_profile_request_surface_cache(unsigned char size_mib);
int xash_profile_surface_cache_changed(void);
extern unsigned xash_surface_cache_hits, xash_surface_cache_rebuilds;
extern int xash_bench_world_only, xash_bench_want_view;
void xash_bench_log_view(const float eye[3], const float angles[3],
                         float fov_x, float fov_y, const int viewport[4]);
void xash_benchmark_start(unsigned frames);

#define XASH_PROFILE(phase, call) do {                         \
    int64_t profile_start = xash_profile_now();                 \
    call;                                                      \
    xash_profile_sample(phase, xash_profile_now() - profile_start); \
} while (0)
#else
#define XASH_PROFILE(phase, call) do { call; } while (0)
#endif
