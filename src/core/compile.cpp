// Song → Stage Tour compiled chart ("STct").
#include <algorithm>

#include "song.h"
#include "util.h"

namespace st {
namespace {

constexpr int32_t kChartMagic = 0x74635453;  // "STct"
constexpr int32_t kChartVersion = 26110701;
constexpr int32_t kTrackMagic = 0x6B745453;  // "STtk"

int32_t clamp_delta(int64_t d) {
    if (d < 0) return 0;
    if (d > 0x7FFFFFFF) return 0x7FFFFFFF;
    return (int32_t)d;
}

// Delta-encodes absolute µs times in order.
class DeltaClock {
public:
    int32_t next(int64_t t) {
        int32_t d = clamp_delta(t - last_);
        last_ += d;
        return d;
    }
private:
    int64_t last_ = 0;
};

void write_pairs(ByteWriter& w, const TempoMap& tm, const std::vector<TickSpan>& spans) {
    std::vector<std::pair<int64_t, int64_t>> us;
    for (auto& s : spans) {
        int64_t a = tm.to_us(s.tick), b = tm.to_us(s.tick + std::max<int64_t>(s.length, 0));
        us.push_back({a, std::max(a, b)});
    }
    std::sort(us.begin(), us.end());
    w.i32((int32_t)us.size());
    int64_t prev_end = 0;
    for (auto& [a, b] : us) {
        int32_t d1 = clamp_delta(a - prev_end);
        int64_t start = prev_end + d1;
        int32_t d2 = clamp_delta(b - start);
        w.leb(d1);
        w.leb(d2);
        prev_end = start + d2;
    }
}

void write_singles(ByteWriter& w, const TempoMap& tm, std::vector<int64_t> ticks) {
    std::sort(ticks.begin(), ticks.end());
    w.i32((int32_t)ticks.size());
    DeltaClock clk;
    for (auto t : ticks) w.leb(clk.next(tm.to_us(t)));
}

void write_empty_pairs(ByteWriter& w) { w.i32(0); }

void block(ByteWriter& out, const ByteWriter* payload) {
    out.i32(kTrackMagic);
    if (!payload) {
        out.i32(0);
        return;
    }
    out.i32((int32_t)payload->size());
    out.bytes(payload->buf.data(), payload->size());
}

ByteWriter sync_track(const TempoMap& tm) {
    ByteWriter w;
    w.i32((int32_t)tm.tempos.size());
    int64_t prev = 0;
    for (auto& t : tm.tempos) {
        w.leb(clamp_delta(t.tick - prev));
        prev = t.tick;
        w.i32((int32_t)t.us_per_quarter);
    }
    w.i32((int32_t)tm.timesigs.size());
    prev = 0;
    for (auto& s : tm.timesigs) {
        w.leb(clamp_delta(s.tick - prev));
        prev = s.tick;
        w.u8(s.num);
        w.u8(s.den_exp);
    }
    return w;
}

ByteWriter beat_track(const Song& song) {
    ByteWriter w;
    std::vector<Beat> beats = song.beats;
    std::stable_sort(beats.begin(), beats.end(), [](auto& a, auto& b) { return a.tick < b.tick; });
    w.i32((int32_t)beats.size());
    DeltaClock clk;
    for (auto& b : beats) {
        w.leb(clk.next(song.tempo.to_us(b.tick)));
        w.u8((uint8_t)b.type);
    }
    return w;
}

ByteWriter sections_track(const Song& song) {
    ByteWriter w;
    std::vector<Section> s = song.sections;
    std::stable_sort(s.begin(), s.end(), [](auto& a, auto& b) { return a.tick < b.tick; });
    w.i32((int32_t)s.size());
    DeltaClock clk;
    for (auto& x : s) {
        w.leb(clk.next(song.tempo.to_us(x.tick)));
        w.str(x.name);
    }
    return w;
}

ByteWriter five_fret_track(const FiveFretPart& p, const TempoMap& tm) {
    ByteWriter w;
    write_pairs(w, tm, p.star_power);
    write_pairs(w, tm, p.solos);
    write_pairs(w, tm, p.face_off1);
    write_pairs(w, tm, p.face_off2);
    w.i32(0);  // FretPositions
    w.i32(1);  // ActiveInstrumentEvents: this part drives its stem from the start
    w.leb(0);
    w.u8(p.stem);
    for (int d = 0; d < 4; d++) {
        // Entries at the same time merge into one chord in the game; each entry carries its own
        // sustain, so emit plain lanes (sustain 0) and one entry per distinct sustain length.
        auto plain_lanes = [](const FiveFretChord& c) {
            uint8_t m = c.mask;
            for (auto& s : c.sustains) m &= uint8_t(~s.first);
            return m;
        };
        int32_t entries = 0;
        for (auto& c : p.diffs[d]) entries += (plain_lanes(c) ? 1 : 0) + (int32_t)c.sustains.size();
        w.i32(entries);
        DeltaClock clk;
        for (auto& c : p.diffs[d]) {
            int64_t t = tm.to_us(c.tick);
            uint8_t style = uint8_t((uint8_t)c.style << 6);
            uint8_t unsustained = plain_lanes(c);
            bool first = true;
            auto emit = [&](uint8_t lanes, int64_t len_ticks) {
                w.leb(first ? clk.next(t) : 0);
                first = false;
                w.u8(uint8_t((lanes & 0x3F) | style));
                int64_t len_us = len_ticks > 0 ? tm.to_us(c.tick + len_ticks) - t : 0;
                w.leb(clamp_delta(len_us));
            };
            if (unsustained) emit(unsustained, 0);
            for (auto& s : c.sustains) emit(s.first, s.second);
        }
    }
    return w;
}

ByteWriter drum_track(const DrumPart& p, const TempoMap& tm) {
    ByteWriter w;
    write_pairs(w, tm, p.star_power);
    write_pairs(w, tm, p.solos);
    write_pairs(w, tm, p.single_rolls);
    write_pairs(w, tm, p.double_rolls);
    write_pairs(w, tm, p.fills);
    write_pairs(w, tm, p.disco_flips);
    write_pairs(w, tm, p.face_off1);
    write_pairs(w, tm, p.face_off2);
    w.i32(0);  // BodyAnimations
    w.i32(0);  // LegAnimations
    w.i32(0);  // HihatAnimations
    for (int d = 0; d < 4; d++) {
        w.i32((int32_t)p.diffs[d].size());
        DeltaClock clk;
        for (auto& c : p.diffs[d]) {
            w.leb(clk.next(tm.to_us(c.tick)));
            w.u8(c.lanes);
            w.u8(c.dynamics);
        }
    }
    std::vector<const DrumChord*> flagged;
    for (auto& c : p.diffs[3])
        if (c.flags) flagged.push_back(&c);
    w.i32((int32_t)flagged.size());
    DeltaClock clk;
    for (auto* c : flagged) {
        w.leb(clk.next(tm.to_us(c->tick)));
        w.u8(c->flags);
    }
    return w;
}

ByteWriter vocal_track(const VocalPart& v, const TempoMap& tm) {
    ByteWriter w;
    // Vocal phrase lists: start delta from previous end, duration, type.
    auto phrase_list = [&](const std::vector<TickSpan>& phrases) {
        w.i32((int32_t)phrases.size());
        int64_t prev_end = 0;
        for (auto& ph : phrases) {
            int64_t a = tm.to_us(ph.tick), b = tm.to_us(ph.tick + ph.length);
            bool powered = false;
            for (auto& sp : v.star_power)
                if (sp.tick < ph.tick + ph.length && ph.tick < sp.tick + sp.length) powered = true;
            int32_t d1 = clamp_delta(a - prev_end);
            int64_t start = prev_end + d1;
            int32_t d2 = clamp_delta(b - start);
            w.leb(d1);
            w.leb(d2);
            w.u8(powered ? 1 : 0);
            prev_end = start + d2;
        }
    };
    phrase_list(v.phrases);              // VocalPhrases_1
    phrase_list(v.phrases);              // VocalPhrases_2 (single part)
    write_pairs(w, tm, v.range_shifts);  // RangeShifts
    write_singles(w, tm, v.lyric_shifts);
    write_empty_pairs(w);                // PowerWindows
    write_pairs(w, tm, v.star_power);    // PowerPhrases
    w.i32(0);                            // TuningInMidiCents

    // Lyrics (time, text) and the note spline (On at note start, Off at note end unless the next note slides).
    std::vector<std::pair<int64_t, std::string>> lyrics;
    std::vector<std::pair<int64_t, uint8_t>> spline;
    for (size_t i = 0; i < v.notes.size(); i++) {
        const auto& n = v.notes[i];
        int64_t a = tm.to_us(n.tick), b = tm.to_us(n.tick + n.length);
        if (!n.slide && !n.lyric.empty()) lyrics.push_back({a, n.lyric});
        spline.push_back({a, uint8_t(0x80 | (n.pitch & 0x7F))});
        bool next_slides = i + 1 < v.notes.size() && v.notes[i + 1].slide;
        if (!next_slides) spline.push_back({b, uint8_t(n.pitch & 0x7F)});
    }
    w.i32((int32_t)lyrics.size());
    DeltaClock lc;
    for (auto& [t, s] : lyrics) {
        w.leb(lc.next(t));
        w.str(s);
    }
    std::stable_sort(spline.begin(), spline.end(), [](auto& a, auto& b) { return a.first < b.first; });
    w.i32((int32_t)spline.size());
    DeltaClock sc;
    for (auto& [t, raw] : spline) {
        w.leb(sc.next(t));
        w.u8(raw);
    }
    write_singles(w, tm, v.percussion);
    write_singles(w, tm, v.percussion_sound_only);
    w.i32(0);  // KeySignatureChanges
    return w;
}

}  // namespace

std::vector<uint8_t> build_song_dat(const std::vector<uint8_t>& album_art, const std::vector<uint8_t>& chart,
                                    const std::vector<uint8_t>& lipsync) {
    // SongFile.ReadHeader: magic, version, then (position, length) for AlbumArt, ChartData, LipSync.
    // Positions are absolute offsets into the file.
    ByteWriter w;
    w.i32(0x47535453);  // "STSG"
    w.i32(26071401);
    int64_t pos = 8 + 3 * 16;
    const std::vector<uint8_t>* sections[3] = {&album_art, &chart, &lipsync};
    for (auto* s : sections) {
        w.i64(s->empty() ? 0 : pos);
        w.i64((int64_t)s->size());
        pos += (int64_t)s->size();
    }
    for (auto* s : sections) w.bytes(s->data(), s->size());
    return std::move(w.buf);
}

std::vector<uint8_t> compile_stct(const Song& song, int64_t end_us) {
    ByteWriter out;
    out.i32(kChartMagic);
    out.i32(kChartVersion);
    out.i32((int32_t)song.tempo.resolution);
    out.i64(end_us);

    ByteWriter sync = sync_track(song.tempo);
    ByteWriter beats = beat_track(song);
    ByteWriter sections = sections_track(song);
    block(out, &sync);
    block(out, song.beats.empty() ? nullptr : &beats);
    block(out, song.sections.empty() ? nullptr : &sections);
    block(out, nullptr);  // Venue

    ByteWriter gtr, rhy, drm, voc;
    if (song.guitar.present) gtr = five_fret_track(song.guitar, song.tempo);
    if (song.rhythm.present) rhy = five_fret_track(song.rhythm, song.tempo);
    if (song.drums.present) drm = drum_track(song.drums, song.tempo);
    if (song.vocals.present) voc = vocal_track(song.vocals, song.tempo);
    block(out, song.guitar.present ? &gtr : nullptr);
    block(out, song.rhythm.present ? &rhy : nullptr);
    block(out, song.drums.present ? &drm : nullptr);
    block(out, song.vocals.present ? &voc : nullptr);
    block(out, nullptr);  // FourLanePad
    block(out, nullptr);  // FiveLanePad
    return std::move(out.buf);
}

}  // namespace st
