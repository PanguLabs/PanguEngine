#ifdef PG_HEADLESS_CORE_TEXT
#include <CoreText/CTDefines.h>

int main() { return 0; }
#elifdef PG_HEADLESS_GAME_CONTROLLER
#include <GameController/GCExtern.h>

int main() { return 0; }
#elifdef PG_HEADLESS_CORE_TEXT_DEPENDENCY
#include <CoreText/CTFont.h>

extern "C" CFTypeID HeadlessCoreTextDependency() { return CTFontGetTypeID(); }
#else
#include <cstdio>
#include <dlfcn.h>

int main()
{
#ifdef PG_HEADLESS_PROBE_LIBRARY
    constexpr auto kLibraryPath = PG_HEADLESS_PROBE_LIBRARY;
#else
    constexpr auto kLibraryPath = "/System/Library/Frameworks/CoreText.framework/CoreText";
#endif
    void* const handle = dlopen(kLibraryPath, RTLD_NOW | RTLD_LOCAL);
    if (handle == nullptr || dlclose(handle) != 0)
    {
        return 1;
    }
    std::puts("core-text-probe-closed");
    return 0;
}
#endif
