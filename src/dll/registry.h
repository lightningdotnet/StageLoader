// The custom songs known to this session, keyed by their "custom_..." ID. Filled once at startup,
// read from any thread afterwards.
#pragma once
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "../core/library.h"

struct Il2CppString;

namespace registry {

struct Song {
    st::SongMeta meta;
    uintptr_t node = 0;   // GC handle: the SongNode the game gets for this ID
    uintptr_t entry = 0;  // GC handle: the SongEntry in the library

    // Compiled chart, wrapped in an STSG container (built on first use, kept for the session).
    std::mutex mu;
    std::vector<uint8_t> chart_dat;
    std::string chart_error;  // non-empty if compiling failed
};

void add(std::unique_ptr<Song> song);  // scan thread only, before set_ready()
void set_ready();                       // the scan is complete; lookups are enabled from here on
bool ready();
Song* find(const std::string& id);
Song* find(Il2CppString* id);
const std::vector<std::unique_ptr<Song>>& all();

// Builds (once) and returns the STSG with the compiled chart; null on failure (logged).
const std::vector<uint8_t>* chart_dat(Song& s);

}  // namespace registry
