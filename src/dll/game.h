// Game symbol resolution (by name through the IL2CPP API) and shared helpers.
#pragma once
#include <cstdint>

#include "hook.h"
#include "il2cpp.h"

namespace game {

struct MethodSpec {
    const char* ns;
    const char* cls;    // nested classes as "Outer/Inner"
    const char* name;
    int argc;
    const char* hints;  // optional per-parameter type hints, see il2cpp::find_method
    uint32_t rva;       // RVA in Stage Tour v0.4 (diagnostics only)
};

Il2CppClass* find_class(const char* ns, const char* name);  // supports "Outer/Inner"
const MethodInfo* resolve(const MethodSpec& s);
void* resolve_ptr(const MethodSpec& s);

// Resolves `s` and hooks it; false (logged) on any failure.
template <class Fn>
bool hook(const MethodSpec& s, Fn detour, Fn* original) {
    void* target = resolve_ptr(s);
    return target && ::hook::install(target, reinterpret_cast<void*>(detour), reinterpret_cast<void**>(original), s.name);
}

// Field offset by name (searching base classes); logs and returns -1 when missing.
int field(Il2CppClass* k, const char* name);

// Custom songs use IDs "custom_<16 hex>"; anything with the prefix is treated as custom.
constexpr char kCustomPrefix[] = "custom_";
bool is_custom_id(Il2CppString* id);
bool is_custom_entry(void* song_entry);  // SongEntry*
Il2CppString* entry_id(void* song_entry);

// Removes custom songs from a List<T> whose elements start with a SongEntry reference (SongEntry or
// ValueTuple<SongEntry, ...>), in place. Returns how many were removed.
int remove_custom_entries(void* list);

bool init_common();  // resolves the classes/fields the helpers above need

// Cysharp UniTask / RebirthApiClient Result layouts (verified against the dump).
struct ApiResult {  // RebirthApiClient.Core.Result
    int32_t error;   // EApiStatusCode; IsSuccess <=> 200
    int32_t server;  // EServerErrorCode
    void* server_error;
};
struct ApiResultRef {  // Result<T> for a reference T
    void* value;
    int32_t error;
    int32_t server;
    void* server_error;
};
struct UniTaskVoid { void* source; int16_t token; };
struct UniTaskBool { void* source; bool result; int16_t token; };
struct UniTaskResult { void* source; ApiResult result; int16_t token; };
struct UniTaskResultRef { void* source; ApiResultRef result; int16_t token; };
static_assert(sizeof(UniTaskVoid) == 0x10 && sizeof(UniTaskBool) == 0x10, "UniTask layout");
static_assert(sizeof(UniTaskResult) == 0x20 && sizeof(UniTaskResultRef) == 0x28, "UniTask<Result> layout");
constexpr int32_t kApiOffline = 903;  // EApiStatusCode.Offline

}  // namespace game
