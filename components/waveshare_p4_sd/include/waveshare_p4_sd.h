#pragma once

#include "esp_err.h"
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Mount the Waveshare 4.3-inch P4 board's onboard slot for the app lifetime.
   Call from one task before using files. Calling again at the same path is
   harmless. A mount failure never formats the card. */
esp_err_t waveshare_p4_sd_mount(const char *base_path, int max_files);

/* SD bus clocks in kHz: default speed and SD high speed. */
#define WAVESHARE_P4_SD_KHZ_DEFAULT 20000
#define WAVESHARE_P4_SD_KHZ_HIGHSPEED 40000

/* Same as waveshare_p4_sd_mount with a bus clock limit. A card without
   high-speed support stays at its default clock. */
esp_err_t waveshare_p4_sd_mount_at(const char *base_path, int max_files, int max_freq_khz);
/* FAT has no directory index: every open rescans its folder one sector at a
   time, 30-90 ms in folders of hundreds of files. Keep `slots` recent
   single-sector reads (directories, FAT) in PSRAM, 512 bytes each, mapped
   by sector number. Writes invalidate what they touch. Call after mounting.
   The buffers are allocated only while PSRAM has more than `headroom` bytes
   free (rechecked now and then), and waveshare_p4_sd_cache_release() frees
   them at once; it returns the bytes released. */
esp_err_t waveshare_p4_sd_cache_sectors(unsigned slots, size_t headroom);
size_t waveshare_p4_sd_cache_release(void);
/* Nothing is allocated until the app allows it. Allow only while long-lived
   allocations are settled (a game level is running) so the cache never sits
   under them; disallowing releases it. */
void waveshare_p4_sd_cache_allow(bool allowed);

#ifdef __cplusplus
}
#endif
