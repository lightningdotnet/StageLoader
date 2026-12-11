#define NOMINMAX
#include "songlib.h"

#include <windows.h>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <cwctype>
#include <exception>
#include <mutex>
#include <random>
#include <thread>
#include <unordered_map>
#include <unordered_set>

#include "../core/library.h"
#include "../core/song.h"
#include "../core/source.h"
#include "game.h"
#include "il2cpp.h"
#include "log.h"
#include "mod.h"
#include "nodes.h"
#include "registry.h"

namespace songlib {
namespace {

using game::MethodSpec;
using MI = const MethodInfo*;

constexpr int32_t kSourceBase = 0x53540000;  // manifest "Source" of custom song i: kSourceBase + i
constexpr char kCustomGenre[] = "Custom Songs";
constexpr char kOtherGenre[] = "Other";
constexpr wchar_t kGenreLocPrefix[] = L"Menu.MusicLibrary.Genres.";

std::string u8(const std::wstring& w) {
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), s.data(), n, nullptr, nullptr);
    return s;
}

std::wstring wide(const std::string& s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), w.data(), n);
    return w;
}

std::string strip(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
    return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
}

// ---------------------------------------------------------------------------------------------
// Song folders and the background scan
// ---------------------------------------------------------------------------------------------

const char kDefaultConfig[] =
    "; StageLoader\r\n"
    ";\r\n"
    "; Custom songs (.sng files, or Clone Hero song folders with song.ini and notes.mid/notes.chart)\r\n"
    "; are loaded from the Songs folder next to this file. To also load songs from other folders,\r\n"
    "; for example an existing Clone Hero songs folder, add one line per folder:\r\n"
    ";\r\n"
    ";   folder = D:\\Games\\Clone Hero\\Songs\r\n"
    ";\r\n"
    "; Folders are searched recursively. Changes apply the next time the game starts.\r\n";

bool read_text(const std::wstring& path, std::string& out) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size{};
    GetFileSizeEx(h, &size);
    out.resize((size_t)std::min<LONGLONG>(size.QuadPart, 1 << 20));
    DWORD got = 0;
    BOOL ok = ReadFile(h, out.data(), (DWORD)out.size(), &got, nullptr);
    CloseHandle(h);
    out.resize(ok ? got : 0);
    return ok != FALSE;
}

std::vector<std::wstring> song_folders(const std::vector<std::wstring>& extra) {
    std::vector<std::wstring> folders;
    const std::wstring dir = mod::mod_dir();
    folders.push_back(dir + L"\\Songs");
    CreateDirectoryW(folders.back().c_str(), nullptr);

    const std::wstring cfg_path = dir + L"\\config.ini";
    std::string cfg;
    if (!read_text(cfg_path, cfg)) {
        HANDLE h = CreateFileW(cfg_path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h != INVALID_HANDLE_VALUE) {
            DWORD wrote = 0;
            WriteFile(h, kDefaultConfig, (DWORD)strlen(kDefaultConfig), &wrote, nullptr);
            CloseHandle(h);
        }
    } else {
        if (cfg.compare(0, 3, "\xEF\xBB\xBF") == 0) cfg.erase(0, 3);
        size_t pos = 0;
        while (pos < cfg.size()) {
            size_t eol = cfg.find('\n', pos);
            if (eol == std::string::npos) eol = cfg.size();
            std::string line = strip(cfg.substr(pos, eol - pos));
            pos = eol + 1;
            if (line.empty() || line[0] == ';' || line[0] == '#' || line[0] == '[') continue;
            size_t eq = line.find('=');
            if (eq == std::string::npos) continue;
            std::string key = strip(line.substr(0, eq)), value = strip(line.substr(eq + 1));
            for (auto& c : key) c = (char)tolower((unsigned char)c);
            if (value.size() >= 2 && value.front() == '"' && value.back() == '"') value = value.substr(1, value.size() - 2);
            if (key == "folder" && !value.empty())
                folders.push_back(wide(value));
            else
                LOG("config.ini: ignored line '%s'", line.c_str());
        }
    }
    for (auto& e : extra) folders.push_back(e);

    // Drop repeats (case-insensitive, trailing separators ignored).
    std::vector<std::wstring> out;
    std::unordered_set<std::wstring> seen;
    for (auto& f : folders) {
        std::wstring k = f;
        while (k.size() > 3 && (k.back() == L'\\' || k.back() == L'/')) k.pop_back();
        std::wstring lower = k;
        for (auto& ch : lower) ch = (wchar_t)towlower(ch);
        if (seen.insert(lower).second) out.push_back(k);
    }
    return out;
}

// song.ini without song_length: use the end of the chart.
int64_t chart_length_ms(const st::SongMeta& meta) {
    try {
        std::string err;
        auto src = st::open_song_source(meta.path, &err);
        st::Song song;
        if (!src || !st::load_song_chart(*src, song, &err)) return 0;
        int64_t last = song.end_tick;
        auto five = [&](const st::FiveFretPart& p) {
            for (auto& d : p.diffs)
                for (auto& c : d) {
                    last = std::max(last, c.tick);
                    for (auto& s : c.sustains) last = std::max(last, c.tick + s.second);
                }
        };
        five(song.guitar);
        five(song.rhythm);
        for (auto& d : song.drums.diffs)
            for (auto& c : d) last = std::max(last, c.tick);
        for (auto& n : song.vocals.notes) last = std::max(last, n.tick + n.length);
        return last > 0 ? song.tempo.to_us(last) / 1000 : 0;
    } catch (...) {
        return 0;
    }
}

std::mutex g_scan_mu;
std::condition_variable g_scan_cv;
bool g_scan_started = false, g_scan_done = false;

void scan(std::vector<std::wstring> extra) {
    auto t0 = std::chrono::steady_clock::now();
    int added = 0, skipped = 0, dups = 0;
    std::unordered_set<std::string> ids;
    for (auto& folder : song_folders(extra)) {
        DWORD attr = GetFileAttributesW(folder.c_str());
        if (attr == INVALID_FILE_ATTRIBUTES || !(attr & FILE_ATTRIBUTE_DIRECTORY)) {
            LOG("song folder not found: %s", u8(folder).c_str());
            continue;
        }
        std::vector<std::wstring> paths;
        try {
            paths = st::find_songs(folder);
        } catch (const std::exception& e) {
            LOG("cannot search %s: %s", u8(folder).c_str(), e.what());
            continue;
        }
        LOG("song folder %s: %zu songs", u8(folder).c_str(), paths.size());
        for (auto& path : paths) {
            try {
                std::string err;
                auto song = std::make_unique<registry::Song>();
                auto src = st::open_song_source(path, &err);
                if (!src || !st::read_song_meta(*src, song->meta, &err)) {
                    skipped++;
                    LOG("  skipped %s: %s", u8(path).c_str(), err.c_str());
                    continue;
                }
                if (!ids.insert(song->meta.id).second) {
                    dups++;
                    LOG("  skipped %s: same chart as another song", u8(path).c_str());
                    continue;
                }
                if (song->meta.length_ms <= 0) song->meta.length_ms = chart_length_ms(song->meta);
                registry::add(std::move(song));
                added++;
            } catch (const std::exception& e) {
                skipped++;
                LOG("  skipped %s: %s", u8(path).c_str(), e.what());
            }
        }
    }
    LOG("song scan: %d custom songs, %d skipped, %d duplicates (%.0f ms)", added, skipped, dups,
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
    registry::set_ready();
    {
        std::lock_guard<std::mutex> lk(g_scan_mu);
        g_scan_done = true;
    }
    g_scan_cv.notify_all();
}

bool wait_for_scan(int seconds) {
    std::unique_lock<std::mutex> lk(g_scan_mu);
    return g_scan_started && g_scan_cv.wait_for(lk, std::chrono::seconds(seconds), [] { return g_scan_done; });
}

// ---------------------------------------------------------------------------------------------
// Game types and calls
// ---------------------------------------------------------------------------------------------

const MethodSpec kLoadSongs{"RebirthCommon.Song", "SongContainer", "LoadSongs", 1, nullptr, 0x4C423E0};
const MethodSpec kLoadManifest{"RebirthCommon.Song", "SongContainer", "LoadManifest", 5, nullptr, 0x4C40BA0};
const MethodSpec kSortEntries{"RebirthCommon.Song", "SongContainer", "SortEntries", 3, nullptr, 0x4C465C0};
const MethodSpec kToSearchString{"RebirthCommon.Song", "StringGroup", "ToSearchString", 1, nullptr, 0x4C4A410};
const MethodSpec kSatisfiesFilters{"RebirthCommon.Song", "SongEntry", "SatisfiesFilters", 0, nullptr, 0x4C47DF0};
const MethodSpec kRandomSong{"RebirthCommon.Song", "SongContainer", "get_RandomSong", 0, nullptr, 0x4C47D40};
const MethodSpec kAddRandomUnrated{"RebirthClient.Campaign.TourTimeline.SongSelection", "SongSelectionSubMenu",
                                   "AddRandomUnratedSongs", 4, nullptr, 0x4BF33B0};
const MethodSpec kTryGetLocalizedKey{"RebirthClient.Common.Localization", "LocalizationManager", "TryGetLocalizedKey", 2, nullptr,
                                     0x4963050};

using LoadSongs_t = void* (*)(Il2CppArray*, MI);
using LoadManifest_t = void (*)(void*, void*, void*, void*, void*, MI);
using SortEntries_t = void* (*)(Il2CppArray*, void*, void*, MI);
// JsonNode.Parse(string, JsonNodeOptions? (2 bytes, 0 = null), JsonDocumentOptions (8 bytes, 0 = default))
using Parse_t = void* (*)(Il2CppString*, uint16_t, uint64_t, MI);
using ToSearchString_t = Il2CppString* (*)(Il2CppString*, MI);
using SatisfiesFilters_t = bool (*)(void*, MI);

LoadSongs_t o_LoadSongs;
LoadManifest_t o_LoadManifest;
const MethodInfo* g_load_manifest_mi = nullptr;
SortEntries_t g_sort_entries;
Parse_t g_parse;
ToSearchString_t g_to_search;
SatisfiesFilters_t g_satisfies_filters;
int g_song_list_off = -1;  // SongContainer._songList (SongEntry[])

std::string search_string(const std::string& s) { return il2cpp::to_utf8(g_to_search(il2cpp::make_string(s), nullptr)); }

// Keys of SortedDictionary<string, List<string>>, read from its red-black tree (no managed calls, so
// nothing here can depend on generic code that was never compiled ahead of time).
bool sorted_dictionary_keys(void* dict, std::vector<std::string>& out) {
    if (!dict) return false;
    int set_off = il2cpp::field_offset(il2cpp::object_get_class((Il2CppObject*)dict), "_set");
    void* set = set_off >= 0 ? il2cpp::at<void*>(dict, set_off) : nullptr;
    if (!set) return false;
    Il2CppClass* sk = il2cpp::object_get_class((Il2CppObject*)set);
    int root_off = il2cpp::field_offset(sk, "root"), count_off = il2cpp::field_offset(sk, "count");
    if (root_off < 0 || count_off < 0) return false;
    void* root = il2cpp::at<void*>(set, root_off);
    int count = il2cpp::at<int32_t>(set, count_off);
    if (!root) return count == 0;
    Il2CppClass* nk = il2cpp::object_get_class((Il2CppObject*)root);
    int item_off = il2cpp::field_offset(nk, "<Item>k__BackingField");  // KeyValuePair: key first
    int left_off = il2cpp::field_offset(nk, "<Left>k__BackingField"), right_off = il2cpp::field_offset(nk, "<Right>k__BackingField");
    if (item_off < 0 || left_off < 0 || right_off < 0) return false;
    std::vector<void*> stack{root};
    int visited = 0;
    while (!stack.empty()) {
        void* n = stack.back();
        stack.pop_back();
        if (++visited > count) return false;
        if (Il2CppString* key = il2cpp::at<Il2CppString*>(n, item_off)) out.push_back(il2cpp::to_utf8(key));
        if (void* l = il2cpp::at<void*>(n, left_off)) stack.push_back(l);
        if (void* r = il2cpp::at<void*>(n, right_off)) stack.push_back(r);
    }
    return visited == count;
}

void list_ids(void* list, std::unordered_set<std::string>& out) {
    if (!list) return;
    Il2CppClass* k = il2cpp::object_get_class((Il2CppObject*)list);
    int items_off = il2cpp::field_offset(k, "_items"), size_off = il2cpp::field_offset(k, "_size");
    if (items_off < 0 || size_off < 0) return;
    Il2CppArray* items = il2cpp::at<Il2CppArray*>(list, items_off);
    int n = il2cpp::at<int32_t>(list, size_off);
    for (int i = 0; items && i < n; i++)
        if (void* e = il2cpp::array_data<void*>(items)[i]) out.insert(il2cpp::to_utf8(game::entry_id(e)));
}

// Genre spellings: SortByGenre keys its genre nodes by search string (lower-cased, no diacritics,
// normalised whitespace) with SortedDictionary.Add, while the genre map itself is case-sensitive.
// So every custom genre takes the spelling of a known genre with the same search string.
class Genres {
public:
    bool load(void* map) {
        std::vector<std::string> keys;
        if (!sorted_dictionary_keys(map, keys)) return false;
        for (auto& k : keys) {
            official_.insert(k);
            by_search_.emplace(search_string(k), k);
        }
        return true;
    }
    std::string canonical(const std::string& genre) {
        auto m = memo_.find(genre);
        if (m != memo_.end()) return m->second;
        std::string s = search_string(genre), out;
        if (s.empty()) {
            out = genre == kOtherGenre ? std::string(kOtherGenre) : canonical(kOtherGenre);
        } else {
            auto it = by_search_.find(s);
            out = it != by_search_.end() ? it->second : (by_search_[s] = genre);
        }
        memo_[genre] = out;
        return out;
    }
    bool official(const std::string& key) const { return official_.count(key) != 0; }
    size_t official_count() const { return official_.size(); }

private:
    std::unordered_set<std::string> official_;
    std::unordered_map<std::string, std::string> by_search_, memo_;
};

// Mod-added genre keys -> display name, for their section headers and filters.
std::mutex g_loc_mu;
std::unordered_map<std::wstring, uintptr_t> g_genre_names;  // GC handles of the display strings

void remember_genre(const std::string& key) {
    std::wstring w = wide(key);
    std::lock_guard<std::mutex> lk(g_loc_mu);
    if (!g_genre_names.count(w)) g_genre_names[w] = il2cpp::gchandle_new((Il2CppObject*)il2cpp::make_string(key), false);
}

// --- manifest JSON (strict: the game parses it with default JsonDocumentOptions) ---------------

void json_str(std::string& o, const std::string& s) {
    o += '"';
    for (unsigned char c : s) {
        switch (c) {
            case '"': o += "\\\""; break;
            case '\\': o += "\\\\"; break;
            case '\n': o += "\\n"; break;
            case '\r': o += "\\r"; break;
            case '\t': o += "\\t"; break;
            default:
                if (c < 0x20) {
                    char b[8];
                    snprintf(b, sizeof b, "\\u%04x", c);
                    o += b;
                } else {
                    o += (char)c;
                }
        }
    }
    o += '"';
}

std::string base64(const uint8_t* p, size_t n) {
    static const char t[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string o;
    for (size_t i = 0; i < n; i += 3) {
        uint32_t v = p[i] << 16 | (i + 1 < n ? p[i + 1] << 8 : 0) | (i + 2 < n ? p[i + 2] : 0);
        o += t[v >> 18 & 63];
        o += t[v >> 12 & 63];
        o += i + 1 < n ? t[v >> 6 & 63] : '=';
        o += i + 2 < n ? t[v & 63] : '=';
    }
    return o;
}

// Clone Hero difficulty tiers (0-6) onto the game's intensity scale (about 0-15; library display and
// sorting only). The game's Rating is the RMS of its categories, so all categories get the rating.
bool rating(int tier, double& r) {
    if (tier < 0) return false;
    r = 1.0 + 2.0 * std::min(tier, 6);
    return true;
}

std::string radar(const char* const names[5], double r) {
    char b[48];
    std::string o = "{";
    snprintf(b, sizeof b, "\"Rating\":%.1f", r);
    o += b;
    for (int i = 0; i < 5; i++) {
        snprintf(b, sizeof b, ",\"%s\":%.1f", names[i], r);
        o += b;
    }
    return o + "}";
}

const char* const kGuitarCats[5] = {"Density", "Peak", "Strumming", "Tapping", "Chording"};
const char* const kDrumCats[5] = {"Density", "Peak", "Beat", "Fills", "Kicks"};
const char* const kVocalCats[5] = {"Density", "Peak", "Pitch", "Breath", "Talkie"};

std::string difficulty_json(const st::SongMeta& m) {
    std::string o = "{";
    double r = 0, band = -1;
    auto part = [&](const char* name, std::string body) {
        if (o.size() > 1) o += ',';
        o += '"';
        o += name;
        o += "\":";
        o += body;
        band = std::max(band, r);
    };
    if (rating(m.diff_guitar, r)) part("LeadGuitar", "{\"Expert\":" + radar(kGuitarCats, r) + "}");
    if (rating(m.diff_bass >= 0 ? m.diff_bass : m.diff_rhythm, r)) part("RhythmGuitar", "{\"Expert\":" + radar(kGuitarCats, r) + "}");
    if (rating(m.diff_drums, r)) part("Drums", "{\"Expert\":" + radar(kDrumCats, r) + "}");
    if (rating(m.diff_vocals, r)) part("Vocals", radar(kVocalCats, r));
    if (rating(m.diff_band, r)) band = r;
    if (band >= 0) {
        char b[32];
        snprintf(b, sizeof b, "%s\"Band\":%.1f", o.size() > 1 ? "," : "", band);
        o += b;
    }
    return o + "}";
}

std::string manifest_json(int32_t source, const st::SongMeta& m, const std::vector<std::string>& genres,
                          const std::vector<std::string>& new_keys) {
    std::string o;
    char b[64];
    snprintf(b, sizeof b, "{\"Source\":%d,\"Genres\":{", source);
    o += b;
    for (size_t i = 0; i < new_keys.size(); i++) {
        if (i) o += ',';
        json_str(o, new_keys[i]);
        o += ":[]";
    }
    o += "},\"Songs\":{";
    json_str(o, m.id);
    o += ":{\"Song\":{\"Name\":";
    json_str(o, m.name);
    o += ",\"Artist\":[";
    json_str(o, m.artist);
    o += "],\"Album\":";
    json_str(o, m.album);
    o += ",\"Genre\":[";
    for (size_t i = 0; i < genres.size(); i++) {
        if (i) o += ',';
        json_str(o, genres[i]);
    }
    o += ']';
    if (m.year > 0) {
        snprintf(b, sizeof b, ",\"Year\":%d", m.year);
        o += b;
    }
    if (m.length_ms > 0) {
        snprintf(b, sizeof b, ",\"SongLength\":%lld", (long long)m.length_ms);
        o += b;
    }
    o += "},\"Chart\":{";
    if (!m.charter.empty()) {
        o += "\"Author\":[";
        json_str(o, m.charter);
        o += "],";
    }
    if (m.preview_start_ms > 0 && m.preview_start_ms < 0xFFFFFFFFll) {
        snprintf(b, sizeof b, "\"PreviewStart\":%lld,", (long long)m.preview_start_ms);
        o += b;
    }
    // ChartHash/AudioHash only feed online tracking, which is blocked for custom songs; give them a
    // stable value anyway (the chart hash from the ID, twice).
    uint64_t h = strtoull(m.id.c_str() + strlen(game::kCustomPrefix), nullptr, 16);
    uint8_t hb[16];
    for (int i = 0; i < 8; i++) hb[i] = hb[8 + i] = (uint8_t)(h >> (56 - 8 * i));
    std::string hash = base64(hb, sizeof hb);
    o += "\"ChartHash\":\"" + hash + "\",\"AudioHash\":\"" + hash + "\"},\"Difficulty\":" + difficulty_json(m) + "}}}";
    return o;
}

// --- injection --------------------------------------------------------------------------------

struct InjectResult {
    int added = 0, failed = 0;
};

// Calls LoadManifest once per custom song. Runs on the thread-pool thread that loads the library.
InjectResult add_custom_songs(void* songs, void* hidden, void* genre_map, void* sources) {
    InjectResult res;
    if (!wait_for_scan(120)) {
        LOG("custom songs not added: the song scan did not finish in time");
        return res;
    }
    auto& all = registry::all();
    if (all.empty()) {
        LOG("no custom songs found (put .sng files in %s\\Songs)", u8(mod::mod_dir()).c_str());
        return res;
    }
    auto t0 = std::chrono::steady_clock::now();
    std::unordered_set<std::string> taken;
    list_ids(songs, taken);
    list_ids(hidden, taken);
    Genres genres;
    if (!genres.load(genre_map)) {
        LOG("custom songs not added: the game's genre list could not be read (game update?)");
        return res;
    }
    const std::string custom_key = genres.canonical(kCustomGenre);
    LOG("adding %zu custom songs (%zu official songs, %zu genres)", all.size(), taken.size(), genres.official_count());

    int32_t source = kSourceBase;
    for (auto& s : all) {
        const st::SongMeta& m = s->meta;
        if (taken.count(m.id)) {
            LOG("  skipped %s: ID %s is already in use", m.name.c_str(), m.id.c_str());
            continue;
        }
        std::vector<std::string> song_genres{genres.canonical(m.genre)};
        if (song_genres[0] != custom_key) song_genres.push_back(custom_key);
        std::vector<std::string> new_keys;
        for (auto& g : song_genres)
            if (!genres.official(g)) new_keys.push_back(g);
        std::string json = manifest_json(source++, m, song_genres, new_keys);
        std::string error;
        try {
            void* node = g_parse(il2cpp::make_string(json), 0, 0, nullptr);
            if (!node) error = "manifest did not parse";
            else o_LoadManifest(node, songs, hidden, genre_map, sources, g_load_manifest_mi);
        } catch (const Il2CppExceptionWrapper& e) {
            error = il2cpp::exception_text(e.ex);
        } catch (...) {
            error = "unknown exception";
        }
        if (!error.empty()) {
            res.failed++;
            LOG("  could not add %s - %s (%s): %s", m.artist.c_str(), m.name.c_str(), u8(m.path).c_str(), error.c_str());
            LOG("  manifest: %s", json.c_str());
            continue;
        }
        taken.insert(m.id);
        for (auto& k : new_keys) remember_genre(k);
        res.added++;
    }
    LOG("added %d custom songs to the library (%d failed) in %.0f ms", res.added, res.failed,
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
    return res;
}

// --- hooks ------------------------------------------------------------------------------------

int g_manifests_expected = -1, g_manifests_seen = 0;

void* hk_LoadSongs(Il2CppArray* arrays, MI mi) {
    g_manifests_expected = (int)il2cpp::array_length(arrays);
    g_manifests_seen = 0;
    LOG("game is loading its song library (%d manifests)", g_manifests_expected);
    void* container = o_LoadSongs(arrays, mi);
    g_manifests_expected = -1;
    return container;
}

void hk_LoadManifest(void* manifest, void* songs, void* hidden, void* genres, void* sources, MI mi) {
    o_LoadManifest(manifest, songs, hidden, genres, sources, mi);
    if (g_manifests_expected < 0 || ++g_manifests_seen != g_manifests_expected) return;
    add_custom_songs(songs, hidden, genres, sources);  // after the last official manifest
}

// LocalizationManager.TryGetLocalizedKey(string key, ref string value): readable headers for genres
// the mod added ("Menu.MusicLibrary.Genres.<genre>" has no translation).
using TryGetLocalizedKey_t = bool (*)(Il2CppString*, Il2CppString**, MI);
TryGetLocalizedKey_t o_TryGetLocalizedKey;
bool hk_TryGetLocalizedKey(Il2CppString* key, Il2CppString** value, MI mi) {
    if (o_TryGetLocalizedKey(key, value, mi)) return true;
    if (!key || !value) return false;
    constexpr int plen = (int)(sizeof(kGenreLocPrefix) / sizeof(wchar_t)) - 1;
    int n = il2cpp::string_length(key);
    const wchar_t* c = il2cpp::string_chars(key);
    if (n <= plen || wmemcmp(c, kGenreLocPrefix, plen) != 0) return false;
    std::lock_guard<std::mutex> lk(g_loc_mu);
    auto it = g_genre_names.find(std::wstring(c + plen, n - plen));
    if (it == g_genre_names.end()) return false;
    il2cpp::gc_wbarrier_set_field(nullptr, (void**)value, il2cpp::gchandle_get_target(it->second));
    return true;
}

// Campaign: custom songs never enter a tour.
using AddRandomUnrated_t = void (*)(void*, void*, void*, int32_t, MI);
AddRandomUnrated_t o_AddRandomUnrated;
void hk_AddRandomUnrated(void* tour, void* candidates, void* songs, int32_t max_songs, MI mi) {
    o_AddRandomUnrated(tour, candidates, songs, max_songs, mi);
    game::remove_custom_entries(candidates);
    game::remove_custom_entries(songs);
}

// SongContainer.get_RandomSong: the fallback for a campaign save naming a missing song.
using RandomSong_t = void* (*)(void*, MI);
RandomSong_t o_RandomSong;
void* hk_RandomSong(void* container, MI mi) {
    void* e = o_RandomSong(container, mi);
    if (!game::is_custom_entry(e) || g_song_list_off < 0) return e;
    Il2CppArray* list = il2cpp::at<Il2CppArray*>(container, g_song_list_off);
    std::vector<void*> official;
    for (uintptr_t i = 0, n = il2cpp::array_length(list); i < n; i++) {
        void* s = il2cpp::array_data<void*>(list)[i];
        if (s && !game::is_custom_entry(s)) official.push_back(s);
    }
    if (official.empty()) return e;
    static std::mt19937 rng{std::random_device{}()};
    return official[std::uniform_int_distribution<size_t>(0, official.size() - 1)(rng)];
}

}  // namespace

bool install() {
    g_load_manifest_mi = game::resolve(kLoadManifest);
    g_sort_entries = (SortEntries_t)game::resolve_ptr(kSortEntries);
    g_to_search = (ToSearchString_t)game::resolve_ptr(kToSearchString);
    g_satisfies_filters = (SatisfiesFilters_t)game::resolve_ptr(kSatisfiesFilters);
    g_song_list_off = game::field(game::find_class("RebirthCommon.Song", "SongContainer"), "_songList");
    // The JsonNode type LoadManifest takes (the game ships two System.Text.Json builds).
    Il2CppClass* json_node = g_load_manifest_mi ? il2cpp::class_from_type(il2cpp::method_get_param(g_load_manifest_mi, 0)) : nullptr;
    const MethodInfo* parse = json_node ? il2cpp::find_method(json_node, "Parse", 3, "System.String") : nullptr;
    g_parse = parse ? (Parse_t)il2cpp::method_pointer(parse) : nullptr;
    if (!g_load_manifest_mi || !g_sort_entries || !g_to_search || !g_satisfies_filters || g_song_list_off < 0 || !g_parse) {
        LOG("song library hooks: game types not found");
        return false;
    }
    bool ok = game::hook(kLoadSongs, &hk_LoadSongs, &o_LoadSongs) && game::hook(kLoadManifest, &hk_LoadManifest, &o_LoadManifest) &&
              game::hook(kTryGetLocalizedKey, &hk_TryGetLocalizedKey, &o_TryGetLocalizedKey) &&
              game::hook(kAddRandomUnrated, &hk_AddRandomUnrated, &o_AddRandomUnrated) &&
              game::hook(kRandomSong, &hk_RandomSong, &o_RandomSong);
    LOG(ok ? "song library hooks installed" : "song library hooks FAILED");
    return ok;
}

void start_scan(const std::vector<std::wstring>& extra_folders) {
    {
        std::lock_guard<std::mutex> lk(g_scan_mu);
        if (g_scan_started) return;
        g_scan_started = true;
    }
    std::thread(scan, extra_folders).detach();
}

// ---------------------------------------------------------------------------------------------
// Offline test (modhost): the LoadSongs pipeline with a stand-in official manifest
// ---------------------------------------------------------------------------------------------

namespace {
Il2CppObject* new_object(const Il2CppType* t) {
    Il2CppClass* k = il2cpp::class_from_type(t);
    Il2CppObject* o = k ? il2cpp::object_new(k) : nullptr;
    const MethodInfo* ctor = o ? il2cpp::class_get_method_from_name(k, ".ctor", 0) : nullptr;
    if (!ctor) return nullptr;
    Il2CppObject* exc = nullptr;
    il2cpp::runtime_invoke(ctor, o, nullptr, &exc);
    return exc ? nullptr : o;
}

Il2CppObject* call0(Il2CppObject* obj, const char* name) {
    const MethodInfo* m = il2cpp::class_get_method_from_name(il2cpp::object_get_class(obj), name, 0);
    Il2CppObject* exc = nullptr;
    Il2CppObject* r = m ? il2cpp::runtime_invoke(m, obj, nullptr, &exc) : nullptr;
    if (exc) LOG("%s threw: %s", name, il2cpp::exception_text(exc).c_str());
    return exc ? nullptr : r;
}
}  // namespace

bool test_library(const std::vector<std::string>& official_genres) {
    if (!wait_for_scan(120)) return false;
    Il2CppObject* objs[4];
    uintptr_t handles[4];
    for (int i = 0; i < 4; i++) {
        objs[i] = new_object(il2cpp::method_get_param(g_load_manifest_mi, (uint32_t)i + 1));
        if (!objs[i]) {
            LOG("test: cannot create LoadManifest argument %d", i + 1);
            return false;
        }
        handles[i] = il2cpp::gchandle_new(objs[i], false);
    }
    void *songs = objs[0], *hidden = objs[1], *genres = objs[2], *sources = objs[3];

    // A stand-in for the official manifest: no songs, just genres (Source 0 = Base).
    std::string official = "{\"Source\":0,\"Genres\":{";
    for (size_t i = 0; i < official_genres.size(); i++) {
        if (i) official += ',';
        json_str(official, official_genres[i]);
        official += ":[]";
    }
    official += "},\"Songs\":{}}";
    g_manifests_expected = 1;
    g_manifests_seen = 0;
    try {
        void* node = g_parse(il2cpp::make_string(official), 0, 0, nullptr);
        hk_LoadManifest(node, songs, hidden, genres, sources, g_load_manifest_mi);
    } catch (const Il2CppExceptionWrapper& e) {
        LOG("test: LoadManifest threw: %s", il2cpp::exception_text(e.ex).c_str());
        return false;
    }

    Il2CppArray* arr = (Il2CppArray*)call0((Il2CppObject*)songs, "ToArray");
    if (!arr) return false;
    void* container = nullptr;
    try {
        container = g_sort_entries(arr, hidden, genres, nullptr);
    } catch (const Il2CppExceptionWrapper& e) {
        LOG("test: SortEntries threw (this would have emptied the library): %s", il2cpp::exception_text(e.ex).c_str());
        return false;
    }
    std::vector<std::string> keys;
    sorted_dictionary_keys(genres, keys);
    std::string all_keys;
    for (auto& k : keys) all_keys += (all_keys.empty() ? "" : ", ") + k;
    LOG("test: genre map now: %s", all_keys.c_str());

    Il2CppArray* list = il2cpp::at<Il2CppArray*>(container, g_song_list_off);
    int visible = 0, custom = 0;
    for (uintptr_t i = 0, n = il2cpp::array_length(list); i < n; i++) {
        void* e = il2cpp::array_data<void*>(list)[i];
        if (!game::is_custom_entry(e)) continue;
        custom++;
        bool shown = false;
        try {
            shown = g_satisfies_filters(e, nullptr);
        } catch (const Il2CppExceptionWrapper& ex) {
            LOG("test: SatisfiesFilters threw: %s", il2cpp::exception_text(ex.ex).c_str());
        }
        visible += shown;
        registry::Song* s = registry::find(game::entry_id(e));
        LOG("test: %s | %s - %s | listed: %s", il2cpp::to_utf8(game::entry_id(e)).c_str(), s ? s->meta.artist.c_str() : "?",
            s ? s->meta.name.c_str() : "?", shown ? "yes" : "NO");
        if (s) {
            void* chart = nodes::chart_for_test(*s);
            LOG("test:   chart through the hooked SongNode.LoadChart: %s", chart ? "loaded" : "FAILED");
            if (!chart) visible = -1000;
        }
    }
    for (auto h : handles) il2cpp::gchandle_free(h);
    LOG("test: %d custom songs in the container, %d listed", custom, visible < 0 ? 0 : visible);
    return custom == (int)registry::all().size() && visible == custom;
}

}  // namespace songlib
