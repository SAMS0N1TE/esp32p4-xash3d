#include "pad.h"
#include "esp_log.h"
#include "esp_timer.h"

static const char *TAG = "pad";
static bool ready, dual;
static pad_pod_layout layout;
static bool swapped;
static uint16_t previous;

static struct {
    bool active;
    pad_pod_layout layout;   /* mapping to restore */
    bool swapped;
    int64_t deadline;
} trial;
static pad_event event;
static int64_t reset_since;

esp_err_t pad_init(void)
{
    if (ready) return ESP_OK;
    static const tk21_pinout left = { .x_gpio = 21, .y_gpio = 22, .buttons_gpio = 49, .key_gpio = 5 };
    static const tk21_pinout right = { .x_gpio = 50, .y_gpio = 51, .buttons_gpio = 52, .key_gpio = 3 };
    esp_err_t error = tk21_init(&left);
    if (error != ESP_OK && error != ESP_ERR_INVALID_STATE) return error;
    dual = tk21_init_module(1, &right, true) == ESP_OK || tk21_present(1);
    layout = settings_pref("hl_pods", PAD_POD_FLAT) == PAD_POD_ENCLOSURE ? PAD_POD_ENCLOSURE : PAD_POD_FLAT;
    swapped = settings_pref("hl_swap", 0) == 1;
    ready = true;
    ESP_LOGI(TAG, "%s layout, pods %s%s", dual ? "Two-stick" : "Single-stick",
             layout == PAD_POD_ENCLOSURE ? "enclosure" : "flat", swapped ? " swapped" : "");
    return ESP_OK;
}

bool pad_dual(void) { return dual; }
pad_pod_layout pad_layout(void) { return layout; }
bool pad_swapped(void) { return swapped; }

void pad_set_layout(pad_pod_layout value)
{
    layout = value;
    settings_set_pref("hl_pods", value == PAD_POD_ENCLOSURE);
}

void pad_set_swapped(bool value)
{
    swapped = value;
    settings_set_pref("hl_swap", value);
}

void pad_try_mapping(pad_pod_layout value, bool swap)
{
    if (!trial.active) {
        trial.layout = layout;
        trial.swapped = swapped;
    }
    trial.active = true;
    trial.deadline = esp_timer_get_time() + PAD_TRIAL_SECONDS * 1000000LL;
    layout = value;
    swapped = swap;
    ESP_LOGI(TAG, "trying pods %s%s", layout == PAD_POD_ENCLOSURE ? "enclosure" : "flat",
             swapped ? " swapped" : "");
}

int pad_trial_seconds_left(void)
{
    if (!trial.active) return 0;
    const int64_t left = trial.deadline - esp_timer_get_time();
    return left > 0 ? (int)((left + 999999) / 1000000) : 1;
}

bool pad_keep_trial(void)
{
    if (!trial.active) return false;
    trial.active = false;
    pad_set_layout(layout);
    pad_set_swapped(swapped);
    event = PAD_EVENT_KEPT;
    ESP_LOGI(TAG, "kept pods %s%s", layout == PAD_POD_ENCLOSURE ? "enclosure" : "flat",
             swapped ? " swapped" : "");
    return true;
}

pad_event pad_take_event(void)
{
    const pad_event taken = event;
    event = PAD_EVENT_NONE;
    return taken;
}

/* Trial keep/revert and the hold-to-reset gesture, applied to each poll. */
static void watch_mapping(pad_state *pad)
{
    const int64_t now = esp_timer_get_time();
    if (trial.active) {
        if (now >= trial.deadline) {
            trial.active = false;
            layout = trial.layout;
            swapped = trial.swapped;
            event = PAD_EVENT_REVERTED;
            ESP_LOGI(TAG, "trial timed out; pods back to %s%s",
                     layout == PAD_POD_ENCLOSURE ? "enclosure" : "flat", swapped ? " swapped" : "");
        }
    }
    // Stick clicks are wired straight to GPIOs, so they stay put in any mapping.
    const uint16_t gesture = dual ? (XB_L3 | XB_R3) : (XB_L3 | XB_START);
    if ((pad->held & gesture) != gesture) {
        reset_since = 0;
        return;
    }
    if (!reset_since) reset_since = now;
    if (reset_since > 0 && now - reset_since >= PAD_RESET_SECONDS * 1000000LL) {
        reset_since = -1;   // once per hold
        trial.active = false;
        pad_set_layout(PAD_POD_FLAT);
        pad_set_swapped(false);
        event = PAD_EVENT_RESET;
        ESP_LOGI(TAG, "controls reset by holding the stick clicks");
    }
}

tk21_raw_state pad_raw(int module)
{
    return module ? tk21_read_raw_module(1) : tk21_read_raw();
}

// Rotates one module into the player's frame and returns its face buttons in
// bottom, right, left, top order. rotation is 0 for a flat module, -1 for the
// enclosure's left pod (turned 90 degrees clockwise) and +1 for the right pod
// (turned 90 degrees counterclockwise).
static void orient(tk21_state in, int rotation, float *x, float *y, uint8_t face[4])
{
    static const uint8_t faces[3][4] = {
        {TK21_U6, TK21_U8, TK21_U5, TK21_U7},  // clockwise
        {TK21_U5, TK21_U6, TK21_U7, TK21_U8},  // flat
        {TK21_U7, TK21_U5, TK21_U8, TK21_U6},  // counterclockwise
    };
    if (rotation < 0) {
        *x = in.y;
        *y = -in.x;
    } else if (rotation > 0) {
        *x = -in.y;
        *y = in.x;
    } else {
        *x = in.x;
        *y = in.y;
    }
    for (int i = 0; i < 4; ++i) face[i] = faces[rotation + 1][i];
}

// map: bottom, right, left, top, Menu button, Alt button, stick press.
static uint16_t bits(uint8_t buttons, const uint8_t face[4], const uint16_t map[7])
{
    uint16_t out = 0;
    for (int i = 0; i < 4; ++i)
        if (buttons & face[i]) out |= map[i];
    if (buttons & TK21_U11) out |= map[4];
    if (buttons & TK21_U10) out |= map[5];
    if (buttons & TK21_KEY) out |= map[6];
    return out;
}

pad_state pad_poll(const game_settings *settings)
{
    pad_state pad = { .dual = dual };
    if (!ready) return pad;
    tk21_state first = settings_input(settings, tk21_poll(), tk21_read_raw());
    uint16_t held;
    if (dual) {
        static const uint16_t left_map[7] = {XB_DOWN, XB_RIGHT, XB_LEFT, XB_UP, XB_START, XB_LT, XB_L3};
        static const uint16_t right_map[7] = {XB_A, XB_B, XB_X, XB_Y, XB_RT, XB_RB, XB_R3};
        // Both sticks get the player's dead zone and sensitivity; the calibration
        // belongs to module 0. Invert applies to the look stick, below.
        tk21_state second = tk21_poll_module(1);
        const tk21_raw_state raw0 = tk21_read_raw(), raw1 = tk21_read_raw_module(1);
        first.x = settings_stick_axis(settings, &raw0, 0, true, false);
        first.y = settings_stick_axis(settings, &raw0, 1, true, false);
        second.x = settings_stick_axis(settings, &raw1, 0, false, false);
        second.y = settings_stick_axis(settings, &raw1, 1, false, false);
        tk21_state left = swapped ? second : first;
        tk21_state right = swapped ? first : second;
        uint8_t face[4];
        orient(left, layout == PAD_POD_ENCLOSURE ? -1 : 0, &pad.lx, &pad.ly, face);
        held = bits(left.held, face, left_map);
        orient(right, layout == PAD_POD_ENCLOSURE ? 1 : 0, &pad.rx, &pad.ry, face);
        held |= bits(right.held, face, right_map);
        if (settings->invert & 1) pad.rx = -pad.rx;
        if (settings->invert & 2) pad.ry = -pad.ry;
    } else {
        static const uint16_t single_map[7] = {XB_A, XB_B, XB_X, XB_Y, XB_START, XB_ALT, XB_L3};
        static const uint8_t flat[4] = {TK21_U5, TK21_U6, TK21_U7, TK21_U8};
        pad.lx = first.x;
        pad.ly = first.y;
        held = bits(first.held, flat, single_map);
    }
    pad.held = held;
    pad.pressed = held & ~previous;
    previous = held;
    watch_mapping(&pad);
    return pad;
}

tk21_state pad_legacy(const pad_state *pad)
{
    static const struct { uint16_t from; uint8_t to; } map[] = {
        {XB_A, PAD_A}, {XB_B, PAD_B}, {XB_X, PAD_X}, {XB_Y, PAD_Y}, {XB_START, PAD_MENU},
        {XB_ALT, PAD_ALT}, {XB_RB, PAD_ALT}, {XB_L3, TK21_KEY}, {XB_R3, TK21_KEY},
    };
    tk21_state out = { .x = pad->lx, .y = pad->ly };
    for (size_t i = 0; i < sizeof(map) / sizeof(*map); ++i) {
        if (pad->held & map[i].from) out.held |= map[i].to;
        if (pad->pressed & map[i].from) out.pressed |= map[i].to;
    }
    return out;
}
