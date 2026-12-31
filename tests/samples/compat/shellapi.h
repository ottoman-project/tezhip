/* Tezhip's D3D12 sample gate: CommandLineToArgvW, which DXSample's ParseCommandLineArgs calls, gives
 * the program's name alone (the gate passes no arguments); LocalFree, which the samples free it
 * with, frees nothing (tests/samples/compat/tezhip_samples_d3d12.h). */
#ifndef TEZHIP_SAMPLES_SHELLAPI_H
#define TEZHIP_SAMPLES_SHELLAPI_H
#include <windows.h>
inline wchar_t **CommandLineToArgvW(const wchar_t *, int *count) {
    static wchar_t name[] = L"tezhip-sample.exe";
    static wchar_t *argv[] = { name, nullptr };
    *count = 1;
    return argv;
}
#endif
