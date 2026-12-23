#ifdef PG_HEADLESS_LOAD_LIBRARY
extern "C" int HeadlessLoadProbe() { return 0; }
#elifdef PG_HEADLESS_LINK_LIBRARY
extern "C" int HeadlessLoadProbe();

int main() { return HeadlessLoadProbe(); }
#elifdef PG_HEADLESS_WINDOW_HEADER
#include <WindowTypes.h>

int main() { return static_cast<int>(pg::window::Mode::kWindowed); }
#else
#include <cstdio>
#include <dlfcn.h>

int main()
{
    void* const handle = dlopen(PG_HEADLESS_PROBE_LIBRARY, RTLD_NOW | RTLD_LOCAL);
    if (handle == nullptr || dlclose(handle) != 0)
    {
        return 1;
    }
    if (void* const remaining = dlopen(PG_HEADLESS_PROBE_LIBRARY, RTLD_NOW | RTLD_NOLOAD); remaining != nullptr)
    {
        dlclose(remaining);
        return 1;
    }
    std::puts("probe-released");
    return 0;
}
#endif
