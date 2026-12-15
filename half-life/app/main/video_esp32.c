#include "common.h"
#include "client.h"
#include "platform.h"
#include "vid_common.h"
#include "display.h"
#include "driver/uart.h"
#include "esp_log.h"
#include "esp_memory_utils.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "xash_esp32.h"
#include "waveshare_p4_sd.h"
#include "profile_esp32.h"
#include <inttypes.h>
#include <stdatomic.h>

static qboolean initialized;
static bool frame_logged;
static bool active_frame_logged;
static bool menu_frame_logged;
static esp_err_t display_error;
static int64_t next_loading_frame;
static uint16_t *pixels;

#ifdef LAKESHARK_XASH_DIAGNOSTICS
static bool capture_requested;
static bool scanout_held;
static bool blue_source_logged;
static int64_t frame_epoch;
static int64_t previous_frame;
static unsigned presented_frames;
static uint64_t phase_time[PROFILE_PHASES];
static uint16_t frame_time_bins[256];
static unsigned timed_frames;
static unsigned char memory_profile;
static unsigned char surface_cache_mib;
static bool surface_cache_changed;
static bool surface_cache_manual;
unsigned xash_surface_cache_hits, xash_surface_cache_rebuilds;
int xash_bench_world_only, xash_bench_want_view;

static struct {
    uint32_t duration_us[300];
    uint64_t phase_us[PROFILE_PHASES];
    unsigned target, count;
    int64_t previous_us;
    size_t min_psram;
} benchmark;
static char last_active_map[sizeof(clgame.mapname)];

void xash_benchmark_start(unsigned frames)
{
    if (!frames || frames > sizeof(benchmark.duration_us) / sizeof(*benchmark.duration_us)) return;
    memset(&benchmark, 0, sizeof(benchmark));
    benchmark.target = frames;
    benchmark.min_psram = SIZE_MAX;
}

static void benchmark_frame(int64_t now)
{
    if (strcmp(last_active_map, clgame.mapname)) {
        snprintf(last_active_map, sizeof(last_active_map), "%s", clgame.mapname);
        ESP_LOGI("xash_bench", "active map=%s us=%" PRIi64 " width=%d height=%d",
                 last_active_map, now, GAME_WIDTH, GAME_HEIGHT);
    }
    if (!benchmark.target) return;
    size_t free_psram = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
    if (free_psram < benchmark.min_psram) benchmark.min_psram = free_psram;
    if (benchmark.previous_us) benchmark.duration_us[benchmark.count++] = now - benchmark.previous_us;
    benchmark.previous_us = now;
    if (!benchmark.count) memset(benchmark.phase_us, 0, sizeof(benchmark.phase_us));
    if (benchmark.count != benchmark.target) return;

    benchmark.target = 0;
    ESP_LOGI("xash_bench", "sample map=%s frames=%u psram=%zu dma_min=%zu server_us=%u view_us=%u world_us=%u entities_us=%u mix_us=%u blit_us=%u display_us=%u sim_us=%u read_us=%u send_us=%u",
             last_active_map, benchmark.count, benchmark.min_psram,
             heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA | MALLOC_CAP_8BIT),
             (unsigned)(benchmark.phase_us[PROFILE_SERVER] / benchmark.count),
             (unsigned)(benchmark.phase_us[PROFILE_VIEW] / benchmark.count),
             (unsigned)(benchmark.phase_us[PROFILE_WORLD] / benchmark.count),
             (unsigned)(benchmark.phase_us[PROFILE_ENTITIES] / benchmark.count),
             (unsigned)(benchmark.phase_us[PROFILE_MIX] / benchmark.count),
             (unsigned)(benchmark.phase_us[PROFILE_BLIT] / benchmark.count),
             (unsigned)(benchmark.phase_us[PROFILE_DISPLAY] / benchmark.count),
             (unsigned)(benchmark.phase_us[PROFILE_SERVER_SIMULATION] / benchmark.count),
             (unsigned)(benchmark.phase_us[PROFILE_SERVER_READ] / benchmark.count),
             (unsigned)(benchmark.phase_us[PROFILE_SERVER_SEND] / benchmark.count));
    char line[256];
    for (unsigned i = 0; i < benchmark.count;) {
        unsigned end = i + 20 < benchmark.count ? i + 20 : benchmark.count;
        size_t n = snprintf(line, sizeof(line), "xash_bench frames %u", i);
        for (; i < end; ++i) n += snprintf(line + n, sizeof(line) - n, " %" PRIu32, benchmark.duration_us[i]);
        uart_write_bytes(UART_NUM_0, line, n);
        uart_write_bytes(UART_NUM_0, "\n", 1);
    }
}

void xash_bench_log_view(const float eye[3], const float angles[3],
                         float fov_x, float fov_y, const int viewport[4])
{
    xash_bench_want_view = 0;
    ESP_LOGI("xash_view", "map=%s eye=%.4f,%.4f,%.4f angles=%.4f,%.4f,%.4f fov=%.4f,%.4f viewport=%d,%d,%d,%d world_only=%d",
             clgame.mapname, eye[0], eye[1], eye[2], angles[0], angles[1], angles[2], fov_x, fov_y,
             viewport[0], viewport[1], viewport[2], viewport[3], xash_bench_world_only);
}

void xash_profile_memory(unsigned char mode)
{
    memory_profile = mode;
}

void *xash_profile_alloc_buffer(size_t size, int depth)
{
    void *buffer = NULL;
    const bool internal = memory_profile == (depth ? 'Z' : 'I');
    if (internal) {
        const uint32_t dma = MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA | MALLOC_CAP_8BIT;
        if (heap_caps_get_free_size(dma) >= size + 64 * 1024) {
            buffer = heap_caps_malloc(size, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        }
    }
    if (!buffer) buffer = malloc(size);
    if (buffer) {
        ESP_LOGI("xash_perf", "%s=%s bytes=%zu requested=%s", depth ? "depth" : "color",
                 esp_ptr_internal(buffer) ? "internal" : "external", size,
                 internal ? "internal" : "default");
    }
    return buffer;
}

int xash_profile_surface_cache_size(int size)
{
    if (surface_cache_mib) {
        int requested = surface_cache_mib * (1024 * 1024);
        size_t largest = heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM);
        if (largest >= (size_t)requested + 256 * 1024) return requested;
        ESP_LOGW("xash_perf", "Requested %u MiB surface cache; largest free PSRAM block %zu bytes",
                 surface_cache_mib, largest);
    }
    return memory_profile == 'C' ? size + size / 2 : size;
}

void xash_profile_request_surface_cache(unsigned char size_mib)
{
    surface_cache_changed = !surface_cache_manual || surface_cache_mib != size_mib;
    surface_cache_mib = size_mib;
    surface_cache_manual = true;
}

int xash_profile_surface_cache_changed(void)
{
    bool changed = surface_cache_changed;
    surface_cache_changed = false;
    return changed;
}

static void reset_profile_window(int64_t now)
{
    frame_epoch = now;
    previous_frame = now;
    presented_frames = timed_frames = 0;
    memset(phase_time, 0, sizeof(phase_time));
    memset(frame_time_bins, 0, sizeof(frame_time_bins));
    xash_surface_cache_hits = xash_surface_cache_rebuilds = 0;
}

static unsigned frame_time_percentile(unsigned percent)
{
    if (!timed_frames) return 0;
    const unsigned rank = (timed_frames * percent + 99) / 100;
    unsigned seen = 0;
    for (unsigned i = 0; i < sizeof(frame_time_bins) / sizeof(*frame_time_bins); i++) {
        seen += frame_time_bins[i];
        if (seen >= rank) return i;
    }
    return 0;
}

static void check_blue_source(void)
{
    if (blue_source_logged) return;
    const uint16_t color = pixels[0];
    const unsigned blue = color & 31;
    if (blue < 16 || blue <= (color >> 11) || blue * 2 <= ((color >> 5) & 63)) return;
    for (unsigned i = 1; i < 64; ++i) {
        if (pixels[i * (GAME_WIDTH * GAME_HEIGHT / 64)] != color) return;
    }
    blue_source_logged = true;
    ESP_LOGW("xash_video", "Solid blue source frame rgb565=0x%04x state=%d map=%s",
             color, cls.state, clgame.mapname);
}

int64_t xash_profile_now(void)
{
    return esp_timer_get_time();
}

void xash_profile_sample(enum xash_phase phase, int64_t elapsed)
{
    if (cls.state == ca_active && elapsed >= 0) {
        phase_time[phase] += elapsed;
        if (benchmark.target) benchmark.phase_us[phase] += elapsed;
    }
}
#endif

// Two-core loops for the game task. Core 1 otherwise runs only MP3 decode, the
// I2S writer and the stick sampler, and sits idle most of a frame. The game task
// and a core-1 worker pull chunks of [0, count) from one counter, so whichever
// core is free takes more. The P4's L1 data cache is shared by both cores, so
// no cache maintenance is needed. Only the game task calls xash_parallel_for.
static TaskHandle_t par_worker;
static SemaphoreHandle_t par_done;
static bool par_unavailable;
static struct {
    xash_range_fn fn;
    void *context;
    int count, chunk;
    atomic_int next;
} par_job;

static void par_chunks(void)
{
    int begin;
    while ((begin = atomic_fetch_add(&par_job.next, par_job.chunk)) < par_job.count) {
        const int end = par_job.count - begin < par_job.chunk ? par_job.count : begin + par_job.chunk;
        par_job.fn(par_job.context, begin, end);
    }
}

#ifdef LAKESHARK_XASH_TDISPLAY
#include "tdisplay.h"

// The game thread owns this flag. Use the idle renderer worker to read
// the next touch sample while the game mixes audio. Join before reading
// the result or assigning the worker any more rendering.
static bool polling_touch;
void td_finish_poll(void)
{
    if (!polling_touch) return;
    xSemaphoreTake(par_done, portMAX_DELAY);
    polling_touch = false;
}
#endif

static void par_task(void *context)
{
    (void)context;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
#ifdef LAKESHARK_XASH_TDISPLAY
        if (!par_job.fn) td_poll();
        else
#endif
            par_chunks();
        xSemaphoreGive(par_done);
    }
}

void xash_parallel_for(xash_range_fn fn, void *context, int count, int chunk)
{
#ifdef LAKESHARK_XASH_TDISPLAY
    td_finish_poll();
#endif
    if (!par_worker && !par_unavailable) {
        par_done = xSemaphoreCreateBinary();
        if (!par_done ||
#ifdef LAKESHARK_XASH_TDISPLAY
            xTaskCreatePinnedToCoreWithCaps(par_task, "xash_par", 3072, NULL, 5, &par_worker, 1,
                                             MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) {
#else
            xTaskCreatePinnedToCore(par_task, "xash_par", 3072, NULL, 5, &par_worker, 1) != pdPASS) {
#endif
            if (par_done) vSemaphoreDelete(par_done);
            par_done = NULL;
            par_worker = NULL;
            par_unavailable = true;
        }
    }
    if (!par_worker || count <= chunk) {
        fn(context, 0, count);
        return;
    }
    par_job.fn = fn;
    par_job.context = context;
    par_job.count = count;
    par_job.chunk = chunk;
    atomic_store(&par_job.next, 0);
    xTaskNotifyGive(par_worker);
    par_chunks();
    // The worker always signals once per job, even when it found no chunks left.
    xSemaphoreTake(par_done, portMAX_DELAY);
}

// Convert 16-bit software pixels to RGB565 in chunks of eight rows.
static struct {
    uint16_t *dst;
    const uint16_t *src, *major, *minor;
    int dst_stride, src_stride, width;
} convert_job;

#ifdef LAKESHARK_XASH_TDISPLAY
// Lift the near-black tones on AMOLED without a 128 KiB palette or a
// second pass over the frame. Black and white remain the endpoints.
static uint16_t tone_rg[2048], tone_b[32];

static unsigned tone(unsigned v, unsigned maxval)
{
    const unsigned d=100*maxval+135*v;
    return (235*v*maxval+d/2)/d;
}

void td_set_shadow_lift(bool lift)
{
    if (!lift) {
        for (unsigned i=0;i<2048;++i) tone_rg[i]=i<<5;
        for (unsigned i=0;i<32;++i) tone_b[i]=i;
        return;
    }
    for (unsigned i=0;i<2048;++i)
        tone_rg[i]=(tone(i>>6,31)<<11)|(tone(i&63,63)<<5);
    for (unsigned i=0;i<32;++i) tone_b[i]=tone(i,31);
}
#endif

static inline uint16_t output_pixel(uint16_t c)
{
#ifdef LAKESHARK_XASH_TDISPLAY
    return tone_rg[c>>5]|tone_b[c&31];
#else
    return c;
#endif
}

static void convert_rows(void *context, int begin, int end)
{
    (void)context;
    uint16_t *dst = convert_job.dst + begin * convert_job.dst_stride;
    const uint16_t *src = convert_job.src + begin * convert_job.src_stride;
    const uint16_t *major = convert_job.major, *minor = convert_job.minor;
    for (int y = begin; y < end; ++y, dst += convert_job.dst_stride, src += convert_job.src_stride) {
        // Fetch both indices before the dependent palette lookups on the P4.
        int x = 0;
        for (; x + 1 < convert_job.width; x += 2) {
            const uint16_t a = src[x], b = src[x + 1];
            dst[x] = output_pixel(major[a >> 8] | minor[a & 255]);
            dst[x + 1] = output_pixel(major[b >> 8] | minor[b & 255]);
        }
        if (x < convert_job.width) dst[x] = output_pixel(major[src[x] >> 8] | minor[src[x] & 255]);
    }
}

// Called only from the renderer's blit on the game task.
void xash_convert_screen(uint16_t *dst, int dst_stride, const uint16_t *src, int src_stride,
                         int width, int height, const uint16_t *major, const uint16_t *minor)
{
#ifdef LAKESHARK_XASH_TDISPLAY
    if (!tone_b[31]) td_set_shadow_lift(true);
#endif
    convert_job.dst = dst;
    convert_job.src = src;
    convert_job.major = major;
    convert_job.minor = minor;
    convert_job.dst_stride = dst_stride;
    convert_job.src_stride = src_stride;
    convert_job.width = width;
    xash_parallel_for(convert_rows, NULL, height, 8);
}

// sound_esp32.c overrides this when audio is built in; -1 means no mixer.
__attribute__((weak)) int xash_audio_take_peak(void)
{
    return -1;
}

// Studio occlusion in the renderer: 0 off, 1 count only, 2 cull hidden models.
int r_studio_occlusion = 2;
unsigned xash_studio_tested, xash_studio_hidden;

int xash_surface_cache_can_grow(int current, int target)
{
#ifdef LAKESHARK_XASH_DIAGNOSTICS
    // Keep the same surface-cache policy in all buffer placement trials.
    if (surface_cache_manual || memory_profile == 'C') return false;
#endif
    const uint32_t psram = MALLOC_CAP_SPIRAM;
    return heap_caps_get_free_size(psram) >= (size_t)(target - current) + 4 * 1024 * 1024 &&
           heap_caps_get_largest_free_block(psram) >= (size_t)target + 256 * 1024;
}

platform_orientation_t Platform_GetDisplayOrientation(void)
{
    return ORIENTATION_LANDSCAPE;
}

qboolean R_Init_Video(ref_graphic_apis_t type)
{
    if (type != REF_SOFTWARE) return false;
    if (!initialized) {
        if (game_display_init() != ESP_OK) return false;
        xash_register_launch_commands();
        initialized = true;
    }
    host.renderinfo_changed = false;
    return VID_SetMode();
}

void R_Free_Video(void) { }

qboolean VID_SetMode(void)
{
    R_SaveVideoMode(GAME_WIDTH, GAME_HEIGHT, GAME_WIDTH, GAME_HEIGHT, false);
    return true;
}

rserr_t R_ChangeDisplaySettings(int width, int height, window_mode_t mode)
{
    (void)mode;
    if (width != GAME_WIDTH || height != GAME_HEIGHT) return rserr_invalid_mode;
    return VID_SetMode() ? rserr_ok : rserr_invalid_context;
}

int R_MaxVideoModes(void) { return 0; }
struct vidmode_s *R_GetVideoMode(int mode) { (void)mode; return NULL; }
void *GL_GetProcAddress(const char *name) { (void)name; return NULL; }
void GL_UpdateSwapInterval(void) { }
int GL_SetAttribute(int attr, int val) { (void)attr; (void)val; return -1; }
int GL_GetAttribute(int attr, int *val) { (void)attr; (void)val; return -1; }
void GL_SwapBuffers(void) { }
void VID_Info_f(void) { Con_Printf("LakeShark P4 %dx%d RGB565\n", GAME_WIDTH, GAME_HEIGHT); }

qboolean SW_CreateBuffer(int width, int height, uint *stride, uint *bpp, uint *r, uint *g, uint *b)
{
    if (!initialized || width != GAME_WIDTH || height != GAME_HEIGHT) return false;
    *stride = GAME_WIDTH;
    *bpp = 2;
    *r = 0xf800;
    *g = 0x07e0;
    *b = 0x001f;
    return true;
}

void *SW_LockBuffer(void)
{
    pixels = game_display_buffer();
    return pixels;
}

void SW_UnlockBuffer(void)
{
    xash_draw_controls(pixels);
    esp_err_t presented;
#ifdef LAKESHARK_XASH_DIAGNOSTICS
    if (scanout_held) return;
#endif
    const bool menu_visible = xash_use_retail_menu() && cls.key_dest == key_menu && UI_IsVisible();
    if (cls.state != ca_active) {
        const int64_t now = esp_timer_get_time();
        if (now < next_loading_frame) return;
        // Keep loading text visible while leaving bandwidth for SD and BSP reads.
        next_loading_frame = now + (menu_visible ? 33333 : 200000);
    } else {
        next_loading_frame = 0;
        // The level's allocations are settled: the sector cache may take PSRAM
        // (only if 1 MB is spare). Map loads disallow it in Mod_LoadWorld.
        waveshare_p4_sd_cache_allow(true);
    }
#ifdef LAKESHARK_XASH_DIAGNOSTICS
    check_blue_source();
#endif
    const bool first_active = cls.state == ca_active && !active_frame_logged;
    const bool first_menu = menu_visible && !menu_frame_logged;
#ifdef LAKESHARK_XASH_TDISPLAY
    if (cls.state == ca_active && par_worker && !polling_touch) {
        par_job.fn = NULL;
        polling_touch = true;
        xTaskNotifyGive(par_worker);
    }
#endif
    XASH_PROFILE(PROFILE_DISPLAY, presented = game_display_present());
    if ((first_active || first_menu) && presented == ESP_OK) {
        presented = game_display_wait_visible();
        if (presented == ESP_OK) presented = game_display_brightness(xash_brightness());
    }
    if (presented != display_error) {
        if (presented == ESP_OK) ESP_LOGI("xash_video", "LCD frame submission recovered");
        else ESP_LOGW("xash_video", "LCD frame submission: %s", esp_err_to_name(presented));
        display_error = presented;
    }
    if (presented != ESP_OK) return;
    if (!frame_logged) {
        frame_logged = true;
        ESP_LOGI("xash_video", "Presented first %dx%d software frame", GAME_WIDTH, GAME_HEIGHT);
    }
    if (first_active) {
        active_frame_logged = true;
        ESP_LOGI("xash_video", "Presented first active client frame");
    }
    if (first_menu) {
        menu_frame_logged = true;
        ESP_LOGI("xash_title", "Presented first main menu frame");
    }
#ifdef LAKESHARK_XASH_DIAGNOSTICS
    if (cls.state == ca_active) {
        int64_t now = esp_timer_get_time();
        benchmark_frame(now);
        if (previous_frame) {
            unsigned ms = (now - previous_frame + 500) / 1000;
            if (ms > 255) ms = 255;
            ++frame_time_bins[ms];
            ++timed_frames;
        }
        previous_frame = now;
        if (!frame_epoch) frame_epoch = now;
        ++presented_frames;
        if (now - frame_epoch >= 5000000) {
            ESP_LOGI("xash_video",
                     "%s %.1f fps, %zu bytes PSRAM, ms/frame server=%u view=%u world=%u entities=%u blit=%u audio=%u mix=%u display=%u server_read=%u server_sim=%u server_send=%u min_dma_sram=%zu mix_peak=%d",
                     clgame.mapname,
                     1000000.0 * presented_frames / (now - frame_epoch),
                     heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
                     (unsigned)(phase_time[PROFILE_SERVER] / presented_frames / 1000),
                     (unsigned)(phase_time[PROFILE_VIEW] / presented_frames / 1000),
                     (unsigned)(phase_time[PROFILE_WORLD] / presented_frames / 1000),
                     (unsigned)(phase_time[PROFILE_ENTITIES] / presented_frames / 1000),
                     (unsigned)(phase_time[PROFILE_BLIT] / presented_frames / 1000),
                     (unsigned)(phase_time[PROFILE_AUDIO] / presented_frames / 1000),
                     (unsigned)(phase_time[PROFILE_MIX] / presented_frames / 1000),
                     (unsigned)(phase_time[PROFILE_DISPLAY] / presented_frames / 1000),
                     (unsigned)(phase_time[PROFILE_SERVER_READ] / presented_frames / 1000),
                     (unsigned)(phase_time[PROFILE_SERVER_SIMULATION] / presented_frames / 1000),
                     (unsigned)(phase_time[PROFILE_SERVER_SEND] / presented_frames / 1000),
                     heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA | MALLOC_CAP_8BIT),
                     xash_audio_take_peak());
            ESP_LOGI("xash_perf", "%s frame_ms p50=%u p95=%u frames=%u studio_us bones=%u light=%u draw=%u cache_hits=%u rebuilds=%u studio_client_us=%u",
                     clgame.mapname, frame_time_percentile(50), frame_time_percentile(95), timed_frames,
                     (unsigned)(phase_time[PROFILE_STUDIO_BONES] / presented_frames),
                     (unsigned)(phase_time[PROFILE_STUDIO_LIGHT] / presented_frames),
                     (unsigned)(phase_time[PROFILE_STUDIO_DRAW] / presented_frames),
                     xash_surface_cache_hits, xash_surface_cache_rebuilds,
                     (unsigned)(phase_time[PROFILE_STUDIO_CLIENT] / presented_frames));
            extern unsigned xash_studio_tested, xash_studio_hidden;
            ESP_LOGI("xash_client", "%s music_us=%u main_stack_free_min=%u studio tested=%.1f hidden=%.1f",
                     clgame.mapname, (unsigned)(phase_time[PROFILE_MUSIC] / presented_frames),
                     (unsigned)uxTaskGetStackHighWaterMark(NULL),
                     (double)xash_studio_tested / presented_frames, (double)xash_studio_hidden / presented_frames);
            xash_studio_tested = xash_studio_hidden = 0;
            ESP_LOGI("xash_client", "%s ms/frame predict=%u receive=%u client_dll=%u per frame: commands=%.1f player_moves=%.1f traces skipped=%.0f brush=%.0f hitbox=%.0f",
                     clgame.mapname,
                     (unsigned)(phase_time[PROFILE_PREDICT] / presented_frames / 1000),
                     (unsigned)(phase_time[PROFILE_RECEIVE] / presented_frames / 1000),
                     (unsigned)(phase_time[PROFILE_CLIENT_DLL] / presented_frames / 1000),
                     (double)xash_predicted_commands / presented_frames,
                     (double)xash_client_player_moves / presented_frames,
                     (double)xash_pm_skipped / presented_frames, (double)xash_pm_brush / presented_frames,
                     (double)xash_pm_hitbox / presented_frames);
            xash_predicted_commands = xash_client_player_moves = 0;
            xash_pm_skipped = xash_pm_brush = xash_pm_hitbox = 0;
            reset_profile_window(now);
        }
    } else {
        last_active_map[0] = 0;
        if (benchmark.target) {
            ESP_LOGW("xash_bench", "sample interrupted by map load");
            benchmark.target = 0;
        }
        if (frame_epoch) reset_profile_window(0);
    }
    if (capture_requested && (cls.state == ca_active || menu_visible)) {
        capture_requested = false;
        char header[32];
        int length = snprintf(header, sizeof(header), "RGB565 %d %d\n", GAME_WIDTH, GAME_HEIGHT);
        uart_write_bytes(UART_NUM_0, header, length);
        uart_write_bytes(UART_NUM_0, pixels, GAME_WIDTH * GAME_HEIGHT * sizeof(*pixels));
        reset_profile_window(esp_timer_get_time());
    }
#endif
}

ref_window_type_t R_GetWindowHandle(void **handle, ref_window_type_t type)
{
    (void)type;
    if (handle) *handle = NULL;
    return REF_WINDOW_TYPE_NULL;
}

#ifdef LAKESHARK_XASH_DIAGNOSTICS
#include "esp_freertos_hooks.h"
#include <stdlib.h>
// Tick-rate PC sampler for core 0 (the game thread). Interrupt entry saves the
// task's stack pointer into its TCB, and the saved frame starts with mepc.
enum { PC_SAMPLES = 16384 };
extern void *volatile pxCurrentTCBs[];
static uint32_t *pc_samples;  // allocated only while profiling
static volatile unsigned pc_count;
static volatile bool pc_sampling;
// Core 1 load while sampling: how often its current task is the idle task.
static volatile unsigned core1_ticks, core1_idle_ticks;
static void *core1_idle_task;

static void pc_tick(void)
{
    if (!pc_sampling || !pc_samples || pc_count >= PC_SAMPLES) return;
    ++core1_ticks;
    if (pxCurrentTCBs[1] == core1_idle_task) ++core1_idle_ticks;
    const uint32_t *frame = *(uint32_t *const *)pxCurrentTCBs[0];
    if (!frame) return;
    uint32_t pc = frame[0];
    // ROM helpers (soft-float, memset) have no symbols: record the caller (ra,
    // RvExcFrame word 1) tagged with bit 0, which code addresses never set.
    if (pc >= 0x4fc00000 && pc < 0x4fc20000) pc = frame[1] | 1;
    // A tick held off by a critical section lands at its exit; name the
    // caller that took the lock instead.
    else if (pc - (uint32_t)&vPortExitCriticalMultiCore < 0x100) pc = frame[1] | 1;
    pc_samples[pc_count++] = pc;
}

static int pc_compare(const void *a, const void *b)
{
    uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
    return x < y ? -1 : x > y;
}

void xash_pc_profile(bool start)
{
    static bool hooked;
    if (!hooked) hooked = esp_register_freertos_tick_hook_for_cpu(pc_tick, 0) == ESP_OK;
    if (start) {
        if (!pc_samples) pc_samples = heap_caps_malloc(PC_SAMPLES * sizeof(*pc_samples), MALLOC_CAP_SPIRAM);
        if (!pc_samples) return;
        pc_count = 0;
        core1_ticks = core1_idle_ticks = 0;
        core1_idle_task = xTaskGetIdleTaskHandleForCore(1);
        pc_sampling = true;
        ESP_LOGI("xash_pcprof", "sampling core 0 at the tick rate");
        return;
    }
    pc_sampling = false;
    if (!pc_samples) return;
    const unsigned count = pc_count;
    qsort(pc_samples, count, sizeof(*pc_samples), pc_compare);
    ESP_LOGI("xash_pcprof", "core 1 idle %u of %u ticks", core1_idle_ticks, core1_ticks);
    ESP_LOGI("xash_pcprof", "begin %u samples", count);
    for (unsigned i = 0; i < count;) {
        unsigned j = i;
        while (j < count && pc_samples[j] == pc_samples[i]) ++j;
        printf("pc %08lx %u\n", (unsigned long)pc_samples[i], j - i);
        i = j;
    }
    ESP_LOGI("xash_pcprof", "end");
    heap_caps_free(pc_samples);
    pc_samples = NULL;
}

void xash_capture_frame(void)
{
    capture_requested = true;
}

void xash_hold_scanout(void)
{
    scanout_held = !scanout_held;
    reset_profile_window(0);
    ESP_LOGI("xash_video", "LCD scanout %s", scanout_held ? "held on one frame" : "resumed");
}
#endif
