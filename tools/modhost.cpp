// modhost <game dir>
// Boots the game's IL2CPP runtime offline (no Unity engine, no rendering, no network) and runs the
// mod's startup: symbol resolution and hook installation against the real GameAssembly.dll.
#define NOMINMAX
#include <windows.h>

#include <cstdio>
#include <string>
#include <vector>

#include "../src/dll/audio.h"
#include "../src/dll/game.h"
#include "../src/dll/hook.h"
#include "../src/dll/il2cpp.h"
#include "../src/dll/log.h"
#include "../src/dll/mod.h"
#include "../src/dll/registry.h"
#include "../src/dll/songlib.h"
#include "../src/dll/startup.h"

// --selftest: hooks two pure game functions and calls through the patched entry points.
// FromSeconds starts with a RIP-relative mulsd, which exercises displacement relocation.
namespace selftest {
int g_calls = 0;
using ms_t = int64_t (*)(int64_t, const void*);
using sec_t = int64_t (*)(double, const void*);
ms_t o_ms;
sec_t o_sec;
int64_t hk_ms(int64_t v, const void* mi) { g_calls++; return o_ms(v, mi) + 1; }
int64_t hk_sec(double s, const void* mi) { g_calls++; return o_sec(s, mi) + 1; }

int run() {
    if (!il2cpp::bind(mod::game_assembly())) return 1;
    const game::MethodSpec ms{"RebirthCommon.Parsing", "Microseconds", "FromMilliseconds", 1, nullptr, 0x4C3EA40};
    const game::MethodSpec sec{"RebirthCommon.Parsing", "Microseconds", "FromSeconds", 1, nullptr, 0x4C3EA50};
    auto f_ms = (ms_t)game::resolve_ptr(ms);
    auto f_sec = (sec_t)game::resolve_ptr(sec);
    if (!f_ms || !f_sec) return 1;
    int64_t a0 = f_ms(5, nullptr), b0 = f_sec(2.5, nullptr);
    if (!game::hook(ms, &hk_ms, &o_ms) || !game::hook(sec, &hk_sec, &o_sec)) return 1;
    int64_t a1 = f_ms(5, nullptr), b1 = f_sec(2.5, nullptr);
    hook::remove_all();
    int64_t a2 = f_ms(5, nullptr), b2 = f_sec(2.5, nullptr);
    bool ok = a0 == 5000 && b0 == 2500000 && a1 == 5001 && b1 == 2500001 && a2 == 5000 && b2 == 2500000 && g_calls == 2;
    printf("selftest: before %lld/%lld, hooked %lld/%lld, unhooked %lld/%lld, detour calls %d -> %s\n", (long long)a0,
           (long long)b0, (long long)a1, (long long)b1, (long long)a2, (long long)b2, g_calls, ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}
}  // namespace selftest

static bool audio_test(const std::wstring& plugins) {
    HMODULE fm = LoadLibraryW((plugins + L"\\fmodstudio.dll").c_str());
    if (!fm) {
        printf("cannot load fmodstudio.dll\n");
        return false;
    }
    using Create_t = int(__stdcall*)(void**, unsigned);
    using SetOutput_t = int(__stdcall*)(void*, int);
    using Init_t = int(__stdcall*)(void*, int, unsigned, void*);
    auto create = (Create_t)GetProcAddress(fm, "FMOD5_System_Create");
    auto set_output = (SetOutput_t)GetProcAddress(fm, "FMOD5_System_SetOutput");
    auto init = (Init_t)GetProcAddress(fm, "FMOD5_System_Init");
    void* sys = nullptr;
    if (!create || create(&sys, 0x00020314) || set_output(sys, 4 /*NOSOUND_NRT*/) || init(sys, 64, 0, nullptr)) {
        printf("FMOD init failed\n");
        return false;
    }
    for (int i = 0; i < 6000 && !registry::ready(); i++) Sleep(10);
    bool ok = !registry::all().empty();
    for (auto& s : registry::all()) {
        printf("== %s - %s\n", s->meta.artist.c_str(), s->meta.name.c_str());
        ok = audio::test_stems(sys, *s) && ok;
    }
    return ok;
}

static std::string utf8(const std::wstring& w) {
    std::string s(WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, nullptr, 0, nullptr, nullptr), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, s.data(), (int)s.size(), nullptr, nullptr);
    s.pop_back();
    return s;
}

// A Studio system set up like FMODUnity.RuntimeManager.Initialize (DEFERRED_CALLBACKS, same plugins,
// the four StreamingAssets banks) on the real-time NOSOUND output, then the mod's song event per song.
static bool event_test(const std::wstring& data_dir) {
    const std::wstring plugins = data_dir + L"\\Plugins\\x86_64", streaming = data_dir + L"\\StreamingAssets";
    HMODULE fm = LoadLibraryW((plugins + L"\\fmodstudio.dll").c_str());
    if (!fm) {
        printf("cannot load fmodstudio.dll\n");
        return false;
    }
    auto studio_create = (int(__stdcall*)(void**, unsigned))GetProcAddress(fm, "FMOD_Studio_System_Create");
    auto get_core = (int(__stdcall*)(void*, void**))GetProcAddress(fm, "FMOD_Studio_System_GetCoreSystem");
    auto set_output = (int(__stdcall*)(void*, int))GetProcAddress(fm, "FMOD5_System_SetOutput");
    auto studio_init = (int(__stdcall*)(void*, int, unsigned, unsigned, void*))GetProcAddress(fm, "FMOD_Studio_System_Initialize");
    auto load_plugin = (int(__stdcall*)(void*, const char*, unsigned*, unsigned))GetProcAddress(fm, "FMOD5_System_LoadPlugin");
    auto register_dsp = (int(__stdcall*)(void*, const void*, unsigned*))GetProcAddress(fm, "FMOD5_System_RegisterDSP");
    auto load_bank = (int(__stdcall*)(void*, const char*, unsigned, void**))GetProcAddress(fm, "FMOD_Studio_System_LoadBankFile");
    void *studio = nullptr, *core = nullptr;
    if (!studio_create || studio_create(&studio, 0x00020314) || get_core(studio, &core) || set_output(core, 2 /*NOSOUND*/) ||
        studio_init(studio, 256, 8 /*DEFERRED_CALLBACKS*/, 0, nullptr)) {
        printf("FMOD Studio init failed\n");
        return false;
    }
    unsigned handle = 0;
    int r = load_plugin(core, utf8(plugins + L"\\resonanceaudio.dll").c_str(), &handle, 0);
    printf("resonanceaudio plugin: %d\n", r);
    // The game's pitch-correction DSP, statically linked into GameAssembly (FMOD_SignalSmith_GetDSPDescription).
    auto get_desc = (const void*(__stdcall*)())(mod::game_assembly() + 0x79A1C0);
    r = register_dsp(core, get_desc(), &handle);
    printf("SignalSmith DSP: %d\n", r);
    for (const char* b : {"Master.strings.bank", "Master.bank", "Gameplay.bank", "Environment.bank"}) {
        void* bank = nullptr;
        r = load_bank(studio, utf8(streaming + L"\\" + std::wstring(b, b + strlen(b))).c_str(), 0, &bank);
        if (r) {
            printf("bank %s: FMOD error %d\n", b, r);
            return false;
        }
    }
    for (int i = 0; i < 6000 && !registry::ready(); i++) Sleep(10);
    bool ok = !registry::all().empty();
    for (auto& s : registry::all()) {
        printf("== %s - %s\n", s->meta.artist.c_str(), s->meta.name.c_str());
        ok = audio::test_event(studio, *s) && ok;
    }
    return ok;
}

static uint8_t* g_ga = nullptr;
static size_t g_ga_size = 0;

static LONG CALLBACK on_exception(EXCEPTION_POINTERS* e) {
    DWORD code = e->ExceptionRecord->ExceptionCode;
    if (code == EXCEPTION_ACCESS_VIOLATION || code == EXCEPTION_ILLEGAL_INSTRUCTION || code == EXCEPTION_PRIV_INSTRUCTION) {
        uint8_t* ip = (uint8_t*)e->ContextRecord->Rip;
        if (ip >= g_ga && ip < g_ga + g_ga_size)
            printf("!! exception %08lX at GameAssembly+0x%llX\n", code, (unsigned long long)(ip - g_ga));
        else
            printf("!! exception %08lX at %p\n", code, ip);
        fflush(stdout);
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

int wmain(int argc, wchar_t** argv) {
    if (argc < 2) {
        fprintf(stderr, "usage: modhost <game dir>\n");
        return 2;
    }
    std::wstring game = argv[1];
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((game + L"\\*_Data").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) {
        fprintf(stderr, "no *_Data folder\n");
        return 1;
    }
    FindClose(h);
    std::wstring data = game + L"\\" + fd.cFileName + L"\\il2cpp_data";

    HMODULE ga = LoadLibraryExW((game + L"\\GameAssembly.dll").c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!ga) {
        fprintf(stderr, "LoadLibrary failed: %lu\n", GetLastError());
        return 1;
    }
    g_ga = (uint8_t*)ga;
    auto nt = (IMAGE_NT_HEADERS*)(g_ga + ((IMAGE_DOS_HEADER*)ga)->e_lfanew);
    g_ga_size = nt->OptionalHeader.SizeOfImage;
    AddVectoredExceptionHandler(1, on_exception);

    auto set_data_dir = (void (*)(const char*))GetProcAddress(ga, "il2cpp_set_data_dir");
    auto init = (int (*)(const char*))GetProcAddress(ga, "il2cpp_init");
    char data_utf8[MAX_PATH * 3];
    WideCharToMultiByte(CP_UTF8, 0, data.c_str(), -1, data_utf8, sizeof data_utf8, nullptr, nullptr);
    set_data_dir(data_utf8);

    modlog::set_echo(true);
    mod::init_host(game, ga);
    if (!init("IL2CPP Root Domain")) {
        fprintf(stderr, "il2cpp_init failed\n");
        return 1;
    }
    int rc = 0;
    if (argc >= 3 && wcscmp(argv[2], L"--selftest") == 0) {
        rc = selftest::run();
    } else if (argc >= 4 && wcscmp(argv[2], L"--libtest") == 0) {
        // --libtest <song folder>: full startup, then the game's library pipeline on those songs with
        // a stand-in official manifest whose genres overlap theirs in spelling only.
        // Optional 4th argument: the stand-in official genres, comma-separated (UTF-8 not needed).
        std::vector<std::string> genres{"Rock", "Metal", "Progressive Metal", "Other"};
        if (argc >= 5) {
            genres.clear();
            std::wstring list = argv[4];
            size_t pos = 0;
            while (pos <= list.size()) {
                size_t comma = list.find(L',', pos);
                if (comma == std::wstring::npos) comma = list.size();
                std::string g;
                for (wchar_t c : list.substr(pos, comma - pos)) g += (char)c;
                if (!g.empty()) genres.push_back(g);
                pos = comma + 1;
            }
        }
        songlib::start_scan({argv[3]});
        startup::run();
        rc = songlib::test_library(genres) ? 0 : 1;
        printf("libtest: %s\n", rc ? "FAIL" : "PASS");
    } else if (argc >= 4 && wcscmp(argv[2], L"--audiotest") == 0) {
        // --audiotest <song folder>: every stem of every song through the game's FMOD with the silent
        // non-realtime output (no sound device is opened).
        songlib::start_scan({argv[3]});
        startup::run();
        rc = audio_test(game + L"\\" + fd.cFileName + L"\\Plugins\\x86_64") ? 0 : 1;
        printf("audiotest: %s\n", rc ? "FAIL" : "PASS");
    } else if (argc >= 4 && wcscmp(argv[2], L"--eventtest") == 0) {
        // --eventtest <song folder>: the mod's song event on the game's banks (no sound device).
        songlib::start_scan({argv[3]});
        startup::run();
        rc = event_test(game + L"\\" + fd.cFileName) ? 0 : 1;
        printf("eventtest: %s\n", rc ? "FAIL" : "PASS");
    } else {
        startup::run();
    }
    fflush(stdout);
    TerminateProcess(GetCurrentProcess(), rc);  // skip runtime shutdown
    return rc;
}
