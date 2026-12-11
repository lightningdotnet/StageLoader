// File logger: <game>\StageLoader\log.txt (truncated at startup).
#pragma once
#include <string>

namespace modlog {
void init(const std::wstring& path);
void write(const char* fmt, ...);
void set_echo(bool on);  // also print to stdout (offline test host)
}  // namespace modlog

#define LOG(...) ::modlog::write(__VA_ARGS__)
