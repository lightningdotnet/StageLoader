// Minimal Standard MIDI File reader tailored to rhythm-game charts.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace st {

struct MidiNote {
    int64_t tick;
    int64_t length;
    uint8_t key;
    uint8_t velocity;
    uint8_t channel;
};

struct MidiText {
    int64_t tick;
    uint8_t type;  // meta type 0x01..0x0F
    std::string text;  // UTF-8
};

struct MidiSysex {
    int64_t tick;
    std::vector<uint8_t> data;  // payload without the leading F0
};

struct MidiTrack {
    std::string name;
    std::vector<MidiNote> notes;      // sorted by tick, then key
    std::vector<MidiText> texts;      // all text-like meta events except the track name
    std::vector<MidiSysex> sysex;
    int64_t end_tick = 0;
};

struct MidiTempo { int64_t tick; uint32_t us_per_quarter; };
struct MidiTimeSig { int64_t tick; uint8_t num; uint8_t den_exp; };

struct MidiFile {
    int format = 1;
    int resolution = 480;
    std::vector<MidiTrack> tracks;
    std::vector<MidiTempo> tempos;     // from all tracks, sorted
    std::vector<MidiTimeSig> timesigs; // from all tracks, sorted

    const MidiTrack* find(const char* name) const;  // case-insensitive
};

bool parse_midi(const uint8_t* data, size_t size, MidiFile& out, std::string* err);

}  // namespace st
