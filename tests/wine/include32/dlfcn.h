/* RTLD_DEFAULT alone, as include/dlfcn.h has it, in 32-bit Windows programs. */
#pragma once
#define RTLD_DEFAULT ((void *)0)
void *__stdcall GetModuleHandleW(const unsigned short *);
void *__stdcall GetProcAddress(void *, const char *);
static inline void *dlsym(void *library, const char *name) {
    (void)library;
    void *found = GetProcAddress(GetModuleHandleW(L"d3d11"), name);
    return found ? found : GetProcAddress(GetModuleHandleW(L"dxgi"), name);
}
