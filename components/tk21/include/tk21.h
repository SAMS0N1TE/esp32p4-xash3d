#pragma once
#include "esp_err.h"
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    TK21_U11 = 1u << 0, TK21_U10 = 1u << 1, TK21_U5 = 1u << 2,
    TK21_U7 = 1u << 3, TK21_U8 = 1u << 4, TK21_U6 = 1u << 5, TK21_KEY = 1u << 6
};

typedef struct {
    int x_gpio, y_gpio, buttons_gpio, key_gpio;
    bool invert_x, invert_y;
} tk21_pinout;

typedef struct {
    float x, y;             /* normalized to [-1, 1], after dead zone */
    uint8_t held, pressed;  /* pressed contains rising edges since the last poll */
} tk21_state;

typedef struct {
    int axis[2], center[2];  /* electrical X/Y before inversion */
    int ladder_mv;
    /* Furthest filtered readings seen since boot (logged by tk21_log, for tuning). */
    int low[2], high[2];
} tk21_raw_state;

#define TK21_MAX_MODULES 2
/* Counts from center to full output, the same in every direction. TK21 sticks
   travel about 1170 to 1380 counts each way from a center near 1600, so full
   output lands just before the physical edge. */
#define TK21_STICK_SPAN 1150

/* Module 0 is the primary controller. Initialize each module once with the stick
   released. The component owns the ADC oneshot units used by these pins and shares
   them between modules. */
esp_err_t tk21_init(const tk21_pinout *pins);
tk21_state tk21_poll(void);
/* Latest filtered ADC counts and boot center, without a second ADC read. */
tk21_raw_state tk21_read_raw(void);
void tk21_log(void);

/* With require_detect, a header that reads like floating inputs returns
   ESP_ERR_NOT_FOUND and leaves the module unused. */
esp_err_t tk21_init_module(int index, const tk21_pinout *pins, bool require_detect);
bool tk21_present(int index);
tk21_state tk21_poll_module(int index);
tk21_raw_state tk21_read_raw_module(int index);
/* Each ADC read busy-waits ~150 us under a lock. Sample every present module on
   a task pinned to `core` every `period_ms`; polls then use the latest sweep and
   cost the caller no ADC time. Call after the modules are initialised. */
esp_err_t tk21_start_sampler(int core, int priority, int period_ms);

#ifdef __cplusplus
}
#endif
