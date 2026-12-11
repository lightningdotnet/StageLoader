#include "source.h"

#define NOMINMAX
#include <windows.h>

#include <cstdio>

#include "util.h"

namespace st {

// ---------------------------------------------------------------- Metadata

void Metadata::set(const std::string& key, const std::string& value) {
    kv_[to_lower(trim(key))] = std::string(trim(value));
}

bool Metadata::has(const std::string& key) const { return kv_.count(to_lower(key)) != 0; }

std::string Metadata::get(const std::string& key, const std::string& def) const {
    auto it = kv_.find(to_lower(key));
    return it == kv_.end() ? def : it->second;
}

int64_t Metadata::get_int(const std::string& key, int64_t def) const {
    auto it = kv_.find(to_lower(key));
    if (it == kv_.end()) return def;
    int64_t v;
    if (parse_i64(it->second, v)) return v;
    double d;
    if (parse_double(it->second, d)) return (int64_t)d;
    return def;
}

double Metadata::get_double(const std::string& key, double def) const {
    auto it = kv_.find(to_lower(key));
    if (it == kv_.end()) return def;
    double d;
    return parse_double(it->second, d) ? d : def;
}

bool Metadata::get_bool(const std::string& key, bool def) const {
    auto it = kv_.find(to_lower(key));
    if (it == kv_.end()) return def;
    std::string v = to_lower(it->second);
    if (v == "true" || v == "1" || v == "yes") return true;
    if (v == "false" || v == "0" || v == "no") return false;
    return def;
}

// ---------------------------------------------------------------- file helpers

static std::wstring utf8_to_wide(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n);
    return w;
}

static std::string wide_to_utf8(const std::wstring& w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), n, nullptr, nullptr);
    return s;
}

class File {
public:
    explicit File(const std::wstring& path) {
        h_ = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr,
                         OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    }
    ~File() { if (ok()) CloseHandle(h_); }
    File(const File&) = delete;
    File& operator=(const File&) = delete;
    bool ok() const { return h_ != INVALID_HANDLE_VALUE; }
    uint64_t size() const {
        LARGE_INTEGER li{};
        return GetFileSizeEx(h_, &li) ? (uint64_t)li.QuadPart : 0;
    }
    bool read_at(uint64_t off, void* dst, size_t n) const {
        uint8_t* p = (uint8_t*)dst;
        while (n > 0) {
            OVERLAPPED ov{};
            ov.Offset = (DWORD)off;
            ov.OffsetHigh = (DWORD)(off >> 32);
            DWORD chunk = (DWORD)(n > (1u << 30) ? (1u << 30) : n), got = 0;
            if (!ReadFile(h_, p, chunk, &got, &ov) || got == 0) return false;
            p += got; off += got; n -= got;
        }
        return true;
    }
private:
    HANDLE h_ = INVALID_HANDLE_VALUE;
};

static bool read_whole_file(const std::wstring& path, std::vector<uint8_t>& out) {
    File f(path);
    if (!f.ok()) return false;
    uint64_t n = f.size();
    if (n > (1ull << 31)) return false;
    out.resize((size_t)n);
    return n == 0 || f.read_at(0, out.data(), (size_t)n);
}

static void parse_ini(const std::string& text, Metadata& md) {
    // Accept the [song] section (any case); tolerate files without a header.
    bool in_song = true, saw_header = false;
    size_t pos = 0;
    std::string t = text;
    if (t.size() >= 3 && (uint8_t)t[0] == 0xEF && (uint8_t)t[1] == 0xBB && (uint8_t)t[2] == 0xBF) t.erase(0, 3);
    t = to_utf8_lenient(t);
    while (pos <= t.size()) {
        size_t nl = t.find('\n', pos);
        if (nl == std::string::npos) nl = t.size();
        std::string_view line = trim(std::string_view(t).substr(pos, nl - pos));
        pos = nl + 1;
        if (line.empty() || line[0] == ';' || line[0] == '#') continue;
        if (line.front() == '[' && line.back() == ']') {
            std::string_view name = trim(line.substr(1, line.size() - 2));
            in_song = iequals(name, "song");
            saw_header = true;
            continue;
        }
        if (!in_song && saw_header) continue;
        size_t eq = line.find('=');
        if (eq == std::string_view::npos) continue;
        md.set(std::string(line.substr(0, eq)), std::string(line.substr(eq + 1)));
    }
}

// ---------------------------------------------------------------- .sng

class SngSource : public SongSource {
public:
    struct Entry { std::string name; uint64_t size, offset; };

    bool open(const std::wstring& path, std::string* err) {
        path_ = path;
        file_ = std::make_unique<File>(path);
        if (!file_->ok()) return fail(err, "cannot open file");
        uint64_t fsize = file_->size();
        uint64_t pos = 0;
        auto rd = [&](void* dst, size_t n) -> bool {
            if (pos + n > fsize || !file_->read_at(pos, dst, n)) return false;
            pos += n;
            return true;
        };
        char magic[6];
        uint32_t version;
        if (!rd(magic, 6) || memcmp(magic, "SNGPKG", 6) != 0) return fail(err, "not an SNGPKG file");
        if (!rd(&version, 4) || version != 1) return fail(err, "unsupported SNG version");
        if (!rd(mask_, 16)) return fail(err, "truncated header");

        uint64_t meta_len, meta_count;
        if (!rd(&meta_len, 8) || !rd(&meta_count, 8)) return fail(err, "truncated metadata");
        uint64_t meta_end = pos - 8 + meta_len;  // length counts the count field
        if (meta_count > 100000) return fail(err, "bad metadata count");
        for (uint64_t i = 0; i < meta_count; i++) {
            int32_t kl, vl;
            if (!rd(&kl, 4) || kl < 0 || kl > (1 << 20)) return fail(err, "bad metadata key");
            std::string k((size_t)kl, '\0');
            if (!rd(k.data(), (size_t)kl)) return fail(err, "truncated metadata key");
            if (!rd(&vl, 4) || vl < 0 || vl > (1 << 24)) return fail(err, "bad metadata value");
            std::string v((size_t)vl, '\0');
            if (!rd(v.data(), (size_t)vl)) return fail(err, "truncated metadata value");
            md_.set(to_utf8_lenient(k), to_utf8_lenient(v));
        }
        if (pos != meta_end) pos = meta_end;  // tolerate padding

        uint64_t index_len, file_count;
        if (!rd(&index_len, 8) || !rd(&file_count, 8)) return fail(err, "truncated file index");
        if (file_count > 100000) return fail(err, "bad file count");
        for (uint64_t i = 0; i < file_count; i++) {
            uint8_t nl;
            if (!rd(&nl, 1)) return fail(err, "truncated file index");
            std::string n(nl, '\0');
            if (!rd(n.data(), nl)) return fail(err, "truncated file name");
            uint64_t sz, off;
            if (!rd(&sz, 8) || !rd(&off, 8)) return fail(err, "truncated file entry");
            if (off > fsize || sz > fsize - off) return fail(err, "file entry out of range");
            entries_.push_back({to_utf8_lenient(n), sz, off});
        }
        return true;
    }

    const Metadata& metadata() const override { return md_; }
    std::vector<std::string> files() const override {
        std::vector<std::string> r;
        for (auto& e : entries_) r.push_back(e.name);
        return r;
    }
    bool exists(const std::string& name) const override { return find(name) != nullptr; }
    bool read(const std::string& name, std::vector<uint8_t>& out) const override {
        const Entry* e = find(name);
        if (!e || e->size > (1ull << 31)) return false;
        out.resize((size_t)e->size);
        if (e->size && !file_->read_at(e->offset, out.data(), (size_t)e->size)) return false;
        for (size_t i = 0; i < out.size(); i++) out[i] ^= uint8_t(mask_[i & 15] ^ (uint8_t)i);
        return true;
    }
    std::wstring path() const override { return path_; }

private:
    const Entry* find(const std::string& name) const {
        for (auto& e : entries_)
            if (iequals(e.name, name)) return &e;
        return nullptr;
    }
    static bool fail(std::string* err, const char* msg) {
        if (err) *err = msg;
        return false;
    }
    std::wstring path_;
    std::unique_ptr<File> file_;
    uint8_t mask_[16]{};
    Metadata md_;
    std::vector<Entry> entries_;
};

// ---------------------------------------------------------------- folder

class FolderSource : public SongSource {
public:
    bool open(const std::wstring& dir, std::string* err) {
        dir_ = dir;
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW((dir + L"\\*").c_str(), &fd);
        if (h == INVALID_HANDLE_VALUE) {
            if (err) *err = "cannot list folder";
            return false;
        }
        do {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
            names_.push_back(wide_to_utf8(fd.cFileName));
        } while (FindNextFileW(h, &fd));
        FindClose(h);
        std::vector<uint8_t> ini;
        if (!read("song.ini", ini)) {
            if (err) *err = "no song.ini";
            return false;
        }
        parse_ini(std::string(ini.begin(), ini.end()), md_);
        return true;
    }
    const Metadata& metadata() const override { return md_; }
    std::vector<std::string> files() const override { return names_; }
    bool exists(const std::string& name) const override { return !actual(name).empty(); }
    bool read(const std::string& name, std::vector<uint8_t>& out) const override {
        std::string a = actual(name);
        return !a.empty() && read_whole_file(dir_ + L"\\" + utf8_to_wide(a), out);
    }
    std::wstring path() const override { return dir_; }

private:
    std::string actual(const std::string& name) const {
        for (auto& n : names_)
            if (iequals(n, name)) return n;
        return {};
    }
    std::wstring dir_;
    std::vector<std::string> names_;
    Metadata md_;
};

std::unique_ptr<SongSource> open_song_source(const std::wstring& path, std::string* err) {
    DWORD attr = GetFileAttributesW(path.c_str());
    if (attr == INVALID_FILE_ATTRIBUTES) {
        if (err) *err = "path not found";
        return nullptr;
    }
    if (attr & FILE_ATTRIBUTE_DIRECTORY) {
        auto s = std::make_unique<FolderSource>();
        if (!s->open(path, err)) return nullptr;
        return s;
    }
    auto s = std::make_unique<SngSource>();
    if (!s->open(path, err)) return nullptr;
    return s;
}

}  // namespace st
