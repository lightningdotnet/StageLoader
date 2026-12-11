// Small string / byte helpers shared by the chart pipeline.
#pragma once
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

namespace st {

inline char ascii_lower(char c) { return (c >= 'A' && c <= 'Z') ? char(c - 'A' + 'a') : c; }

inline std::string to_lower(std::string_view s) {
    std::string r(s);
    for (auto& c : r) c = ascii_lower(c);
    return r;
}

inline bool iequals(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); i++)
        if (ascii_lower(a[i]) != ascii_lower(b[i])) return false;
    return true;
}

inline bool istarts_with(std::string_view s, std::string_view prefix) {
    return s.size() >= prefix.size() && iequals(s.substr(0, prefix.size()), prefix);
}

inline std::string_view trim(std::string_view s) {
    size_t b = 0, e = s.size();
    while (b < e && (s[b] == ' ' || s[b] == '\t' || s[b] == '\r' || s[b] == '\n')) b++;
    while (e > b && (s[e - 1] == ' ' || s[e - 1] == '\t' || s[e - 1] == '\r' || s[e - 1] == '\n')) e--;
    return s.substr(b, e - b);
}

// Returns true and sets out if s (after trimming) is a whole decimal integer.
inline bool parse_i64(std::string_view s, int64_t& out) {
    s = trim(s);
    if (s.empty()) return false;
    bool neg = false;
    size_t i = 0;
    if (s[0] == '-' || s[0] == '+') { neg = s[0] == '-'; i = 1; }
    if (i >= s.size()) return false;
    int64_t v = 0;
    for (; i < s.size(); i++) {
        if (s[i] < '0' || s[i] > '9') return false;
        v = v * 10 + (s[i] - '0');
    }
    out = neg ? -v : v;
    return true;
}

inline bool parse_double(std::string_view s, double& out) {
    std::string tmp(trim(s));
    if (tmp.empty()) return false;
    char* end = nullptr;
    out = strtod(tmp.c_str(), &end);
    return end && *end == 0;
}

inline bool is_valid_utf8(std::string_view s) {
    size_t i = 0;
    while (i < s.size()) {
        unsigned char c = (unsigned char)s[i];
        int n;
        if (c < 0x80) n = 0;
        else if ((c >> 5) == 6) n = 1;
        else if ((c >> 4) == 14) n = 2;
        else if ((c >> 3) == 30) n = 3;
        else return false;
        if (i + n >= s.size()) return false;
        for (int k = 1; k <= n; k++)
            if ((((unsigned char)s[i + k]) >> 6) != 2) return false;
        i += n + 1;
    }
    return true;
}

// MIDI text is usually Latin-1/CP1252; .sng/.chart text is UTF-8. Normalise to UTF-8.
inline std::string to_utf8_lenient(std::string_view s) {
    if (is_valid_utf8(s)) return std::string(s);
    std::string r;
    r.reserve(s.size() * 2);
    for (unsigned char c : s) {
        if (c < 0x80) r.push_back(char(c));
        else { r.push_back(char(0xC0 | (c >> 6))); r.push_back(char(0x80 | (c & 0x3F))); }
    }
    return r;
}

// Little-endian binary writer used to build STct / STSG blobs.
class ByteWriter {
public:
    std::vector<uint8_t> buf;
    void u8(uint8_t v) { buf.push_back(v); }
    void i32(int32_t v) { put(&v, 4); }
    void i64(int64_t v) { put(&v, 8); }
    void f32(float v) { put(&v, 4); }
    void bytes(const void* p, size_t n) { put(p, n); }
    // .NET BinaryWriter.Write7BitEncodedInt (operates on the uint32 bit pattern).
    void leb(int32_t value) {
        uint32_t v = (uint32_t)value;
        while (v >= 0x80) { buf.push_back(uint8_t(v | 0x80)); v >>= 7; }
        buf.push_back(uint8_t(v));
    }
    void str(std::string_view s) {
        leb((int32_t)s.size());
        put(s.data(), s.size());
    }
    size_t size() const { return buf.size(); }
    void patch_i32(size_t at, int32_t v) { memcpy(&buf[at], &v, 4); }
private:
    void put(const void* p, size_t n) {
        const uint8_t* b = (const uint8_t*)p;
        buf.insert(buf.end(), b, b + n);
    }
};

}  // namespace st
