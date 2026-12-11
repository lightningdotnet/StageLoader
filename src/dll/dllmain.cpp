// version.dll proxy entry point. Forwards the real version.dll API and, inside StageTour.exe only,
// starts the mod.
#define NOMINMAX
#include <windows.h>

#include <cwchar>

#include "mod.h"

extern "C" void* g_version_real[15];

namespace {

const char* const kVersionExports[15] = {
    "GetFileVersionInfoA",    "GetFileVersionInfoByHandle", "GetFileVersionInfoExA",     "GetFileVersionInfoExW",
    "GetFileVersionInfoSizeA", "GetFileVersionInfoSizeExA",  "GetFileVersionInfoSizeExW", "GetFileVersionInfoSizeW",
    "GetFileVersionInfoW",    "VerFindFileA",               "VerFindFileW",              "VerInstallFileA",
    "VerInstallFileW",        "VerQueryValueA",             "VerQueryValueW",
};

// Used for any export the real DLL lacks: fail cleanly instead of jumping to null.
uintptr_t missing_export() {
    SetLastError(ERROR_PROC_NOT_FOUND);
    return 0;
}

void load_real_version() {
    wchar_t path[MAX_PATH];
    UINT n = GetSystemDirectoryW(path, MAX_PATH);
    HMODULE real = nullptr;
    if (n && n < MAX_PATH - 16) {
        wcscat_s(path, L"\\version.dll");
        real = LoadLibraryW(path);
    }
    for (int i = 0; i < 15; i++) {
        void* p = real ? (void*)GetProcAddress(real, kVersionExports[i]) : nullptr;
        g_version_real[i] = p ? p : (void*)&missing_export;
    }
}

bool is_game_process() {
    wchar_t exe[MAX_PATH];
    DWORD n = GetModuleFileNameW(nullptr, exe, MAX_PATH);
    if (!n || n >= MAX_PATH) return false;
    const wchar_t* name = wcsrchr(exe, L'\\');
    name = name ? name + 1 : exe;
    return _wcsicmp(name, L"StageTour.exe") == 0;
}

}  // namespace

BOOL WINAPI DllMain(HINSTANCE self, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(self);
        load_real_version();
        // The crash handlers in the game folder load this DLL too; only the game gets the mod.
        if (is_game_process()) mod::attach(self);
    }
    return TRUE;
}
