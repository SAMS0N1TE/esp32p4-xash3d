#include "common.h"
#include "sound.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "waveshare_p4_audio.h"
#include "xash_esp32.h"
#include <stdatomic.h>
#include <stdlib.h>

enum { BLOCK_FRAMES = 256, RING_FRAMES = 16384, CHANNELS = 2 };
static waveshare_p4_audio *speaker;
static SemaphoreHandle_t mix_lock, writer_done;
static TaskHandle_t writer;
static atomic_bool running, active;
static unsigned read_pos;
// Loudest mixed sample since the last read. Muted test runs can't be heard, so
// the game thread's 5 s fps line reports it (logging from this task would
// interleave with binary frame captures on the same UART).
static atomic_int mix_peak;

int xash_audio_take_peak(void)
{
    return atomic_exchange(&mix_peak, 0);
}

static void write_audio(void *context)
{
    (void)context;
    int16_t block[BLOCK_FRAMES * CHANNELS];
    bool output_logged = false;
    while (atomic_load(&running)) {
        if (!atomic_load(&active)) {
            vTaskDelay(pdMS_TO_TICKS(5));
            continue;
        }
        bool nonzero = false, mixed = false;
        // Wait out the game thread's mix. DMA queues 4 x 256 frames (~46 ms), so
        // 20 ms does not underrun. A miss writes silence but keeps the mixed block.
        if (xSemaphoreTakeRecursive(mix_lock, pdMS_TO_TICKS(20)) == pdTRUE) {
            mixed = true;
            int16_t *ring = (int16_t *)snd.buffer + read_pos;
            for (unsigned i = 0; i < BLOCK_FRAMES; ++i) {
                int16_t mono = (ring[i * CHANNELS] + ring[i * CHANNELS + 1]) / 2;
                block[i * CHANNELS] = block[i * CHANNELS + 1] = mono;
                nonzero |= mono != 0;
            }
            memset(ring, 0, sizeof(block));
            xSemaphoreGiveRecursive(mix_lock);
#ifdef LAKESHARK_XASH_DIAGNOSTICS
            int peak = 0;
            for (unsigned i = 0; i < BLOCK_FRAMES; ++i) {
                const int level = abs(block[i * CHANNELS]);
                if (level > peak) peak = level;
            }
            for (int seen = atomic_load(&mix_peak); peak > seen &&
                 !atomic_compare_exchange_weak(&mix_peak, &seen, peak);) {
            }
#endif
        } else {
            memset(block, 0, sizeof(block));
        }
        if (xash_audio_muted()) {
            memset(block, 0, sizeof(block));
            nonzero = false;
        }
        size_t sent = 0;
        esp_err_t result = waveshare_p4_audio_write(speaker, block, BLOCK_FRAMES, &sent, 30);
        if (result == ESP_OK && nonzero && !output_logged) {
            ESP_LOGI("xash_audio", "Submitted game audio to the ES8311 I2S output");
            output_logged = true;
        }
        if (sent == BLOCK_FRAMES) {
            if (mixed) {
                xSemaphoreTakeRecursive(mix_lock, portMAX_DELAY);
                read_pos = (read_pos + BLOCK_FRAMES * CHANNELS) % (RING_FRAMES * CHANNELS);
                snd.samplepos = read_pos;
                xSemaphoreGiveRecursive(mix_lock);
            }
        } else {
            vTaskDelay(pdMS_TO_TICKS(5));
        }
    }
    xSemaphoreGive(writer_done);
#ifdef LAKESHARK_XASH_TDISPLAY
    // The owner releases the external stack after the last write.
    for (;;) vTaskDelay(portMAX_DELAY);
#else
    vTaskDelete(NULL);
#endif
}

qboolean SNDDMA_Init(void)
{
    const unsigned volume = xash_audio_volume();
    esp_err_t result = waveshare_p4_audio_open(&speaker, SOUND_DMA_SPEED, volume);
    if (result != ESP_OK) {
        ESP_LOGW("xash_audio", "Speaker initialization: %s", esp_err_to_name(result));
        return false;
    }
    ESP_LOGI("xash_audio", "Speaker volume %u%%", volume);
    mix_lock = xSemaphoreCreateRecursiveMutex();
    writer_done = xSemaphoreCreateBinary();
    if (!mix_lock || !writer_done) {
        SNDDMA_Shutdown();
        return false;
    }
    snd.format.speed = SOUND_DMA_SPEED;
    snd.format.channels = CHANNELS;
    snd.format.width = sizeof(int16_t);
    snd.samples = RING_FRAMES * CHANNELS;
    snd.buffer = Mem_Calloc(sndpool, snd.samples * sizeof(int16_t));
    snd.samplepos = 0;
    read_pos = 0;
    snd.backend_name = "Waveshare ES8311 I2S";
    atomic_store(&running, true);
    atomic_store(&active, true);
#ifdef LAKESHARK_XASH_TDISPLAY
    if (xTaskCreatePinnedToCoreWithCaps(write_audio, "xash_audio", 4096, NULL, 6, &writer, 1,
                                        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) {
#else
    if (xTaskCreatePinnedToCore(write_audio, "xash_audio", 4096, NULL, 6, &writer, 1) != pdPASS) {
#endif
        SNDDMA_Shutdown();
        return false;
    }
    snd.initialized = true;
    return true;
}

esp_err_t xash_apply_audio_volume(unsigned volume)
{
    return speaker ? waveshare_p4_audio_set_volume(speaker, volume) : ESP_OK;
}

void SNDDMA_BeginPainting(void)
{
    if (mix_lock) xSemaphoreTakeRecursive(mix_lock, portMAX_DELAY);
}

void SNDDMA_Submit(void)
{
    if (mix_lock) xSemaphoreGiveRecursive(mix_lock);
}

void SNDDMA_Activate(qboolean enabled)
{
    atomic_store(&active, enabled);
}

void S_Activate(qboolean enabled)
{
    SNDDMA_Activate(enabled);
}

void SNDDMA_Shutdown(void)
{
    atomic_store(&running, false);
    if (writer) {
        xSemaphoreTake(writer_done, portMAX_DELAY);
#ifdef LAKESHARK_XASH_TDISPLAY
        vTaskDeleteWithCaps(writer);
#endif
        writer = NULL;
    }
    if (snd.buffer) {
        Mem_Free(snd.buffer);
        snd.buffer = NULL;
    }
    if (writer_done) vSemaphoreDelete(writer_done);
    if (mix_lock) vSemaphoreDelete(mix_lock);
    writer_done = mix_lock = NULL;
    waveshare_p4_audio_close(speaker);
    speaker = NULL;
    snd.initialized = false;
}

qboolean VoiceCapture_Init(void) { return false; }
qboolean VoiceCapture_Activate(qboolean activate) { (void)activate; return false; }
qboolean VoiceCapture_Lock(qboolean lock) { (void)lock; return false; }
void VoiceCapture_Shutdown(void) { }
