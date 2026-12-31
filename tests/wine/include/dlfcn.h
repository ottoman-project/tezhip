#pragma once
/* RTLD_DEFAULT alone: Tezhip's own exports, wherever they are. */
#define RTLD_DEFAULT ((void *)0)
void *GetModuleHandleW(const unsigned short *);
void *GetProcAddress(void *, const char *);
static inline void *dlsym(void *library, const char *name) {
    static const unsigned short d3d11[] = {'d', '3', 'd', '1', '1', 0}, dxgi[] = {'d', 'x', 'g', 'i', 0};
    (void)library;
    void *found = GetProcAddress(GetModuleHandleW(d3d11), name);
    return found ? found : GetProcAddress(GetModuleHandleW(dxgi), name);
}
