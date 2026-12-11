// Mod bootstrap and shared paths.
#pragma once
#include <cstdint>
#include <string>

struct HINSTANCE__;

namespace mod {

constexpr char kVersion[] = "0.1.0";

void attach(HINSTANCE__* self);  // called from DllMain with the loader lock held: minimal work only

const std::wstring& game_dir();  // folder containing StageTour.exe
const std::wstring& mod_dir();   // <game>\StageLoader
uint8_t* game_assembly();        // GameAssembly.dll base (null until loaded)

// Offline test host: sets the paths and GameAssembly base without going through DllMain.
void init_host(const std::wstring& game_dir, void* game_assembly);

}  // namespace mod
