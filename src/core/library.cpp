#include "library.h"

#define NOMINMAX
#include <windows.h>

#include <algorithm>
#include <cctype>
#include <cstdio>

#include "util.h"

namespace st {
namespace {

std::string lower(std::string s) {
    for (auto& c : s) c = (char)tolower((unsigned char)c);
    return s;
}

bool ends_with_ci(const std::wstring& s, const wchar_t* suffix) {
    size_t n = wcslen(suffix);
    return s.size() >= n && _wcsicmp(s.c_str() + s.size() - n, suffix) == 0;
}

uint64_t fnv1a64(const std::vector<uint8_t>& b) {
    uint64_t h = 1469598103934665603ULL;
    for (uint8_t c : b) h = (h ^ c) * 1099511628211ULL;
    return h;
}

// "stem.ext" -> stem, or false if not a supported audio file.
bool audio_stem(const std::string& file, Stem& out) {
    std::string f = lower(file);
    size_t dot = f.rfind('.');
    if (dot == std::string::npos) return false;
    std::string base = f.substr(0, dot), ext = f.substr(dot + 1);
    if (ext != "opus" && ext != "ogg" && ext != "mp3" && ext != "wav" && ext != "flac") return false;
    struct { const char* name; Stem stem; } map[] = {
        {"song", Stem::Backing},  {"guitar", Stem::Guitar}, {"bass", Stem::Bass},     {"rhythm", Stem::Rhythm},
        {"keys", Stem::Keys},     {"drums", Stem::Drums},   {"drums_1", Stem::Drums}, {"drums_2", Stem::Drums},
        {"drums_3", Stem::Drums}, {"drums_4", Stem::Drums}, {"vocals", Stem::Vocals}, {"vocals_1", Stem::Vocals},
        {"vocals_2", Stem::Vocals}, {"crowd", Stem::Crowd},
    };
    for (auto& m : map)
        if (base == m.name) {
            out = m.stem;
            return true;
        }
    return false;
}

int parse_year(const std::string& s) {
    for (size_t i = 0; i + 4 <= s.size(); i++) {
        if (isdigit((unsigned char)s[i]) && isdigit((unsigned char)s[i + 1]) && isdigit((unsigned char)s[i + 2]) &&
            isdigit((unsigned char)s[i + 3]) && (i + 4 == s.size() || !isdigit((unsigned char)s[i + 4])))
            return atoi(s.c_str() + i);
    }
    return 0;
}

void walk(const std::wstring& dir, std::vector<std::wstring>& out, int depth) {
    if (depth > 12) return;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((dir + L"\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    std::vector<std::wstring> subdirs;
    bool has_ini = false, has_chart = false;
    std::vector<std::wstring> sngs;
    do {
        std::wstring name = fd.cFileName;
        if (name == L"." || name == L"..") continue;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) subdirs.push_back(dir + L"\\" + name);
        } else if (ends_with_ci(name, L".sng")) {
            sngs.push_back(dir + L"\\" + name);
        } else if (_wcsicmp(name.c_str(), L"song.ini") == 0) {
            has_ini = true;
        } else if (ends_with_ci(name, L".mid") || ends_with_ci(name, L".chart")) {
            has_chart = true;
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    out.insert(out.end(), sngs.begin(), sngs.end());
    if (has_ini && has_chart) {
        out.push_back(dir);
        return;  // a song folder holds no further songs
    }
    for (auto& d : subdirs) walk(d, out, depth + 1);
}

std::string pick_chart(const SongSource& src) {
    if (src.exists("notes.mid")) return "notes.mid";
    if (src.exists("notes.chart")) return "notes.chart";
    for (auto& f : src.files()) {
        std::string l = lower(f);
        if (l.size() > 4 && (l.compare(l.size() - 4, 4, ".mid") == 0 || (l.size() > 6 && l.compare(l.size() - 6, 6, ".chart") == 0)))
            return f;
    }
    return {};
}

}  // namespace

std::string strip_tags(const std::string& s) {
    std::string r;
    r.reserve(s.size());
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] == '<') {
            size_t close = s.find('>', i + 1);
            if (close != std::string::npos && close - i <= 48 && i + 1 < s.size() &&
                (isalpha((unsigned char)s[i + 1]) || s[i + 1] == '/' || s[i + 1] == '#')) {
                i = close;
                continue;
            }
        }
        r += s[i];
    }
    return std::string(trim(r));
}

bool read_song_meta(const SongSource& src, SongMeta& out, std::string* err) {
    out = SongMeta{};
    out.path = src.path();
    out.chart_file = pick_chart(src);
    if (out.chart_file.empty()) {
        if (err) *err = "no notes.mid or notes.chart";
        return false;
    }
    std::vector<uint8_t> chart;
    if (!src.read(out.chart_file, chart) || chart.empty()) {
        if (err) *err = "cannot read " + out.chart_file;
        return false;
    }
    char id[32];
    snprintf(id, sizeof id, "custom_%016llx", (unsigned long long)fnv1a64(chart));
    out.id = id;

    const Metadata& md = src.metadata();
    auto text = [&](const char* key) { return strip_tags(to_utf8_lenient(md.get(key))); };
    out.name = text("name");
    out.artist = text("artist");
    out.album = text("album");
    out.genre = text("genre");
    out.charter = text("charter");
    if (out.charter.empty()) out.charter = text("frets");
    out.loading_phrase = text("loading_phrase");
    out.year = parse_year(md.get("year"));
    out.length_ms = std::max<int64_t>(0, md.get_int("song_length", 0));
    out.preview_start_ms = md.get_int("preview_start_time", -1);
    out.diff_guitar = (int)md.get_int("diff_guitar", -1);
    out.diff_bass = (int)md.get_int("diff_bass", -1);
    out.diff_rhythm = (int)md.get_int("diff_rhythm", -1);
    out.diff_keys = (int)md.get_int("diff_keys", -1);
    out.diff_drums = (int)md.get_int("diff_drums", -1);
    out.diff_vocals = (int)md.get_int("diff_vocals", -1);
    out.diff_band = (int)md.get_int("diff_band", -1);
    if (out.name.empty()) {
        // Fall back to the file or folder name.
        std::wstring p = out.path;
        size_t slash = p.find_last_of(L"\\/");
        std::wstring base = slash == std::wstring::npos ? p : p.substr(slash + 1);
        if (ends_with_ci(base, L".sng")) base.resize(base.size() - 4);
        int n = WideCharToMultiByte(CP_UTF8, 0, base.c_str(), (int)base.size(), nullptr, 0, nullptr, nullptr);
        out.name.resize(n);
        WideCharToMultiByte(CP_UTF8, 0, base.c_str(), (int)base.size(), out.name.data(), n, nullptr, nullptr);
    }
    if (out.artist.empty()) out.artist = "Unknown Artist";
    if (out.genre.empty()) out.genre = "Other";

    for (auto& f : src.files()) {
        Stem s;
        if (audio_stem(f, s)) out.audio.push_back({f, s});
        std::string l = lower(f);
        if (out.album_art.empty() && (l == "album.png" || l == "album.jpg" || l == "album.jpeg")) out.album_art = f;
    }
    if (out.audio.empty()) {
        if (err) *err = "no audio files";
        return false;
    }
    return true;
}

std::vector<std::wstring> find_songs(const std::wstring& root) {
    std::vector<std::wstring> out;
    walk(root, out, 0);
    return out;
}

}  // namespace st
