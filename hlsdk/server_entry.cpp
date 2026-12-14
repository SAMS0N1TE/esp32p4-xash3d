#include "extdll.h"

extern "C" int GetEntityAPI2(DLL_FUNCTIONS *callbacks, int *version);

static int read_server_version()
{
    int version = 0;
    if (GetEntityAPI2(nullptr, &version) || version != INTERFACE_VERSION) return -1;
    DLL_FUNCTIONS callbacks{};
    if (!GetEntityAPI2(&callbacks, &version) || !callbacks.pfnGameInit || !callbacks.pfnSpawn ||
        !callbacks.pfnGetGameDescription) return -2;
    const char *description = callbacks.pfnGetGameDescription();
    if (!description || !*description) return -3;
    return version;
}

extern "C" int lakeshark_server_probe(int argc, char **argv)
{
    if (argc != 1 || !argv || !argv[0]) return -4;
    int version = read_server_version();
    *reinterpret_cast<int *>(argv[0]) = version;
    return version;
}
