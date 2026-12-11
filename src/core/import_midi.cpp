// Rock Band / Clone Hero style MIDI → Song.
#include <algorithm>
#include <map>
#include <set>

#include "midi.h"
#include "song.h"
#include "util.h"

namespace st {
namespace {

std::vector<TickSpan> spans_for_key(const MidiTrack& t, uint8_t key) {
    std::vector<TickSpan> r;
    for (auto& n : t.notes)
        if (n.key == key) r.push_back({n.tick, n.length});
    return r;
}

std::vector<TickSpan> merge_spans(std::vector<TickSpan> s) {
    std::sort(s.begin(), s.end(), [](auto& a, auto& b) { return a.tick < b.tick; });
    std::vector<TickSpan> r;
    for (auto& x : s) {
        if (!r.empty() && x.tick <= r.back().tick + r.back().length) {
            int64_t end = std::max(r.back().tick + r.back().length, x.tick + x.length);
            r.back().length = end - r.back().tick;
        } else {
            r.push_back(x);
        }
    }
    return r;
}

bool track_has_text(const MidiTrack& t, const char* needle) {
    for (auto& x : t.texts) {
        std::string s = to_lower(trim(x.text));
        if (s == needle || s == std::string("[") + needle + "]") return true;
    }
    return false;
}

bool in_spans(const std::vector<TickSpan>& spans, int64_t tick) {
    for (auto& s : spans)
        if (tick >= s.tick && tick < s.tick + std::max<int64_t>(s.length, 1)) return true;
    return false;
}

// Phase Shift SysEx: 'P' 'S' 00 00 <diff 0-3 | FF> <type> <on> [F7]. type 1 = open, 4 = tap.
struct PsSpans { std::vector<TickSpan> open[4], tap[4]; };

PsSpans parse_ps_sysex(const MidiTrack& t) {
    PsSpans r;
    std::map<std::pair<int, int>, int64_t> start;  // (diff, type) -> start tick
    for (auto& sx : t.sysex) {
        const auto& d = sx.data;
        if (d.size() < 7 || d[0] != 'P' || d[1] != 'S' || d[2] != 0) continue;
        int diff = d[4], type = d[5], on = d[6];
        if (type != 1 && type != 4) continue;
        for (int k = 0; k < 4; k++) {
            if (diff != 0xFF && diff != k) continue;
            auto key = std::make_pair(k, type);
            if (on) {
                start[key] = sx.tick;
            } else if (start.count(key)) {
                int64_t s = start[key];
                (type == 1 ? r.open[k] : r.tap[k]).push_back({s, std::max<int64_t>(sx.tick - s, 1)});
                start.erase(key);
            }
        }
    }
    for (auto& [key, s] : start)
        (key.second == 1 ? r.open[key.first] : r.tap[key.first]).push_back({s, t.end_tick - s + 1});
    return r;
}

FiveFretPart import_five_fret(const MidiTrack& t, uint8_t stem, int64_t hopo, int64_t cutoff) {
    FiveFretPart part;
    part.stem = stem;
    bool enhanced_opens = track_has_text(t, "enhanced_opens");
    PsSpans ps = parse_ps_sysex(t);
    auto tap_all = spans_for_key(t, 104);
    for (int d = 0; d < 4; d++) {
        int base = 60 + 12 * d;
        std::vector<FretNote> notes;
        FretMarkers mk;
        for (auto& n : t.notes) {
            int k = n.key - base;
            if (k >= 0 && k <= 4) {
                uint8_t lane = uint8_t(kGreen + k);
                if (lane == kGreen && in_spans(ps.open[d], n.tick)) lane = kOpen;
                notes.push_back({n.tick, n.length, lane});
            } else if (k == -1 && enhanced_opens) {
                notes.push_back({n.tick, n.length, kOpen});
            } else if (k == 5) {
                mk.force_hopo.push_back({n.tick, n.length});
            } else if (k == 6) {
                mk.force_strum.push_back({n.tick, n.length});
            }
        }
        mk.tap = tap_all;
        mk.tap.insert(mk.tap.end(), ps.tap[d].begin(), ps.tap[d].end());
        part.diffs[d] = build_five_fret(std::move(notes), mk, hopo, cutoff);
    }
    part.star_power = merge_spans(spans_for_key(t, 116));
    part.solos = merge_spans(spans_for_key(t, 103));
    part.face_off1 = merge_spans(spans_for_key(t, 105));
    part.face_off2 = merge_spans(spans_for_key(t, 106));
    part.present = part.note_count() > 0;
    return part;
}

DrumPart import_drums(const MidiTrack& t, const MidiTrack* events, const ImportSettings& cfg) {
    DrumPart part;
    bool dynamics = track_has_text(t, "enable_chart_dynamics") || (events && track_has_text(*events, "enable_chart_dynamics"));
    auto tom_y = spans_for_key(t, 110), tom_b = spans_for_key(t, 111), tom_g = spans_for_key(t, 112);
    bool pro = cfg.pro_drums || !tom_y.empty() || !tom_b.empty() || !tom_g.empty();
    bool five = cfg.five_lane_drums;
    for (auto& n : t.notes)
        if (n.key == 101 || n.key == 89 || n.key == 77 || n.key == 65) five = true;
    auto flams = spans_for_key(t, 109);

    for (int d = 0; d < 4; d++) {
        int base = 60 + 12 * d;
        // Collect per tick: lanes 0..5 (kick, red, yellow, blue, green/orange, green5), plus 2x kick.
        struct Acc { uint8_t present = 0; uint8_t vel[6] = {}; bool plus_kick = false; };
        std::map<int64_t, Acc> at;
        for (auto& n : t.notes) {
            int k = n.key - base;
            if (k >= 0 && k <= 5) {
                auto& a = at[n.tick];
                a.present |= uint8_t(1u << k);
                a.vel[k] = n.velocity;
            } else if (d == 3 && n.key == 95) {
                at[n.tick].plus_kick = true;
            }
        }
        for (auto& [tick, a] : at) {
            DrumChord c{tick, 0, 0, 0};
            auto dyn = [&](int lane, uint8_t accent_bit) {
                if (!dynamics) return;
                if (a.vel[lane] == 127) c.dynamics |= accent_bit;
                else if (a.vel[lane] == 1) c.dynamics |= uint8_t(accent_bit << 4);
            };
            if (a.present & 0x01) c.lanes |= kDrumKick;
            if (a.present & 0x02) { c.lanes |= kDrumSnare; dyn(1, 0x01); }
            if (!five) {
                if (a.present & 0x04) { c.lanes |= (pro && !in_spans(tom_y, tick)) ? kDrumYellowCym : kDrumYellowPad; dyn(2, 0x02); }
                if (a.present & 0x08) { c.lanes |= (pro && !in_spans(tom_b, tick)) ? kDrumBlueCym : kDrumBluePad; dyn(3, 0x04); }
                if (a.present & 0x10) { c.lanes |= (pro && !in_spans(tom_g, tick)) ? kDrumGreenCym : kDrumGreenPad; dyn(4, 0x08); }
            } else {
                // 5-lane: yellow cymbal, blue pad, orange cymbal, green pad → 4-lane pro.
                if (a.present & 0x04) { c.lanes |= kDrumYellowCym; dyn(2, 0x02); }
                if (a.present & 0x08) { c.lanes |= kDrumBluePad; dyn(3, 0x04); }
                if (a.present & 0x10) { c.lanes |= kDrumGreenCym; dyn(4, 0x08); }
                if (a.present & 0x20) {
                    if (!(c.lanes & kDrumGreenCym)) c.lanes |= kDrumGreenPad;
                    else if (!(c.lanes & kDrumBluePad)) c.lanes |= kDrumBluePad;
                    dyn(5, 0x08);
                }
            }
            if (a.plus_kick && !(a.present & 0x01)) {
                c.lanes |= kDrumKick;
                c.flags |= kDrumFlagPlusKick;
            }
            if (d == 3 && in_spans(flams, tick)) c.flags |= kDrumFlagFlam;
            if (c.lanes) part.diffs[d].push_back(c);
        }
    }
    part.star_power = merge_spans(spans_for_key(t, 116));
    part.solos = merge_spans(spans_for_key(t, 103));
    part.face_off1 = merge_spans(spans_for_key(t, 105));
    part.face_off2 = merge_spans(spans_for_key(t, 106));
    part.single_rolls = merge_spans(spans_for_key(t, 126));
    part.double_rolls = merge_spans(spans_for_key(t, 127));
    std::vector<TickSpan> fills;
    for (uint8_t k = 120; k <= 124; k++) {
        auto s = spans_for_key(t, k);
        fills.insert(fills.end(), s.begin(), s.end());
    }
    part.fills = merge_spans(fills);
    // Disco flip: "[mix 3 drums<n>d]" (expert) on until the next expert mix event.
    int64_t disco_start = -1;
    for (auto& x : t.texts) {
        std::string s = to_lower(trim(x.text));
        if (!s.empty() && s.front() == '[') s = s.substr(1);
        if (!s.empty() && s.back() == ']') s.pop_back();
        if (!istarts_with(s, "mix 3 drums")) continue;
        bool on = !s.empty() && s.back() == 'd' && s.find("dnoflip") == std::string::npos;
        if (on && disco_start < 0) disco_start = x.tick;
        if (!on && disco_start >= 0) {
            part.disco_flips.push_back({disco_start, x.tick - disco_start});
            disco_start = -1;
        }
    }
    if (disco_start >= 0) part.disco_flips.push_back({disco_start, t.end_tick - disco_start});
    part.present = part.note_count() > 0;
    return part;
}

// Clean a Rock Band lyric syllable. Returns false for pure slide markers ("+").
std::string clean_lyric(std::string s, bool& talkie, bool& slide) {
    s = std::string(trim(s));
    talkie = false;
    slide = false;
    if (s == "+") { slide = true; return ""; }
    if (!s.empty() && s[0] == '+') { slide = true; s.erase(0, 1); }
    std::string out;
    for (size_t i = 0; i < s.size(); i++) {
        char c = s[i];
        if (c == '#' || c == '^' || c == '*') { talkie = true; continue; }
        if (c == '%' || c == '$' || c == '/') continue;
        if (c == '=') { out.push_back('-'); continue; }   // literal hyphen
        if (c == '_') { out.push_back(' '); continue; }
        out.push_back(c);
    }
    // "§" (U+00A7) joins syllables with a space in RB; render as a plain space.
    for (size_t p; (p = out.find("\xC2\xA7")) != std::string::npos;) out.replace(p, 2, " ");
    return out;
}

VocalPart import_vocals(const MidiTrack& t) {
    VocalPart v;
    std::multimap<int64_t, std::string> lyrics;
    for (auto& x : t.texts) {
        if (x.type != 0x01 && x.type != 0x05) continue;
        std::string s(trim(x.text));
        if (s.empty() || s[0] == '[') continue;
        lyrics.emplace(x.tick, s);
    }
    for (auto& n : t.notes) {
        if (n.key >= 36 && n.key <= 84) {
            VocalNote vn{n.tick, std::max<int64_t>(n.length, 1), n.key, "", false};
            auto it = lyrics.find(n.tick);
            bool talkie = false, slide = false;
            if (it != lyrics.end()) vn.lyric = clean_lyric(it->second, talkie, slide);
            if (talkie) vn.pitch = 0;
            vn.slide = slide;
            v.notes.push_back(std::move(vn));
        } else if (n.key == 96) {
            v.percussion.push_back(n.tick);
        } else if (n.key == 97) {
            v.percussion_sound_only.push_back(n.tick);
        } else if (n.key == 1) {
            v.lyric_shifts.push_back(n.tick);
        }
    }
    std::vector<TickSpan> phrases = spans_for_key(t, 105), p2 = spans_for_key(t, 106);
    phrases.insert(phrases.end(), p2.begin(), p2.end());
    v.phrases = merge_spans(phrases);
    v.star_power = merge_spans(spans_for_key(t, 116));
    v.range_shifts = merge_spans(spans_for_key(t, 0));
    v.present = !v.notes.empty();
    return v;
}

}  // namespace

bool import_midi(const std::vector<uint8_t>& data, const ImportSettings& cfg, Song& song, std::string* err) {
    MidiFile mf;
    if (!parse_midi(data.data(), data.size(), mf, err)) return false;
    song.tempo.resolution = mf.resolution;
    for (auto& t : mf.tempos) song.tempo.tempos.push_back({t.tick, t.us_per_quarter});
    for (auto& s : mf.timesigs) song.tempo.timesigs.push_back({s.tick, s.num, s.den_exp});
    song.tempo.finalize();

    const int64_t res = mf.resolution;
    int64_t hopo = cfg.hopo_threshold > 0 ? cfg.hopo_threshold : (cfg.eighth_note_hopo ? res / 2 : res * 170 / 480);
    int64_t cutoff = cfg.sustain_cutoff >= 0 ? cfg.sustain_cutoff : res / 3;

    const MidiTrack* events = mf.find("EVENTS");
    if (events) {
        for (auto& x : events->texts) {
            std::string s(trim(x.text));
            if (s.size() >= 2 && s.front() == '[' && s.back() == ']') s = s.substr(1, s.size() - 2);
            if (istarts_with(s, "section ") || istarts_with(s, "prc_"))
                song.sections.push_back({x.tick, pretty_section_name(s)});
            else if (iequals(s, "end"))
                song.end_tick = song.end_tick < 0 ? x.tick : std::min(song.end_tick, x.tick);
        }
    }
    if (const MidiTrack* beat = mf.find("BEAT")) {
        for (auto& n : beat->notes) {
            if (n.key == 12) song.beats.push_back({n.tick, BeatType::Measure});
            else if (n.key == 13) song.beats.push_back({n.tick, BeatType::Strong});
        }
    }

    const MidiTrack* gtr = mf.find("PART GUITAR");
    if (!gtr) gtr = mf.find("T1 GEMS");
    if (gtr) song.guitar = import_five_fret(*gtr, 1 /*Guitar*/, hopo, cutoff);
    if (!song.guitar.present) {
        if (const MidiTrack* keys = mf.find("PART KEYS")) song.guitar = import_five_fret(*keys, 4 /*Keys*/, hopo, cutoff);
    }
    if (const MidiTrack* bass = mf.find("PART BASS")) song.rhythm = import_five_fret(*bass, 2 /*Bass*/, hopo, cutoff);
    if (!song.rhythm.present) {
        if (const MidiTrack* rh = mf.find("PART RHYTHM")) song.rhythm = import_five_fret(*rh, 3 /*Rhythm*/, hopo, cutoff);
    }
    const MidiTrack* drums = mf.find("PART DRUMS");
    if (!drums) drums = mf.find("PART DRUM");
    if (drums) song.drums = import_drums(*drums, events, cfg);
    if (const MidiTrack* voc = mf.find("PART VOCALS")) song.vocals = import_vocals(*voc);

    int64_t last = 0;
    for (auto& t : mf.tracks) last = std::max(last, t.end_tick);
    generate_beats(song, last);
    return true;
}

}  // namespace st
