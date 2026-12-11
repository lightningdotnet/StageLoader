// IL2CPP runtime API (resolved from GameAssembly.dll exports) and lookup helpers.
#pragma once
#include <cstdint>
#include <string>

struct Il2CppDomain;
struct Il2CppAssembly;
struct Il2CppImage;
struct Il2CppClass;
struct Il2CppType;
struct FieldInfo;
struct MethodInfo;
struct Il2CppObject;
struct Il2CppString;
struct Il2CppArray;

// What IL2CPP throws (as a C++ exception) for a managed exception. MSVC matches catch clauses across
// modules by type name, so this declaration catches the runtime's own throws.
struct Il2CppExceptionWrapper {
    Il2CppObject* ex;
};

namespace il2cpp {

#define IL2CPP_FN(ret, name, args) using name##_t = ret(*) args; extern name##_t name;
IL2CPP_FN(Il2CppDomain*, domain_get, ())
IL2CPP_FN(const Il2CppAssembly**, domain_get_assemblies, (const Il2CppDomain*, size_t*))
IL2CPP_FN(const Il2CppImage*, assembly_get_image, (const Il2CppAssembly*))
IL2CPP_FN(Il2CppClass*, class_from_name, (const Il2CppImage*, const char*, const char*))
IL2CPP_FN(const MethodInfo*, class_get_method_from_name, (Il2CppClass*, const char*, int))
IL2CPP_FN(FieldInfo*, class_get_field_from_name, (Il2CppClass*, const char*))
IL2CPP_FN(Il2CppClass*, class_get_parent, (Il2CppClass*))
IL2CPP_FN(const Il2CppType*, class_get_type, (Il2CppClass*))
IL2CPP_FN(Il2CppClass*, class_from_type, (const Il2CppType*))
IL2CPP_FN(size_t, field_get_offset, (FieldInfo*))
IL2CPP_FN(void, field_static_get_value, (FieldInfo*, void*))
IL2CPP_FN(void, field_static_set_value, (FieldInfo*, void*))
IL2CPP_FN(Il2CppObject*, object_new, (const Il2CppClass*))
IL2CPP_FN(Il2CppClass*, object_get_class, (Il2CppObject*))
IL2CPP_FN(void*, object_unbox, (Il2CppObject*))
IL2CPP_FN(Il2CppObject*, value_box, (Il2CppClass*, void*))
IL2CPP_FN(Il2CppString*, string_new, (const char*))
IL2CPP_FN(Il2CppString*, string_new_utf16, (const wchar_t*, int32_t))
IL2CPP_FN(const wchar_t*, string_chars, (Il2CppString*))
IL2CPP_FN(int32_t, string_length, (Il2CppString*))
IL2CPP_FN(Il2CppArray*, array_new, (Il2CppClass*, uintptr_t))
IL2CPP_FN(Il2CppObject*, runtime_invoke, (const MethodInfo*, void*, void**, Il2CppObject**))
IL2CPP_FN(void, runtime_class_init, (Il2CppClass*))
// GC handles are pointer-sized in this IL2CPP (Unity 6: Il2CppGCHandle is a pointer, not a uint32).
IL2CPP_FN(uintptr_t, gchandle_new, (Il2CppObject*, bool))
IL2CPP_FN(void, gchandle_free, (uintptr_t))
IL2CPP_FN(Il2CppObject*, gchandle_get_target, (uintptr_t))
IL2CPP_FN(void*, thread_attach, (Il2CppDomain*))
IL2CPP_FN(void*, thread_current, ())
IL2CPP_FN(void, format_exception, (const Il2CppObject*, char*, int))
IL2CPP_FN(const char*, method_get_name, (const MethodInfo*))
IL2CPP_FN(uint32_t, method_get_param_count, (const MethodInfo*))
IL2CPP_FN(const MethodInfo*, class_get_methods, (Il2CppClass*, void**))
IL2CPP_FN(Il2CppClass*, class_get_nested_types, (Il2CppClass*, void**))
IL2CPP_FN(const char*, class_get_name, (Il2CppClass*))
IL2CPP_FN(const char*, class_get_namespace, (Il2CppClass*))
IL2CPP_FN(int32_t, class_instance_size, (Il2CppClass*))
IL2CPP_FN(bool, class_is_valuetype, (const Il2CppClass*))
IL2CPP_FN(const Il2CppType*, method_get_param, (const MethodInfo*, uint32_t))
IL2CPP_FN(uint32_t, method_get_flags, (const MethodInfo*, uint32_t*))
IL2CPP_FN(char*, type_get_name, (const Il2CppType*))
IL2CPP_FN(void, free, (void*))
IL2CPP_FN(void, gc_wbarrier_set_field, (Il2CppObject*, void**, Il2CppObject*))
IL2CPP_FN(int, array_element_size, (const Il2CppClass*))
#undef IL2CPP_FN

bool bind(void* game_assembly);  // resolves all exports; false if any is missing

// Lookups (cached by the caller); return null and log on failure.
Il2CppClass* find_class(const char* ns, const char* name);
// Finds a method by name and parameter count, searching base classes. `hints` (optional) is a
// '|'-separated list with one entry per parameter: a substring the parameter's type name must contain
// ("" = any). A lookup that stays ambiguous fails rather than guessing.
const MethodInfo* find_method(Il2CppClass* k, const char* name, int argc, const char* hints = nullptr);
Il2CppClass* find_nested(Il2CppClass* outer, const char* name);
void* method_pointer(const MethodInfo* m);  // MethodInfo::methodPointer
int field_offset(Il2CppClass* k, const char* name);  // walks base classes; -1 if missing
FieldInfo* find_field(Il2CppClass* k, const char* name);

// Object helpers.
template <class T>
inline T& at(void* obj, int offset) { return *reinterpret_cast<T*>(static_cast<char*>(obj) + offset); }
// Stores a managed reference into a field or array slot of a managed object, with the GC write barrier.
inline void set_ref(void* obj, int offset, void* value) {
    gc_wbarrier_set_field(static_cast<Il2CppObject*>(obj), reinterpret_cast<void**>(static_cast<char*>(obj) + offset),
                          static_cast<Il2CppObject*>(value));
}
std::string to_utf8(Il2CppString* s);
std::string type_name(const Il2CppType* t);
std::string class_full_name(Il2CppClass* k);
Il2CppString* make_string(const std::string& utf8);
inline uintptr_t array_length(Il2CppArray* a) { return a ? *reinterpret_cast<uintptr_t*>(reinterpret_cast<char*>(a) + 0x18) : 0; }
template <class T>
inline T* array_data(Il2CppArray* a) { return reinterpret_cast<T*>(reinterpret_cast<char*>(a) + 0x20); }

// Ensures the calling native thread is attached to the IL2CPP domain.
void attach_thread();

// Text of a managed exception (type, message, stack) for the log.
std::string exception_text(Il2CppObject* ex);

}  // namespace il2cpp
