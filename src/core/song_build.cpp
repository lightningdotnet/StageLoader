#include <algorithm>
#include <cmath>
#include <map>

#include "song.h"
#include "util.h"

namespace st {

// ---------------------------------------------------------------- TempoMap

void TempoMap::finalize() {
    if (resolution <= 0) resolution = 480;
    auto by_tick = [](auto& a, auto& b) { return a.tick < b.tick; };
    std::stable_sort(tempos.begin(), tempos.end(), by_tick);
    std::stable_sort(timesigs.begin(), timesigs.end(), by_tick);

    // Keep the last event at a given tick; drop invalid ones.
    std::vector<TempoChange> t;
    for (auto& e : tempos) {
        if (e.us_per_quarter == 0 || e.tick < 0) continue;
        if (!t.empty() && t.back().tick == e.tick) t.back() = e;
        else if (t.empty() || t.back().us_per_quarter != e.us_per_quarter) t.push_back(e);
    }
    if (t.empty() || t.front().tick > 0) t.insert(t.begin(), TempoChange{0, 500000});
    tempos.swap(t);

    std::vector<TimeSigChange> s;
    for (auto& e : timesigs) {
        if (e.num == 0 || e.den_exp > 6 || e.tick < 0) continue;
        if (!s.empty() && s.back().tick == e.tick) s.back() = e;
        else if (s.empty() || s.back().num != e.num || s.back().den_exp != e.den_exp) s.push_back(e);
    }
    if (s.empty() || s.front().tick > 0) s.insert(s.begin(), TimeSigChange{0, 4, 2});
    timesigs.swap(s);

    tempo_us_.assign(tempos.size(), 0.0);
    for (size_t i = 1; i < tempos.size(); i++)
        tempo_us_[i] = tempo_us_[i - 1] +
                       double(tempos[i - 1].us_per_quarter) * double(tempos[i].tick - tempos[i - 1].tick) / double(resolution);
}

int64_t TempoMap::to_us(int64_t tick) const {
    size_t i = 0;
    // Binary search for the last tempo at or before tick.
    size_t lo = 0, hi = tempos.size();
    while (lo + 1 < hi) {
        size_t mid = (lo + hi) / 2;
        if (tempos[mid].tick <= tick) lo = mid; else hi = mid;
    }
    i = lo;
    double us = tempo_us_[i] + double(tempos[i].us_per_quarter) * double(tick - tempos[i].tick) / double(resolution);
    return (int64_t)llround(us);
}

int64_t TempoMap::to_tick(int64_t us) const {
    size_t lo = 0, hi = tempos.size();
    while (lo + 1 < hi) {
        size_t mid = (lo + hi) / 2;
        if (tempo_us_[mid] <= double(us)) lo = mid; else hi = mid;
    }
    double t = double(tempos[lo].tick) + (double(us) - tempo_us_[lo]) * double(resolution) / double(tempos[lo].us_per_quarter);
    return (int64_t)llround(t);
}

// ---------------------------------------------------------------- counts

int FiveFretPart::note_count() const {
    int n = 0;
    for (auto& d : diffs) n += (int)d.size();
    return n;
}

int DrumPart::note_count() const {
    int n = 0;
    for (auto& d : diffs) n += (int)d.size();
    return n;
}

// ---------------------------------------------------------------- five-fret

static bool in_spans(const std::vector<TickSpan>& spans, int64_t tick) {
    for (auto& s : spans)
        if (tick >= s.tick && tick < s.tick + std::max<int64_t>(s.length, 1)) return true;
    return false;
}

static int popcount8(uint8_t v) {
    int n = 0;
    for (; v; v &= v - 1) n++;
    return n;
}

std::vector<FiveFretChord> build_five_fret(std::vector<FretNote> notes, const FretMarkers& markers,
                                           int64_t hopo_threshold, int64_t sustain_cutoff) {
    std::stable_sort(notes.begin(), notes.end(), [](const FretNote& a, const FretNote& b) {
        return a.tick != b.tick ? a.tick < b.tick : a.lane < b.lane;
    });
    std::vector<FiveFretChord> chords;
    size_t i = 0;
    while (i < notes.size()) {
        int64_t tick = notes[i].tick;
        int64_t len[6] = {-1, -1, -1, -1, -1, -1};
        for (; i < notes.size() && notes[i].tick == tick; i++) {
            uint8_t lane = notes[i].lane;
            if (lane > kOrange) continue;
            int64_t l = notes[i].length > sustain_cutoff ? notes[i].length : 0;
            len[lane] = std::max(len[lane], l);
        }
        uint8_t mask = 0;
        for (int l = 0; l < 6; l++)
            if (len[l] >= 0) mask |= uint8_t(1u << l);
        if (mask == 0) continue;
        if ((mask & 1) && mask != 1) {  // open + frets is not a valid chord: drop the open
            mask &= uint8_t(~1u);
            len[0] = -1;
        }
        FiveFretChord c{tick, mask, NoteStyle::Strum, {}};
        // Group lanes by sustain length (disjoint chords keep separate lengths).
        std::map<int64_t, uint8_t> by_len;
        for (int l = 0; l < 6; l++)
            if (len[l] > 0) by_len[len[l]] |= uint8_t(1u << l);
        for (auto& [l, m] : by_len) c.sustains.push_back({m, l});
        chords.push_back(std::move(c));
    }

    auto has_tick = [](const std::vector<int64_t>& v, int64_t t) { return std::binary_search(v.begin(), v.end(), t); };
    std::vector<int64_t> forced = markers.chart_forced, tapped = markers.chart_tap;
    std::sort(forced.begin(), forced.end());
    std::sort(tapped.begin(), tapped.end());

    for (size_t k = 0; k < chords.size(); k++) {
        auto& c = chords[k];
        bool hopo = false;
        if (k > 0) {
            auto& p = chords[k - 1];
            bool single = popcount8(c.mask) == 1;
            hopo = single && (c.tick - p.tick) <= hopo_threshold && (c.mask & p.mask) == 0;
        }
        if (has_tick(forced, c.tick)) hopo = !hopo;
        if (in_spans(markers.force_hopo, c.tick)) hopo = true;
        if (in_spans(markers.force_strum, c.tick)) hopo = false;
        if (k == 0) hopo = false;  // the game rejects a HOPO on the first note
        c.style = hopo ? NoteStyle::Hopo : NoteStyle::Strum;
        if (has_tick(tapped, c.tick) || in_spans(markers.tap, c.tick)) c.style = NoteStyle::Tap;
    }
    return chords;
}

// ---------------------------------------------------------------- beats

void generate_beats(Song& song, int64_t last_tick) {
    if (!song.beats.empty()) return;
    const auto& ts = song.tempo.timesigs;
    const int64_t res = song.tempo.resolution;
    for (size_t i = 0; i < ts.size(); i++) {
        int64_t start = ts[i].tick;
        int64_t step = res * 4 / (int64_t(1) << ts[i].den_exp);
        if (step <= 0) step = 1;
        int64_t num = ts[i].num;
        int64_t end = i + 1 < ts.size() ? ts[i + 1].tick : last_tick + step * num * 2;
        bool compound = ts[i].den_exp >= 3 && num > 3 && num % 3 == 0;
        int64_t idx = 0;
        for (int64_t t = start; t < end; t += step, idx++) {
            BeatType type;
            if (idx % num == 0) type = BeatType::Measure;
            else if (compound) type = (idx % num) % 3 == 0 ? BeatType::Strong : BeatType::Weak;
            else type = BeatType::Strong;
            song.beats.push_back({t, type});
        }
    }
}

std::string pretty_section_name(const std::string& raw) {
    std::string s(trim(raw));
    if (istarts_with(s, "section ")) s = s.substr(8);
    if (istarts_with(s, "prc_")) s = s.substr(4);
    std::string out;
    bool cap = true;
    for (char ch : s) {
        if (ch == '_' || ch == ' ') {
            if (!out.empty() && out.back() != ' ') out.push_back(' ');
            cap = true;
            continue;
        }
        if (cap && ch >= 'a' && ch <= 'z') ch = char(ch - 'a' + 'A');
        cap = false;
        out.push_back(ch);
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out.empty() ? raw : out;
}

// ---------------------------------------------------------------- settings / loading

ImportSettings ImportSettings::from_metadata(const Metadata& md) {
    ImportSettings s;
    int64_t hf = md.get_int("hopo_frequency", -1);
    if (hf > 0) s.hopo_threshold = hf;
    s.eighth_note_hopo = md.get_bool("eighthnote_hopo", false);
    int64_t sc = md.get_int("sustain_cutoff_threshold", -1);
    if (sc >= 0) s.sustain_cutoff = sc;
    s.pro_drums = md.get_bool("pro_drums", false);
    s.five_lane_drums = md.get_bool("five_lane_drums", false);
    return s;
}

namespace {
// Charts often only have Expert (or skip a level). The game lets players pick any difficulty, so an
// empty one would be unplayable: fill it from the nearest charted difficulty, preferring harder ones.
template <class T>
int fill_diffs(std::vector<T> (&diffs)[4]) {
    int filled = 0;
    for (int d = 0; d < 4; d++) {
        if (!diffs[d].empty()) continue;
        for (int dist = 1; dist < 4; dist++) {
            int src = d + dist < 4 && !diffs[d + dist].empty() ? d + dist : d - dist >= 0 && !diffs[d - dist].empty() ? d - dist : -1;
            if (src < 0) continue;
            diffs[d] = diffs[src];
            filled |= 1 << d;
            break;
        }
    }
    return filled;
}

void note_filled(Song& song, const char* part, int filled) {
    static const char* names[4] = {"Easy", "Medium", "Hard", "Expert"};
    std::string w;
    for (int d = 0; d < 4; d++)
        if (filled & (1 << d)) w += std::string(w.empty() ? "" : ", ") + names[d];
    if (!w.empty()) song.warnings.push_back(std::string(part) + ": no notes on " + w + "; copied from the nearest charted difficulty");
}
}  // namespace

void fill_missing_difficulties(Song& song) {
    note_filled(song, "guitar", fill_diffs(song.guitar.diffs));
    note_filled(song, "bass/rhythm", fill_diffs(song.rhythm.diffs));
    note_filled(song, "drums", fill_diffs(song.drums.diffs));
}

bool load_song_chart(const SongSource& src, Song& song, std::string* err) {
    ImportSettings cfg = ImportSettings::from_metadata(src.metadata());
    std::vector<uint8_t> data;
    bool ok = false, found = false;
    if (src.read("notes.mid", data)) {
        found = true, ok = import_midi(data, cfg, song, err);
    } else if (src.read("notes.chart", data)) {
        found = true, ok = import_chart(data, cfg, song, err);
    } else {
        for (auto& f : src.files()) {  // any other .mid / .chart
            std::string l = to_lower(f);
            if (l.size() > 4 && l.compare(l.size() - 4, 4, ".mid") == 0 && src.read(f, data)) {
                found = true, ok = import_midi(data, cfg, song, err);
                break;
            }
            if (l.size() > 6 && l.compare(l.size() - 6, 6, ".chart") == 0 && src.read(f, data)) {
                found = true, ok = import_chart(data, cfg, song, err);
                break;
            }
        }
    }
    if (!found && err) *err = "no notes.mid or notes.chart";
    if (ok) fill_missing_difficulties(song);
    return ok;
}

}  // namespace st
