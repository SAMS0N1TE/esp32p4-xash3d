#pragma once
#include "settings.h"
#include <stdbool.h>
#include <stdint.h>

/* One controller layout for the library, its games and Half-Life. With a second
   TK21 the original module is the left pod (move, D-pad, Start, LT) and the new
   one the right pod (look, A/B/X/Y, RT, RB). A single module keeps its original
   meaning: A bottom, B right, X left, Y top, Menu, Alt and the stick press. */
enum {
    XB_A = 1u << 0, XB_B = 1u << 1, XB_X = 1u << 2, XB_Y = 1u << 3,
    XB_RT = 1u << 4, XB_RB = 1u << 5, XB_R3 = 1u << 6,
    XB_START = 1u << 7, XB_LT = 1u << 8, XB_L3 = 1u << 9,
    XB_UP = 1u << 10, XB_DOWN = 1u << 11, XB_LEFT = 1u << 12, XB_RIGHT = 1u << 13,
    XB_ALT = 1u << 14,  /* single module only: the Alt button */
};

typedef struct {
    float lx, ly, rx, ry;   /* +x right, +y up, after calibration and orientation */
    uint16_t held, pressed;
    bool dual;              /* both modules present */
} pad_state;

typedef enum { PAD_POD_FLAT, PAD_POD_ENCLOSURE } pad_pod_layout;

esp_err_t pad_init(void);
bool pad_dual(void);
pad_state pad_poll(const game_settings *settings);
/* Latest raw readings of module 0 (calibration) or module 1. */
tk21_raw_state pad_raw(int module);

pad_pod_layout pad_layout(void);
bool pad_swapped(void);
/* Saved immediately: only for resets. Menus use pad_try_mapping. */
void pad_set_layout(pad_pod_layout layout);
void pad_set_swapped(bool swapped);

/* A layout or side change can move A and B away from where the player expects,
   so menus apply it as a trial: live but unsaved. The menu calls
   pad_keep_trial when A is pressed (in the new mapping) within
   PAD_TRIAL_SECONDS; otherwise pad_poll puts the previous mapping back. */
#define PAD_TRIAL_SECONDS 10
void pad_try_mapping(pad_pod_layout layout, bool swapped);
bool pad_keep_trial(void);          /* true if a trial was running and is now saved */
int pad_trial_seconds_left(void);   /* 0 when no trial is running */
typedef enum { PAD_EVENT_NONE, PAD_EVENT_KEPT, PAD_EVENT_REVERTED, PAD_EVENT_RESET } pad_event;
/* One-shot: what the last trial or emergency reset did, for a notice. */
pad_event pad_take_event(void);

/* Emergency reset from any mapping: hold both stick clicks (single module:
   stick click and Start) for PAD_RESET_SECONDS. pad_poll restores flat pods
   and normal sides itself and reports PAD_EVENT_RESET; the app then restores
   its dead zone, sensitivity, invert, calibration and buttons. */
#define PAD_RESET_SECONDS 3

/* The single-module view the existing games and bindings expect: left stick,
   A/B/X/Y on PAD_A..PAD_Y, Start on PAD_MENU, Alt (or RB) on PAD_ALT, L3 on KEY. */
tk21_state pad_legacy(const pad_state *pad);
