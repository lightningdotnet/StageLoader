#include "mod.h"

#define NOMINMAX
#include <windows.h>
#include <winternl.h>

#include <atomic>

#include "hook.h"
#include "il2cpp.h"
#include "log.h"
#include "startup.h"

namespace mod {
namespace {

std::wstring g_game_dir, g_mod_dir;
uint8_t* g_ga = nullptr;

struct DllLoadedData {
    ULONG Flags;
    PCUNICODE_STRING FullDllName;
    PCUNICODE_STRING BaseDllName;
    PVOID DllBase;
    ULONG SizeOfImage;
};
using DllNotification = VOID(CALLBACK*)(ULONG reason, const DllLoadedData* data, PVOID ctx);
using LdrRegisterDllNotification_t = NTSTATUS(NTAPI*)(ULONG flags, DllNotification fn, PVOID ctx, PVOID* cookie);
constexpr ULONG kDllLoaded = 1;

using init_t = int (*)(const char*);
using init16_t = int (*)(const wchar_t*);
init_t o_init = nullptr;
init16_t o_init16 = nullptr;
int g_init_depth = 0;  // il2cpp_init_utf16 may call il2cpp_init internally
std::atomic<bool> g_started{false};
std::atomic<bool> g_hooked_init{false};

void run_startup() {
    // Never let a mod failure take the game down: log and leave the game vanilla.
    __try {
        startup::run();
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        LOG("FATAL: exception 0x%08X during startup; mod disabled", GetExceptionCode());
        hook::remove_all();
    }
}

void after_init(int ok) {
    if (ok && g_init_depth == 0 && !g_started.exchange(true)) run_startup();
}

int hk_il2cpp_init(const char* domain) {
    g_init_depth++;
    int r = o_init(domain);
    g_init_depth--;
    after_init(r);
    return r;
}

int hk_il2cpp_init_utf16(const wchar_t* domain) {
    g_init_depth++;
    int r = o_init16(domain);
    g_init_depth--;
    after_init(r);
    return r;
}

void hook_runtime_init(void* base) {
    if (g_hooked_init.exchange(true)) return;
    g_ga = (uint8_t*)base;
    LOG("GameAssembly.dll mapped at %p", base);
    HMODULE m = (HMODULE)base;
    void* init = (void*)GetProcAddress(m, "il2cpp_init");
    void* init16 = (void*)GetProcAddress(m, "il2cpp_init_utf16");
    bool any = false;
    if (init) any |= hook::install(init, (void*)&hk_il2cpp_init, (void**)&o_init, "il2cpp_init");
    if (init16) any |= hook::install(init16, (void*)&hk_il2cpp_init_utf16, (void**)&o_init16, "il2cpp_init_utf16");
    if (!any) LOG("could not hook the IL2CPP entry points; mod inactive");
}

VOID CALLBACK on_dll_notification(ULONG reason, const DllLoadedData* d, PVOID) {
    if (reason != kDllLoaded || !d || !d->BaseDllName || !d->BaseDllName->Buffer) return;
    const UNICODE_STRING* n = d->BaseDllName;
    if (n->Length == 16 * sizeof(wchar_t) && _wcsnicmp(n->Buffer, L"GameAssembly.dll", 16) == 0)
        hook_runtime_init(d->DllBase);
}

}  // namespace

const std::wstring& game_dir() { return g_game_dir; }
const std::wstring& mod_dir() { return g_mod_dir; }
uint8_t* game_assembly() { return g_ga; }

void init_host(const std::wstring& dir, void* ga) {
    g_game_dir = dir;
    g_mod_dir = dir + L"\\StageLoader";
    g_ga = (uint8_t*)ga;
}

void attach(HINSTANCE__*) {
    wchar_t exe[MAX_PATH];
    DWORD n = GetModuleFileNameW(nullptr, exe, MAX_PATH);
    g_game_dir.assign(exe, n);
    g_game_dir.resize(g_game_dir.find_last_of(L'\\'));
    g_mod_dir = g_game_dir + L"\\StageLoader";
    CreateDirectoryW(g_mod_dir.c_str(), nullptr);
    modlog::init(g_mod_dir + L"\\log.txt");
    LOG("StageLoader %s loaded into %ls", kVersion, exe);

    if (HMODULE ga = GetModuleHandleW(L"GameAssembly.dll")) {
        hook_runtime_init(ga);  // unusual load order; still before il2cpp_init in practice
        return;
    }
    auto reg = (LdrRegisterDllNotification_t)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "LdrRegisterDllNotification");
    PVOID cookie = nullptr;
    if (!reg || reg(0, &on_dll_notification, nullptr, &cookie) != 0) LOG("LdrRegisterDllNotification failed; mod inactive");
}

}  // namespace mod
