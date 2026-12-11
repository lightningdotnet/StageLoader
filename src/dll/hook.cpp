#include "hook.h"

#define NOMINMAX
#include <windows.h>

#include <cstdlib>
#include <cstring>
#include <vector>

#include "log.h"

namespace hook {
namespace {

enum : uint8_t { M = 1, I8 = 2, IZ = 4, I16 = 8, BAD = 16, IV = 32, MOFFS = 64 };

struct Tables {
    uint8_t one[256];
    uint8_t two[256];
    Tables() {
        memset(one, 0, sizeof one);
        auto set = [](uint8_t* t, int a, int b, uint8_t f) { for (int i = a; i <= b; i++) t[i] = f; };
        for (int base = 0; base < 0x40; base += 8) {
            set(one, base, base + 3, M);
            one[base + 4] = I8;
            one[base + 5] = IZ;
        }
        for (int op : {0x06, 0x07, 0x0E, 0x16, 0x17, 0x1E, 0x1F, 0x27, 0x2F, 0x37, 0x3F, 0x60, 0x61, 0x62, 0x82, 0x9A,
                       0xC4, 0xC5, 0xCE, 0xD4, 0xD5, 0xD6, 0xEA})
            one[op] = BAD;
        one[0x63] = M;
        one[0x68] = IZ;
        one[0x69] = M | IZ;
        one[0x6A] = I8;
        one[0x6B] = M | I8;
        set(one, 0x70, 0x7F, I8);
        one[0x80] = M | I8;
        one[0x81] = M | IZ;
        one[0x83] = M | I8;
        set(one, 0x84, 0x8F, M);
        set(one, 0xA0, 0xA3, MOFFS);
        one[0xA8] = I8;
        one[0xA9] = IZ;
        set(one, 0xB0, 0xB7, I8);
        set(one, 0xB8, 0xBF, IV);
        one[0xC0] = one[0xC1] = M | I8;
        one[0xC2] = I16;
        one[0xC6] = M | I8;
        one[0xC7] = M | IZ;
        one[0xC8] = I16 | I8;
        one[0xCA] = I16;
        one[0xCD] = I8;
        set(one, 0xD0, 0xD3, M);
        set(one, 0xD8, 0xDF, M);
        set(one, 0xE0, 0xE7, I8);
        one[0xEB] = I8;
        one[0xF6] = one[0xF7] = M;
        one[0xFE] = one[0xFF] = M;

        set(two, 0x00, 0xFF, M);
        for (int op : {0x05, 0x06, 0x07, 0x08, 0x09, 0x0B, 0x0E, 0x30, 0x31, 0x32, 0x33, 0x34, 0x35, 0x37, 0x77, 0xA0,
                       0xA1, 0xA2, 0xA8, 0xA9, 0xAA})
            two[op] = 0;
        set(two, 0xC8, 0xCF, 0);
        for (int op : {0x04, 0x0A, 0x0C, 0x36, 0x39, 0x3B, 0x3C, 0x3D, 0x3E, 0x3F}) two[op] = BAD;
        two[0x0F] = M | I8;
        set(two, 0x70, 0x73, M | I8);
        for (int op : {0xA4, 0xAC, 0xBA, 0xC2, 0xC4, 0xC5, 0xC6}) two[op] = M | I8;
        set(two, 0x80, 0x8F, 0);  // jcc rel32, handled explicitly
    }
};

const Tables& tables() {
    static Tables t;
    return t;
}

}  // namespace

Insn decode(const uint8_t* p) {
    const Tables& T = tables();
    Insn r;
    const uint8_t* s = p;
    bool opsize = false, addrsize = false, rexw = false;
    for (;;) {
        uint8_t b = *p;
        if (b == 0x66) opsize = true;
        else if (b == 0x67) addrsize = true;
        else if (!(b == 0xF0 || b == 0xF2 || b == 0xF3 || b == 0x2E || b == 0x36 || b == 0x3E || b == 0x26 || b == 0x64 || b == 0x65))
            break;
        p++;
        if (p - s > 14) return r;
    }
    if ((*p & 0xF0) == 0x40) {
        rexw = (*p & 8) != 0;
        p++;
    }
    uint8_t op = *p++;
    bool modrm = false, onebyte = false;
    int imm = 0;
    if (op == 0xC4 || op == 0xC5) {  // VEX
        int map = 1;
        if (op == 0xC5) p += 1;
        else { map = p[0] & 0x1F; p += 2; }
        uint8_t vop = *p++;
        r.opcode = vop;
        modrm = !(map == 1 && vop == 0x77);
        if (map == 3) imm = 1;
        if (map == 1 && ((vop >= 0x70 && vop <= 0x73) || vop == 0xC2 || vop == 0xC4 || vop == 0xC5 || vop == 0xC6)) imm = 1;
    } else if (op == 0x0F) {
        uint8_t op2 = *p++;
        r.opcode = op2;
        if (op2 == 0x38) { p++; modrm = true; }
        else if (op2 == 0x3A) { p++; modrm = true; imm = 1; }
        else if (op2 >= 0x80 && op2 <= 0x8F) { r.kind = Insn::Jcc; r.rel_size = 4; imm = 4; }
        else {
            uint8_t f = T.two[op2];
            if (f & BAD) return r;
            modrm = (f & M) != 0;
            if (f & I8) imm = 1;
        }
    } else {
        onebyte = true;
        r.opcode = op;
        uint8_t f = T.one[op];
        if (f & BAD) return r;
        modrm = (f & M) != 0;
        if (f & I8) imm += 1;
        if (f & I16) imm += 2;
        if (f & IZ) imm += opsize ? 2 : 4;
        if (f & IV) imm = rexw ? 8 : (opsize ? 2 : 4);
        if (f & MOFFS) imm = addrsize ? 4 : 8;
        if (op >= 0x70 && op <= 0x7F) { r.kind = Insn::Jcc; r.rel_size = 1; }
        else if (op == 0xEB) { r.kind = Insn::Jmp; r.rel_size = 1; }
        else if (op == 0xE9) { r.kind = Insn::Jmp; r.rel_size = 4; imm = 4; }
        else if (op == 0xE8) { r.kind = Insn::Call; r.rel_size = 4; imm = 4; }
        else if (op >= 0xE0 && op <= 0xE3) { r.kind = Insn::Loop; r.rel_size = 1; }
    }
    if (modrm) {
        uint8_t m = *p++;
        int mod = m >> 6, reg = (m >> 3) & 7, rm = m & 7;
        if (onebyte && op == 0xF6 && reg < 2) imm = 1;
        if (onebyte && op == 0xF7 && reg < 2) imm = opsize ? 2 : 4;
        if (mod != 3) {
            if (rm == 4) {
                uint8_t sib = *p++;
                if (mod == 0 && (sib & 7) == 5) p += 4;
            } else if (mod == 0 && rm == 5) {
                r.disp_off = (int)(p - s);
                p += 4;
            }
            if (mod == 1) p += 1;
            else if (mod == 2) p += 4;
        }
    }
    if (r.kind != Insn::Other) r.rel_off = (int)(p - s);
    p += imm;
    r.len = (int)(p - s);
    return r;
}

namespace {

struct Installed {
    uint8_t* target;
    uint8_t saved[32];
    int len;
};
std::vector<Installed> g_installed;

struct Pool {
    uint8_t* base = nullptr;
    size_t used = 0, size = 0;
};
std::vector<Pool> g_pools;

uint8_t* alloc_near(uint8_t* target, size_t n) {
    n = (n + 15) & ~size_t(15);
    for (auto& p : g_pools) {
        intptr_t dist = p.base - target;
        if (dist > -0x60000000LL && dist < 0x60000000LL && p.used + n <= p.size) {
            uint8_t* r = p.base + p.used;
            p.used += n;
            return r;
        }
    }
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    const uintptr_t gran = si.dwAllocationGranularity, size = 0x10000;
    uintptr_t t = (uintptr_t)target;
    uintptr_t lo = t > 0x60000000 ? t - 0x60000000 : gran, hi = t + 0x60000000;
    // Walk free regions downward from the target, then upward.
    for (int dir = 0; dir < 2; dir++) {
        uintptr_t a = (t & ~(gran - 1));
        while (dir == 0 ? a > lo : a < hi) {
            MEMORY_BASIC_INFORMATION mbi;
            if (!VirtualQuery((void*)a, &mbi, sizeof mbi)) break;
            if (mbi.State == MEM_FREE) {
                uintptr_t cand = ((uintptr_t)mbi.BaseAddress + gran - 1) & ~(gran - 1);
                if (cand + size <= (uintptr_t)mbi.BaseAddress + mbi.RegionSize) {
                    if (void* m = VirtualAlloc((void*)cand, size, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE)) {
                        g_pools.push_back({(uint8_t*)m, n, size});
                        return (uint8_t*)m;
                    }
                }
            }
            if (dir == 0) {
                uintptr_t below = (uintptr_t)mbi.AllocationBase ? (uintptr_t)mbi.AllocationBase : (uintptr_t)mbi.BaseAddress;
                if (below < gran) break;
                a = (below - gran) & ~(gran - 1);
            } else {
                a = ((uintptr_t)mbi.BaseAddress + mbi.RegionSize + gran - 1) & ~(gran - 1);
            }
        }
    }
    return nullptr;
}

bool fits32(int64_t v) { return v == (int32_t)v; }

}  // namespace

bool install(void* target, void* detour, void** original, const char* name) {
    uint8_t* t = (uint8_t*)target;
    std::vector<Insn> insns;
    int stolen = 0;
    while (stolen < 5) {
        Insn in = decode(t + stolen);
        if (!in.len || in.kind == Insn::Loop) {
            LOG("hook %s: cannot relocate instruction at +%d (%02X %02X %02X)", name, stolen, t[stolen], t[stolen + 1], t[stolen + 2]);
            return false;
        }
        insns.push_back(in);
        stolen += in.len;
    }
    uint8_t* mem = alloc_near(t, 16 + stolen * 4 + 16);
    if (!mem) {
        LOG("hook %s: no memory near target", name);
        return false;
    }
    // Relay: jmp [rip+0] -> detour
    mem[0] = 0xFF;
    mem[1] = 0x25;
    *(int32_t*)(mem + 2) = 0;
    *(uint64_t*)(mem + 6) = (uint64_t)detour;
    uint8_t* tramp = mem + 16;
    uint8_t* o = tramp;
    int src = 0;
    for (auto& in : insns) {
        uint8_t* ip = t + src;
        if (in.kind == Insn::Other) {
            memcpy(o, ip, in.len);
            if (in.disp_off >= 0) {
                uint8_t* abs = ip + in.len + *(int32_t*)(ip + in.disp_off);
                int64_t nd = abs - (o + in.len);
                if (!fits32(nd)) { LOG("hook %s: RIP displacement out of range", name); return false; }
                *(int32_t*)(o + in.disp_off) = (int32_t)nd;
            }
            o += in.len;
        } else {
            int64_t rel = in.rel_size == 1 ? (int8_t)ip[in.rel_off] : *(int32_t*)(ip + in.rel_off);
            uint8_t* dest = ip + in.len + rel;
            if (in.kind == Insn::Jcc) {
                uint8_t cc = ip[in.rel_off - 1] & 0x0F;
                o[0] = 0x0F;
                o[1] = uint8_t(0x80 | cc);
                if (!fits32(dest - (o + 6))) return false;
                *(int32_t*)(o + 2) = (int32_t)(dest - (o + 6));
                o += 6;
            } else {
                o[0] = in.kind == Insn::Call ? 0xE8 : 0xE9;
                if (!fits32(dest - (o + 5))) return false;
                *(int32_t*)(o + 1) = (int32_t)(dest - (o + 5));
                o += 5;
            }
        }
        src += in.len;
    }
    o[0] = 0xE9;
    *(int32_t*)(o + 1) = (int32_t)((t + stolen) - (o + 5));
    FlushInstructionCache(GetCurrentProcess(), mem, (o + 5) - mem);

    *original = tramp;
    Installed rec{t, {}, stolen};
    memcpy(rec.saved, t, stolen);
    DWORD old;
    if (!VirtualProtect(t, stolen, PAGE_EXECUTE_READWRITE, &old)) {
        LOG("hook %s: VirtualProtect failed", name);
        return false;
    }
    uint8_t patch[32];
    patch[0] = 0xE9;
    *(int32_t*)(patch + 1) = (int32_t)(mem - (t + 5));
    for (int i = 5; i < stolen; i++) patch[i] = 0x90;
    memcpy(t, patch, stolen);
    VirtualProtect(t, stolen, old, &old);
    FlushInstructionCache(GetCurrentProcess(), t, stolen);
    g_installed.push_back(rec);
    LOG("hook %s installed at %p (%d bytes relocated)", name, target, stolen);
    return true;
}

void remove_all() {
    for (auto& h : g_installed) {
        DWORD old;
        if (VirtualProtect(h.target, h.len, PAGE_EXECUTE_READWRITE, &old)) {
            memcpy(h.target, h.saved, h.len);
            VirtualProtect(h.target, h.len, old, &old);
            FlushInstructionCache(GetCurrentProcess(), h.target, h.len);
        }
    }
    g_installed.clear();
}

}  // namespace hook
