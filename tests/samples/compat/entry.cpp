// Tezhip's D3D11 sample gate: main() for a sample with a Windows entry point, built with the sample's
// own flags (so LPWSTR has its width): wWinMain with TEZHIP_SAMPLES_WWINMAIN, otherwise WinMain.
#include <windows.h>

extern "C" int tezhip_samples_finish(int code);

#ifdef TEZHIP_SAMPLES_WWINMAIN
int WINAPI wWinMain(HINSTANCE instance, HINSTANCE previous, LPWSTR command_line, int show);
int main() {
    static WCHAR empty[1] = { 0 };
    return tezhip_samples_finish(wWinMain(nullptr, nullptr, empty, SW_SHOWDEFAULT));
}
#else
int WINAPI WinMain(HINSTANCE instance, HINSTANCE previous, LPSTR command_line, int show);
int main() {
    static char empty[1] = { 0 };
    return tezhip_samples_finish(WinMain(nullptr, nullptr, empty, SW_SHOWDEFAULT));
}
#endif
