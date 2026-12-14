#pragma once

/* Call first thing in app_main: keeps the ROM cache driver's table pointer valid
   for esp_restart() (switching between the library and Half-Life). */
void lakeshark_rom_guard_init(void);

/* Restart into the app the boot partition now names (library <-> Half-Life)
   with a full system reset, avoiding esp_restart()'s ROM cache write-back. */
void lakeshark_switch_apps(void);
