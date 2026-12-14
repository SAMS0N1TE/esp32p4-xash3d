#include "platform.h"
#include "filesystem.h"
#include "library.h"
#include "whereami.h"
#include "ref_api.h"
#ifdef LAKESHARK_XASH_MAINUI
#include "client.h"
#include "menu_int.h"
#include "xash_esp32.h"
#include "esp_heap_caps.h"
#endif
#include "esp_elf.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <stdlib.h>
#include <string.h>

extern int GetFSAPI(int version, fs_api_t *api, fs_globals_t **globals, fs_interface_t *callbacks);
extern void *CreateInterface(const char *name, int *status);
static char filesystem_handle;
static char renderer_handle;
#ifdef LAKESHARK_XASH_MAINUI
static char mainui_handle;
extern int mainui_GetMenuAPI(UI_FUNCTIONS *, ui_enginefuncs_t *, ui_globalvars_t *);
extern int mainui_GetExtAPI(int, UI_EXTENDED_FUNCTIONS *, ui_extendedfuncs_t *);
extern qboolean __real_UI_LoadProgs(void);
extern void UI_UnloadProgs(void);
static bool mainui_loaded;
static ui_globalvars_t mainui_inactive_globals;
static size_t mainui_initial_free;
static int (*mainui_vid_init)(void);
static HIMAGE (*mainui_load_pic)(const char *, const byte *, int, int);
static void (*mainui_free_pic)(const char *);
typedef struct mainui_tile_s {
    struct mainui_tile_s *next;
    char name[];
} mainui_tile_t;
static mainui_tile_t *mainui_tiles;

static HIMAGE mainui_track_pic(const char *name, const byte *buffer, int size, int flags)
{
    if (!name || strncmp(name, "resource/background/", 20))
        return mainui_load_pic(name, buffer, size, flags);
    for (mainui_tile_t *it = mainui_tiles; it; it = it->next)
        if (!strcmp(it->name, name)) return mainui_load_pic(name, buffer, size, flags);
    size_t length = strlen(name) + 1;
    mainui_tile_t *tile = malloc(sizeof(*tile) + length);
    if (!tile) return 0;
    HIMAGE image = mainui_load_pic(name, buffer, size, flags);
    if (!image) {
        free(tile);
        return 0;
    }
    memcpy(tile->name, name, length);
    tile->next = mainui_tiles;
    mainui_tiles = tile;
    return image;
}

static int mainui_measure_vid_init(void)
{
    int result = mainui_vid_init();
    ESP_LOGI("mainui", "PSRAM before menu %zu, after video init %zu bytes",
             mainui_initial_free, heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    return result;
}

static int mainui_connect(UI_FUNCTIONS *ui, ui_enginefuncs_t *engine, ui_globalvars_t *globals)
{
    mainui_load_pic = engine->pfnPIC_Load;
    mainui_free_pic = engine->pfnPIC_Free;
    engine->pfnPIC_Load = mainui_track_pic;
    int ok = mainui_GetMenuAPI(ui, engine, globals);
    if (ok) {
        mainui_vid_init = ui->pfnVidInit;
        ui->pfnVidInit = mainui_measure_vid_init;
    }
    return ok;
}

qboolean __wrap_UI_LoadProgs(void)
{
    if (!xash_use_retail_menu()) {
        gameui.globals = &mainui_inactive_globals;
        return false;
    }
    mainui_initial_free = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
    mainui_loaded = __real_UI_LoadProgs();
    return mainui_loaded;
}
#endif

void xash_release_retail_menu(void)
{
#ifdef LAKESHARK_XASH_MAINUI
    if (!mainui_loaded) return;
    size_t before = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
    UI_UnloadProgs();
    // Client sign-on and demo recording still write these fields without a menu.
    gameui.globals = &mainui_inactive_globals;
    mainui_loaded = false;
    ESP_LOGI("mainui", "PSRAM before menu unload %zu, after %zu bytes",
             before, heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
#endif
}
extern int GetRefAPI(int version, ref_interface_t *funcs, ref_api_t *engfuncs, ref_globals_t *globals);
extern const uint8_t client_start[] asm("_binary_client_probe_bin_start");
extern const uint8_t client_end[] asm("_binary_client_probe_bin_end");
#ifdef LAKESHARK_XASH_EMBEDDED_SERVER
extern const uint8_t server_start[] asm("_binary_server_module_bin_start");
extern const uint8_t server_end[] asm("_binary_server_module_bin_end");
#endif

// Defined by the audio build's sound cache. Frees idle sounds until `required`
// bytes fit in PSRAM.
void xash_trim_pcm_cache(size_t required) __attribute__((weak));
size_t xash_path_release_memory(void);  // path_esp32.c
static TaskHandle_t game_thread;

void xash_mark_game_thread(void)
{
    game_thread = xTaskGetCurrentTaskHandle();
}

// Frees optional memory for a failed allocation: first the file cache buffers,
// then idle sounds. Only the game thread mixes and owns the sound cache.
static bool reclaim_for(size_t size, int step)
{
    if (xTaskGetCurrentTaskHandle() != game_thread) return false;
    if (step == 0) {
        const size_t released = xash_path_release_memory();
        if (released) ESP_LOGW("xash_memory", "Allocation of %zu bytes failed, released %zu bytes of file cache",
                               size, released);
        return released != 0;
    }
    if (!xash_trim_pcm_cache) return false;
    ESP_LOGW("xash_memory", "Allocation of %zu bytes failed, evicting idle sounds", size);
    xash_trim_pcm_cache(size + 64 * 1024);
    return true;
}

void *xash_engine_malloc(size_t size)
{
    void *memory = malloc(size);
    for (int step = 0; !memory && size && step < 2; ++step)
        if (reclaim_for(size, step)) memory = malloc(size);
    return memory;
}

void *xash_engine_realloc(void *memory, size_t size)
{
    void *resized = realloc(memory, size);
    for (int step = 0; !resized && size && step < 2; ++step)
        if (reclaim_for(size, step)) resized = realloc(memory, size);
    return resized;
}

double Platform_DoubleTime(void)
{
    return esp_timer_get_time() / 1000000.0;
}

void Platform_Sleep(int msec)
{
    TickType_t ticks = msec > 0 ? pdMS_TO_TICKS(msec) : 0;
    vTaskDelay(ticks ? ticks : 1);
}

qboolean Platform_DebuggerPresent(void) { return false; }
void Platform_Minimize_f(void) {}
void Platform_ShellExecute(const char *path, const char *args) { (void)path; (void)args; }

int wai_getExecutablePath(char *out, int capacity, int *dirname_length)
{
    // The running ESP-IDF app is a flash image without a POSIX executable path.
    (void)out;
    (void)capacity;
    (void)dirname_length;
    return -1;
}

int wai_getModulePath(char *out, int capacity, int *dirname_length)
{
    return wai_getExecutablePath(out, capacity, dirname_length);
}

int execv(const char *path, char *const args[])
{
    (void)path;
    (void)args;
    errno = ENOSYS;
    return -1;
}

int gethostname(char *out, size_t size)
{
    static const char name[] = "lakeshark";
    if (size < sizeof(name)) {
        errno = ENAMETOOLONG;
        return -1;
    }
    memcpy(out, name, sizeof(name));
    return 0;
}
qboolean Platform_CheckLibraryDirectDependency(const byte *data, size_t size, const char *dep)
{
    (void)data;
    (void)size;
    (void)dep;
    return false;
}

void *COM_LoadLibrary(const char *name, int ordinals, qboolean direct)
{
    (void)ordinals;
    (void)direct;
    COM_ResetLibraryError();
#ifdef LAKESHARK_XASH_MAINUI
    if (strcmp(name, "libmenu.so") == 0 || strcmp(name, "menu.so") == 0)
        return &mainui_handle;
#endif
    if (strcmp(name, "filesystem_stdio.so") == 0) return &filesystem_handle;
    if (strcmp(name, "ref_soft.so") == 0 || strcmp(name, "libref_soft.so") == 0)
        return &renderer_handle;
    const char *relative = name;
    if (strncmp(name, "/xash/", 6) == 0) relative += 6;
    elf_file_t file = {0};
    qboolean embedded = strcmp(relative, "valve/cl_dlls/lakeshark-client.so") == 0;
#ifdef LAKESHARK_XASH_EMBEDDED_SERVER
    // The firmware carries the server module built with its client and imports.
    if (!embedded && strcmp(relative, "valve/dlls/lakeshark-hl-p4-v3.so") == 0) {
        embedded = true;
        file.payload = (uint8_t *)server_start;
        file.size = server_end - server_start;
    } else
#endif
    if (embedded) {
        file.payload = (uint8_t *)client_start;
        file.size = client_end - client_start;
    } else if (esp_elf_open(&file, relative) != 0) {
        COM_PushLibraryError("Cannot read the ELF module");
        return NULL;
    }
    esp_elf_t *module = calloc(1, sizeof(*module));
    if (!module) {
        if (!embedded) esp_elf_close(&file);
        COM_PushLibraryError("Cannot allocate the ELF module");
        return NULL;
    }
    int status = esp_elf_init(module);
    if (status == 0) status = esp_elf_relocate(module, file.payload, file.size);
    if (!embedded) esp_elf_close(&file);
    // The game modules built by link_hlsdk.py use an entry with this argument.
    // Requesting the entry also runs the module's C++ constructors.
    if (status == 0 && module->entry) {
        int result = 0;
        char *args[] = {(char *)&result, NULL};
        status = esp_elf_request(module, 0, 1, args);
    }
    if (status != 0) {
        esp_elf_deinit(module);
        free(module);
        COM_PushLibraryError("Cannot relocate or initialize the ELF module");
        return NULL;
    }
#ifdef LAKESHARK_XASH_DIAGNOSTICS
    ESP_LOGI("xash_elf", "%s loaded at %p (ELF base 0x%08x, %zu bytes)",
             relative, module->psegment, (unsigned)module->svaddr,
             (size_t)module->segment_size);
#endif
    return module;
}

void *COM_GetProcAddress(void *module, const char *name)
{
#ifdef LAKESHARK_XASH_MAINUI
    if (module == &mainui_handle) {
        if (strcmp(name, "GetMenuAPI") == 0) return mainui_connect;
        if (strcmp(name, "GetExtAPI") == 0) return mainui_GetExtAPI;
        return NULL;
    }
#endif
    if (module == &renderer_handle)
        return strcmp(name, "GetRefAPI") == 0 ? GetRefAPI : NULL;
    if (module == &filesystem_handle) {
        if (strcmp(name, "GetFSAPI") == 0) return GetFSAPI;
        if (strcmp(name, "CreateInterface") == 0) return CreateInterface;
        return NULL;
    }
    if (!module) return NULL;
    const esp_elf_t *elf = module;
    for (size_t i = 0; i < elf->num; ++i)
        if (elf->symtab[i].name && strcmp(elf->symtab[i].name, name) == 0)
            return elf->symtab[i].addr;
    return NULL;
}

void COM_FreeLibrary(void *module)
{
#ifdef LAKESHARK_XASH_MAINUI
    if (module == &mainui_handle) {
        while (mainui_tiles) {
            mainui_tile_t *tile = mainui_tiles;
            mainui_tiles = tile->next;
            mainui_free_pic(tile->name);
            free(tile);
        }
        mainui_loaded = false;
        return;
    }
#endif
    if (module && module != &filesystem_handle && module != &renderer_handle) {
        esp_elf_deinit(module);
        free(module);
    }
}

void *COM_GetProcAddressFromDependency(void *module, const char *dependency, const char *name)
{
    (void)module;
    (void)dependency;
    (void)name;
    return NULL;
}

void *COM_FunctionFromName(void *module, const char *name)
{
    return COM_GetProcAddress(module, name);
}

const char *COM_NameForFunction(void *module, void *address)
{
    if (!module || module == &filesystem_handle || module == &renderer_handle || !address) return NULL;
    const esp_elf_t *elf = module;
    for (size_t i = 0; i < elf->num; ++i)
        if (elf->symtab[i].addr == address) return elf->symtab[i].name;
#ifdef LAKESHARK_XASH_DIAGNOSTICS
    uintptr_t base = (uintptr_t)elf->psegment;
    uintptr_t ptr = (uintptr_t)address;
    if (ptr >= base && ptr - base < elf->segment_size) {
        ESP_LOGI("xash_elf", "Unresolved save callback: ELF address 0x%08x",
                 (unsigned)(ptr - base + elf->svaddr));
    } else {
        ESP_LOGI("xash_elf", "Unresolved save callback outside ELF: %p", address);
    }
#endif
    return NULL;
}
