#include <windows.h>

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    MessageBoxW(nullptr, L"Hello from MemLLVM Win32 Flat Binary!", L"MemLLVM", MB_OK | MB_ICONINFORMATION);
    return 0;
}
