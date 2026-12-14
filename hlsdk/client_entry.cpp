extern "C" int HUD_GetHullBounds(int index, float *minimum, float *maximum);

using Destructor = void (*)();
static Destructor callbacks[32];
static unsigned callback_count;

// FreeVGUI may register C++ destructors during module startup. Run them
// while the loader still owns the module's executable memory.
extern "C" int __wrap_atexit(Destructor destroy)
{
    if (callback_count == sizeof(callbacks) / sizeof(*callbacks)) return -1;
    callbacks[callback_count++] = destroy;
    return 0;
}

__attribute__((destructor)) static void run_destructors()
{
    while (callback_count) callbacks[--callback_count]();
}

extern "C" int lakeshark_client_probe(int argc, char **argv)
{
    if (argc != 1 || !argv || !argv[0]) return -1;
    int hulls = 0;
    for (int index = 0; index < 4; ++index) {
        float minimum[3], maximum[3];
        if (!HUD_GetHullBounds(index, minimum, maximum)) break;
        if (minimum[2] != -maximum[2] || maximum[2] < 0) break;
        ++hulls;
    }
    *reinterpret_cast<int *>(argv[0]) = hulls;
    return hulls;
}
