#include "game.h"

#include <cstring>
#include <string>

#include "log.h"
#include "mod.h"

namespace game {
namespace {
int g_entry_id = -1;  // SongEntry._id
}

Il2CppClass* find_class(const char* ns, const char* name) {
    const char* slash = strchr(name, '/');
    if (!slash) return il2cpp::find_class(ns, name);
    std::string outer(name, slash);
    Il2CppClass* k = il2cpp::find_class(ns, outer.c_str());
    while (k && slash) {
        const char* next = strchr(slash + 1, '/');
        std::string part = next ? std::string(slash + 1, next) : std::string(slash + 1);
        k = il2cpp::find_nested(k, part.c_str());
        slash = next;
    }
    return k;
}

const MethodInfo* resolve(const MethodSpec& s) {
    Il2CppClass* k = find_class(s.ns, s.cls);
    if (!k) return nullptr;
    const MethodInfo* m = il2cpp::find_method(k, s.name, s.argc, s.hints);
    if (!m) return nullptr;
    void* p = il2cpp::method_pointer(m);
    if (!p) {
        LOG("%s.%s has no compiled body", s.cls, s.name);
        return nullptr;
    }
    uint32_t rva = (uint32_t)((uint8_t*)p - mod::game_assembly());
    if (s.rva && rva != s.rva) LOG("note: %s.%s at RVA 0x%X (v0.4: 0x%X)", s.cls, s.name, rva, s.rva);
    return m;
}

void* resolve_ptr(const MethodSpec& s) {
    const MethodInfo* m = resolve(s);
    return m ? il2cpp::method_pointer(m) : nullptr;
}

int field(Il2CppClass* k, const char* name) {
    if (!k) return -1;
    int off = il2cpp::field_offset(k, name);
    if (off < 0) LOG("field %s.%s not found", il2cpp::class_full_name(k).c_str(), name);
    return off;
}

bool init_common() {
    g_entry_id = field(find_class("RebirthCommon.Song", "SongEntry"), "_id");
    return g_entry_id >= 0;
}

Il2CppString* entry_id(void* e) { return e && g_entry_id >= 0 ? il2cpp::at<Il2CppString*>(e, g_entry_id) : nullptr; }

bool is_custom_id(Il2CppString* id) {
    if (!id) return false;
    constexpr int n = sizeof(kCustomPrefix) - 1;
    if (il2cpp::string_length(id) < n) return false;
    const wchar_t* c = il2cpp::string_chars(id);
    for (int i = 0; i < n; i++)
        if (c[i] != (wchar_t)kCustomPrefix[i]) return false;
    return true;
}

bool is_custom_entry(void* e) { return is_custom_id(entry_id(e)); }

int remove_custom_entries(void* list) {
    // List<T> where each element starts with a SongEntry reference (SongEntry, or ValueTuple<SongEntry, ...>).
    if (!list) return 0;
    Il2CppClass* k = il2cpp::object_get_class((Il2CppObject*)list);
    int items_off = il2cpp::field_offset(k, "_items"), size_off = il2cpp::field_offset(k, "_size");
    int version_off = il2cpp::field_offset(k, "_version");
    Il2CppArray* items = items_off >= 0 ? il2cpp::at<Il2CppArray*>(list, items_off) : nullptr;
    if (!items || size_off < 0) return 0;
    int stride = il2cpp::array_element_size(il2cpp::object_get_class((Il2CppObject*)items));
    if (stride < (int)sizeof(void*)) return 0;
    int32_t& size = il2cpp::at<int32_t>(list, size_off);
    char* data = il2cpp::array_data<char>(items);
    int kept = 0;
    for (int i = 0; i < size; i++) {
        char* e = data + (size_t)i * stride;
        if (is_custom_entry(*(void**)e)) continue;
        if (kept != i) {
            char* dst = data + (size_t)kept * stride;
            memmove(dst, e, stride);
            // Re-store the reference through the write barrier so an incremental GC cycle that already
            // scanned this slot rescans it (the other bytes of a tuple element are plain values).
            il2cpp::gc_wbarrier_set_field((Il2CppObject*)items, (void**)dst, *(Il2CppObject**)dst);
        }
        kept++;
    }
    int removed = size - kept;
    if (removed) {
        memset(data + (size_t)kept * stride, 0, (size_t)removed * stride);
        size = kept;
        if (version_off >= 0) il2cpp::at<int32_t>(list, version_off)++;
    }
    return removed;
}

}  // namespace game
