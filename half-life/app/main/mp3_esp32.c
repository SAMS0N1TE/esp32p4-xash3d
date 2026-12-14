#include "soundlib.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include <limits.h>

#define MINIMP3_IMPLEMENTATION
#define MINIMP3_ONLY_MP3
#define MINIMP3_NO_SIMD
#define MINIMP3_NO_STDIO
#include "minimp3_ex.h"

// The soundtrack decodes ahead on core 1 into a PSRAM ring, so the game thread
// only copies samples. About 0.37 s of 44.1 kHz stereo covers a slow frame. When
// the ring is empty the game thread decodes the request itself, and when the
// ring cannot be allocated the stream stays fully synchronous. Tight maps
// (Surface Tension) keep the synchronous path so saves keep their workspace.
enum {
    RING_SAMPLES = 32 * 1024,
    RING_HEADROOM = 1536 * 1024,
    DECODE_STACK = 24 * 1024,
    FRAME_SAMPLES = MINIMP3_MAX_SAMPLES_PER_FRAME,
};

typedef struct {
    mp3dec_ex_t decoder;
    mp3dec_io_t io;
    SemaphoreHandle_t lock;
    TaskHandle_t task;
    SemaphoreHandle_t task_done;
    mp3d_sample_t *ring;
    size_t head, tail, count;
    uint64_t consumed;  // interleaved samples handed to the engine
    bool eof, stop;
} mp3_stream;

static size_t read_file(void *data, size_t count, void *file)
{
    fs_offset_t read = FS_Read(file, data, count);
    return read > 0 ? (size_t)read : 0;
}

static int seek_file(uint64_t offset, void *file)
{
    return offset > INT64_MAX ? -1 : FS_Seek(file, (fs_offset_t)offset, SEEK_SET);
}

// Decodes one frame into the ring. Call with the lock held.
static bool decode_into_ring(mp3_stream *state)
{
    mp3d_sample_t *frame;
    mp3dec_frame_info_t info;
    size_t samples = mp3dec_ex_read_frame(&state->decoder, &frame, &info, FRAME_SAMPLES);
    if (!samples) {
        state->eof = true;
        return false;
    }
    for (size_t i = 0; i < samples; ++i) {
        state->ring[state->head] = frame[i];
        state->head = (state->head + 1) % RING_SAMPLES;
    }
    state->count += samples;
    return true;
}

static void decode_ahead(void *context)
{
    mp3_stream *state = context;
    while (true) {
        xSemaphoreTake(state->lock, portMAX_DELAY);
        if (state->stop) {
            xSemaphoreGive(state->lock);
            break;
        }
        bool decoded = false;
        if (!state->eof && state->count + FRAME_SAMPLES <= RING_SAMPLES)
            decoded = decode_into_ring(state);
        xSemaphoreGive(state->lock);
        if (!decoded) vTaskDelay(pdMS_TO_TICKS(10));
    }
    // A task with a caps-allocated stack is deleted by its owner.
    xSemaphoreGive(state->task_done);
    for (;;) vTaskDelay(portMAX_DELAY);
}

static void start_decoder_task(mp3_stream *state)
{
    if (heap_caps_get_free_size(MALLOC_CAP_SPIRAM) > RING_HEADROOM)
        state->ring = heap_caps_malloc(RING_SAMPLES * sizeof(*state->ring), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    state->lock = state->ring ? xSemaphoreCreateMutex() : NULL;
    state->task_done = state->ring ? xSemaphoreCreateBinary() : NULL;
    if (state->ring && state->lock && state->task_done &&
        xTaskCreatePinnedToCoreWithCaps(decode_ahead, "xash_mp3", DECODE_STACK, state, 4, &state->task, 1,
                                        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) == pdPASS)
        return;
    ESP_LOGW("xash_audio", "Soundtrack decodes on the game thread (no memory for the decode ring)");
    if (state->ring) heap_caps_free(state->ring);
    if (state->lock) vSemaphoreDelete(state->lock);
    if (state->task_done) vSemaphoreDelete(state->task_done);
    state->ring = NULL;
    state->lock = state->task_done = NULL;
    state->task = NULL;
}

static void stop_decoder_task(mp3_stream *state)
{
    if (!state->task) return;
    xSemaphoreTake(state->lock, portMAX_DELAY);
    state->stop = true;
    xSemaphoreGive(state->lock);
    xSemaphoreTake(state->task_done, portMAX_DELAY);
    vTaskDeleteWithCaps(state->task);
    vSemaphoreDelete(state->task_done);
    vSemaphoreDelete(state->lock);
    heap_caps_free(state->ring);
    state->task = NULL;
    state->ring = NULL;
}

stream_t *Stream_OpenMPG(const char *filename)
{
    file_t *file = FS_Open(filename, "rb", false);
    if (!file) return NULL;
    mp3_stream *state = Mem_Calloc(host.soundpool, sizeof(*state));
    state->io = (mp3dec_io_t){
        .read = read_file, .read_data = file, .seek = seek_file, .seek_data = file,
    };
    if (mp3dec_ex_open_cb(&state->decoder, &state->io, MP3D_SEEK_TO_SAMPLE | MP3D_DO_NOT_SCAN) ||
        state->decoder.info.hz < 8000 || state->decoder.info.channels < 1 ||
        state->decoder.info.channels > 2) {
        mp3dec_ex_close(&state->decoder);
        Mem_Free(state);
        FS_Close(file);
        return NULL;
    }
    stream_t *stream = Mem_Calloc(host.soundpool, sizeof(*stream));
    stream->file = file;
    stream->ptr = state;
    stream->type = WF_MPGDATA;
    stream->width = sizeof(mp3d_sample_t);
    stream->rate = state->decoder.info.hz;
    stream->channels = state->decoder.info.channels;
    start_decoder_task(state);
    Con_Reportf("Streaming %s at %d Hz%s\n", filename, stream->rate, state->task ? " (decoding on core 1)" : "");
    return stream;
}

static size_t read_direct(mp3_stream *state, mp3d_sample_t *out, size_t remaining)
{
    size_t done = 0;
    while (done < remaining) {
        mp3d_sample_t *frame;
        mp3dec_frame_info_t info;
        size_t samples = mp3dec_ex_read_frame(&state->decoder, &frame, &info, remaining - done);
        if (!samples) break;
        memcpy(out + done, frame, samples * sizeof(*frame));
        done += samples;
    }
    return done;
}

int Stream_ReadMPG(stream_t *stream, int bytes, void *buffer)
{
    if (bytes <= 0) return 0;
    mp3_stream *state = stream->ptr;
    const size_t wanted = (size_t)bytes / sizeof(mp3d_sample_t);
    mp3d_sample_t *out = buffer;
    if (!state->task) {
        size_t done = read_direct(state, out, wanted);
        state->consumed += done;
        return (int)(done * sizeof(mp3d_sample_t));
    }
    xSemaphoreTake(state->lock, portMAX_DELAY);
    // Only report the end of the track once the ring has drained; a short ring
    // read is returned as is and the engine asks again.
    if (!state->count && !state->eof) decode_into_ring(state);
    size_t done = 0;
    while (done < wanted && state->count) {
        out[done++] = state->ring[state->tail];
        state->tail = (state->tail + 1) % RING_SAMPLES;
        --state->count;
    }
    state->consumed += done;
    xSemaphoreGive(state->lock);
    return (int)(done * sizeof(mp3d_sample_t));
}

int Stream_GetPosMPG(stream_t *stream)
{
    mp3_stream *state = stream->ptr;
    return Q_min(state->consumed / stream->channels, INT_MAX);
}

int Stream_SetPosMPG(stream_t *stream, int position)
{
    mp3_stream *state = stream->ptr;
    if (position < 0) return false;
    if (state->lock) xSemaphoreTake(state->lock, portMAX_DELAY);
    const bool moved = mp3dec_ex_seek(&state->decoder, (uint64_t)position * stream->channels) == 0;
    if (moved) {
        state->head = state->tail = state->count = 0;
        state->eof = false;
        state->consumed = (uint64_t)position * stream->channels;
    }
    if (state->lock) xSemaphoreGive(state->lock);
    return moved;
}

void Stream_FreeMPG(stream_t *stream)
{
    mp3_stream *state = stream->ptr;
    stop_decoder_task(state);
    mp3dec_ex_close(&state->decoder);
    Mem_Free(state);
    FS_Close(stream->file);
    Mem_Free(stream);
}

qboolean Sound_LoadMPG(const char *name, const byte *buffer, fs_offset_t size)
{
    (void)name;
    enum { MAX_EFFECT_BYTES = 1024 * 1024 };
    if (!buffer || size <= 0 || size > MAX_EFFECT_BYTES) return false;
    mp3dec_ex_t *decoder = calloc(1, sizeof(*decoder));
    if (!decoder) return false;
    qboolean success = false;
    if (mp3dec_ex_open_buf(decoder, buffer, (size_t)size, 0) == 0 &&
        decoder->info.channels >= 1 && decoder->info.channels <= 2 &&
        decoder->info.hz >= 8000 && decoder->samples > 0 &&
        decoder->samples <= MAX_EFFECT_BYTES / sizeof(mp3d_sample_t)) {
        sound.wav = Mem_Malloc(host.soundpool, decoder->samples * sizeof(mp3d_sample_t));
        size_t samples = mp3dec_ex_read(decoder, (mp3d_sample_t *)sound.wav, decoder->samples);
        sound.channels = decoder->info.channels;
        sound.rate = decoder->info.hz;
        sound.width = sizeof(mp3d_sample_t);
        sound.type = WF_PCMDATA;
        sound.samples = samples / sound.channels;
        sound.size = samples * sound.width;
        success = sound.samples != 0;
        if (!success) {
            Mem_Free(sound.wav);
            sound.wav = NULL;
        }
    }
    mp3dec_ex_close(decoder);
    free(decoder);
    return success;
}
