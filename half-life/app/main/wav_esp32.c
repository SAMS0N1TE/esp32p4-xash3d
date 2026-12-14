#include "soundlib.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"

enum { PCM_RESERVE = 48 * 1024, LARGE_WAV_BYTES = 128 * 1024 };
void xash_trim_pcm_cache(size_t required);

typedef struct {
    int channels, width, rate;
    fs_offset_t data;
    uint32_t bytes, loop_start, loop_length;
    bool looped;
} wav_header;

// heap_caps_get_largest_free_block() walks every PSRAM block under the heap
// lock. A TLSF malloc/free probe answers the same question in constant time.
qboolean xash_psram_fits(size_t bytes)
{
    if (bytes == SIZE_MAX) return false;
    void *probe = heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!probe) return false;
    heap_caps_free(probe);
    return true;
}

static uint32_t little32(const byte *data)
{
    return (uint32_t)data[0] | (uint32_t)data[1] << 8 |
           (uint32_t)data[2] << 16 | (uint32_t)data[3] << 24;
}

static bool read_section(file_t *file, fs_offset_t at, byte *buffer, size_t bytes)
{
    return FS_Seek(file, at, SEEK_SET) != -1 && FS_Read(file, buffer, bytes) == bytes;
}

static bool read_wave(file_t *file, wav_header *header, qboolean *legacy)
{
    byte riff[12];
    if (!read_section(file, 0, riff, sizeof(riff)) ||
        memcmp(riff, "RIFF", 4) || memcmp(riff + 8, "WAVE", 4)) return false;
    const uint32_t length = little32(riff + 4);
    if (length < 4 || length > INT32_MAX - 8) return false;
    const fs_offset_t end = (fs_offset_t)length + 8;
    bool format_found = false;
    for (fs_offset_t pos = sizeof(riff); pos + 8 <= end;) {
        byte chunk[8];
        if (!read_section(file, pos, chunk, sizeof(chunk))) return false;
        const uint32_t length = little32(chunk + 4);
        const fs_offset_t value = pos + 8;
        if ((fs_offset_t)length > end - value) return false;
        if (!memcmp(chunk, "fmt ", 4) && length >= 16 && !format_found) {
            byte info[16];
            if (!read_section(file, value, info, sizeof(info))) return false;
            if (info[0] != 1 || info[1] != 0) {
                *legacy = true;
                return false;
            }
            header->channels = info[2] | info[3] << 8;
            header->rate = little32(info + 4);
            header->width = (info[14] | info[15] << 8) / 8;
            format_found = true;
        } else if (!memcmp(chunk, "data", 4) && !header->data) {
            header->data = value;
            header->bytes = length;
        } else if (!memcmp(chunk, "cue ", 4) && length >= 28) {
            byte offset[4];
            if (!read_section(file, value + 24, offset, sizeof(offset))) return false;
            header->looped = true;
            header->loop_start = little32(offset);
        } else if (!memcmp(chunk, "LIST", 4) && header->looped && length >= 24) {
            byte marker[8];
            if (!read_section(file, value + 16, marker, sizeof(marker))) return false;
            if (!memcmp(marker + 4, "mark", 4)) header->loop_length = little32(marker);
        }
        pos = value + length + (length & 1u);
    }
    return format_found && header->data && header->bytes &&
           (header->width == 1 || header->width == 2) &&
           (header->channels == 1 || header->channels == 2) &&
           header->rate > 0 && header->rate <= 192000;
}

static bool read_pcm(file_t *file, const wav_header *wav, wavdata_t *output, unsigned factor)
{
    if (FS_Seek(file, wav->data, SEEK_SET) == -1) return false;
    if (factor == 1) {
        if (FS_Read(file, output->buffer, output->size) != output->size) return false;
        if (wav->width == 1) {
            for (size_t i = 0; i < output->size; ++i) output->buffer[i] ^= 0x80;
        }
        return true;
    }

    // Average neighboring samples when reducing long effects to 11.025 kHz mono.
    byte buffer[2048];
    const unsigned bytes_per_sample = wav->channels * wav->width;
    const unsigned bytes_per_group = bytes_per_sample * factor;
    size_t produced = 0;
    while (produced < output->size) {
        const size_t groups = Q_min(output->size - produced, sizeof(buffer) / bytes_per_group);
        const size_t bytes = groups * bytes_per_group;
        if (FS_Read(file, buffer, bytes) != bytes) return false;
        const byte *sample = buffer;
        for (size_t i = 0; i < groups; ++i) {
            int sum = 0;
            for (unsigned j = 0; j < factor * wav->channels; ++j, sample += wav->width)
                sum += (int)sample[wav->width - 1] - (wav->width == 1 ? 128 : (sample[1] & 128 ? 256 : 0));
            output->buffer[produced++] = (byte)(sum / (int)(factor * wav->channels));
        }
    }
    return true;
}

wavdata_t *xash_load_pcm_wav(const char *path, qboolean *legacy)
{
    *legacy = false;
#ifdef LAKESHARK_XASH_DIAGNOSTICS
    const int64_t load_start = esp_timer_get_time();
#endif
    file_t *file = FS_Open(path, "rb", false);
#ifdef LAKESHARK_XASH_DIAGNOSTICS
    const int64_t opened = esp_timer_get_time();
#endif
    if (!file) return NULL;
    wav_header wav = {0};
    wavdata_t *output = NULL;
    if (!read_wave(file, &wav, legacy)) goto done;
    uint32_t samples = wav.bytes / (wav.width * wav.channels);
    if (wav.loop_length && wav.loop_start < samples && wav.loop_length <= samples - wav.loop_start)
        samples = wav.loop_start + wav.loop_length;
    unsigned factor = 1;
    if (wav.bytes >= LARGE_WAV_BYTES && (wav.rate == 22050 || wav.rate == 44100))
        factor = wav.rate / 11025;
    const unsigned channels = factor > 1 ? 1 : wav.channels;
    const unsigned width = factor > 1 ? 1 : wav.width;
    const size_t bytes = (samples / factor) * channels * width;
    const size_t required = bytes + sizeof(*output) + PCM_RESERVE;
    if (bytes) xash_trim_pcm_cache(required);
    if (!bytes || !xash_psram_fits(required)) {
        Con_Printf(S_WARN "Audio cache full while loading %s\n", path);
        goto done;
    }
    output = Mem_Malloc(host.soundpool, sizeof(*output) + bytes);
    output->size = bytes;
    output->samples = samples / factor;
    output->rate = wav.rate / factor;
    output->width = width;
    output->channels = channels;
    output->type = WF_PCMDATA;
    output->loop_start = wav.loop_start / factor;
    output->flags = wav.looped && output->loop_start < output->samples ? SOUND_LOOPED : 0;
    if (!output->flags) output->loop_start = 0;
    if (!read_pcm(file, &wav, output, factor)) {
        Mem_Free(output);
        output = NULL;
    }
done:
    FS_Close(file);
#ifdef LAKESHARK_XASH_DIAGNOSTICS
    // Sounds load on first play; a slow one stalls that frame.
    const int64_t loaded = esp_timer_get_time();
    if (loaded - load_start > 30000)
        ESP_LOGI("xash_audio", "slow wav %s open=%lld ms read=%lld ms bytes=%u", path,
                 (opened - load_start) / 1000, (loaded - opened) / 1000, (unsigned)wav.bytes);
#endif
    return output;
}
