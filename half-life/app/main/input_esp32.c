#include "common.h"
#include "client.h"
#include "input.h"
#include "keydefs.h"
#include "xash_esp32.h"
#include "display.h"
#include "esp_heap_caps.h"
#include "driver/uart.h"
#include "e3d.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "nvs.h"
#include "pad.h"
#ifdef LAKESHARK_XASH_TDISPLAY
#include "tdisplay.h"
#include "td_menu.h"
#endif
#include "ls_theme.h"
#include "ui_draw.h"
#include "profile_esp32.h"
#include "settings.h"
#include "waveshare_p4_touch.h"
#include <stdatomic.h>
#include <sys/stat.h>
#include <strings.h>
#include <dirent.h>

enum { RESUME, SAVE, LOAD, CONTROLS, SOUND, LIGHT, EXIT, TITLE, PAUSE_ROWS };
static const char *const rows[] = {
    "Resume", "Save game", "Load game", "Controls", "Sound", "Screen", "Exit Half-Life", "Main Menu",
};
static atomic_bool audio_muted;
static uint8_t audio_volume = 40;
static game_settings settings;
static bool controller_ready;
static bool pause_open, controls_open, paused_by_menu, look_mode;

/* System panel (hold Start): device and performance settings that apply live
   while the game keeps running beside the panel, plus the FPS readout. */
enum { SYS_SCREEN, SYS_SOUND, SYS_LOOK, SYS_SENS, SYS_DEADZONE, SYS_FPS, SYS_OCCLUSION, SYS_DLIGHTS,
       SYS_WEAPON, SYS_DITHER, SYS_ROWS };
static bool system_open;
static int system_row;
static uint8_t fps_mode;   // 0 off, 1 FPS, 2 FPS and frame time
static bool perf_occlusion = true, perf_dlights = true, perf_weapon = true, perf_dither;
// Right-stick turn speed, % of the engine's 100 deg/s at full push (hl_look).
static uint8_t look_speed = 60;
static int64_t start_since;
static bool start_was_held, start_used;
extern int r_studio_occlusion;  // video_esp32.c: 0 off, 2 cull models hidden behind walls
static bool stick_neutral, volume_neutral;
static bool touch_ready, touch_enabled = true;
// Second TK21: the original module is the left pod and the new one the right pod.
// The library and Half-Life share pad.c for the two-stick layout and its settings.
static bool dual_ready;
static int controls_row;
static uint16_t previous_dual;
typedef pad_state dual_pad;
enum { CONTROL_TOUCH, CONTROL_PODS, CONTROL_SIDES, CONTROL_ROWS };
static waveshare_p4_touch_sample touch_anchor;
static float yaw_delta, pitch_delta;
static int selection;
static uint8_t previous_buttons;
static int64_t hint_until;
static const char *notice;
static int menu_direction;
static int64_t menu_repeat;
static bool menu_touch;
#ifdef LAKESHARK_XASH_DIAGNOSTICS
static int64_t move_until;
static float move_x, move_y;
static uint8_t move_buttons;
static bool report_status;
#ifdef LAKESHARK_XASH_TDISPLAY
static bool td_in_title, td_title_quit;
#endif
static char receiving_command;
static size_t transition_length;
static char transition_request[96];
#endif

void xash_input_init(void)
{
#if defined(LAKESHARK_XASH_TDISPLAY)
    settings_defaults(&settings);
    settings.brightness = 78;
    audio_volume = 25;
    dual_ready = true;
    touch_ready = true; // Checked before mounting the card.
#elif defined(LAKESHARK_XASH_DB_HEADLESS)
    settings_defaults(&settings);
#else
    settings_load(&settings);
    nvs_handle_t store;
    if (nvs_open("lsgame", NVS_READONLY, &store) == ESP_OK) {
        uint8_t muted = 0;
        if (nvs_get_u8(store, "hl_mute", &muted) == ESP_OK && muted == 1) {
            atomic_store_explicit(&audio_muted, true, memory_order_relaxed);
            ESP_LOGI("xash_audio", "Speaker output muted (saved setting)");
        }
        uint8_t touch = 1;
        if (nvs_get_u8(store, "hl_touch", &touch) == ESP_OK) touch_enabled = touch != 0;
        uint8_t volume;
        if (nvs_get_u8(store, "hl_volume", &volume) == ESP_OK && volume <= 100) audio_volume = volume;
        uint8_t value;
        if (nvs_get_u8(store, "hl_fps", &value) == ESP_OK && value <= 2) fps_mode = value;
        if (nvs_get_u8(store, "hl_look", &value) == ESP_OK && value >= 20 && value <= 200) look_speed = value;
        if (nvs_get_u8(store, "hl_occl", &value) == ESP_OK) perf_occlusion = value != 0;
        if (nvs_get_u8(store, "hl_dlight", &value) == ESP_OK) perf_dlights = value != 0;
        if (nvs_get_u8(store, "hl_vmodel", &value) == ESP_OK) perf_weapon = value != 0;
        if (nvs_get_u8(store, "hl_dither", &value) == ESP_OK) perf_dither = value != 0;
        nvs_close(store);
    }
    controller_ready = pad_init() == ESP_OK;
    if (!controller_ready) ESP_LOGW("xash_input", "TK21 controller unavailable");
    dual_ready = controller_ready && pad_dual();
    // Sample the sticks on core 1 (below the audio, blit and MP3 tasks) so the
    // game thread spends no time in ADC reads.
    if (controller_ready && tk21_start_sampler(1, 3, 20) != ESP_OK)
        ESP_LOGW("xash_input", "TK21 sampler unavailable; polling on the game thread");
    touch_ready = waveshare_p4_touch_init() == ESP_OK;
    if (!touch_ready) ESP_LOGW("xash_input", "Touch camera unavailable");
#endif
#ifdef LAKESHARK_XASH_DIAGNOSTICS
    ESP_ERROR_CHECK(uart_driver_install(UART_NUM_0, 256, 0, 0, NULL, 0));
    // Discard any boot-time UART bytes before advertising diagnostic readiness.
    ESP_ERROR_CHECK(uart_flush_input(UART_NUM_0));
#endif
}

unsigned xash_brightness(void)
{
    return settings.brightness;
}

bool xash_audio_muted(void)
{
    return atomic_load_explicit(&audio_muted, memory_order_relaxed);
}

static esp_err_t save_preference(const char *key, uint8_t value)
{
#ifdef LAKESHARK_XASH_TDISPLAY
    return ESP_OK;
#endif
    nvs_handle_t store;
    esp_err_t result = nvs_open("lsgame", NVS_READWRITE, &store);
    if (result == ESP_OK) {
        result = nvs_set_u8(store, key, value);
        if (result == ESP_OK) result = nvs_commit(store);
        nvs_close(store);
    }
    return result;
}

unsigned xash_audio_volume(void)
{
    return audio_volume;
}

static void change_volume(int step)
{
    const uint8_t volume = bound(0, (int)audio_volume + step, 100);
    if (volume == audio_volume) return;
#ifdef LAKESHARK_XASH_HAS_AUDIO
    if (ESP_ERROR_CHECK_WITHOUT_ABORT(xash_apply_audio_volume(volume)) != ESP_OK) return;
#endif
    audio_volume = volume;
    ESP_ERROR_CHECK_WITHOUT_ABORT(save_preference("hl_volume", volume));
    ESP_LOGI("xash_audio", "Speaker volume %u%%", volume);
}

// Backlight level, shared with the library (the profile's brightness, 5-100%).
static void change_brightness(int step)
{
    const int level = bound(5, (int)settings.brightness + step, 100);
    if (level == settings.brightness) return;
    settings.brightness = level;
    ESP_ERROR_CHECK_WITHOUT_ABORT(game_display_brightness(level));
#ifndef LAKESHARK_XASH_TDISPLAY
    ESP_ERROR_CHECK_WITHOUT_ABORT(settings_save(&settings));
#endif
    ESP_LOGI("xash_input", "Brightness %d%%", level);
}

// Test runs: silence this session without changing the saved setting. Input init
// only ever sets the flag, so this may run before it (UART 'Q' at startup).
void xash_mute_session(void)
{
    atomic_store_explicit(&audio_muted, true, memory_order_relaxed);
    ESP_LOGI("xash_audio", "Speaker output muted for this session");
}

void xash_set_audio_muted(bool muted)
{
    if (atomic_exchange_explicit(&audio_muted, muted, memory_order_relaxed) != muted) {
        const esp_err_t error = save_preference("hl_mute", muted);
        if (error != ESP_OK)
            ESP_LOGW("xash_audio", "Could not save speaker setting: %s", esp_err_to_name(error));
    }
    ESP_LOGI("xash_audio", "Speaker output %s", muted ? "muted" : "enabled");
}

void xash_consume_look(float *pitch, float *yaw)
{
    *pitch += pitch_delta;
    *yaw += yaw_delta;
    pitch_delta = yaw_delta = 0;
}

static void touch_look(bool in_game)
{
    if (!in_game || !touch_ready || !touch_enabled) {
        touch_anchor.down = false;
        return;
    }
    waveshare_p4_touch_sample touch;
    const esp_err_t result = waveshare_p4_touch_read(&touch);
    if (result == ESP_ERR_NOT_FOUND) return;
    if (result != ESP_OK) {
        touch_anchor.down = false;
        return;
    }
    if (touch.down && touch_anchor.down && touch.id == touch_anchor.id) {
        // The PPA rotates the landscape frame 90 degrees counterclockwise.
        yaw_delta += (touch.y - touch_anchor.y) * .16f;
        pitch_delta += (touch.x - touch_anchor.x) * .16f;
    }
    touch_anchor = touch;
}

static void pause_close(void)
{
    if (paused_by_menu) Cbuf_AddText("pause\n");
    pause_open = false;
    controls_open = false;
    paused_by_menu = false;
}

/* Called by the engine after each save (quick or autosave). */
void xash_note_save(const char *name)
{
    nvs_handle_t store;
    if (nvs_open("lsgame", NVS_READWRITE, &store) != ESP_OK) return;
    if (nvs_set_str(store, "hl_lastsave", name) == ESP_OK) nvs_commit(store);
    nvs_close(store);
}

static bool save_exists(const char *name)
{
    char path[192];
    struct stat info;
    snprintf(path, sizeof(path), "%s/valve/save/%s.sav", xash_save_root, name);
    return stat(path, &info) == 0;
}

/* The last save written if it is still there; otherwise any save, newest by
   file time (unreliable without a clock, but better than nothing). */
static bool newest_save(char *name, size_t size)
{
    nvs_handle_t store;
    if (nvs_open("lsgame", NVS_READONLY, &store) == ESP_OK) {
        size_t length = size;
        const bool known = nvs_get_str(store, "hl_lastsave", name, &length) == ESP_OK;
        nvs_close(store);
        if (known && save_exists(name)) return true;
    }
    char folder[96], path[192];
    snprintf(folder, sizeof(folder), "%s/valve/save", xash_save_root);
    DIR *dir = opendir(folder);
    if (!dir) return false;
    time_t newest = 0;
    bool found = false;
    struct dirent *entry;
    while ((entry = readdir(dir))) {
        const size_t length = strlen(entry->d_name);
        if (length < 5 || length - 4 >= size || strcasecmp(entry->d_name + length - 4, ".sav")) continue;
        struct stat info;
        snprintf(path, sizeof(path), "%s/%s", folder, entry->d_name);
        if (stat(path, &info) != 0 || (found && info.st_mtime <= newest)) continue;
        newest = info.st_mtime;
        memcpy(name, entry->d_name, length - 4);
        name[length - 4] = 0;
        found = true;
    }
    closedir(dir);
    return found;
}

#ifdef LAKESHARK_XASH_TDISPLAY
#ifdef LAKESHARK_XASH_DIAGNOSTICS
static void diagnostic_input(tk21_state *pad, int64_t now);
#endif
// The desktop title menu leaves only a few rows of pixels for each touch.
// Select the launch action before allocating the engine's map and client.
int td_title(char *save, size_t size)
{
    bool saved = newest_save(save, size);
    if (saved && (strspn(save,"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-") != strlen(save)))
        saved = false;
    int selected=saved?1:0, action=3;
    bool pointing=false, redraw=true;
    if (game_display_init()!=ESP_OK) return 3;
    td_load_options();
    uint16_t *background=td_background();
    ESP_LOGI("xash_title","Touch menu ready, continue=%d background=%d",saved,background!=NULL);
    for (;;) {
#ifdef LAKESHARK_XASH_DIAGNOSTICS
        tk21_state cmd = {0};
        td_in_title = true;
        diagnostic_input(&cmd, esp_timer_get_time());
        td_in_title = false;
        if (td_title_quit) break;
        if (report_status) {
            report_status = false;
            ESP_LOGI("xash_title","Main menu visible=1");
        }
#endif
        float yaw=0,pitch=0;
        pad_state keys=td_input(true,true,&yaw,&pitch);
        int x,y;
        bool down=td_pointer(&x,&y), tap=down && !pointing;
        pointing=down;
        if (td_options_open) {
            td_edit_options(keys.pressed,tap,x,y);
        } else {
            if (keys.pressed & XB_B) break;
            if (keys.pressed & (XB_UP|XB_DOWN|XB_LEFT|XB_RIGHT)) {
                int step=keys.pressed & (XB_UP|XB_LEFT)?4:1;
                do selected=(selected+step)%5; while (selected==1 && !saved);
            }
            bool go=(keys.pressed & XB_A)!=0;
            if (tap && x<144 && y>=29 && y<114 && (saved || (y-29)/17!=1)) {
                selected=(y-29)/17;
                go=true;
            }
            if (go && (selected!=1 || saved)) {
                if (selected==3) td_open_options();
                else { action=selected; break; }
            }
        }
        if (redraw || keys.pressed || tap) {
            uint16_t *fb=game_display_buffer();
            td_clear_text();
            if (td_options_open) td_draw_options(fb);
            else td_draw_title(fb,background,saved,selected);
            if (game_display_present()!=ESP_OK || game_display_wait_visible()!=ESP_OK ||
                game_display_brightness(xash_brightness())!=ESP_OK) break;
            redraw=false;
        }
        vTaskDelay(pdMS_TO_TICKS(15));
    }
    free(background);
    return action;
}
#endif

static void pause_input(tk21_state pad)
{
    // A trial mapping is live: only A (keep) counts until it is kept or reverts.
    if (pad_trial_seconds_left()) {
        if (pad.pressed & PAD_A) pad_keep_trial();
        return;
    }
    if (pad.pressed & PAD_B) {
        if (controls_open) controls_open = false;
        else pause_close();
        return;
    }
    if (controls_open) {
        if (dual_ready) {
            if (fabsf(pad.y) < .3f) stick_neutral = true;
            if (stick_neutral && fabsf(pad.y) > .55f) {
                controls_row = (controls_row + (pad.y > 0 ? CONTROL_ROWS - 1 : 1)) % CONTROL_ROWS;
                stick_neutral = false;
            }
        }
        if (!(pad.pressed & PAD_A)) return;
        const int row = dual_ready ? controls_row : CONTROL_TOUCH;
        if (row == CONTROL_TOUCH && touch_ready) {
            touch_enabled = !touch_enabled;
            ESP_ERROR_CHECK_WITHOUT_ABORT(save_preference("hl_touch", touch_enabled));
        } else if (row == CONTROL_PODS) {
            pad_try_mapping(pad_layout() == PAD_POD_ENCLOSURE ? PAD_POD_FLAT : PAD_POD_ENCLOSURE, pad_swapped());
        } else if (row == CONTROL_SIDES) {
            pad_try_mapping(pad_layout(), !pad_swapped());
        }
        return;
    }
    if (fabsf(pad.y) < .3f) stick_neutral = true;
    if (stick_neutral && fabsf(pad.y) > .55f) {
        int count = xash_use_retail_menu() ? PAUSE_ROWS : TITLE;
        selection = (selection + (pad.y > 0 ? count - 1 : 1)) % count;
        stick_neutral = false;
    }
    const bool level_row = selection == SOUND || selection == LIGHT;
    if (!level_row || fabsf(pad.x) < .3f) volume_neutral = true;
    if (level_row && volume_neutral && fabsf(pad.y) < .3f && fabsf(pad.x) > .55f) {
        if (selection == SOUND) change_volume(pad.x > 0 ? 5 : -5);
        else change_brightness(pad.x > 0 ? 5 : -5);
        volume_neutral = false;
    }
    if (!(pad.pressed & PAD_A)) return;
    switch (selection) {
    case RESUME:
        pause_close();
        break;
    case SAVE:
        Cbuf_AddText("save lakeshark\n");
        pause_close();
        break;
    case LOAD: {
        // The newest save of any kind: the quick slot or a level-change autosave.
        char name[64], command[80];
        pause_close();
        if (newest_save(name, sizeof(name))) {
            snprintf(command, sizeof(command), "load \"%s\"\n", name);
            Cbuf_AddText(command);
        } else {
            notice = "[ NO SAVES YET ]";
            hint_until = esp_timer_get_time() + 2500000;
        }
        break;
    }
    case CONTROLS:
#ifdef LAKESHARK_XASH_TDISPLAY
        td_open_options();
        break;
#endif
        controls_open = true;
        controls_row = CONTROL_TOUCH;
        stick_neutral = false;
        break;
    case SOUND:
        xash_set_audio_muted(!xash_audio_muted());
        break;
    case LIGHT:
#ifdef LAKESHARK_XASH_TDISPLAY
        change_brightness(settings.brightness >= 90 ? 15 - settings.brightness : 15);
#endif
        break;
    case EXIT:
        Cbuf_AddText("quit\n");
        break;
    case TITLE:
#ifdef LAKESHARK_XASH_TDISPLAY
        pause_close();
        Cbuf_AddText("disconnect\n");
#else
        xash_return_to_title();
#endif
        break;
    }
}

static bool retail_menu_open(void)
{
    return xash_use_retail_menu() && cls.key_dest == key_menu && UI_IsVisible();
}

static void menu_key(int key)
{
    Key_Event(key, true);
    Key_Event(key, false);
}

static void retail_menu_input(tk21_state pad, int64_t now)
{
    int direction = 0;
    if (fabsf(pad.y) > .55f && fabsf(pad.y) >= fabsf(pad.x))
        direction = pad.y > 0 ? K_UPARROW : K_DOWNARROW;
    else if (fabsf(pad.x) > .55f)
        direction = pad.x > 0 ? K_RIGHTARROW : K_LEFTARROW;
    if (direction && (direction != menu_direction || now >= menu_repeat)) {
        menu_key(direction);
        menu_repeat = now + (direction == menu_direction ? 130000 : 360000);
    }
    menu_direction = direction;

    if (pad.pressed & (PAD_B | PAD_MENU)) menu_key(K_ESCAPE);
    else if (pad.pressed & PAD_A) menu_key(K_ENTER);
    if (!touch_ready || !retail_menu_open()) return;
#ifdef LAKESHARK_XASH_TDISPLAY
    int x, y;
    bool down = td_pointer(&x, &y);
    if (down) UI_MouseMove(x, y);
#else

    waveshare_p4_touch_sample touch;
    esp_err_t result = waveshare_p4_touch_read(&touch);
    if (result == ESP_ERR_NOT_FOUND) return;
    bool down = result == ESP_OK && touch.down;
    if (down) {
        int x = bound(0, (799 - (int)touch.y) * GAME_WIDTH / 800, GAME_WIDTH - 1);
        int y = bound(0, (int)touch.x * GAME_HEIGHT / 480, GAME_HEIGHT - 1);
        UI_MouseMove(x, y);
    }
#endif
    if (down != menu_touch) Key_Event(K_MOUSE1, down);
    menu_touch = down;
}

static void game_buttons(uint8_t held)
{
    static const struct { uint8_t button; int key; const char *command; } keys[] = {
        {PAD_A, K_A_BUTTON, "+jump"},
        {PAD_B, K_B_BUTTON, "+use"},
        {PAD_X, K_X_BUTTON, "+attack"},
        {PAD_Y, K_Y_BUTTON, "+reload"},
        {TK21_KEY, K_LSTICK, "+duck"},
    };
    static bool bindings_ready;
    if (!bindings_ready) {
        // The retail config can clear Xash's default controller bindings on startup.
        for (size_t i = 0; i < sizeof(keys) / sizeof(*keys); ++i)
            Key_SetBinding(keys[i].key, keys[i].command);
        bindings_ready = true;
    }
    uint8_t changed = held ^ previous_buttons;
    for (size_t i = 0; i < sizeof(keys) / sizeof(*keys); ++i) {
        if (changed & keys[i].button)
            Key_Event(keys[i].key, (held & keys[i].button) != 0);
    }
    previous_buttons = held;
}

static void dual_buttons(uint16_t held)
{
    static const struct { uint16_t button; int key; const char *command; } keys[] = {
        {XB_A, K_A_BUTTON, "+jump"},
        {XB_B, K_B_BUTTON, "+duck"},
        {XB_X, K_X_BUTTON, "+reload"},
        {XB_Y, K_Y_BUTTON, "+use"},
        {XB_RT, K_RTRIGGER, "+attack"},
        {XB_LT, K_LTRIGGER, "+attack2"},
        {XB_RB, K_R1_BUTTON, "invnext"},
        {XB_R3, K_RSTICK, "lastinv"},
        {XB_L3, K_LSTICK, "+duck"},
        {XB_UP, K_DPAD_UP, "impulse 100"},
        {XB_DOWN, K_DPAD_DOWN, "+speed"},
        {XB_LEFT, K_DPAD_LEFT, "invprev"},
        {XB_RIGHT, K_DPAD_RIGHT, "invnext"},
    };
    static bool bindings_ready;
    if (!bindings_ready) {
        // The retail config can clear these on startup, so set them on first use.
        for (size_t i = 0; i < sizeof(keys) / sizeof(*keys); ++i)
            Key_SetBinding(keys[i].key, keys[i].command);
        bindings_ready = true;
    }
    uint16_t changed = held ^ previous_dual;
    for (size_t i = 0; i < sizeof(keys) / sizeof(*keys); ++i) {
        if (changed & keys[i].button)
            Key_Event(keys[i].key, (held & keys[i].button) != 0);
    }
    previous_dual = held;
}

static dual_pad read_dual(void)
{
    return pad_poll(&settings);
}

// Menus keep the single-stick meaning: A selects, B goes back and Start pauses.
// Either stick or the D-pad navigates.
static tk21_state dual_menu_pad(const dual_pad *pad)
{
    tk21_state menu = {pad->lx, pad->ly, 0, 0};
    if (pad->held & XB_LEFT) menu.x = -1;
    if (pad->held & XB_RIGHT) menu.x = 1;
    if (pad->held & XB_UP) menu.y = 1;
    if (pad->held & XB_DOWN) menu.y = -1;
    if (fabsf(menu.x) < .3f && fabsf(menu.y) < .3f) {
        menu.x = pad->rx;
        menu.y = pad->ry;
    }
    static const uint16_t buttons[] = {XB_A, XB_B, XB_START};
    static const uint8_t legacy[] = {PAD_A, PAD_B, PAD_MENU};
    for (int i = 0; i < 3; ++i) {
        if (pad->held & buttons[i]) menu.held |= legacy[i];
        if (pad->pressed & buttons[i]) menu.pressed |= legacy[i];
    }
    return menu;
}

#ifdef LAKESHARK_XASH_DIAGNOSTICS
static void diagnostic_motion(int64_t now)
{
    int forward, side, yaw, pitch, duration, buttons, end = 0;
    if (sscanf(transition_request, "%4d %4d %5d %5d %4d %2d%n",
               &forward, &side, &yaw, &pitch, &duration, &buttons, &end) != 6 ||
        transition_request[end] || abs(forward) > 100 || abs(side) > 100 ||
        abs(yaw) > 1800 || abs(pitch) > 900 || duration < 0 || duration > 3000 ||
        buttons < 0 || buttons > 15) return;
    move_x = side / 100.0f;
    move_y = forward / 100.0f;
    yaw_delta += yaw / 10.0f;
    pitch_delta += pitch / 10.0f;
    move_until = now + duration * 1000;
    move_buttons = ((buttons & 1) ? PAD_A : 0) | ((buttons & 2) ? PAD_B : 0) |
                   ((buttons & 4) ? TK21_KEY : 0) | ((buttons & 8) ? PAD_X : 0);
}

static void diagnostic_combat_status(void)
{
    const frame_t *frame = &cl.frames[cl.parsecountmod];
    int weapon = frame->clientdata.m_iId;
    int clip = weapon > 0 && weapon < MAX_LOCAL_WEAPONS ? frame->weapondata[weapon].m_iClip : -1;
    ESP_LOGI("xash_bench", "combat map=%s weapon=%d clip=%d health=%.0f",
             clgame.mapname, weapon, clip, frame->clientdata.health);
}

static void diagnostic_command_byte(uint8_t byte, int64_t now)
{
    if (byte != '\n') {
        if (transition_length < sizeof(transition_request))
            transition_request[transition_length++] = byte;
        return;
    }

    const char command = receiving_command;
    receiving_command = 0;
    if (transition_length && transition_length < sizeof(transition_request) &&
        !memchr(transition_request, 0, transition_length)) {
        const char *map_chars = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-";
        const char *landmark_chars = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-/";
        transition_request[transition_length] = '\0';
#ifdef LAKESHARK_XASH_TDISPLAY
        if (command == '@') {
            if (transition_length && transition_length<=3 &&
                strspn(transition_request, "0123456789")==transition_length)
                td_test_key((unsigned)atoi(transition_request));
            transition_length=0;
            return;
        }
        if (command == 'T') {
            int id, x, y, end = 0;
            if (sscanf(transition_request, "%1d %5d %5d%n", &id, &x, &y, &end) == 3 &&
                transition_request[end] == 0) td_test_contact(id, x, y);
            transition_length = 0;
            return;
        }
#endif
        if (command == 'P') {
            diagnostic_motion(now);
            transition_length = 0;
            return;
        }
        if (command == 'B') {
            if (transition_length <= 3 && strspn(transition_request, "0123456789") == transition_length)
                xash_benchmark_start((unsigned)atoi(transition_request));
            transition_length = 0;
            return;
        }
        if (command == 'X') {
            // Console command for A/B runs, restricted to cvar-style text.
            const char *allowed = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_ .-";
            if (strspn(transition_request, allowed) == transition_length) {
                ESP_LOGI("xash_input", "console: %s", transition_request);
                Cbuf_AddTextf("%s\n", transition_request);
            }
            transition_length = 0;
            return;
        }
        if (command == 'M') {
            if (transition_length < 32 && strspn(transition_request, map_chars) == transition_length)
                Cbuf_AddTextf("map %s\n", transition_request);
            transition_length = 0;
            return;
        }
        char *landmark = strchr(transition_request, ' ');
        if (landmark) {
            *landmark++ = '\0';
            size_t map_length = strlen(transition_request);
            size_t landmark_length = strlen(landmark);
            if (map_length > 0 && map_length < 32 && landmark_length > 0 &&
                strspn(transition_request, map_chars) == map_length &&
                strspn(landmark, landmark_chars) == landmark_length) {
                Cbuf_AddTextf("changelevel2 %s %s\n", transition_request, landmark);
            }
        }
    }
    transition_length = 0;
}

static void diagnostic_input(tk21_state *pad, int64_t now)
{
    uint8_t bytes[16];
    int count = uart_read_bytes(UART_NUM_0, bytes, sizeof(bytes), 0);
    for (int i = 0; i < count; ++i) {
        if (receiving_command) {
            diagnostic_command_byte(bytes[i], now);
            continue;
        }
#ifdef LAKESHARK_XASH_TDISPLAY
        // No engine command buffer or game heap exists on the touch title.
        if (td_in_title && !strchr("TC@?q", bytes[i])) continue;
#endif
        switch (bytes[i]) {
#ifdef LAKESHARK_XASH_TDISPLAY
        case '@': case 'T': receiving_command = bytes[i]; break;
        case 'C': td_capture_scanout(); break;
#endif
        case 'c': xash_capture_frame(); break;
        case 'f': xash_hold_scanout(); break;
        case 'p': pad->pressed |= PAD_MENU; break;
        case 'a': pad->pressed |= PAD_A; break;
        case 'b': pad->pressed |= PAD_B; break;
        case 't': pad->pressed |= PAD_ALT; break;
        case 'w':
            if (retail_menu_open()) pad->y = 1;
            else { move_until = now + 1000000; move_x = 0; move_y = 1; move_buttons = 0; }
            break;
        case 's': if (retail_menu_open()) pad->y = -1; break;
        case 'h': if (retail_menu_open()) pad->x = -1; break;
        case 'l': if (retail_menu_open()) pad->x = 1; break;
        case 'u': xash_set_audio_muted(!xash_audio_muted()); break;
        case 'U': xash_set_audio_muted(true); break;
        case 'V': xash_set_audio_muted(false); break;
        case 'Q': xash_mute_session(); break;
        case '1': Cbuf_AddText("save lakeshark-verify\n"); break;
        case '2': Cbuf_AddText("load lakeshark-verify\n"); break;
        case '4': Cbuf_AddText("map c2a5f\n"); break;
        case '5': Cbuf_AddText("map c4a1f\n"); break;
        case '6': Cbuf_AddText("map c5a1\n"); break;
        case '7': Cbuf_AddText("save lakeshark-fps-check\n"); break;
        case '8': Cbuf_AddText("load lakeshark-fps-check\n"); break;
        case '9': Cbuf_AddText("load lakeshark-speech\n"); break;
        case 'i': xash_bench_want_view = 1; break;
        case 'F': Cbuf_AddText("pause\n"); break;
        case 'g': Cbuf_AddText("sv_cheats 1\nimpulse 101\n"); break;
        case 'k': Cbuf_AddText("weapon_9mmhandgun\n"); break;
        case 'j': diagnostic_combat_status(); break;
        case 'W': xash_bench_world_only = !xash_bench_world_only; break;
        case 'e': {
            extern int xash_phys_profile;
            xash_phys_profile = !xash_phys_profile;
            ESP_LOGI("xash_perf", "server physics profile %s", xash_phys_profile ? "on" : "off");
            break;
        }
        case 'Y': { extern void xash_pc_profile(bool); xash_pc_profile(true); break; }
        case 'y': { extern void xash_pc_profile(bool); xash_pc_profile(false); break; }
        case 'O': {
            // Studio occlusion: 0 off, 1 count only, 2 cull.
            extern int r_studio_occlusion;
            r_studio_occlusion = (r_studio_occlusion + 1) % 3;
            ESP_LOGI("xash_perf", "studio occlusion mode %d", r_studio_occlusion);
            break;
        }
        case 'J': xash_profile_request_surface_cache(0); break;
        case 'K': xash_profile_request_surface_cache(2); break;
        case 'H': xash_profile_request_surface_cache(3); break;
        case 'm': Cbuf_AddText("map c1a0\n"); break;
        case 'L': case 'P': case 'B': case 'M': case 'X': receiving_command = bytes[i]; break;
        case 'q':
#ifdef LAKESHARK_XASH_TDISPLAY
            if (td_in_title) { td_title_quit = true; break; }
#endif
            Cbuf_AddText("quit\n"); break;
        case 'Z': system_open = !system_open; break;  // System panel (normally: hold Start)
        case '?': report_status = true; break;
        }
    }
    if (now < move_until) {
        pad->x = move_x;
        pad->y = move_y;
        pad->held |= move_buttons;
    }
}
#endif

static void apply_performance(void)
{
#ifdef LAKESHARK_XASH_TDISPLAY
    perf_occlusion = (td_video.flags & TD_CULL) != 0;
    perf_dlights = (td_video.flags & TD_LIGHTS) != 0;
    perf_weapon = (td_video.flags & TD_HANDS) != 0;
    perf_dither = (td_video.flags & TD_DITHER) != 0;
    fps_mode = td_video.fps;
    td_set_shadow_lift((td_video.flags & TD_LIFT) != 0);
    static const float scale[] = {1.5f, 1.0f, .70f};
    Cvar_SetValue("sw_mipscale", scale[td_video.detail]);
    ESP_LOGI("video", "Applied flags=%u mip=%.2f fps=%u", td_video.flags,
             Cvar_VariableValue("sw_mipscale"), fps_mode);
#endif
    r_studio_occlusion = perf_occlusion ? 2 : 0;
    Cvar_SetValue("r_dynamic", perf_dlights);
    Cvar_SetValue("r_drawviewmodel", perf_weapon);
    Cvar_SetValue("sw_texfilt", perf_dither);
    Cvar_SetValue("joy_yaw", look_speed);
    Cvar_SetValue("joy_pitch", look_speed);
}

// A (dir 0) toggles or cycles; left/right (dir -1/+1) steps.
static void system_adjust(int dir)
{
    bool *flag = NULL;
    const char *key = NULL;
    switch (system_row) {
    case SYS_SCREEN: if (dir) change_brightness(dir * 5); return;
    case SYS_SOUND:
        if (dir) change_volume(dir * 5);
        else xash_set_audio_muted(!xash_audio_muted());
        return;
    case SYS_LOOK:
        if (!dir) return;
        look_speed = bound(20, look_speed + dir * 10, 200);
        apply_performance();
        ESP_ERROR_CHECK_WITHOUT_ABORT(save_preference("hl_look", look_speed));
        return;
    case SYS_SENS:
    case SYS_DEADZONE:
        // Shared with the library's Settings > Controls (the saved profile).
        if (!dir) return;
        if (system_row == SYS_SENS) settings.sensitivity = bound(50, settings.sensitivity + dir * 10, 150);
        else settings.deadzone = bound(0, settings.deadzone + dir, 35);
        ESP_ERROR_CHECK_WITHOUT_ABORT(settings_save(&settings));
        return;
    case SYS_FPS:
        fps_mode = (fps_mode + (dir < 0 ? 2 : 1)) % 3;
        ESP_ERROR_CHECK_WITHOUT_ABORT(save_preference("hl_fps", fps_mode));
        return;
    case SYS_OCCLUSION: flag = &perf_occlusion; key = "hl_occl"; break;
    case SYS_DLIGHTS: flag = &perf_dlights; key = "hl_dlight"; break;
    case SYS_WEAPON: flag = &perf_weapon; key = "hl_vmodel"; break;
    case SYS_DITHER: flag = &perf_dither; key = "hl_dither"; break;
    default: return;
    }
    *flag = !*flag;
    apply_performance();
    ESP_ERROR_CHECK_WITHOUT_ABORT(save_preference(key, *flag));
}

static void system_input(tk21_state pad)
{
    if (pad.pressed & PAD_B) {
        system_open = false;
        return;
    }
    if (fabsf(pad.y) < .3f) stick_neutral = true;
    if (stick_neutral && fabsf(pad.y) > .55f) {
        system_row = (system_row + (pad.y > 0 ? SYS_ROWS - 1 : 1)) % SYS_ROWS;
        stick_neutral = false;
    }
    if (fabsf(pad.x) < .3f) volume_neutral = true;
    if (volume_neutral && fabsf(pad.y) < .3f && fabsf(pad.x) > .55f) {
        system_adjust(pad.x > 0 ? 1 : -1);
        volume_neutral = false;
    }
    if (pad.pressed & PAD_A) system_adjust(0);
}

void xash_input_frame(void)
{
    static bool checked_menu;
    if (!checked_menu) {
        checked_menu = true;
        // The pad already applies the player's dead zone. The engine's own 12.5%
        // on top of it left only a short band between still and full speed, which
        // made the sticks feel like a D-pad.
        Cvar_SetValue("joy_forward_deadzone", 0);
        Cvar_SetValue("joy_side_deadzone", 0);
        Cvar_SetValue("joy_pitch_deadzone", 0);
        Cvar_SetValue("joy_yaw_deadzone", 0);
        apply_performance();
        if (xash_use_retail_menu() && !gameui.hInstance)
            Cbuf_AddText("map c0a0\n");
    }
    // With a local server the command reaches the server before its frame and the
    // client reads the result in the same frame, so movement prediction only repeats
    // the server's player physics. Client weapon prediction still runs.
    static int local_prediction = -1;
    if (cls.state == ca_active) {
        const int local = SV_Active() ? 1 : 0;
        if (local != local_prediction) {
            Cvar_SetValue("cl_nopred", local);
            local_prediction = local;
        }
    }
    bool in_retail_menu = retail_menu_open();
    if (cls.state != ca_active && !in_retail_menu) {
        touch_anchor.down = false;
        pitch_delta = yaw_delta = 0;
        return;
    }
    tk21_state pad = {0};
    dual_pad dual = {0};
    if (dual_ready) {
#ifdef LAKESHARK_XASH_TDISPLAY
        dual = td_input(in_retail_menu || pause_open || system_open, in_retail_menu, &yaw_delta, &pitch_delta);
#else
        dual = read_dual();
#endif
        pad.x = dual.lx;
        pad.y = dual.ly;
    } else if (controller_ready) {
        pad = tk21_poll();
        pad = settings_input(&settings, pad, tk21_read_raw());
    }
    int64_t now = esp_timer_get_time();
#ifdef LAKESHARK_XASH_DIAGNOSTICS
    diagnostic_input(&pad, now);
    if (dual_ready) {
        // Scripted input keeps its single-stick meaning: A jump, B use, X fire.
        static const uint8_t legacy[] = {PAD_A, PAD_B, PAD_X, TK21_KEY, PAD_MENU};
        static const uint16_t actions[] = {XB_A, XB_Y, XB_RT, XB_L3, XB_START};
        for (int i = 0; i < 5; ++i) {
            if (pad.held & legacy[i]) dual.held |= actions[i];
            if (pad.pressed & legacy[i]) dual.pressed |= actions[i];
        }
        dual.lx = pad.x;
        dual.ly = pad.y;
    }
#endif
    switch (pad_take_event()) {
    case PAD_EVENT_KEPT: notice = "[ LAYOUT KEPT ]"; hint_until = now + 2000000; break;
    case PAD_EVENT_REVERTED: notice = "[ NO A: LAYOUT BACK ]"; hint_until = now + 2500000; break;
    case PAD_EVENT_RESET: {
        // Both stick clicks held: pad defaults, display settings kept.
        const unsigned brightness = settings.brightness, theme = settings.theme;
        settings_defaults(&settings);
        settings.brightness = brightness;
        settings.theme = theme;
        ESP_ERROR_CHECK_WITHOUT_ABORT(settings_save(&settings));
        notice = "[ CONTROLS RESET ]";
        hint_until = now + 2500000;
        break;
    }
    default: break;
    }
    if (dual_ready) pad = dual_menu_pad(&dual);
    if (in_retail_menu) {
        if (previous_buttons) game_buttons(0);
        if (previous_dual) dual_buttons(0);
        touch_anchor.down = false;
        pitch_delta = yaw_delta = 0;
        retail_menu_input(pad, now);
#ifdef LAKESHARK_XASH_DIAGNOSTICS
        if (report_status) {
            report_status = false;
            ESP_LOGI("xash_title", "Main menu visible=%d", retail_menu_open());
        }
#endif
        return;
    }
    if (menu_touch) {
        Key_Event(K_MOUSE1, false);
        menu_touch = false;
    }
    menu_direction = 0;
    // Start: a tap pauses (on release), holding it 0.8 s opens System. Serial
    // test presses arrive without a hold and count as taps.
#ifdef LAKESHARK_XASH_TDISPLAY
    if (pause_open && !td_options_open && (pad.pressed & PAD_B)) {
        pad.pressed &= ~PAD_B;
        pad.pressed |= PAD_MENU;
    }
    pad.held &= ~PAD_MENU;
#endif
    const bool start_held = pad.held & PAD_MENU;
    bool start_tap = false;
    if (pad.pressed & PAD_MENU) {
        start_since = now;
        start_used = false;
        if (!start_held) start_tap = true;
    }
    if (start_held && !start_used && now - start_since >= 800000) {
        start_used = true;
        if (pause_open) pause_close();
        system_open = !system_open;
        stick_neutral = volume_neutral = false;
    }
    if (start_was_held && !start_held && !start_used) start_tap = true;
    start_was_held = start_held;
    if (start_tap) {
        if (system_open) {
            system_open = false;
        } else if (pause_open) {
            pause_close();
        } else {
            pause_open = true;
            paused_by_menu = !cl.paused && cl.maxclients <= 1;
            selection = RESUME;
            stick_neutral = false;
            if (paused_by_menu) Cbuf_AddText("pause\n");
        }
    } else if (system_open) {
        system_input(pad);
    } else if (pause_open) {
#ifdef LAKESHARK_XASH_TDISPLAY
        // Two columns of four touch targets. A tap activates the row.
        static bool pointing;
        int x, y;
        bool down = td_pointer(&x, &y);
        bool tap = down && !pointing;
        pointing = down;
        if (td_options_open) {
            td_options before = td_video;
            td_edit_options(dual.pressed, tap, x, y);
            if (memcmp(&before, &td_video, sizeof(before))) apply_performance();
        } else {
            if (tap && y >= 20 && y < 116 && (xash_use_retail_menu() || x < 100 || y < 92)) {
                selection = (x >= 100 ? 4 : 0) + (y - 20) / 24;
                pad.pressed |= PAD_A;
            }
            pause_input(pad);
        }
#else
        pause_input(pad);
#endif
    } else if (!dual_ready && (pad.pressed & PAD_ALT)) {
        look_mode = !look_mode;
        hint_until = now + 1600000;
        notice = look_mode ? "[ LOOK ]" : "[ MOVE ]";
    }

    const bool menu_up = pause_open || system_open;
    const bool in_game = !menu_up && cls.key_dest == key_game && !cl.paused && !cl.intermission;
    if (!in_game) pitch_delta = yaw_delta = 0;
#ifndef LAKESHARK_XASH_TDISPLAY
    touch_look(in_game);
#endif
    if (dual_ready) {
        const bool playing = !menu_up && cls.key_dest == key_game;
        dual_buttons(playing ? dual.held & ~XB_START : 0);
        Joy_AxisMotionEvent(JOY_AXIS_SIDE, playing ? (short)(dual.lx * 32767) : 0);
        Joy_AxisMotionEvent(JOY_AXIS_FWD, playing ? (short)(-dual.ly * 32767) : 0);
        Joy_AxisMotionEvent(JOY_AXIS_YAW, playing ? (short)(dual.rx * 32767) : 0);
        Joy_AxisMotionEvent(JOY_AXIS_PITCH, playing ? (short)(-dual.ry * 32767) : 0);
    } else {
        game_buttons(menu_up || cls.key_dest != key_game ? 0 : pad.held);
        short x = menu_up ? 0 : (short)(pad.x * 32767);
        short y = menu_up ? 0 : (short)(-pad.y * 32767);
        Joy_AxisMotionEvent(JOY_AXIS_SIDE, look_mode ? 0 : x);
        Joy_AxisMotionEvent(JOY_AXIS_FWD, look_mode ? 0 : y);
        Joy_AxisMotionEvent(JOY_AXIS_YAW, look_mode ? x : 0);
        Joy_AxisMotionEvent(JOY_AXIS_PITCH, look_mode ? y : 0);
    }
#ifdef LAKESHARK_XASH_DIAGNOSTICS
    if (report_status) {
        report_status = false;
        tk21_log();
        ESP_LOGI("xash_input", "state=%d menu=%d mode=%s row=%d map=%s origin=%.1f,%.1f,%.1f fov=%.1f yaw=%.1f pitch=%.1f touch=%d",
                 cls.state, pause_open, look_mode ? "look" : "move", selection,
                 clgame.mapname, cl.simorg[0], cl.simorg[1], cl.simorg[2], cl.local.scr_fov,
                 cl.viewangles[YAW], cl.viewangles[PITCH], touch_ready && touch_enabled);
    }
#endif
}

static const ls_tui_theme_t *const overlay_themes[] = {
    &ls_theme_terminal_bay, &ls_theme_amber, &ls_theme_phosphor,
};

static void darken(uint16_t *pixels, int left, int top, int width, int height)
{
    for (int y = top; y < top + height; ++y) {
        uint16_t *line = pixels + y * GAME_WIDTH;
        for (int x = left; x < left + width; ++x) line[x] = (line[x] >> 2) & 0x39e7;
    }
}

static const char *weapon_name(int id)
{
    static const char *const names[] = {
        "none", "Crowbar", "9mm pistol", ".357", "MP5", "Chaingun", "Crossbow", "Shotgun", "RPG",
        "Gauss", "Egon", "Hornet gun", "Grenades", "Tripmines", "Satchels", "Snarks",
    };
    return id >= 0 && id < (int)(sizeof(names) / sizeof(*names)) ? names[id] : "?";
}

// Tab cut into a frame's top border.
static void tab(uint16_t *f, int x, int y, const char *label, uint16_t hue)
{
    const int width = (int)strlen(label) * 7;
    ui_rect(f, x, y - 3, width + 14, 7, ui_pal[0]);
    ui_vline(f, x + 2, y - 3, y + 3, hue);
    ui_t11(f, x + 7, y - 6, label, hue);
    ui_vline(f, x + 10 + width, y - 3, y + 3, hue);
}

static void overlay_row(uint16_t *f, int y, const char *label, bool active, uint16_t hue)
{
    ui_rect(f, 22, y + 2, active ? 3 : 1, 12, active ? hue : ui_pal[8]);
    if (active) ui_brackets(f, 28, y - 1, 140, 17, hue);
    ui_t11(f, 34, y + 1, label, active ? hue : ui_pal[15]);
}

static void button_chart(uint16_t *f, int y, uint16_t hue)
{
    (void)hue;
    if (dual_ready) {
        static const char *const map[][2] = {
            {"A", "Jump"}, {"B", "Crouch"}, {"X", "Reload"}, {"Y", "Use"},
            {"RT", "Fire"}, {"LT", "Alt fire"}, {"RB", "Next gun"}, {"R3", "Last gun"},
            {"^", "Light"}, {"<>", "Weapons"},
        };
        for (int i = 0; i < 10; ++i)
            ui_chip(f, 34 + (i % 2) * 130, y + (i / 2) * 13, map[i][0], map[i][1], ui_button_color(map[i][0][0]));
    } else {
        static const char *const map[][2] = {
            {"A", "Jump"}, {"B", "Use"}, {"X", "Fire"}, {"Y", "Reload"}, {"K", "Crouch"}, {"Alt", "Look"},
        };
        for (int i = 0; i < 6; ++i)
            ui_chip(f, 34 + (i % 2) * 130, y + (i / 2) * 13, map[i][0], map[i][1], ui_button_color(map[i][0][0]));
    }
}

// Frame timing for the readout and the System panel, measured at presentation.
static float frame_ms_avg;
static char fps_text[24];

static void draw_fps(uint16_t *pixels, uint16_t hue)
{
    static int64_t last, next_text;
    const int64_t now = esp_timer_get_time();
    if (last) {
        const float ms = (now - last) / 1000.0f;
        frame_ms_avg = frame_ms_avg ? frame_ms_avg + (ms - frame_ms_avg) * 0.1f : ms;
    }
    last = now;
    if (now >= next_text && frame_ms_avg > 0) {
        next_text = now + 250000;
        if (fps_mode == 2) snprintf(fps_text, sizeof(fps_text), "%.1f FPS %.0fms", 1000 / frame_ms_avg, frame_ms_avg);
        else snprintf(fps_text, sizeof(fps_text), "%.1f FPS", 1000 / frame_ms_avg);
    }
    if (!fps_mode || system_open || pause_open || !fps_text[0]) return;
    const int width = (int)strlen(fps_text) * 7 + 10;
    darken(pixels, GAME_WIDTH - width - 4, 4, width, 15);
    // Colour for meaning: green smooth, amber playable, red slow.
    const float fps = 1000 / frame_ms_avg;
    ui_t11(pixels, GAME_WIDTH - width + 1, 6, fps_text, fps >= 20 ? ui_pal[10] : fps >= 12 ? ui_pal[11] : ui_pal[9]);
    (void)hue;
}

static void system_toggle(uint16_t *pixels, int y, bool on, const char *yes, const char *no)
{
    ui_lamp(pixels, 112, y + 7, on, ui_pal[10]);
    ui_t11(pixels, 121, y + 1, on ? yes : no, on ? ui_pal[10] : ui_pal[8]);
}

static void draw_system(uint16_t *pixels, uint16_t hue)
{
    // Left panel; the game keeps running on the right so changes show at once.
    const int left = 8, top = 10, width = 172, height = GAME_HEIGHT - 18;
    darken(pixels, left, top - 4, width, height + 6);
    ui_frame_box(pixels, left, top, width, height, hue);
    tab(pixels, left + 8, top, "SYSTEM", hue);
    char text[40];
    static const char *const labels[] = {
        "Screen", "Sound", "Look speed", "Stick sens", "Dead zone", "FPS", "Occlusion", "D-lights",
        "Weapon", "Dither",
    };
    for (int row = 0; row < SYS_ROWS; ++row) {
        const int y = top + 8 + row * 13;
        const bool active = row == system_row;
        ui_rect(pixels, left + 6, y + 2, active ? 3 : 1, 11, active ? hue : ui_pal[8]);
        ui_t11(pixels, left + 14, y + 1, labels[row], active ? hue : ui_pal[15]);
        switch (row) {
        case SYS_SCREEN:
            ui_meter(pixels, 100, y + 1, 4, settings.brightness, 5, 100, active ? hue : ui_dim(hue, 11));
            snprintf(text, sizeof(text), "%u%%", (unsigned)settings.brightness);
            ui_t11(pixels, 144, y + 1, text, ui_pal[7]);
            break;
        case SYS_SOUND: {
            const bool off = xash_audio_muted();
            ui_meter(pixels, 100, y + 1, 4, audio_volume, 0, 100, off ? ui_pal[8] : (active ? hue : ui_dim(hue, 11)));
            snprintf(text, sizeof(text), off ? "off" : "%u%%", audio_volume);
            ui_t11(pixels, 144, y + 1, text, off ? ui_pal[8] : ui_pal[7]);
            break;
        }
        case SYS_LOOK:
        case SYS_SENS:
        case SYS_DEADZONE: {
            const int value = row == SYS_LOOK ? look_speed : row == SYS_SENS ? settings.sensitivity : settings.deadzone;
            const int low = row == SYS_LOOK ? 20 : row == SYS_SENS ? 50 : 0;
            const int high = row == SYS_LOOK ? 200 : row == SYS_SENS ? 150 : 35;
            ui_meter(pixels, 100, y + 1, 4, value, low, high, active ? hue : ui_dim(hue, 11));
            snprintf(text, sizeof(text), "%d%%", value);
            ui_t11(pixels, 144, y + 1, text, ui_pal[7]);
            break;
        }
        case SYS_FPS: {
            static const char *const modes[] = {"off", "FPS", "FPS+ms"};
            ui_t11(pixels, 112, y + 1, modes[fps_mode], fps_mode ? ui_pal[14] : ui_pal[8]);
            break;
        }
        case SYS_OCCLUSION: system_toggle(pixels, y, perf_occlusion, "on", "off"); break;
        case SYS_DLIGHTS: system_toggle(pixels, y, perf_dlights, "on", "off"); break;
        case SYS_WEAPON: system_toggle(pixels, y, perf_weapon, "shown", "hidden"); break;
        case SYS_DITHER: system_toggle(pixels, y, perf_dither, "on", "off"); break;
        }
    }

    // What the selected row does, then live numbers.
    static const char *const notes[] = {
        "backlight, < > level", "A mutes, < > level", "right stick turn rate", "both sticks, < > level",
        "stick rest area", "corner readout", "skip hidden models",
        "flash and blast light", "first-person gun", "smoother, slower",
    };
    int y = top + 8 + SYS_ROWS * 13 + 2;
    ui_t11(pixels, left + 14, y, notes[system_row], ui_pal[8]);
    y += 13;
    ui_dotted(pixels, left + 6, left + width - 7, y, ui_pal[8]);
    y += 4;
    const float fps = frame_ms_avg > 0 ? 1000 / frame_ms_avg : 0;
    snprintf(text, sizeof(text), "%.1f", fps);
    ui_t11(pixels, left + 14, y, text, fps >= 20 ? ui_pal[10] : fps >= 12 ? ui_pal[11] : ui_pal[9]);
    snprintf(text, sizeof(text), "fps  %.0f ms", frame_ms_avg);
    ui_t11(pixels, left + 14 + 35, y, text, ui_pal[7]);
}

void xash_draw_controls(uint16_t *pixels)
{
    ui_pal = overlay_themes[settings.theme < 3 ? settings.theme : 0]->palette;
    const uint16_t hue = ui_pal[11];
#ifdef LAKESHARK_XASH_TDISPLAY
    if (pause_open || system_open || cls.state != ca_active) td_clear_text();
#endif
    const int next = GameState->nextstate;
    if (cls.state == ca_active && !GameState->backgroundMap &&
        (next == STATE_CHANGELEVEL || next == STATE_LOAD_LEVEL || next == STATE_LOAD_GAME)) {
        // A level change or load draws one last game frame, which the panel holds
        // for the whole load. Mark it so the frozen frame reads as loading.
        const int width = 120, height = 26, left = (GAME_WIDTH - width) / 2, top = GAME_HEIGHT / 2 - 34;
        darken(pixels, left, top, width, height);
        ui_frame_box(pixels, left, top, width, height, hue);
        ui_t11(pixels, left + 18, top + 7, "LOADING", hue);
        ui_t11(pixels, left + 74, top + 7, "...", ui_pal[7]);
        return;
    }
    if (cls.state != ca_active) return;
    draw_fps(pixels, hue);
    if (system_open) {
        draw_system(pixels, hue);
        return;
    }
    if (!pause_open) {
        if (notice && esp_timer_get_time() < hint_until) {
            darken(pixels, 6, 4, (int)strlen(notice) * 7 + 10, 17);
            ui_t11(pixels, 11, 6, notice, ui_pal[14]);
        }
        return;
    }

    // Dim the game, then a framed panel with the map cut into its border.
    darken(pixels, 0, 0, GAME_WIDTH, GAME_HEIGHT);
#ifdef LAKESHARK_XASH_TDISPLAY
    if (td_options_open) { td_draw_options(pixels); return; }
    const uint16_t amber=0xfd87;
    td_label(8, 2, "HALF-LIFE   /   PAUSED", 3, amber);
    const char *names[] = {"Resume", "Save Game", "Load Game", "Options",
        xash_audio_muted() ? "Unmute" : "Mute", "Brightness", "LakeShark", "Main Menu"};
    for (int i = 0; i < (xash_use_retail_menu() ? PAUSE_ROWS : TITLE); ++i) {
        int x = 4 + 100 * (i / 4), y = 20 + 24 * (i % 4);
        ui_rect(pixels, x, y, 92, 22, i == selection ? 0x59e2 : 0x3185);
        if (i == selection) ui_rect(pixels, x, y, 2, 22, amber);
        td_label(x + 6, y + 4, names[i], 4, i == selection ? amber : 0xffbd);
    }
    return;
#endif
    const int left = 14, top = 12, width = GAME_WIDTH - 28, height = GAME_HEIGHT - 24;
    ui_frame_box(pixels, left, top, width, height, hue);
    tab(pixels, left + 8, top, controls_open ? "CONTROLS" : "PAUSED", hue);
    char text[48];
    snprintf(text, sizeof(text), "%.16s", clgame.mapname);
    const int map_width = (int)strlen(text) * 7;
    ui_rect(pixels, left + width - map_width - 16, top - 3, map_width + 10, 7, ui_pal[0]);
    ui_t11(pixels, left + width - map_width - 11, top - 6, text, ui_pal[7]);

    const int footer_y = top + height - 17;
    ui_dotted(pixels, left + 6, left + width - 7, footer_y - 3, ui_pal[8]);
    if (controls_open) {
        int y = top + 12;
        const int rows_shown = dual_ready ? CONTROL_ROWS : 1;
        for (int row = 0; row < rows_shown; ++row, y += 17) {
            const bool active = (dual_ready ? controls_row : CONTROL_TOUCH) == row;
            static const char *const labels[] = {"Touch look", "Stick pods", "Pod sides"};
            overlay_row(pixels, y, labels[row], active, hue);
            if (row == CONTROL_TOUCH) {
                const bool on = touch_ready && touch_enabled;
                ui_lamp(pixels, 186, y + 7, on, ui_pal[10]);
                ui_t11(pixels, 195, y + 1, !touch_ready ? "n/a" : on ? "ON" : "off", on ? ui_pal[10] : ui_pal[8]);
            } else {
                const char *value = row == CONTROL_PODS ? (pad_layout() == PAD_POD_ENCLOSURE ? "Enclosure" : "Flat")
                                                        : (pad_swapped() ? "Swapped" : "Normal");
                if (active) ui_t11(pixels, 180, y + 1, "<", hue);
                ui_t11(pixels, 190, y + 1, value, active ? ui_pal[15] : ui_pal[7]);
                if (active) ui_t11(pixels, 194 + (int)strlen(value) * 7, y + 1, ">", hue);
            }
        }
        button_chart(pixels, y + 6, hue);
        if (pad_trial_seconds_left()) {
            char keep[40];
            snprintf(keep, sizeof(keep), "KEEP THIS LAYOUT  back in %d s", pad_trial_seconds_left());
            ui_chip(pixels, left + 8, footer_y, "A", keep, ui_button_color('A'));
            return;
        }
        int x = ui_chip(pixels, left + 8, footer_y, "A", "CHANGE", ui_button_color('A'));
        ui_chip(pixels, x, footer_y, "B", "BACK", ui_button_color('B'));
        return;
    }

    static const char *const notes[] = {
        "back to the game", "quick slot", "newest save", "sticks and touch", "A mutes, < > level",
        "brightness, < > level", "to the library", "title screen",
    };
    const int count = xash_use_retail_menu() ? PAUSE_ROWS : TITLE;
    for (int row = 0; row < count; ++row) {
        const int y = top + 10 + row * 16;
        const bool active = row == selection;
        overlay_row(pixels, y, rows[row], active, hue);
        if (row == SOUND) {
            const bool off = xash_audio_muted();
            ui_meter(pixels, 92, y + 1, 5, audio_volume, 0, 100, off ? ui_pal[8] : (active ? hue : ui_dim(hue, 11)));
            snprintf(text, sizeof(text), off ? "off" : "%u%%", audio_volume);
            ui_t11(pixels, 143, y + 1, text, off ? ui_pal[8] : ui_pal[7]);
        } else if (row == LIGHT) {
            ui_meter(pixels, 92, y + 1, 5, settings.brightness, 5, 100, active ? hue : ui_dim(hue, 11));
            snprintf(text, sizeof(text), "%u%%", (unsigned)settings.brightness);
            ui_t11(pixels, 143, y + 1, text, ui_pal[7]);
        }
    }

    // Right column: what is happening now.
    const int rx = 182;
    ui_dotted_v(pixels, rx - 6, top + 8, footer_y - 6, ui_pal[8]);
    const frame_t *frame = &cl.frames[cl.parsecountmod];
    const int health = (int)frame->clientdata.health;
    ui_t11(pixels, rx, top + 10, "HEALTH", ui_pal[8]);
    ui_meter(pixels, rx, top + 23, 10, health > 100 ? 100 : health < 0 ? 0 : health, 0, 100,
             health > 50 ? ui_pal[10] : health > 25 ? ui_pal[11] : ui_pal[9]);
    snprintf(text, sizeof(text), "%d", health);
    ui_t11(pixels, rx + 92, top + 10, text, ui_pal[15]);
    const int weapon = frame->clientdata.m_iId;
    ui_t11(pixels, rx, top + 42, "WEAPON", ui_pal[8]);
    ui_t11(pixels, rx, top + 55, weapon_name(weapon), ui_pal[15]);
    if (weapon > 0 && weapon < MAX_LOCAL_WEAPONS && frame->weapondata[weapon].m_iClip >= 0) {
        snprintf(text, sizeof(text), "clip %d", frame->weapondata[weapon].m_iClip);
        ui_t11(pixels, rx, top + 68, text, ui_pal[7]);
    }
    ui_t11(pixels, rx, top + 88, "NOTE", ui_pal[8]);
    ui_t11(pixels, rx, top + 101, notes[selection], ui_pal[7]);

    if (selection == SOUND) {
        int x = ui_chip(pixels, left + 8, footer_y, "A", "MUTE", ui_button_color('A'));
        x = ui_chip(pixels, x, footer_y, "<>", "VOLUME", ui_pal[7]);
        ui_chip(pixels, x, footer_y, "B", "RESUME", ui_button_color('B'));
    } else if (selection == LIGHT) {
        int x = ui_chip(pixels, left + 8, footer_y, "<>", "BRIGHTNESS", ui_pal[7]);
        ui_chip(pixels, x, footer_y, "B", "RESUME", ui_button_color('B'));
    } else {
        int x = ui_chip(pixels, left + 8, footer_y, "A", "SELECT", ui_button_color('A'));
        ui_chip(pixels, x, footer_y, "B", "RESUME", ui_button_color('B'));
    }
}
