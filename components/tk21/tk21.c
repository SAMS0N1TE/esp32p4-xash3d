#include "tk21.h"
#include "driver/gpio.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_check.h"
#include "esp_log.h"
#include <math.h>
#include <stdlib.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_timer.h"

enum { X, Y, LADDER, ANALOG_INPUTS };
static const char *TAG = "tk21";
/* Both modules share the ADC oneshot unit handles. The second module's pins sit
   on ADC2 next to the first module's ladder input. */
static adc_oneshot_unit_handle_t units[SOC_ADC_PERIPH_NUM];

typedef struct {
    gpio_num_t key;
    struct {
        adc_unit_t unit;
        adc_channel_t channel;
    } analog[ANALOG_INPUTS];
    adc_cali_handle_t ladder_cal;
    int center[2], raw_axis[2], ladder_mv;
    int low[2], high[2];   /* travel seen so far, see tk21_raw_state */
    float filtered[2], direction[2];
    /* Re-centering: a stick that was pushed and then rests off-center. */
    float settle_ref[2];
    int64_t settle_since[2];
    bool moved[2];
    uint8_t held, candidate, stable_count;
    bool present;
} tk21_module;

static tk21_module modules[TK21_MAX_MODULES];

static int average(tk21_module *m, int signal, int samples, int fallback)
{
    int sum = 0, good = 0;
    for (int i = 0; i < samples; ++i) {
        int raw;
        if (adc_oneshot_read(units[m->analog[signal].unit], m->analog[signal].channel, &raw) == ESP_OK) {
            sum += raw;
            ++good;
        }
    }
    return good ? sum / good : fallback;
}

/* An unconnected header reads floating ADC values. A fitted TK21 rests near the
   middle of the range with little noise and an idle ladder below the lowest key. */
static bool detect(tk21_module *m)
{
    int low[2] = {4095, 4095}, high[2] = {0, 0};
    for (int axis = 0; axis < 2; ++axis) {
        for (int i = 0; i < 16; ++i) {
            int raw = average(m, axis, 2, -1);
            if (raw < 0) return false;
            if (raw < low[axis]) low[axis] = raw;
            if (raw > high[axis]) high[axis] = raw;
        }
    }
    int raw = average(m, LADDER, 8, -1), mv = -1;
    if (raw >= 0) adc_cali_raw_to_voltage(m->ladder_cal, raw, &mv);
    ESP_LOGI(TAG, "probe x=%d..%d y=%d..%d ladder=%dmV", low[X], high[X], low[Y], high[Y], mv);
    for (int axis = 0; axis < 2; ++axis)
        if (low[axis] < 500 || high[axis] > 3600 || high[axis] - low[axis] > 400) return false;
    return mv >= 0 && mv < 250;
}

esp_err_t tk21_init_module(int index, const tk21_pinout *pins, bool require_detect)
{
    if (index < 0 || index >= TK21_MAX_MODULES || !pins || !GPIO_IS_VALID_GPIO(pins->key_gpio))
        return ESP_ERR_INVALID_ARG;
    tk21_module *m = &modules[index];
    if (m->ladder_cal) return ESP_ERR_INVALID_STATE;

    const int pin[] = {pins->x_gpio, pins->y_gpio, pins->buttons_gpio};
    const adc_oneshot_chan_cfg_t cfg = { .atten = ADC_ATTEN_DB_12, .bitwidth = ADC_BITWIDTH_12 };
    for (int i = 0; i < ANALOG_INPUTS; ++i) {
        if (pin[i] == pins->key_gpio) return ESP_ERR_INVALID_ARG;
        for (int j = 0; j < i; ++j)
            if (pin[i] == pin[j]) return ESP_ERR_INVALID_ARG;
        ESP_RETURN_ON_ERROR(adc_oneshot_io_to_channel(pin[i], &m->analog[i].unit, &m->analog[i].channel),
                            TAG, "TK21 needs three ADC pins");
    }

    for (int i = 0; i < ANALOG_INPUTS; ++i) {
        adc_unit_t unit = m->analog[i].unit;
        if (!units[unit]) {
            const adc_oneshot_unit_init_cfg_t init = { .unit_id = unit };
            ESP_RETURN_ON_ERROR(adc_oneshot_new_unit(&init, &units[unit]), TAG, "ADC unit");
        }
        ESP_RETURN_ON_ERROR(adc_oneshot_config_channel(units[unit], m->analog[i].channel, &cfg),
                            TAG, "ADC channel");
    }
    const adc_cali_curve_fitting_config_t cal = {
        .unit_id = m->analog[LADDER].unit, .chan = m->analog[LADDER].channel,
        .atten = cfg.atten, .bitwidth = cfg.bitwidth,
    };
    ESP_RETURN_ON_ERROR(adc_cali_create_scheme_curve_fitting(&cal, &m->ladder_cal), TAG,
                        "ladder calibration");
    if (require_detect && !detect(m)) {
        ESP_LOGI(TAG, "module %d: nothing on GPIO%d/%d/%d", index, pin[X], pin[Y], pin[LADDER]);
        adc_cali_delete_scheme_curve_fitting(m->ladder_cal);
        m->ladder_cal = NULL;
        return ESP_ERR_NOT_FOUND;
    }
    for (int i = 0; i < 2; ++i) {
        m->center[i] = m->raw_axis[i] = average(m, i, 24, 2048);
        if (m->center[i] < 700 || m->center[i] > 3400) m->center[i] = 2048;
        m->filtered[i] = m->center[i];
        m->low[i] = m->high[i] = m->center[i];
    }
    m->direction[X] = pins->invert_x ? -1 : 1;
    m->direction[Y] = pins->invert_y ? -1 : 1;
    m->key = pins->key_gpio;
    /* The TK21 has its own 10 kOhm pull-down and drives KEY high on click. */
    const gpio_config_t key_cfg = { .pin_bit_mask = 1ULL << m->key, .mode = GPIO_MODE_INPUT };
    esp_err_t err = gpio_config(&key_cfg);
    if (err != ESP_OK) {
        adc_cali_delete_scheme_curve_fitting(m->ladder_cal);
        m->ladder_cal = NULL;
        ESP_LOGE(TAG, "stick switch: %s", esp_err_to_name(err));
        return err;
    }
    m->present = true;
    ESP_LOGI(TAG, "module %d: GPIO%d/%d/%d/%d ready, stick center %d/%d", index,
             pin[X], pin[Y], pin[LADDER], m->key, m->center[X], m->center[Y]);
    return ESP_OK;
}

esp_err_t tk21_init(const tk21_pinout *pins)
{
    return tk21_init_module(0, pins, false);
}

bool tk21_present(int index)
{
    return index >= 0 && index < TK21_MAX_MODULES && modules[index].present;
}

static float normalized(float value, int zero)
{
    float n = (value - zero) / TK21_STICK_SPAN;
    const float dead = 0.13f;
    if (fabsf(n) < dead) return 0;
    return copysignf(fminf(1, (fabsf(n) - dead) / (1 - dead)), n);
}

/* Each oneshot read busy-waits ~150 us under a lock on the caller's core, and
   games poll every frame: two reads per axis, smoothed by the poll filter. */
static int read_axis(tk21_module *m, int axis, int fallback)
{
    return average(m, axis, 2, fallback);
}

/* Ladder steps are >= 140 mV (~185 counts) apart. Two agreeing reads settle it;
   a pair that disagrees (key moving, noise) takes the full eight. */
static int read_ladder(tk21_module *m)
{
    int first = average(m, LADDER, 1, -1), second = average(m, LADDER, 1, -1);
    if (first >= 0 && second >= 0 && abs(first - second) < 40) return (first + second) / 2;
    return average(m, LADDER, 8, -1);
}

static struct {
    volatile int axis[2], ladder;
} sampled[TK21_MAX_MODULES];
static TaskHandle_t sampler;
static TickType_t sampler_period;

static void sample_all(void)
{
    for (int i = 0; i < TK21_MAX_MODULES; ++i) {
        tk21_module *m = &modules[i];
        if (!m->present) continue;
        for (int a = 0; a < 2; ++a) sampled[i].axis[a] = read_axis(m, a, sampled[i].axis[a]);
        sampled[i].ladder = read_ladder(m);
    }
}

static void sampler_task(void *arg)
{
    TickType_t wake = xTaskGetTickCount();
    for (;;) {
        sample_all();
        vTaskDelayUntil(&wake, sampler_period);
    }
}

esp_err_t tk21_start_sampler(int core, int priority, int period_ms)
{
    if (sampler) return ESP_OK;
    for (int i = 0; i < TK21_MAX_MODULES; ++i) {
        sampled[i].axis[X] = modules[i].raw_axis[X];
        sampled[i].axis[Y] = modules[i].raw_axis[Y];
        sampled[i].ladder = -1;
    }
    sample_all();
    sampler_period = pdMS_TO_TICKS(period_ms) ? pdMS_TO_TICKS(period_ms) : 1;
    TaskHandle_t task;
    if (xTaskCreatePinnedToCore(sampler_task, "tk21_adc", 3072, NULL, priority, &task, core) != pdPASS)
        return ESP_ERR_NO_MEM;
    sampler = task;
    return ESP_OK;
}

/* Pots don't spring back to exactly the same reading: after a push, a stick can
   rest a hundred or more counts off the center captured at boot, which reads as
   drift. Once a stick that went past RECENTER_MOVED settles within
   RECENTER_LIMIT of center (steady to RECENTER_STEADY counts for
   RECENTER_SETTLE_US), that resting point becomes its center. A small deliberate
   push without a big one before it is never taken. */
enum { RECENTER_MOVED = 400, RECENTER_LIMIT = 260, RECENTER_STEADY = 15 };
#define RECENTER_SETTLE_US 400000

static void recenter(tk21_module *m, int axis)
{
    const int64_t now = esp_timer_get_time();
    const float value = m->filtered[axis];
    const float offset = value - m->center[axis];
    if (fabsf(offset) > RECENTER_MOVED) m->moved[axis] = true;
    if (fabsf(value - m->settle_ref[axis]) > RECENTER_STEADY) {
        m->settle_ref[axis] = value;
        m->settle_since[axis] = now;
    } else if (m->moved[axis] && fabsf(offset) < RECENTER_LIMIT &&
               now - m->settle_since[axis] >= RECENTER_SETTLE_US) {
        m->center[axis] = (int)(m->settle_ref[axis] + 0.5f);
        m->moved[axis] = false;
    }
}

tk21_state tk21_poll_module(int index)
{
    if (index < 0 || index >= TK21_MAX_MODULES || !modules[index].present) return (tk21_state){0};
    tk21_module *m = &modules[index];
    const int threshold[] = {2475, 1375, 963, 743, 605, 275};
    uint8_t raw_buttons = 0;
    for (int i = 0; i < 2; ++i) {
        m->raw_axis[i] = sampler ? sampled[index].axis[i] : read_axis(m, i, m->raw_axis[i]);
        m->filtered[i] += (m->raw_axis[i] - m->filtered[i]) * 0.45f;
        recenter(m, i);
        const int seen = (int)(m->filtered[i] + 0.5f);
        if (seen < m->low[i]) m->low[i] = seen;
        if (seen > m->high[i]) m->high[i] = seen;
    }
    int raw = sampler ? sampled[index].ladder : read_ladder(m);
    if (raw >= 0 && adc_cali_raw_to_voltage(m->ladder_cal, raw, &m->ladder_mv) == ESP_OK) {
        for (int i = 0; i < 6; ++i) {
            if (m->ladder_mv >= threshold[i]) {
                raw_buttons = 1u << i;
                break;
            }
        }
    } else {
        raw_buttons = m->candidate & ~TK21_KEY;
    }
    if (gpio_get_level(m->key)) raw_buttons |= TK21_KEY;
    uint8_t previous = m->held;
    if (raw_buttons != m->candidate) {
        m->candidate = raw_buttons;
        m->stable_count = 1;
    } else if (m->stable_count < 2 && ++m->stable_count == 2) {
        m->held = m->candidate;
    }
    return (tk21_state){
        m->direction[X] * normalized(m->filtered[X], m->center[X]),
        m->direction[Y] * normalized(m->filtered[Y], m->center[Y]),
        m->held, m->held & ~previous,
    };
}

tk21_state tk21_poll(void)
{
    return tk21_poll_module(0);
}

tk21_raw_state tk21_read_raw_module(int index)
{
    if (index < 0 || index >= TK21_MAX_MODULES) return (tk21_raw_state){0};
    const tk21_module *m = &modules[index];
    return (tk21_raw_state){
        .axis = {(int)(m->filtered[X] + 0.5f), (int)(m->filtered[Y] + 0.5f)},
        .center = {m->center[X], m->center[Y]}, .ladder_mv = m->ladder_mv,
        .low = {m->low[X], m->low[Y]}, .high = {m->high[X], m->high[Y]},
    };
}

tk21_raw_state tk21_read_raw(void)
{
    return tk21_read_raw_module(0);
}

void tk21_log(void)
{
    for (int i = 0; i < TK21_MAX_MODULES; ++i) {
        const tk21_module *m = &modules[i];
        if (!m->present) continue;
        ESP_LOGI(TAG, "module %d raw=%d/%d center=%d/%d travel x=%d..%d y=%d..%d ladder=%dmV key=%d held=0x%02x",
                 i, m->raw_axis[X], m->raw_axis[Y], m->center[X], m->center[Y], m->low[X], m->high[X],
                 m->low[Y], m->high[Y], m->ladder_mv, gpio_get_level(m->key), m->held);
    }
}
