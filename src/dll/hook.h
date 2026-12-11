// Minimal x64 inline hooking: 5-byte rel32 jump to a nearby relay, relocated trampoline for the original.
#pragma once
#include <cstdint>

namespace hook {

struct Insn {
    int len = 0;        // 0 = could not decode
    int disp_off = -1;  // offset of a RIP-relative disp32, or -1
    int rel_off = -1;   // offset of a relative branch displacement, or -1
    int rel_size = 0;   // 1 or 4
    enum Kind { Other, Jmp, Call, Jcc, Loop } kind = Other;
    uint8_t opcode = 0;  // primary opcode (second byte for 0F xx)
};

// Decodes one instruction (64-bit mode).
Insn decode(const uint8_t* p);

// Installs a hook; *original receives a callable trampoline. Returns false (and logs) on failure.
bool install(void* target, void* detour, void** original, const char* name);

// Restores every hooked function's original bytes.
void remove_all();

}  // namespace hook
