#include "midi.h"

#include <algorithm>
#include <deque>
#include <map>

#include "util.h"

namespace st {

const MidiTrack* MidiFile::find(const char* name) const {
    for (auto& t : tracks)
        if (iequals(t.name, name)) return &t;
    return nullptr;
}

namespace {

struct Reader {
    const uint8_t* p;
    const uint8_t* end;
    bool ok = true;
    uint8_t u8() {
        if (p >= end) { ok = false; return 0; }
        return *p++;
    }
    uint32_t be(int n) {
        uint32_t v = 0;
        for (int i = 0; i < n; i++) v = (v << 8) | u8();
        return v;
    }
    uint32_t vlq() {
        uint32_t v = 0;
        for (int i = 0; i < 4; i++) {
            uint8_t b = u8();
            v = (v << 7) | (b & 0x7F);
            if (!(b & 0x80)) return v;
        }
        return v;
    }
    bool skip(size_t n) {
        if ((size_t)(end - p) < n) { ok = false; p = end; return false; }
        p += n;
        return true;
    }
};

bool parse_track(const uint8_t* data, size_t len, MidiTrack& tr, MidiFile& mf) {
    Reader r{data, data + len};
    int64_t tick = 0;
    uint8_t running = 0;
    bool first_name = true;
    // Open notes per (channel, key): FIFO of (tick, velocity).
    std::map<int, std::deque<std::pair<int64_t, uint8_t>>> open;

    while (r.ok && r.p < r.end) {
        tick += r.vlq();
        uint8_t status = r.u8();
        if (!r.ok) break;
        if (status < 0x80) {
            if (!running) return false;  // data byte without running status
            r.p--;
            status = running;
        }
        if (status == 0xFF) {
            uint8_t type = r.u8();
            uint32_t n = r.vlq();
            if ((size_t)(r.end - r.p) < n) return false;
            const uint8_t* d = r.p;
            r.skip(n);
            if (type == 0x2F) break;  // end of track
            if (type == 0x51 && n >= 3) {
                uint32_t us = (uint32_t(d[0]) << 16) | (uint32_t(d[1]) << 8) | d[2];
                if (us) mf.tempos.push_back({tick, us});
            } else if (type == 0x58 && n >= 2) {
                mf.timesigs.push_back({tick, d[0], d[1]});
            } else if (type >= 0x01 && type <= 0x0F) {
                std::string s = to_utf8_lenient(std::string((const char*)d, n));
                if (type == 0x03 && first_name) {
                    tr.name = std::string(trim(s));
                    first_name = false;
                } else {
                    tr.texts.push_back({tick, type, s});
                }
            }
            continue;
        }
        if (status == 0xF0 || status == 0xF7) {
            uint32_t n = r.vlq();
            if ((size_t)(r.end - r.p) < n) return false;
            MidiSysex sx{tick, std::vector<uint8_t>(r.p, r.p + n)};
            tr.sysex.push_back(std::move(sx));
            r.skip(n);
            continue;
        }
        running = status;
        uint8_t kind = status & 0xF0, ch = status & 0x0F;
        uint8_t a = r.u8();
        uint8_t b = (kind == 0xC0 || kind == 0xD0) ? 0 : r.u8();
        if (kind == 0x90 && b > 0) {
            open[(ch << 8) | a].push_back({tick, b});
        } else if (kind == 0x80 || (kind == 0x90 && b == 0)) {
            auto it = open.find((ch << 8) | a);
            if (it != open.end() && !it->second.empty()) {
                auto [t0, vel] = it->second.front();
                it->second.pop_front();
                tr.notes.push_back({t0, tick - t0, a, vel, ch});
            }
        }
    }
    tr.end_tick = tick;
    for (auto& [k, q] : open)
        for (auto& [t0, vel] : q)
            tr.notes.push_back({t0, std::max<int64_t>(0, tick - t0), uint8_t(k & 0xFF), vel, uint8_t(k >> 8)});
    std::stable_sort(tr.notes.begin(), tr.notes.end(), [](const MidiNote& x, const MidiNote& y) {
        return x.tick != y.tick ? x.tick < y.tick : x.key < y.key;
    });
    std::stable_sort(tr.texts.begin(), tr.texts.end(),
                     [](const MidiText& x, const MidiText& y) { return x.tick < y.tick; });
    return true;
}

}  // namespace

bool parse_midi(const uint8_t* data, size_t size, MidiFile& out, std::string* err) {
    Reader r{data, data + size};
    auto fail = [&](const char* m) { if (err) *err = m; return false; };
    // Some files carry a RIFF/RMID wrapper; search for MThd.
    const uint8_t* start = nullptr;
    for (size_t i = 0; i + 4 <= size && i < 4096; i++)
        if (memcmp(data + i, "MThd", 4) == 0) { start = data + i; break; }
    if (!start) return fail("no MThd header");
    r.p = start + 4;
    uint32_t hlen = r.be(4);
    const uint8_t* hdr_end = r.p + hlen;
    out.format = (int)r.be(2);
    uint32_t ntracks = r.be(2);
    uint32_t division = r.be(2);
    if (!r.ok) return fail("truncated header");
    if (division & 0x8000) return fail("SMPTE time division is not supported");
    if (division == 0) return fail("zero resolution");
    out.resolution = (int)division;
    r.p = hdr_end;
    for (uint32_t t = 0; t < ntracks && r.ok && r.p + 8 <= r.end; t++) {
        char id[4];
        for (auto& c : id) c = (char)r.u8();
        uint32_t len = r.be(4);
        if (!r.ok) break;
        size_t avail = (size_t)(r.end - r.p);
        if (len > avail) len = (uint32_t)avail;  // tolerate truncated final track
        if (memcmp(id, "MTrk", 4) != 0) { r.skip(len); t--; continue; }
        MidiTrack tr;
        if (!parse_track(r.p, len, tr, out)) return fail("malformed track data");
        out.tracks.push_back(std::move(tr));
        r.skip(len);
    }
    auto by_tick = [](auto& a, auto& b) { return a.tick < b.tick; };
    std::stable_sort(out.tempos.begin(), out.tempos.end(), by_tick);
    std::stable_sort(out.timesigs.begin(), out.timesigs.end(), by_tick);
    return true;
}

}  // namespace st
