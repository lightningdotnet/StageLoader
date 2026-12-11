#include "log.h"

#define NOMINMAX
#include <windows.h>

#include <cstdarg>
#include <cstdio>
#include <mutex>

namespace modlog {
namespace {
std::mutex g_mu;
FILE* g_file = nullptr;
bool g_echo = false;
}  // namespace

void init(const std::wstring& path) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_file) return;
    g_file = _wfsopen(path.c_str(), L"w", _SH_DENYWR);
}

void write(const char* fmt, ...) {
    char msg[2048];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof msg, fmt, ap);
    va_end(ap);
    SYSTEMTIME t;
    GetLocalTime(&t);
    char line[2200];
    snprintf(line, sizeof line, "[%02d:%02d:%02d.%03d] %s\n", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds, msg);
    OutputDebugStringA(line);
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_echo) fputs(line, stdout);
    if (g_file) {
        fputs(line, g_file);
        fflush(g_file);
    }
}

}  // namespace modlog

namespace modlog {
void set_echo(bool on) { g_echo = on; }
}  // namespace modlog
