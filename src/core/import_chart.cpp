// Moonscraper / Clone Hero .chart → Song.
#include <algorithm>
#include <cmath>
#include <map>
#include <set>

#include "song.h"
#include "util.h"

namespace st {
namespace {

struct Line {
    int64_t tick;
    std::string type;               // "N", "S", "E", "B", "TS", "A", ...
    std::vector<std::string> args;  // whitespace separated; E keeps the rest of the line in args[0]
};

struct ChartFile {
    std::map<std::string, std::vector<Line>> tracks;             // lower-case section name
    std::map<std::string, std::string> song;                     // [Song] key/values (lower-case keys)
};

std::vector<std::string> split_ws(std::string_view s) {
    std::vector<std::string> r;
    size_t i = 0;
    while (i < s.size()) {
        while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) i++;
        size_t b = i;
        while (i < s.size() && s[i] != ' ' && s[i] != '\t') i++;
        if (i > b) r.emplace_back(s.substr(b, i - b));
    }
    return r;
}

std::string unquote(std::string_view s) {
    s = trim(s);
    if (s.size() >= 2 && s.front() == '"' && s.back() == '"') s = s.substr(1, s.size() - 2);
    return std::string(s);
}

void parse_chart_text(const std::string& text, ChartFile& cf) {
    std::string section;
    bool in_song = false;
    size_t pos = 0;
    while (pos <= text.size()) {
        size_t nl = text.find('\n', pos);
        if (nl == std::string::npos) nl = text.size();
        std::string_view line = trim(std::string_view(text).substr(pos, nl - pos));
        pos = nl + 1;
        if (line.empty() || line == "{" || line == "}") continue;
        if (line.front() == '[' && line.back() == ']') {
            section = to_lower(trim(line.substr(1, line.size() - 2)));
            in_song = section == "song";
            continue;
        }
        size_t eq = line.find('=');
        if (eq == std::string_view::npos) continue;
        std::string_view key = trim(line.substr(0, eq)), val = trim(line.substr(eq + 1));
        if (in_song) {
            cf.song[to_lower(key)] = unquote(val);
            continue;
        }
        int64_t tick;
        if (!parse_i64(key, tick)) continue;
        size_t sp = val.find_first_of(" \t");
        Line l{tick, std::string(val.substr(0, sp)), {}};
        std::string_view rest = sp == std::string_view::npos ? std::string_view() : trim(val.substr(sp));
        if (l.type == "E") l.args.push_back(unquote(rest));
        else l.args = split_ws(rest);
        cf.tracks[section].push_back(std::move(l));
    }
}

int64_t arg_i(const Line& l, size_t i, int64_t def = 0) {
    int64_t v;
    return i < l.args.size() && parse_i64(l.args[i], v) ? v : def;
}

const char* kDiffNames[4] = {"easy", "medium", "hard", "expert"};

FiveFretPart import_five_fret(const ChartFile& cf, const char* inst, uint8_t stem, int64_t hopo, int64_t cutoff) {
    FiveFretPart part;
    part.stem = stem;
    bool first_sp = true;
    for (int d = 3; d >= 0; d--) {
        auto it = cf.tracks.find(std::string(kDiffNames[d]) + inst);
        if (it == cf.tracks.end()) continue;
        std::vector<FretNote> notes;
        FretMarkers mk;
        std::vector<TickSpan> sp, solos;
        int64_t solo_start = -1;
        for (auto& l : it->second) {
            if (l.type == "N") {
                int64_t n = arg_i(l, 0), len = arg_i(l, 1);
                if (n >= 0 && n <= 4) notes.push_back({l.tick, len, uint8_t(kGreen + n)});
                else if (n == 7) notes.push_back({l.tick, len, kOpen});
                else if (n == 5) mk.chart_forced.push_back(l.tick);
                else if (n == 6) mk.chart_tap.push_back(l.tick);
            } else if (l.type == "S") {
                if (arg_i(l, 0) == 2) sp.push_back({l.tick, arg_i(l, 1)});
            } else if (l.type == "E" && !l.args.empty()) {
                std::string e = to_lower(l.args[0]);
                if (e == "solo") solo_start = l.tick;
                else if (e == "soloend" && solo_start >= 0) { solos.push_back({solo_start, l.tick - solo_start}); solo_start = -1; }
            }
        }
        part.diffs[d] = build_five_fret(std::move(notes), mk, hopo, cutoff);
        // Phrases come from the highest difficulty that has them.
        if (first_sp && !part.diffs[d].empty()) {
            part.star_power = sp;
            part.solos = solos;
            first_sp = false;
        }
    }
    part.present = part.note_count() > 0;
    return part;
}

DrumPart import_drums(const ChartFile& cf, const ImportSettings& cfg) {
    DrumPart part;
    bool five = cfg.five_lane_drums;
    for (int d = 0; d < 4; d++) {
        auto it = cf.tracks.find(std::string(kDiffNames[d]) + "drums");
        if (it == cf.tracks.end()) continue;
        for (auto& l : it->second)
            if (l.type == "N" && arg_i(l, 0) == 5) five = true;
    }
    bool first_sp = true;
    for (int d = 3; d >= 0; d--) {
        auto it = cf.tracks.find(std::string(kDiffNames[d]) + "drums");
        if (it == cf.tracks.end()) continue;
        struct Acc { uint8_t present = 0, cym = 0, accent = 0, ghost = 0; bool plus_kick = false; };
        std::map<int64_t, Acc> at;
        std::vector<TickSpan> sp, fills, rolls1, rolls2, solos;
        int64_t solo_start = -1;
        for (auto& l : it->second) {
            if (l.type == "N") {
                int64_t n = arg_i(l, 0);
                auto& a = at[l.tick];
                if (n >= 0 && n <= 5) a.present |= uint8_t(1u << n);
                else if (n == 32) a.plus_kick = true;
                else if (n >= 66 && n <= 68) a.cym |= uint8_t(1u << (n - 64));      // bits 2..4 = Y/B/G
                else if (n >= 34 && n <= 38) a.accent |= uint8_t(1u << (n - 33));   // bits 1..5
                else if (n >= 40 && n <= 44) a.ghost |= uint8_t(1u << (n - 39));
            } else if (l.type == "S") {
                int64_t ty = arg_i(l, 0), len = arg_i(l, 1);
                if (ty == 2) sp.push_back({l.tick, len});
                else if (ty == 64) fills.push_back({l.tick, len});
                else if (ty == 65) rolls1.push_back({l.tick, len});
                else if (ty == 66) rolls2.push_back({l.tick, len});
            } else if (l.type == "E" && !l.args.empty()) {
                std::string e = to_lower(l.args[0]);
                if (e == "solo") solo_start = l.tick;
                else if (e == "soloend" && solo_start >= 0) { solos.push_back({solo_start, l.tick - solo_start}); solo_start = -1; }
            }
        }
        for (auto& [tick, a] : at) {
            DrumChord c{tick, 0, 0, 0};
            auto dyn = [&](int bit, uint8_t accent_bit) {
                if (a.accent & (1u << bit)) c.dynamics |= accent_bit;
                else if (a.ghost & (1u << bit)) c.dynamics |= uint8_t(accent_bit << 4);
            };
            if (a.present & 0x01) c.lanes |= kDrumKick;
            if (a.present & 0x02) { c.lanes |= kDrumSnare; dyn(1, 0x01); }
            if (!five) {
                if (a.present & 0x04) { c.lanes |= (a.cym & 0x04) ? kDrumYellowCym : kDrumYellowPad; dyn(2, 0x02); }
                if (a.present & 0x08) { c.lanes |= (a.cym & 0x08) ? kDrumBlueCym : kDrumBluePad; dyn(3, 0x04); }
                if (a.present & 0x10) { c.lanes |= (a.cym & 0x10) ? kDrumGreenCym : kDrumGreenPad; dyn(4, 0x08); }
            } else {
                if (a.present & 0x04) { c.lanes |= kDrumYellowCym; dyn(2, 0x02); }
                if (a.present & 0x08) { c.lanes |= kDrumBluePad; dyn(3, 0x04); }
                if (a.present & 0x10) { c.lanes |= kDrumGreenCym; dyn(4, 0x08); }
                if (a.present & 0x20) {
                    if (!(c.lanes & kDrumGreenCym)) c.lanes |= kDrumGreenPad;
                    else if (!(c.lanes & kDrumBluePad)) c.lanes |= kDrumBluePad;
                    dyn(5, 0x08);
                }
            }
            if (d == 3 && a.plus_kick && !(a.present & 0x01)) {
                c.lanes |= kDrumKick;
                c.flags |= kDrumFlagPlusKick;
            }
            if (c.lanes) part.diffs[d].push_back(c);
        }
        if (first_sp && !part.diffs[d].empty()) {
            part.star_power = sp;
            part.fills = fills;
            part.single_rolls = rolls1;
            part.double_rolls = rolls2;
            part.solos = solos;
            first_sp = false;
        }
    }
    (void)cfg;
    part.present = part.note_count() > 0;
    return part;
}

}  // namespace

bool import_chart(const std::vector<uint8_t>& data, const ImportSettings& cfg, Song& song, std::string* err) {
    std::string text;
    // UTF-16 LE/BE BOM → convert; UTF-8 BOM → strip.
    if (data.size() >= 2 && ((data[0] == 0xFF && data[1] == 0xFE) || (data[0] == 0xFE && data[1] == 0xFF))) {
        bool le = data[0] == 0xFF;
        for (size_t i = 2; i + 1 < data.size(); i += 2) {
            uint32_t c = le ? (data[i] | (data[i + 1] << 8)) : ((data[i] << 8) | data[i + 1]);
            if (c < 0x80) text.push_back(char(c));
            else if (c < 0x800) { text.push_back(char(0xC0 | (c >> 6))); text.push_back(char(0x80 | (c & 0x3F))); }
            else { text.push_back(char(0xE0 | (c >> 12))); text.push_back(char(0x80 | ((c >> 6) & 0x3F))); text.push_back(char(0x80 | (c & 0x3F))); }
        }
    } else {
        size_t off = (data.size() >= 3 && data[0] == 0xEF && data[1] == 0xBB && data[2] == 0xBF) ? 3 : 0;
        text = to_utf8_lenient(std::string(data.begin() + off, data.end()));
    }
    ChartFile cf;
    parse_chart_text(text, cf);
    if (!cf.tracks.count("synctrack")) {
        if (err) *err = "missing [SyncTrack]";
        return false;
    }
    int64_t res = 192;
    if (cf.song.count("resolution")) {
        int64_t r;
        if (parse_i64(cf.song["resolution"], r) && r > 0) res = r;
    }
    song.tempo.resolution = res;
    for (auto& l : cf.tracks["synctrack"]) {
        if (l.type == "B") {
            int64_t milli_bpm = arg_i(l, 0);
            if (milli_bpm > 0) song.tempo.tempos.push_back({l.tick, (uint32_t)llround(60000000000.0 / double(milli_bpm))});
        } else if (l.type == "TS") {
            int64_t num = arg_i(l, 0, 4), den = arg_i(l, 1, 2);
            song.tempo.timesigs.push_back({l.tick, (uint8_t)num, (uint8_t)den});
        }
    }
    song.tempo.finalize();

    for (auto& l : cf.tracks["events"]) {
        if (l.type != "E" || l.args.empty()) continue;
        const std::string& e = l.args[0];
        if (istarts_with(e, "section ") || istarts_with(e, "prc_")) song.sections.push_back({l.tick, pretty_section_name(e)});
        else if (iequals(trim(e), "end")) song.end_tick = l.tick;
    }

    int64_t hopo = cfg.hopo_threshold > 0 ? cfg.hopo_threshold : (cfg.eighth_note_hopo ? res / 2 : res * 65 / 192);
    int64_t cutoff = cfg.sustain_cutoff >= 0 ? cfg.sustain_cutoff : 0;
    song.guitar = import_five_fret(cf, "single", 1, hopo, cutoff);
    if (!song.guitar.present) song.guitar = import_five_fret(cf, "keyboard", 4, hopo, cutoff);
    song.rhythm = import_five_fret(cf, "doublebass", 2, hopo, cutoff);
    if (!song.rhythm.present) song.rhythm = import_five_fret(cf, "doublerhythm", 3, hopo, cutoff);
    song.drums = import_drums(cf, cfg);

    int64_t last = 0;
    for (auto& [name, lines] : cf.tracks)
        for (auto& l : lines) last = std::max(last, l.tick + (l.type == "N" || l.type == "S" ? arg_i(l, 1) : 0));
    generate_beats(song, last);
    return true;
}

}  // namespace st
