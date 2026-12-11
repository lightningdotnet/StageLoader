// Format-neutral song model (tick based) built from .mid or .chart, compiled to Stage Tour's STct.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "source.h"

namespace st {

struct TempoChange { int64_t tick; uint32_t us_per_quarter; };
struct TimeSigChange { int64_t tick; uint8_t num; uint8_t den_exp; };

class TempoMap {
public:
    int64_t resolution = 480;
    std::vector<TempoChange> tempos;      // sorted; first at tick 0 after finalize()
    std::vector<TimeSigChange> timesigs;  // sorted; first at tick 0 after finalize()

    void finalize();  // dedupe, insert defaults at tick 0, precompute µs positions
    int64_t to_us(int64_t tick) const;
    int64_t to_tick(int64_t us) const;

private:
    std::vector<double> tempo_us_;  // µs position of each tempo change
};

struct TickSpan { int64_t tick; int64_t length; };

enum class BeatType : uint8_t { Measure = 0, Strong = 1, Weak = 2 };
struct Beat { int64_t tick; BeatType type; };

// Lane indices used while importing five-fret parts.
enum FretLane : uint8_t { kOpen = 0, kGreen, kRed, kYellow, kBlue, kOrange };

struct FretNote { int64_t tick; int64_t length; uint8_t lane; };

enum class NoteStyle : uint8_t { Strum = 0, Hopo = 1, Tap = 2 };

struct FiveFretChord {
    int64_t tick;
    uint8_t mask;  // bit (lane) per FretLane
    NoteStyle style;
    std::vector<std::pair<uint8_t, int64_t>> sustains;  // (lane mask, length ticks) grouped by length
};

struct FiveFretPart {
    bool present = false;
    uint8_t stem = 1;  // RebirthCommon.Info.SongStem
    std::vector<FiveFretChord> diffs[4];  // Easy, Medium, Hard, Expert
    std::vector<TickSpan> star_power, solos, face_off1, face_off2;
    int note_count() const;
};

// Bits match RebirthCommon.Parsing.Drums.DrumLaneMask / DrumDynamicsMask / DrumFlags.
enum : uint8_t {
    kDrumKick = 0x01, kDrumSnare = 0x02, kDrumYellowPad = 0x04, kDrumBluePad = 0x08, kDrumGreenPad = 0x10,
    kDrumYellowCym = 0x20, kDrumBlueCym = 0x40, kDrumGreenCym = 0x80,
};
enum : uint8_t { kDrumFlagPlusKick = 0x01, kDrumFlagNonPlusKick = 0x02, kDrumFlagFlam = 0x04 };

struct DrumChord {
    int64_t tick;
    uint8_t lanes;
    uint8_t dynamics;
    uint8_t flags;  // only honoured on Expert
};

struct DrumPart {
    bool present = false;
    std::vector<DrumChord> diffs[4];
    std::vector<TickSpan> star_power, solos, single_rolls, double_rolls, fills, disco_flips, face_off1, face_off2;
    int note_count() const;
};

struct VocalNote {
    int64_t tick;
    int64_t length;
    uint8_t pitch;  // MIDI note; 0 = talkie (unpitched)
    std::string lyric;  // cleaned display text
    bool slide;         // '+' continuation of the previous syllable
};

struct VocalPart {
    bool present = false;
    std::vector<VocalNote> notes;
    std::vector<TickSpan> phrases, star_power, range_shifts;
    std::vector<int64_t> lyric_shifts, percussion, percussion_sound_only;
};

struct Section { int64_t tick; std::string name; };

struct Song {
    TempoMap tempo;
    std::vector<Section> sections;
    std::vector<Beat> beats;  // from a BEAT track if present; generated otherwise
    int64_t end_tick = -1;    // [end] event, if any
    FiveFretPart guitar;      // Instrument.FiveFretGuitar
    FiveFretPart rhythm;      // Instrument.FiveFretRhythm (bass or rhythm guitar)
    DrumPart drums;           // Instrument.FourLaneDrums
    VocalPart vocals;         // Instrument.Vocals (lead)
    std::vector<std::string> warnings;
};

// Settings derived from song.ini that affect note interpretation.
struct ImportSettings {
    int64_t hopo_threshold = -1;     // ticks; -1 = format default
    bool eighth_note_hopo = false;
    int64_t sustain_cutoff = -1;     // ticks; -1 = format default
    bool pro_drums = false;
    bool five_lane_drums = false;
    static ImportSettings from_metadata(const Metadata& md);
};

bool import_midi(const std::vector<uint8_t>& data, const ImportSettings& cfg, Song& song, std::string* err);
bool import_chart(const std::vector<uint8_t>& data, const ImportSettings& cfg, Song& song, std::string* err);

// Shared post-processing (song_build.cpp).
// Groups raw notes into chords, applies natural/forced HOPO and tap rules.
struct FretMarkers {
    std::vector<TickSpan> force_hopo, force_strum, tap;  // MIDI style explicit markers
    std::vector<int64_t> chart_forced, chart_tap;        // .chart style per-tick flags (N5 toggles, N6 tap)
};
std::vector<FiveFretChord> build_five_fret(std::vector<FretNote> notes, const FretMarkers& markers,
                                           int64_t hopo_threshold, int64_t sustain_cutoff);
void generate_beats(Song& song, int64_t last_tick);
std::string pretty_section_name(const std::string& raw);

// Compiles to the STct byte format.
std::vector<uint8_t> compile_stct(const Song& song, int64_t end_us);

// Convenience: open a source, pick notes.mid / notes.chart, import.
bool load_song_chart(const SongSource& src, Song& song, std::string* err);

// Copies the nearest charted difficulty into empty ones (load_song_chart does this).
void fill_missing_difficulties(Song& song);

// Builds the per-song .dat container ("STSG"): album art image bytes, STct chart, lipsync (may be empty).
std::vector<uint8_t> build_song_dat(const std::vector<uint8_t>& album_art, const std::vector<uint8_t>& chart,
                                    const std::vector<uint8_t>& lipsync);

}  // namespace st
