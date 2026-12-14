#include "rom_guard.h"
#include "common.h"
#include "deathmatch_esp32.h"
#include "display.h"
#ifdef LAKESHARK_XASH_DIAGNOSTICS
#include "driver/uart.h"
#endif
#include "esp_elf.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "profile_esp32.h"
#include "waveshare_p4_sd.h"
#include "xash_esp32.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "module_imports.inc"

#define STRING_VALUE(value) #value
#define STRING(value) STRING_VALUE(value)
#ifdef LAKESHARK_XASH_DB_HEADLESS
#define XASH_TEST_SAVE_ROOT XASH_ASSET_ROOT "/lakeshark-half-life-db-bench"
#else
#define XASH_TEST_SAVE_ROOT XASH_ASSET_ROOT "/lakeshark-half-life-checks"
#endif

const char *xash_save_root = XASH_SAVE_ROOT;
static bool retail_menu;

#ifdef LAKESHARK_XASH_DIAGNOSTICS
static void stage_menu_test_save(void)
{
    static const char path[] = XASH_TEST_SAVE_ROOT "/valve/save/lakeshark-speech.sav";
    static const char temporary[] = XASH_TEST_SAVE_ROOT "/valve/save/lakeshark-speech.tmp";
    FILE *source = fopen(XASH_SAVE_ROOT "/valve/save/lakeshark-verify.sav", "rb");
    if (!source) return;
    mkdir(XASH_TEST_SAVE_ROOT "/valve/save", 0777);
    FILE *copy = fopen(temporary, "wb");
    bool copied = copy != NULL;
    if (copy) {
        char chunk[2048];
        size_t bytes;
        while ((bytes = fread(chunk, 1, sizeof(chunk), source)) != 0) {
            if (fwrite(chunk, 1, bytes, copy) != bytes) {
                copied = false;
                break;
            }
        }
        if (ferror(source)) copied = false;
        if (fclose(copy)) copied = false;
    }
    fclose(source);
    if (copied) {
        remove(path);
        if (!rename(temporary, path)) return;
    }
    remove(temporary);
}
#endif

bool xash_use_retail_menu(void)
{
    return retail_menu;
}

static void start_practice_deathmatch(void)
{
    xash_deathmatch_set_practice(true);
    Cbuf_AddText("disconnect\nmaxplayers 2\ncoop 0\ndeathmatch 1\nmap frenzy\n");
}

void xash_register_launch_commands(void)
{
    Cmd_AddCommand("ls_deathmatch", start_practice_deathmatch, "Start Half-Life practice deathmatch");
}

static void return_to_library(void)
{
    const esp_partition_t *library =
        esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_FACTORY, NULL);
    if (library && esp_ota_set_boot_partition(library) == ESP_OK) lakeshark_switch_apps();
    ESP_LOGE("lakeshark_half_life", "Could not return to the LakeShark library");
}

void xash_quit_to_library(void)
{
    if (esp_ota_get_running_partition()->subtype != ESP_PARTITION_SUBTYPE_APP_OTA_0) return;
    if (host.type == HOST_NORMAL && host.status != HOST_ERR_FATAL) Host_WriteConfig();
    ESP_LOGI("lakeshark_half_life", "Returning to the LakeShark library");
    return_to_library();
}

void xash_return_to_title(void)
{
    Host_WriteConfig();
    game_display_blank_for_restart();
    lakeshark_switch_apps();
}

void xash_recover_fatal(void)
{
    // A fatal allocator error cannot safely walk the same heap during shutdown.
    // The panic reset lets the installed app return to LakeShark on its next boot.
    if (esp_ota_get_running_partition()->subtype == ESP_PARTITION_SUBTYPE_APP_OTA_0) abort();
}

static void run_game(void)
{
    const char *tag = "lakeshark_half_life";
    xash_mark_game_thread();
    // Map loads read many small FatFs sectors. High speed halves each transfer.
    esp_err_t mount = waveshare_p4_sd_mount_at(XASH_ASSET_ROOT, 48, WAVESHARE_P4_SD_KHZ_HIGHSPEED);
    if (mount != ESP_OK) {
        ESP_LOGW(tag, "High-speed microSD mount failed (%s); retrying at default speed", esp_err_to_name(mount));
        mount = waveshare_p4_sd_mount(XASH_ASSET_ROOT, 48);
    }
    if (mount != ESP_OK) {
        ESP_LOGE(tag, "Mounting microSD: %s", esp_err_to_name(mount));
        return;
    }
#ifdef LAKESHARK_XASH_DB_HEADLESS
    struct stat asset;
    const char *map_path = XASH_ASSET_ROOT "/valve/maps/c0a0.bsp";
    const char *wad_path = XASH_ASSET_ROOT "/valve/halflife.wad";
    const long map_bytes = stat(map_path, &asset) == 0 ? (long)asset.st_size : -1;
    const long wad_bytes = stat(wad_path, &asset) == 0 ? (long)asset.st_size : -1;
    ESP_LOGI(tag, "SD assets c0a0.bsp=%ld halflife.wad=%ld", map_bytes, wad_bytes);
    if (stat(XASH_ASSET_ROOT "/valve", &asset) != 0 || !S_ISDIR(asset.st_mode)) {
        ESP_LOGE(tag, "Missing valve directory at the card root");
        return;
    }
#endif
    // Sounds open on first play; in folders like sound/vox each open rescanned
    // the directory from the card (30-90 ms). 128 sectors = 64 KB of PSRAM, held
    // like the path cache: only with 1 MB to spare, released before saves and
    // on allocation failure (xash_path_release_memory).
    const esp_err_t cache = waveshare_p4_sd_cache_sectors(128, 1024 * 1024);
    if (cache != ESP_OK) ESP_LOGW(tag, "microSD sector cache: %s", esp_err_to_name(cache));
    xash_input_init();
    esp_log_level_set("ELF", ESP_LOG_WARN);
    int error = esp_elf_register_symbol(module_imports);
    if (error != 0) {
        ESP_LOGE(tag, "Registering HLSDK imports: %d", error);
        return;
    }
    static char *const server_modules[] = {
        XASH_ASSET_ROOT "/valve/dlls/lakeshark-hl-p4-v3.so",
        XASH_ASSET_ROOT "/valve/dlls/lakeshark-hl-p4-v2.so",
        XASH_ASSET_ROOT "/valve/dlls/lakeshark-hl-p4.so",
        XASH_ASSET_ROOT "/valve/dlls/lakeshark-hl.so",
    };
    struct stat module;
    const size_t server_count = sizeof(server_modules) / sizeof(server_modules[0]);
#ifdef LAKESHARK_XASH_EMBEDDED_SERVER
    // platform_esp32.c serves this name from the copy embedded in the firmware.
    (void)module;
    (void)server_count;
    char *server_path = server_modules[0];
#else
    char *server_path = server_modules[server_count - 1];
    for (size_t i = 0; i < server_count; ++i) {
        if (stat(server_modules[i], &module) == 0 && S_ISREG(module.st_mode)) {
            server_path = server_modules[i];
            break;
        }
    }
#endif
    char start_map[32] = "c0a0";
    char *maxplayers = "1";
    bool start_game = true;
    bool silent = false;
#ifdef LAKESHARK_XASH_MAINUI
    start_game = false;
#endif
#ifdef LAKESHARK_XASH_DIAGNOSTICS
#ifdef LAKESHARK_XASH_DB_HEADLESS
    start_game = true;
    silent = true;
    xash_save_root = XASH_TEST_SAVE_ROOT;
    ESP_LOGI(tag, "DB benchmark ready (D default, I internal color, Z internal depth)");
#else
    ESP_LOGI(tag, "Audio test ready (G campaign, T test title, D/M<map> test saves, J<map> deathmatch, N/U audio, Z/C memory, E native benchmark)");
#endif
    bool stage_save = false;
    uint8_t command;
    int got = uart_read_bytes(UART_NUM_0, &command, sizeof(command), pdMS_TO_TICKS(500));
    // Test scripts send Q first so the session is silent before any sound plays.
    while (got == 1 && command == 'Q') {
        xash_mute_session();
        got = uart_read_bytes(UART_NUM_0, &command, sizeof(command), pdMS_TO_TICKS(500));
    }
    if (got == 1) {
        if (command == 'E') {
            lakeshark_native_benchmark();
            return;
        }
        if (strchr("GNDUMJZCI", command) && command) start_game = true;
        if (command == 'N') {
            silent = true;
            ESP_LOGI(tag, "Audio test started with mixer and I2S disabled");
        } else if (command == 'U') {
            xash_set_audio_muted(true);
        } else if (command == 'D') {
            xash_save_root = XASH_TEST_SAVE_ROOT;
        } else if (command == 'T') {
            xash_save_root = XASH_TEST_SAVE_ROOT;
            stage_save = true;
        } else if (command == 'Z' || command == 'C' || command == 'I') {
            xash_profile_memory(command);
        } else if (command == 'M' || command == 'J') {
            char request[sizeof(start_map)];
            int length = uart_read_bytes(UART_NUM_0, request, sizeof(request), pdMS_TO_TICKS(160));
            if (length > 1 && request[length - 1] == '\n') {
                request[length - 1] = '\0';
                const char *valid = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-";
                if (strspn(request, valid) == (size_t)(length - 1)) {
                    memcpy(start_map, request, length);
                    xash_save_root = XASH_TEST_SAVE_ROOT;
                    if (command == 'J') {
                        maxplayers = "2";
                        xash_deathmatch_set_practice(true);
                        ESP_LOGI(tag, "Starting diagnostic deathmatch %s", start_map);
                    } else ESP_LOGI(tag, "Starting diagnostic map %s", start_map);
                }
            }
        }
    }
#endif
    retail_menu = !start_game;
    char *args[40] = {
        "xash", "-dev", "1", "-noch", "-rodir", XASH_ASSET_ROOT, "-noip", "-noip6",
        "-nointro", "-ref", "soft", "-width", STRING(LAKESHARK_RENDER_WIDTH),
        "-height", STRING(LAKESHARK_RENDER_HEIGHT),
        "-clientlib", XASH_ASSET_ROOT "/valve/cl_dlls/lakeshark-client.so",
        "-dll", server_path, "+maxplayers", maxplayers, "+coop", "0", "+showpause", "0", "+default_fov", "90",
        "+con_notifytime", "0",
        // Mix past slow frames (4-13 FPS). The default 0.12 s leaves gaps on any longer frame.
        "+_snd_mixahead", "0.3",
#if LAKESHARK_RENDER_WIDTH == 200
        // Fit the game's 320-pixel HUD layout inside the 200-pixel renderer.
        "+hud_scale_minimal_width", "320", "+hud_scale", "0.625",
#elif LAKESHARK_RENDER_WIDTH == 320
        // Saves from the 200-pixel build may carry its HUD downscale setting.
        "+hud_scale", "1",
#endif
    };
    int argc = 0;
    while (args[argc]) ++argc;
    if (start_game) {
        args[argc++] = "+map";
        args[argc++] = start_map;
    }
    if (silent) args[argc++] = "-nosound";
    if (mkdir(xash_save_root, 0777) != 0 && errno != EEXIST) {
        ESP_LOGE(tag, "Creating Half-Life save directory: %s", strerror(errno));
        return;
    }
    char save_valve[sizeof(XASH_TEST_SAVE_ROOT "/valve")];
    snprintf(save_valve, sizeof(save_valve), "%s/valve", xash_save_root);
    if (mkdir(save_valve, 0777) != 0 && errno != EEXIST) {
        ESP_LOGE(tag, "Creating writable game directory: %s", strerror(errno));
        return;
    }
#ifdef LAKESHARK_XASH_DIAGNOSTICS
    if (stage_save) stage_menu_test_save();
#endif
    setenv("XASH3D_BASEDIR", xash_save_root, 1);
    if (retail_menu) xash_splash();
    int status = Host_Main(argc, args, "valve", 0, NULL);
    ESP_LOGI(tag, "Host returned %d. Minimum free PSRAM: %zu bytes.", status,
             heap_caps_get_minimum_free_size(MALLOC_CAP_SPIRAM));
}

void app_main(void)
{
#if CONFIG_ESP32P4_SELECTS_REV_LESS_V3
    lakeshark_rom_guard_init();
#endif
    const esp_partition_t *running = esp_ota_get_running_partition();
    const bool launched_from_library = running->subtype == ESP_PARTITION_SUBTYPE_APP_OTA_0;
    const esp_reset_reason_t reason = esp_reset_reason();
    const bool crashed = reason == ESP_RST_PANIC || reason == ESP_RST_INT_WDT ||
                         reason == ESP_RST_TASK_WDT || reason == ESP_RST_WDT;
    if (!launched_from_library || !crashed) run_game();
    if (launched_from_library) return_to_library();
}
