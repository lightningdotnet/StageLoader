#include "registry.h"

#include <atomic>
#include <chrono>
#include <exception>
#include <unordered_map>

#include "../core/song.h"
#include "../core/source.h"
#include "game.h"
#include "il2cpp.h"
#include "log.h"

namespace registry {
namespace {
std::vector<std::unique_ptr<Song>> g_songs;
std::unordered_map<std::string, Song*> g_by_id;
std::atomic<bool> g_ready{false};
}  // namespace

void add(std::unique_ptr<Song> song) {
    g_by_id[song->meta.id] = song.get();
    g_songs.push_back(std::move(song));
}

void set_ready() { g_ready.store(true, std::memory_order_release); }
bool ready() { return g_ready.load(std::memory_order_acquire); }

Song* find(const std::string& id) {
    if (!ready()) return nullptr;
    auto it = g_by_id.find(id);
    return it == g_by_id.end() ? nullptr : it->second;
}

Song* find(Il2CppString* id) {
    if (!game::is_custom_id(id)) return nullptr;  // cheap reject for official songs
    int n = il2cpp::string_length(id);
    const wchar_t* c = il2cpp::string_chars(id);
    std::string key(n, '\0');
    for (int i = 0; i < n; i++) key[i] = c[i] < 0x80 ? (char)c[i] : '?';
    return find(key);
}

const std::vector<std::unique_ptr<Song>>& all() { return g_songs; }

const std::vector<uint8_t>* chart_dat(Song& s) {
    std::lock_guard<std::mutex> lk(s.mu);
    if (!s.chart_dat.empty()) return &s.chart_dat;
    if (!s.chart_error.empty()) return nullptr;
    auto t0 = std::chrono::steady_clock::now();
    try {
        std::string err;
        auto src = st::open_song_source(s.meta.path, &err);
        st::Song song;
        if (!src || !st::load_song_chart(*src, song, &err)) {
            s.chart_error = err.empty() ? "unreadable chart" : err;
        } else {
            int64_t end_us = song.end_tick >= 0 ? song.tempo.to_us(song.end_tick) : 0;
            std::vector<uint8_t> stct = st::compile_stct(song, end_us);
            s.chart_dat = st::build_song_dat({}, stct, {});
            for (auto& w : song.warnings) LOG("  chart warning (%s): %s", s.meta.id.c_str(), w.c_str());
        }
    } catch (const std::exception& e) {
        s.chart_error = e.what();
    }
    if (!s.chart_error.empty()) {
        LOG("chart compile failed for %s (%ls): %s", s.meta.id.c_str(), s.meta.path.c_str(), s.chart_error.c_str());
        return nullptr;
    }
    LOG("compiled chart for %s in %.1f ms (%zu bytes)", s.meta.id.c_str(),
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count(), s.chart_dat.size());
    return &s.chart_dat;
}

}  // namespace registry
