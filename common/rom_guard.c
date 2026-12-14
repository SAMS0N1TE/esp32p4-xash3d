#include "rom_guard.h"
#include "esp32p4/rom/cache.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "esp_system.h"
#include "esp_private/system_internal.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <stdbool.h>
#include <stdint.h>

/* ESP-IDF 5.5 hands the startup stack region to the heap once the app runs, but
   on P4 below rev 3 the ROM cache driver keeps its table pointer there
   (rom_cache_internal_table_ptr, 0x4ff3ffd8). esp_restart() calls ROM
   Cache_WriteBack_All, which jumps through that pointer: when a heap block has
   landed on it, switching apps faults in ROM (store access fault, MTVAL
   0x3ff1xxxx). Save it at boot and put it back just before restarting. */
static const struct cache_internal_stub_table *rom_cache_table;

static void restore_rom_cache_table(void)
{
    if (!rom_cache_table || rom_cache_internal_table_ptr == rom_cache_table) return;
    esp_rom_printf("rom_guard: heap had overwritten the ROM cache table pointer (%p); restored\n",
                   (void *)rom_cache_internal_table_ptr);
    rom_cache_internal_table_ptr = rom_cache_table;
}

void lakeshark_switch_apps(void)
{
    /* esp_restart() flushes the L1 data cache to PSRAM with ROM
       Cache_WriteBack_All before resetting the CPUs. On this P4 (rev 1.3) that
       ROM call now and then store-faults (MEPC 0x4fc10a60, MTVAL 0x3ff100a0)
       even with the table pointer intact, turning an app switch into a panic.
       A full system reset needs no flush: nothing in RAM survives it, and the
       boot partition and NVS writes are already on flash. */
    esp_reset_reason_set_hint(ESP_RST_SW);
    vTaskDelay(pdMS_TO_TICKS(20));  // let the last log line leave the UART
    esp_rom_software_reset_system();
}

void lakeshark_rom_guard_init(void)
{
    if (rom_cache_table) return;
    const uintptr_t table = (uintptr_t)rom_cache_internal_table_ptr;
    // The ROM points it at its own table: ROM code/rodata or ROM data in L2MEM.
    const bool plausible = (table >= 0x4fc00000 && table < 0x4fc40000) ||
                           (table >= 0x4ff00000 && table < 0x4ffc0000);
    ESP_LOGI("rom_guard", "ROM cache table %p%s", (void *)table, plausible ? "" : " (not saved)");
    if (!plausible) return;
    rom_cache_table = rom_cache_internal_table_ptr;
    esp_register_shutdown_handler(restore_rom_cache_table);
}
