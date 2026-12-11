// Custom song discovery: finds .sng packages and song folders and reads what the menus need.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "source.h"

namespace st {

// The game's SongStem values.
enum class Stem : uint8_t { Backing = 0, Guitar = 1, Bass = 2, Rhythm = 3, Keys = 4, Drums = 5, Vocals = 6, Crowd = 7 };

struct AudioFile {
    std::string name;  // file name inside the song
    Stem stem;
};

struct SongMeta {
    std::string id;          // "custom_" + 16 hex digits of a hash of the chart file
    std::wstring path;       // .sng file or song folder
    std::string chart_file;  // chart file name inside the song
    std::string name, artist, album, genre, charter, loading_phrase;
    int year = 0;
    int64_t length_ms = 0;          // 0 = unknown
    int64_t preview_start_ms = -1;  // -1 = unknown
    // song.ini difficulty ratings (0-6, -1 = part absent / unknown).
    int diff_guitar = -1, diff_bass = -1, diff_rhythm = -1, diff_keys = -1, diff_drums = -1, diff_vocals = -1, diff_band = -1;
    std::string album_art;  // file name, empty if none
    std::vector<AudioFile> audio;
};

// Reads metadata and file layout; `err` explains a failure.
bool read_song_meta(const SongSource& src, SongMeta& out, std::string* err);

// Recursively lists songs under `root`: every .sng file and every folder holding song.ini and a chart.
std::vector<std::wstring> find_songs(const std::wstring& root);

// Strips Clone Hero rich-text tags such as <color=#FF0000>...</color> from display strings.
std::string strip_tags(const std::string& s);

}  // namespace st
