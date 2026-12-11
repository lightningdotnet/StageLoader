// sngc: inspect a Clone Hero song (.sng or folder) and compile its chart to Stage Tour's STct format.
//   sngc <song.sng | song folder> [out.stct]
#define NOMINMAX
#include <windows.h>

#include <cstdio>
#include <string>

#include <chrono>
#include <cmath>
#include <vector>

#include "../src/core/library.h"
#include "../src/core/opus_stream.h"
#include "../src/core/song.h"
#include "../src/core/source.h"

using namespace st;

// Decodes every .opus file: reports length, peak and speed, and checks seek accuracy.
static void test_audio(const SongSource& src, const std::wstring& opus_dir) {
    if (const char* pr = getenv("SNGC_PREROLL")) OggOpusStream::set_preroll(atoi(pr));
    for (auto& name : src.files()) {
        if (name.size() < 5 || _stricmp(name.c_str() + name.size() - 5, ".opus") != 0) continue;
        std::vector<uint8_t> bytes;
        if (!src.read(name, bytes)) { printf("  %s: read failed\n", name.c_str()); continue; }
        OggOpusStream s;
        std::string err;
        if (!s.open(std::move(bytes), opus_dir, &err)) { printf("  %s: %s\n", name.c_str(), err.c_str()); continue; }
        auto t0 = std::chrono::steady_clock::now();
        const int ch = s.channels();
        std::vector<float> all;  // whole linear decode, the reference for seeks
        all.reserve((size_t)s.length() * ch);
        std::vector<float> buf(4096 * ch);
        float peak = 0;
        while (size_t n = s.read(buf.data(), 4096)) {
            for (size_t i = 0; i < n * ch; i++) peak = std::max(peak, std::fabs(buf[i]));
            all.insert(all.end(), buf.begin(), buf.begin() + n * ch);
        }
        int64_t total = (int64_t)(all.size() / ch);
        double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        printf("  %-14s %dch %8.3fs (decoded %lld) peak %.3f, %.0fx realtime\n", name.c_str(), ch, s.length() / 48000.0,
               (long long)total, peak, (s.length() / 48000.0) / secs);
        // Seek accuracy: max |diff| against the linear decode in three windows after the seek point.
        const int win[4] = {0, 120, 480, 4800};  // 0-2.5 ms, 2.5-10 ms, 10-100 ms
        float worst[3] = {0, 0, 0};
        std::vector<float> got(4800 * ch);
        for (int k = 1; k <= 16; k++) {
            int64_t probe = s.length() * k / 17 + k * 37;  // arbitrary, mostly mid-packet positions
            s.seek(probe);
            size_t n = s.read(got.data(), 4800);
            for (int w = 0; w < 3; w++)
                for (int i = win[w]; i < win[w + 1] && i < (int)n; i++)
                    for (int c = 0; c < ch; c++)
                        worst[w] = std::max(worst[w], std::fabs(got[(size_t)i * ch + c] - all[(size_t)(probe + i) * ch + c]));
        }
        printf("      seek |diff| over 16 probes: 0-2.5ms %.5f, 2.5-10ms %.5f, 10-100ms %.5f\n", worst[0], worst[1], worst[2]);
    }
}

static const char* kDiff[4] = {"Easy", "Medium", "Hard", "Expert"};
static const char* kStyle[3] = {"strum", "hopo", "tap"};

static void print_five(const char* name, const FiveFretPart& p, const TempoMap& tm) {
    if (!p.present) {
        printf("%-8s: absent\n", name);
        return;
    }
    printf("%-8s: stem %d, SP %zu, solos %zu\n", name, p.stem, p.star_power.size(), p.solos.size());
    for (int d = 0; d < 4; d++) {
        int styles[3] = {}, sus = 0, chords = 0;
        for (auto& c : p.diffs[d]) {
            styles[(int)c.style]++;
            sus += (int)c.sustains.size();
            int bits = 0;
            for (uint8_t m = c.mask; m; m &= m - 1) bits++;
            if (bits > 1) chords++;
        }
        printf("   %-6s %5zu notes (%d chords, %d sustains; %d %s / %d %s / %d %s)\n", kDiff[d], p.diffs[d].size(), chords,
               sus, styles[0], kStyle[0], styles[1], kStyle[1], styles[2], kStyle[2]);
    }
    const auto& ex = p.diffs[3];
    printf("   first Expert notes:");
    for (size_t i = 0; i < ex.size() && i < 8; i++)
        printf(" [%.3fs m%02X %s]", tm.to_us(ex[i].tick) / 1e6, ex[i].mask, kStyle[(int)ex[i].style]);
    printf("\n");
}

int wmain(int argc, wchar_t** argv) {
    SetConsoleOutputCP(CP_UTF8);
    if (argc < 2) {
        fprintf(stderr, "usage: sngc <song.sng | folder> [out.stct]\n       sngc --scan <songs folder>\n");
        return 2;
    }
    if (wcscmp(argv[1], L"--scan") == 0 && argc >= 3) {
        auto t0 = std::chrono::steady_clock::now();
        auto paths = find_songs(argv[2]);
        int ok = 0;
        for (auto& p : paths) {
            std::string e;
            auto s = open_song_source(p, &e);
            SongMeta m;
            if (!s || !read_song_meta(*s, m, &e)) {
                printf("SKIP %ls: %s\n", p.c_str(), e.c_str());
                continue;
            }
            ok++;
            printf("%s  %s - %s (%s, %d) [%s] len %llds preview %llds art=%s stems=%zu diffs g%d b%d d%d v%d k%d\n",
                   m.id.c_str(), m.artist.c_str(), m.name.c_str(), m.album.c_str(), m.year, m.genre.c_str(),
                   (long long)m.length_ms / 1000, (long long)m.preview_start_ms / 1000,
                   m.album_art.empty() ? "-" : m.album_art.c_str(), m.audio.size(), m.diff_guitar, m.diff_bass,
                   m.diff_drums, m.diff_vocals, m.diff_keys);
        }
        printf("%d of %zu songs readable in %.0f ms\n", ok, paths.size(),
               std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
        return 0;
    }
    std::string err;
    auto src = open_song_source(argv[1], &err);
    if (!src) {
        fprintf(stderr, "open failed: %s\n", err.c_str());
        return 1;
    }
    const auto& md = src->metadata();
    printf("%s - %s (%s)  charter: %s\n", md.get("artist").c_str(), md.get("name").c_str(), md.get("year").c_str(),
           md.get("charter").c_str());
    printf("files:");
    for (auto& f : src->files()) printf(" %s", f.c_str());
    printf("\n");

    Song song;
    if (!load_song_chart(*src, song, &err)) {
        fprintf(stderr, "chart import failed: %s\n", err.c_str());
        return 1;
    }
    const auto& tm = song.tempo;
    printf("resolution %lld, %zu tempos, %zu time sigs, %zu beats, %zu sections, end tick %lld\n",
           (long long)tm.resolution, tm.tempos.size(), tm.timesigs.size(), song.beats.size(), song.sections.size(),
           (long long)song.end_tick);
    printf("first tempo %.3f BPM, first TS %d/%d\n", 60000000.0 / tm.tempos[0].us_per_quarter, tm.timesigs[0].num,
           1 << tm.timesigs[0].den_exp);
    for (size_t i = 0; i < song.sections.size() && i < 6; i++)
        printf("   section %.3fs %s\n", tm.to_us(song.sections[i].tick) / 1e6, song.sections[i].name.c_str());
    print_five("guitar", song.guitar, tm);
    print_five("rhythm", song.rhythm, tm);
    if (song.drums.present) {
        printf("drums   : SP %zu, fills %zu, rolls %zu/%zu, disco %zu\n", song.drums.star_power.size(),
               song.drums.fills.size(), song.drums.single_rolls.size(), song.drums.double_rolls.size(),
               song.drums.disco_flips.size());
        for (int d = 0; d < 4; d++) {
            int cym = 0, flagged = 0, dyn = 0;
            for (auto& c : song.drums.diffs[d]) {
                if (c.lanes & 0xE0) cym++;
                if (c.flags) flagged++;
                if (c.dynamics) dyn++;
            }
            printf("   %-6s %5zu chords (%d with cymbals, %d dynamics, %d flagged)\n", kDiff[d],
                   song.drums.diffs[d].size(), cym, dyn, flagged);
        }
    } else {
        printf("drums   : absent\n");
    }
    if (song.vocals.present)
        printf("vocals  : %zu notes, %zu phrases, %zu SP\n", song.vocals.notes.size(), song.vocals.phrases.size(),
               song.vocals.star_power.size());
    else
        printf("vocals  : absent\n");

    int64_t end_us = song.end_tick >= 0 ? tm.to_us(song.end_tick) : 0;
    auto bytes = compile_stct(song, end_us);
    printf("compiled STct: %zu bytes, endTime %.3fs\n", bytes.size(), end_us / 1e6);
    if (argc >= 4 && wcscmp(argv[3], L"--audio") == 0) {
        // Uses the game's opus.dll: sngc <song> <out.stct> --audio <dir containing opus.dll>
        printf("audio:\n");
        test_audio(*src, argc >= 5 ? argv[4] : L"");
    }
    if (argc >= 3) {
        FILE* f = _wfopen(argv[2], L"wb");
        if (!f) {
            fprintf(stderr, "cannot write output\n");
            return 1;
        }
        fwrite(bytes.data(), 1, bytes.size(), f);
        fclose(f);
        printf("wrote %ls\n", argv[2]);
    }
    return 0;
}
