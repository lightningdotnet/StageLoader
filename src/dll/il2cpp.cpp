#include "il2cpp.h"

#define NOMINMAX
#include <windows.h>

#include <cstring>

#include "log.h"

namespace il2cpp {

#define IL2CPP_FN(ret, name, args) name##_t name = nullptr;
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

bool bind(void* ga) {
    HMODULE m = (HMODULE)ga;
    bool ok = true;
#define B(name)                                                              \
    name = reinterpret_cast<name##_t>(GetProcAddress(m, "il2cpp_" #name));   \
    if (!name) { LOG("missing export il2cpp_%s", #name); ok = false; }
    B(domain_get) B(domain_get_assemblies) B(assembly_get_image) B(class_from_name)
    B(class_get_method_from_name) B(class_get_field_from_name) B(class_get_parent) B(class_get_type)
    B(class_from_type) B(field_get_offset) B(field_static_get_value) B(field_static_set_value) B(object_new)
    B(object_get_class) B(object_unbox) B(value_box) B(string_new) B(string_new_utf16) B(string_chars)
    B(string_length) B(array_new) B(runtime_invoke) B(runtime_class_init) B(gchandle_new) B(gchandle_free)
    B(gchandle_get_target) B(thread_attach) B(thread_current) B(format_exception) B(method_get_name)
    B(method_get_param_count) B(class_get_methods) B(class_get_nested_types) B(class_get_name)
    B(class_get_namespace) B(class_instance_size) B(class_is_valuetype) B(method_get_param) B(method_get_flags)
    B(type_get_name) B(free) B(gc_wbarrier_set_field)
    array_element_size = reinterpret_cast<array_element_size_t>(GetProcAddress(m, "il2cpp_class_array_element_size"));
    if (!array_element_size) { LOG("missing export il2cpp_class_array_element_size"); ok = false; }
#undef B
    return ok;
}

Il2CppClass* find_class(const char* ns, const char* name) {
    size_t n = 0;
    const Il2CppAssembly** asms = domain_get_assemblies(domain_get(), &n);
    for (size_t i = 0; i < n; i++)
        if (Il2CppClass* k = class_from_name(assembly_get_image(asms[i]), ns, name)) return k;
    LOG("class not found: %s.%s", ns, name);
    return nullptr;
}

std::string type_name(const Il2CppType* t) {
    if (!t) return {};
    char* n = il2cpp::type_get_name(t);
    std::string r = n ? n : "";
    if (n) il2cpp::free(n);
    return r;
}

std::string class_full_name(Il2CppClass* k) {
    if (!k) return "<null>";
    std::string ns = class_get_namespace(k);
    return ns.empty() ? std::string(class_get_name(k)) : ns + "." + class_get_name(k);
}

static bool params_match(const MethodInfo* m, int argc, const char* hints) {
    if (!hints) return true;
    const char* h = hints;
    for (int i = 0; i < argc; i++) {
        const char* end = strchr(h, '|');
        std::string want = end ? std::string(h, end) : std::string(h);
        if (!want.empty() && type_name(method_get_param(m, (uint32_t)i)).find(want) == std::string::npos) return false;
        if (!end) break;
        h = end + 1;
    }
    return true;
}

const MethodInfo* find_method(Il2CppClass* k, const char* name, int argc, const char* hints) {
    for (Il2CppClass* c = k; c; c = class_get_parent(c)) {
        const MethodInfo* found = nullptr;
        int matches = 0;
        void* it = nullptr;
        while (const MethodInfo* m = class_get_methods(c, &it)) {
            if (strcmp(method_get_name(m), name) != 0 || (int)method_get_param_count(m) != argc) continue;
            if (!params_match(m, argc, hints)) continue;
            found = m;
            matches++;
        }
        if (matches == 1) return found;
        if (matches > 1) {
            LOG("method %s.%s/%d is ambiguous (%d overloads)", class_full_name(k).c_str(), name, argc, matches);
            return nullptr;
        }
    }
    LOG("method not found: %s.%s/%d", class_full_name(k).c_str(), name, argc);
    return nullptr;
}

Il2CppClass* find_nested(Il2CppClass* outer, const char* name) {
    void* it = nullptr;
    while (Il2CppClass* n = class_get_nested_types(outer, &it))
        if (strcmp(class_get_name(n), name) == 0) return n;
    LOG("nested class not found: %s/%s", class_full_name(outer).c_str(), name);
    return nullptr;
}

void* method_pointer(const MethodInfo* m) { return m ? *reinterpret_cast<void* const*>(m) : nullptr; }

FieldInfo* find_field(Il2CppClass* k, const char* name) {
    for (Il2CppClass* c = k; c; c = class_get_parent(c))
        if (FieldInfo* f = class_get_field_from_name(c, name)) return f;
    return nullptr;
}

int field_offset(Il2CppClass* k, const char* name) {
    FieldInfo* f = find_field(k, name);
    if (!f) {
        LOG("field not found: %s", name);
        return -1;
    }
    return (int)field_get_offset(f);
}

std::string to_utf8(Il2CppString* s) {
    if (!s) return {};
    const wchar_t* w = string_chars(s);
    int n = string_length(s);
    int len = WideCharToMultiByte(CP_UTF8, 0, w, n, nullptr, 0, nullptr, nullptr);
    std::string r(len, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w, n, r.data(), len, nullptr, nullptr);
    return r;
}

std::string exception_text(Il2CppObject* ex) {
    if (!ex) return "(null exception)";
    char buf[2048] = {};
    format_exception(ex, buf, sizeof buf - 1);
    return buf;
}

Il2CppString* make_string(const std::string& utf8) {
    int n = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), (int)utf8.size(), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), (int)utf8.size(), w.data(), n);
    return string_new_utf16(w.c_str(), n);
}

void attach_thread() {
    if (!thread_current()) thread_attach(domain_get());
}

}  // namespace il2cpp
