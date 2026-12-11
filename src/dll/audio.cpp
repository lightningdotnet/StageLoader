#define NOMINMAX
#include "audio.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "../core/library.h"
#include "../core/opus_stream.h"
#include "../core/source.h"
#include "game.h"
#include "il2cpp.h"
#include "log.h"
#include "mod.h"
#include "registry.h"

namespace audio {
namespace {

using game::MethodSpec;
using MI = const MethodInfo*;
using U = uintptr_t;

// ---------------------------------------------------------------------------------------------
// FMOD 2.03 C API (exported by the game's fmodstudio.dll; layouts match its build)
// ---------------------------------------------------------------------------------------------

typedef int FMOD_RESULT;
struct FMOD_SYSTEM;
struct FMOD_SOUND;
struct FMOD_CHANNEL;
struct FMOD_CHANNELGROUP;
struct FMOD_DSP;
struct FMOD_DSP_METERING_INFO {
    int numsamples;
    float peaklevel[32];
    float rmslevel[32];
    short numchannels;
};
struct FMOD_STUDIO_SYSTEM;
struct FMOD_STUDIO_EVENTDESCRIPTION;
struct FMOD_STUDIO_EVENTINSTANCE;

enum : int { FMOD_OK = 0 };
enum : unsigned {
    FMOD_LOOP_OFF = 0x1, FMOD_2D = 0x8, FMOD_CREATESTREAM = 0x80, FMOD_CREATESAMPLE = 0x100, FMOD_OPENUSER = 0x400,
    FMOD_OPENMEMORY = 0x800, FMOD_ACCURATETIME = 0x4000, FMOD_OPENMEMORY_POINT = 0x10000000,
};
enum : unsigned { FMOD_TIMEUNIT_MS = 1, FMOD_TIMEUNIT_PCM = 2, FMOD_TIMEUNIT_PCMBYTES = 4 };
enum : int { FMT_PCM8 = 1, FMT_PCM16 = 2, FMT_PCM24 = 3, FMT_PCM32 = 4, FMT_PCMFLOAT = 5 };
enum : unsigned { CB_DESTROYED = 0x2, CB_CREATE_PROGRAMMER_SOUND = 0x80, CB_DESTROY_PROGRAMMER_SOUND = 0x100 };
constexpr int kStopImmediate = 1;  // FMOD_STUDIO_STOP_IMMEDIATE

typedef FMOD_RESULT(__stdcall* PcmReadCb)(FMOD_SOUND*, void*, unsigned int);
typedef FMOD_RESULT(__stdcall* PcmSetPosCb)(FMOD_SOUND*, int, unsigned int, unsigned int);
typedef FMOD_RESULT(__stdcall* EventCb)(unsigned int, FMOD_STUDIO_EVENTINSTANCE*, void*);

struct FMOD_CREATESOUNDEXINFO {
    int cbsize; unsigned int length; unsigned int fileoffset; int numchannels; int defaultfrequency; int format;
    unsigned int decodebuffersize; int initialsubsound; int numsubsounds; const int* inclusionlist; int inclusionlistnum;
    PcmReadCb pcmreadcallback; PcmSetPosCb pcmsetposcallback; void* nonblockcallback;
    const char* dlsname; const char* encryptionkey; int maxpolyphony; void* userdata; int suggestedsoundtype;
    void* fileuseropen; void* fileuserclose; void* fileuserread; void* fileuserseek; void* fileuserasyncread;
    void* fileuserasynccancel; void* fileuserdata; int filebuffersize; int channelorder; void* initialsoundgroup;
    unsigned int initialseekposition; unsigned int initialseekpostype; int ignoresetfilesystem; unsigned int audioqueuepolicy;
    unsigned int minmidigranularity; int nonblockthreadid; void* fsbguid;
};
static_assert(sizeof(FMOD_CREATESOUNDEXINFO) == 0xE0, "CREATESOUNDEXINFO size");
static_assert(offsetof(FMOD_CREATESOUNDEXINFO, pcmreadcallback) == 0x38, "pcmreadcallback");
static_assert(offsetof(FMOD_CREATESOUNDEXINFO, userdata) == 0x68, "userdata");

struct ProgrammerSoundProps {
    const char* name;
    FMOD_SOUND* sound;
    int subsoundIndex;
};
static_assert(sizeof(ProgrammerSoundProps) == 0x18, "PROGRAMMER_SOUND_PROPERTIES");

#define FMOD_FUNCS(X)                                                                                              \
    X(FMOD5_System_CreateSound, (FMOD_SYSTEM*, const char*, unsigned, FMOD_CREATESOUNDEXINFO*, FMOD_SOUND**))      \
    X(FMOD5_System_PlaySound, (FMOD_SYSTEM*, FMOD_SOUND*, FMOD_CHANNELGROUP*, int, FMOD_CHANNEL**))                \
    X(FMOD5_System_Update, (FMOD_SYSTEM*))                                                                          \
    X(FMOD5_Sound_Release, (FMOD_SOUND*))                                                                           \
    X(FMOD5_Sound_GetUserData, (FMOD_SOUND*, void**))                                                               \
    X(FMOD5_Sound_GetFormat, (FMOD_SOUND*, int*, int*, int*, int*))                                                 \
    X(FMOD5_Sound_GetLength, (FMOD_SOUND*, unsigned*, unsigned))                                                    \
    X(FMOD5_Sound_GetDefaults, (FMOD_SOUND*, float*, int*))                                                         \
    X(FMOD5_Sound_Lock, (FMOD_SOUND*, unsigned, unsigned, void**, void**, unsigned*, unsigned*))                   \
    X(FMOD5_Sound_Unlock, (FMOD_SOUND*, void*, void*, unsigned, unsigned))                                          \
    X(FMOD5_Channel_GetPosition, (FMOD_CHANNEL*, unsigned*, unsigned))                                              \
    X(FMOD5_Channel_SetPosition, (FMOD_CHANNEL*, unsigned, unsigned))                                               \
    X(FMOD5_Channel_IsPlaying, (FMOD_CHANNEL*, int*))                                                               \
    X(FMOD5_Channel_Stop, (FMOD_CHANNEL*))                                                                          \
    X(FMOD5_System_GetMasterChannelGroup, (FMOD_SYSTEM*, FMOD_CHANNELGROUP**))                                      \
    X(FMOD5_ChannelGroup_GetDSP, (FMOD_CHANNELGROUP*, int, FMOD_DSP**))                                             \
    X(FMOD5_DSP_SetMeteringEnabled, (FMOD_DSP*, int, int))                                                          \
    X(FMOD5_DSP_GetMeteringInfo, (FMOD_DSP*, FMOD_DSP_METERING_INFO*, FMOD_DSP_METERING_INFO*))                     \
    X(FMOD_Studio_System_GetCoreSystem, (FMOD_STUDIO_SYSTEM*, FMOD_SYSTEM**))                                       \
    X(FMOD_Studio_System_GetEvent, (FMOD_STUDIO_SYSTEM*, const char*, FMOD_STUDIO_EVENTDESCRIPTION**))              \
    X(FMOD_Studio_System_FlushCommands, (FMOD_STUDIO_SYSTEM*))                                                      \
    X(FMOD_Studio_EventDescription_CreateInstance, (FMOD_STUDIO_EVENTDESCRIPTION*, FMOD_STUDIO_EVENTINSTANCE**))     \
    X(FMOD_Studio_EventInstance_SetCallback, (FMOD_STUDIO_EVENTINSTANCE*, EventCb, unsigned))                       \
    X(FMOD_Studio_EventInstance_SetUserData, (FMOD_STUDIO_EVENTINSTANCE*, void*))                                   \
    X(FMOD_Studio_EventInstance_GetUserData, (FMOD_STUDIO_EVENTINSTANCE*, void**))                                  \
    X(FMOD_Studio_EventInstance_SetPaused, (FMOD_STUDIO_EVENTINSTANCE*, int))                                       \
    X(FMOD_Studio_EventInstance_Start, (FMOD_STUDIO_EVENTINSTANCE*))                                                \
    X(FMOD_Studio_EventInstance_Stop, (FMOD_STUDIO_EVENTINSTANCE*, int))                                            \
    X(FMOD_Studio_EventInstance_Release, (FMOD_STUDIO_EVENTINSTANCE*))                                              \
    X(FMOD_Studio_EventInstance_GetPlaybackState, (FMOD_STUDIO_EVENTINSTANCE*, int*))                               \
    X(FMOD_Studio_EventInstance_GetTimelinePosition, (FMOD_STUDIO_EVENTINSTANCE*, int*))                            \
    X(FMOD_Studio_EventInstance_SetTimelinePosition, (FMOD_STUDIO_EVENTINSTANCE*, int))                             \
    X(FMOD_Studio_System_Update, (FMOD_STUDIO_SYSTEM*))

struct Fmod {
#define DECLARE(name, args) FMOD_RESULT(__stdcall* name) args = nullptr;
    FMOD_FUNCS(DECLARE)
#undef DECLARE
};
Fmod F;
std::mutex g_bind_mu;
bool g_bound = false;

bool bind_fmod() {
    std::lock_guard<std::mutex> lk(g_bind_mu);
    if (g_bound) return true;
    HMODULE m = GetModuleHandleW(L"fmodstudio.dll");
    if (!m) {
        LOG("audio: fmodstudio.dll is not loaded");
        return false;
    }
    bool ok = true;
#define BIND(name, args)                                                     \
    F.name = reinterpret_cast<decltype(F.name)>(GetProcAddress(m, #name));  \
    if (!F.name) {                                                           \
        LOG("audio: FMOD export %s is missing", #name);                      \
        ok = false;                                                          \
    }
    FMOD_FUNCS(BIND)
#undef BIND
    g_bound = ok;
    return ok;
}

// ---------------------------------------------------------------------------------------------
// PCM sources and the mixing stream
// ---------------------------------------------------------------------------------------------

class PcmSource {
public:
    virtual ~PcmSource() = default;
    virtual int channels() const = 0;
    virtual int rate() const = 0;
    virtual int64_t length() const = 0;                     // frames
    virtual size_t read(float* out, size_t frames) = 0;     // interleaved, channels() per frame
    virtual void seek(int64_t frame) = 0;
};

std::wstring opus_dir() {
    static std::wstring dir = [] {
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW((mod::game_dir() + L"\\*_Data").c_str(), &fd);
        if (h == INVALID_HANDLE_VALUE) return std::wstring();
        FindClose(h);
        return mod::game_dir() + L"\\" + fd.cFileName + L"\\Plugins\\x86_64";
    }();
    return dir;
}

class OpusSource : public PcmSource {
public:
    bool open(std::vector<uint8_t> data, std::string* err) { return s_.open(std::move(data), opus_dir(), err); }
    int channels() const override { return s_.channels(); }
    int rate() const override { return st::OggOpusStream::kRate; }
    int64_t length() const override { return s_.length(); }
    size_t read(float* out, size_t frames) override { return s_.read(out, frames); }
    void seek(int64_t frame) override { s_.seek(frame); }

private:
    st::OggOpusStream s_;
};

// A file FMOD decoded completely into memory (CREATESAMPLE), read through Sound_Lock.
class SampleSource : public PcmSource {
public:
    ~SampleSource() override {
        if (!snd_) return;
        if (p1_) F.FMOD5_Sound_Unlock(snd_, p1_, p2_, l1_, l2_);
        F.FMOD5_Sound_Release(snd_);
    }
    bool open(FMOD_SYSTEM* core, const std::vector<uint8_t>& data, std::string* err) {
        FMOD_CREATESOUNDEXINFO ex = {};
        ex.cbsize = sizeof ex;
        ex.length = (unsigned)data.size();
        FMOD_RESULT r = F.FMOD5_System_CreateSound(core, (const char*)data.data(),
                                                   FMOD_CREATESAMPLE | FMOD_OPENMEMORY | FMOD_ACCURATETIME | FMOD_LOOP_OFF | FMOD_2D, &ex, &snd_);
        if (r != FMOD_OK || !snd_) {
            snd_ = nullptr;
            *err = "FMOD cannot decode it (error " + std::to_string(r) + ")";
            return false;
        }
        int type = 0, bits = 0, prio = 0;
        float freq = 0;
        unsigned frames = 0;
        F.FMOD5_Sound_GetFormat(snd_, &type, &fmt_, &ch_, &bits);
        F.FMOD5_Sound_GetDefaults(snd_, &freq, &prio);
        F.FMOD5_Sound_GetLength(snd_, &frames, FMOD_TIMEUNIT_PCM);
        rate_ = (int)std::lround(freq);
        bytes_ = fmt_ == FMT_PCM8 ? 1 : fmt_ == FMT_PCM16 ? 2 : fmt_ == FMT_PCM24 ? 3 : fmt_ == FMT_PCM32 || fmt_ == FMT_PCMFLOAT ? 4 : 0;
        if (!bytes_ || ch_ <= 0 || rate_ <= 0 || !frames) {
            *err = "unsupported decoded format " + std::to_string(fmt_);
            return false;
        }
        r = F.FMOD5_Sound_Lock(snd_, 0, frames * (unsigned)(ch_ * bytes_), &p1_, &p2_, &l1_, &l2_);
        if (r != FMOD_OK || !p1_) {
            p1_ = nullptr;
            *err = "cannot read the decoded audio (error " + std::to_string(r) + ")";
            return false;
        }
        len_ = std::min<int64_t>(frames, (int64_t)(l1_ + l2_) / (ch_ * bytes_));
        return true;
    }
    int channels() const override { return ch_; }
    int rate() const override { return rate_; }
    int64_t length() const override { return len_; }
    size_t read(float* out, size_t frames) override {
        size_t n = (size_t)std::max<int64_t>(0, std::min<int64_t>((int64_t)frames, len_ - pos_));
        size_t first = (size_t)pos_ * ch_;
        for (size_t i = 0; i < n * ch_; i++) out[i] = sample(first + i);
        pos_ += n;
        return n;
    }
    void seek(int64_t frame) override { pos_ = std::max<int64_t>(0, std::min(frame, len_)); }

private:
    float sample(size_t index) const {
        size_t off = index * bytes_;
        const uint8_t* p = off < l1_ ? (const uint8_t*)p1_ + off : (const uint8_t*)p2_ + (off - l1_);
        switch (fmt_) {
            case FMT_PCM8: return (int8_t)p[0] / 128.0f;
            case FMT_PCM16: return (int16_t)(p[0] | p[1] << 8) / 32768.0f;
            case FMT_PCM24: return (int32_t)((uint32_t)p[0] << 8 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 24) / 2147483648.0f;
            case FMT_PCM32: return (int32_t)((uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24) / 2147483648.0f;
            default: {
                float f;
                memcpy(&f, p, 4);
                return f;
            }
        }
    }
    FMOD_SOUND* snd_ = nullptr;
    void *p1_ = nullptr, *p2_ = nullptr;
    unsigned l1_ = 0, l2_ = 0;
    int ch_ = 0, rate_ = 0, fmt_ = 0, bytes_ = 0;
    int64_t len_ = 0, pos_ = 0;
};

// The FMOD OPENUSER stream behind one programmer instrument: the sum of its parts.
struct Mixer {
    std::vector<std::unique_ptr<PcmSource>> parts;
    int channels = 2, rate = 48000;
    int64_t length = 0;  // frames
    std::mutex mu;
    std::vector<float> tmp;
};

FMOD_RESULT __stdcall mixer_read(FMOD_SOUND* snd, void* data, unsigned int bytes) {  // FMOD stream thread
    memset(data, 0, bytes);
    void* ud = nullptr;
    F.FMOD5_Sound_GetUserData(snd, &ud);
    auto* m = static_cast<Mixer*>(ud);
    if (!m) return FMOD_OK;
    const int ch = m->channels;
    const size_t frames = bytes / (sizeof(float) * ch);
    float* out = static_cast<float*>(data);
    std::lock_guard<std::mutex> lk(m->mu);
    for (auto& p : m->parts) {
        const int pc = p->channels();
        m->tmp.resize(frames * pc);
        size_t got = p->read(m->tmp.data(), frames);
        const float* in = m->tmp.data();
        for (size_t f = 0; f < got; f++)
            for (int c = 0; c < ch; c++) out[f * ch + c] += in[f * pc + std::min(c, pc - 1)];
    }
    return FMOD_OK;
}

FMOD_RESULT __stdcall mixer_setpos(FMOD_SOUND* snd, int, unsigned int pos, unsigned int postype) {
    void* ud = nullptr;
    F.FMOD5_Sound_GetUserData(snd, &ud);
    auto* m = static_cast<Mixer*>(ud);
    if (!m) return FMOD_OK;
    int64_t frame = pos;
    if (postype == FMOD_TIMEUNIT_MS) frame = (int64_t)pos * m->rate / 1000;
    else if (postype == FMOD_TIMEUNIT_PCMBYTES) frame = pos / (int64_t)(sizeof(float) * m->channels);
    std::lock_guard<std::mutex> lk(m->mu);
    for (auto& p : m->parts) p->seek(frame);
    return FMOD_OK;
}

// ---------------------------------------------------------------------------------------------
// A song's stem sounds (owned by the FMOD event instance; freed when it is destroyed)
// ---------------------------------------------------------------------------------------------

constexpr int kStemSlots = 9;  // SongStem values 0..8
const char* const kStemNames[kStemSlots] = {"backing", "guitar", "bass", "rhythm", "keys", "drums", "vocals", "crowd", "count-in"};

// Diagnostics: song contexts alive (each is freed by its event's DESTROYED callback), sounds handed out.
std::atomic<int> g_live_ctx{0}, g_sounds_handed{0};

struct SongCtx {
    SongCtx() { g_live_ctx++; }
    SongCtx(const SongCtx&) = delete;
    SongCtx& operator=(const SongCtx&) = delete;

    FMOD_SOUND* sounds[kStemSlots] = {};  // programmer sound per SongStem; null = silent
    std::vector<std::unique_ptr<Mixer>> mixers;
    std::vector<std::unique_ptr<std::vector<uint8_t>>> files;  // backing memory of OPENMEMORY_POINT streams
    int64_t length_ms = 0;
    std::string id;

    ~SongCtx() {
        // Streams first: once Sound_Release returns FMOD no longer calls mixer_read.
        for (auto& s : sounds)
            if (s) F.FMOD5_Sound_Release(s), s = nullptr;
        mixers.clear();  // sample sources release their FMOD samples here
        files.clear();
        g_live_ctx--;
    }
};

bool is_opus(const std::vector<uint8_t>& d) {
    if (d.size() < 64 || memcmp(d.data(), "OggS", 4) != 0) return false;
    for (size_t i = 0; i + 8 <= std::min<size_t>(d.size(), 128); i++)
        if (memcmp(d.data() + i, "OpusHead", 8) == 0) return true;
    return false;
}

std::string lower_ext(const std::string& name) {
    size_t dot = name.find_last_of('.');
    std::string e = dot == std::string::npos ? "" : name.substr(dot);
    for (auto& c : e) c = (char)tolower((unsigned char)c);
    return e;
}

// One programmer sound for a stem made of `names` (already filtered to that stem).
FMOD_SOUND* open_stem(FMOD_SYSTEM* core, const st::SongSource& src, const std::vector<std::string>& names, SongCtx& ctx,
                      int64_t& length_ms, std::string& log) {
    std::vector<std::unique_ptr<std::vector<uint8_t>>> data;
    for (auto& n : names) {
        auto d = std::make_unique<std::vector<uint8_t>>();
        if (!src.read(n, *d) || d->empty()) {
            log += " [" + n + ": unreadable]";
            continue;
        }
        data.push_back(std::move(d));
    }
    if (data.empty()) return nullptr;

    // A single non-Opus file: FMOD streams it straight from memory.
    if (data.size() == 1 && !is_opus(*data[0])) {
        FMOD_CREATESOUNDEXINFO ex = {};
        ex.cbsize = sizeof ex;
        ex.length = (unsigned)data[0]->size();
        FMOD_SOUND* s = nullptr;
        FMOD_RESULT r = F.FMOD5_System_CreateSound(core, (const char*)data[0]->data(),
                                                   FMOD_CREATESTREAM | FMOD_OPENMEMORY_POINT | FMOD_ACCURATETIME | FMOD_LOOP_OFF | FMOD_2D, &ex, &s);
        if (r != FMOD_OK || !s) {
            log += " [" + names[0] + ": FMOD error " + std::to_string(r) + "]";
            return nullptr;
        }
        unsigned ms = 0;
        F.FMOD5_Sound_GetLength(s, &ms, FMOD_TIMEUNIT_MS);
        length_ms = ms;
        ctx.files.push_back(std::move(data[0]));
        log += " " + names[0] + " (FMOD stream)";
        return s;
    }

    // Otherwise the mod decodes and mixes: Opus with opus.dll, the rest decoded by FMOD up front.
    auto mixer = std::make_unique<Mixer>();
    for (size_t i = 0; i < data.size(); i++) {
        std::string err;
        std::unique_ptr<PcmSource> part;
        if (is_opus(*data[i])) {
            auto o = std::make_unique<OpusSource>();
            if (o->open(std::move(*data[i]), &err)) part = std::move(o);
        } else {
            auto smp = std::make_unique<SampleSource>();
            if (smp->open(core, *data[i], &err)) part = std::move(smp);
        }
        if (!part) {
            log += " [" + names[i] + ": " + err + "]";
            continue;
        }
        if (!mixer->parts.empty() && part->rate() != mixer->rate) {
            log += " [" + names[i] + ": sample rate " + std::to_string(part->rate()) + " differs from the other parts, left out]";
            continue;
        }
        if (mixer->parts.empty()) mixer->rate = part->rate(), mixer->channels = 1;
        mixer->channels = std::min(2, std::max(mixer->channels, part->channels()));
        mixer->length = std::max(mixer->length, part->length());
        log += " " + names[i];
        mixer->parts.push_back(std::move(part));
    }
    if (mixer->parts.empty()) return nullptr;
    mixer->tmp.reserve((size_t)mixer->rate * 2);

    FMOD_CREATESOUNDEXINFO ex = {};
    ex.cbsize = sizeof ex;
    ex.length = (unsigned)std::min<uint64_t>((uint64_t)mixer->length * mixer->channels * sizeof(float), 0xFFFFFFF0ull);
    ex.numchannels = mixer->channels;
    ex.defaultfrequency = mixer->rate;
    ex.format = FMT_PCMFLOAT;
    ex.pcmreadcallback = mixer_read;
    ex.pcmsetposcallback = mixer_setpos;
    ex.userdata = mixer.get();
    FMOD_SOUND* s = nullptr;
    FMOD_RESULT r = F.FMOD5_System_CreateSound(core, nullptr, FMOD_OPENUSER | FMOD_CREATESTREAM | FMOD_LOOP_OFF | FMOD_2D, &ex, &s);
    if (r != FMOD_OK || !s) {
        log += " [stream: FMOD error " + std::to_string(r) + "]";
        return nullptr;
    }
    length_ms = mixer->length * 1000 / mixer->rate;
    ctx.mixers.push_back(std::move(mixer));
    return s;
}

// Opens every stem the game wants (excluded: bit per SongStem). Runs on the loading thread.
bool open_song(FMOD_SYSTEM* core, const registry::Song& song, unsigned excluded, SongCtx& ctx, std::string* err) {
    auto src = st::open_song_source(song.meta.path, err);
    if (!src) return false;
    std::vector<std::string> by_stem[kStemSlots];
    for (auto& a : song.meta.audio) by_stem[(int)a.stem].push_back(a.name);
    int opened = 0;
    std::string log;
    for (int stem = 0; stem <= 6; stem++) {  // backing..vocals; crowd has no instrument, count-in stays silent
        if (by_stem[stem].empty() || (excluded & (1u << stem))) continue;
        int64_t len = 0;
        log += std::string(" | ") + kStemNames[stem] + ":";
        ctx.sounds[stem] = open_stem(core, *src, by_stem[stem], ctx, len, log);
        if (!ctx.sounds[stem]) continue;
        ctx.length_ms = std::max(ctx.length_ms, len);
        opened++;
    }
    LOG("audio %s:%s", song.meta.id.c_str(), log.c_str());
    if (!opened && err) *err = "no playable audio";
    return opened > 0 || excluded != 0;  // everything excluded is fine (silent preview, say)
}

int instrument_to_stem(const char* name) {
    static const struct { const char* n; int s; } map[] = {{"BackingTrack", 0}, {"Guitar", 1}, {"Bass", 2}, {"Rhythm", 3},
                                                             {"Keys", 4},         {"Drums", 5},  {"Vocals", 6}, {"CountIn", 8}};
    for (auto& e : map)
        if (name && strcmp(name, e.n) == 0) return e.s;
    return -1;
}

// Studio event callback (FMOD Studio thread): hand out the stem sounds; free everything on destroy.
FMOD_RESULT __stdcall song_event_cb(unsigned int type, FMOD_STUDIO_EVENTINSTANCE* ev, void* params) {
    void* ud = nullptr;
    F.FMOD_Studio_EventInstance_GetUserData(ev, &ud);
    auto* ctx = static_cast<SongCtx*>(ud);
    if (!ctx) return FMOD_OK;
    if (type == CB_CREATE_PROGRAMMER_SOUND) {
        // Sent when the event starts and again after every seek: the same stream each time (FMOD
        // stops the old instrument instance and seeks the stream for the new one).
        auto* p = static_cast<ProgrammerSoundProps*>(params);
        int stem = instrument_to_stem(p->name);
        if (stem >= 0 && ctx->sounds[stem]) {
            p->sound = ctx->sounds[stem];
            p->subsoundIndex = -1;
            g_sounds_handed++;
        }
    } else if (type == CB_DESTROYED) {
        F.FMOD_Studio_EventInstance_SetUserData(ev, nullptr);
        delete ctx;
    }
    return FMOD_OK;
}

// ---------------------------------------------------------------------------------------------
// BankSongAudio.Load
// ---------------------------------------------------------------------------------------------

const MethodSpec kLoad{"RebirthClient.Common.Audio", "BankSongAudio", "Load", 4, nullptr, 0x4A0F1A0};
const MethodSpec kWaitTillReady{"RebirthClient.Common.Audio", "FMODExtensions", "waitTillReady", 3, "EventInstance", 0x4A10EB0};
const MethodSpec kGetStudio{"FMODUnity", "RuntimeManager", "get_StudioSystem", 0, nullptr, 0x111B5E0};
const MethodSpec kSongAudioCtor{"RebirthClient.Common.Audio", "SongAudio", ".ctor", 4, nullptr, 0x4A1DE00};

using Load_t = void* (*)(void*, float, U, Il2CppArray*, MI);
using WaitTillReady_t = bool (*)(FMOD_STUDIO_EVENTINSTANCE*, U, float, MI);
using GetStudio_t = FMOD_STUDIO_SYSTEM* (*)(MI);
using SongAudioCtor_t = void (*)(void*, FMOD_STUDIO_EVENTINSTANCE*, Il2CppString*, int32_t, float, MI);

Load_t o_Load;
WaitTillReady_t g_wait_ready;
GetStudio_t g_get_studio;
SongAudioCtor_t g_song_audio_ctor;
Il2CppClass* g_song_audio_class;
int g_song_length_off = -1;  // SongEntry._song.SongLength (Int64, ms)

// The game's song event with ctx's sounds behind its programmer instruments, started paused, as
// SongAudio.CreateEventInstance does. The event owns ctx from here on (freed when it is destroyed).
FMOD_STUDIO_EVENTINSTANCE* start_event(FMOD_STUDIO_SYSTEM* studio, std::unique_ptr<SongCtx> ctx) {
    FMOD_STUDIO_EVENTDESCRIPTION* desc = nullptr;
    FMOD_STUDIO_EVENTINSTANCE* inst = nullptr;
    FMOD_RESULT r = F.FMOD_Studio_System_GetEvent(studio, "event:/Music/SongInstance", &desc);
    if (r == FMOD_OK) r = F.FMOD_Studio_EventDescription_CreateInstance(desc, &inst);
    if (r != FMOD_OK || !inst) {
        LOG("audio: cannot create the song event (FMOD error %d)", r);
        return nullptr;  // ctx goes with its sounds
    }
    F.FMOD_Studio_EventInstance_SetUserData(inst, ctx.get());
    F.FMOD_Studio_EventInstance_SetCallback(inst, song_event_cb, CB_DESTROYED | CB_CREATE_PROGRAMMER_SOUND | CB_DESTROY_PROGRAMMER_SOUND);
    F.FMOD_Studio_EventInstance_SetPaused(inst, 1);
    F.FMOD_Studio_EventInstance_Start(inst);
    F.FMOD_Studio_EventInstance_Release(inst);
    ctx.release();
    F.FMOD_Studio_System_FlushCommands(studio);  // runs the CREATE_PROGRAMMER_SOUND callbacks
    return inst;
}

void* load_custom(registry::Song& s, void* entry, float speed, U ct, Il2CppArray* excluded) {
    auto t0 = std::chrono::steady_clock::now();
    unsigned mask = 0;
    for (uintptr_t i = 0, n = il2cpp::array_length(excluded); i < n; i++) mask |= 1u << (il2cpp::array_data<int32_t>(excluded)[i] & 31);
    if (!bind_fmod()) return nullptr;
    FMOD_STUDIO_SYSTEM* studio = g_get_studio(nullptr);
    FMOD_SYSTEM* core = nullptr;
    if (!studio || F.FMOD_Studio_System_GetCoreSystem(studio, &core) != FMOD_OK || !core) {
        LOG("audio: no FMOD system");
        return nullptr;
    }
    auto ctx = std::make_unique<SongCtx>();
    ctx->id = s.meta.id;
    std::string err;
    if (!open_song(core, s, mask, *ctx, &err)) {
        LOG("audio for %s (%s - %s) failed: %s", s.meta.id.c_str(), s.meta.artist.c_str(), s.meta.name.c_str(), err.c_str());
        return nullptr;
    }
    // The song lasts as long as its longest stem, or song_length if that is longer.
    int64_t& entry_len = il2cpp::at<int64_t>(entry, g_song_length_off);
    const int64_t length = std::max(entry_len, ctx->length_ms);
    FMOD_STUDIO_EVENTINSTANCE* inst = start_event(studio, std::move(ctx));
    if (!inst) return nullptr;
    if (length != entry_len) entry_len = length;  // plain Int64 field: progress bar and end of song agree
    if (!g_wait_ready(inst, ct, 0.25f, nullptr)) {  // the game's own wait: handles cancellation and logs
        LOG("audio for %s: the event did not start (cancelled or timed out)", s.meta.id.c_str());
        F.FMOD_Studio_EventInstance_Stop(inst, kStopImmediate);
        F.FMOD_Studio_System_FlushCommands(studio);
        return nullptr;
    }
    void* audio = il2cpp::object_new(g_song_audio_class);
    g_song_audio_ctor(audio, inst, game::entry_id(entry), (int32_t)length, speed, nullptr);
    LOG("audio for %s ready: %.1f s, speed %.2f, built in %.0f ms (%d song audio alive)", s.meta.id.c_str(), length / 1000.0, speed,
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count(), g_live_ctx.load());
    return audio;
}

void* hk_Load(void* song, float speed, U ct, Il2CppArray* excluded, MI mi) {
    registry::Song* s = registry::find(game::entry_id(song));
    if (!s) return o_Load(song, speed, ct, excluded, mi);
    try {
        return load_custom(*s, song, speed, ct, excluded);
    } catch (const std::exception& e) {
        LOG("audio for %s failed: %s", s->meta.id.c_str(), e.what());
        return nullptr;  // the game shows "Failed to load audio" and returns to the menu
    }
}

}  // namespace

bool install() {
    g_wait_ready = (WaitTillReady_t)game::resolve_ptr(kWaitTillReady);
    g_get_studio = (GetStudio_t)game::resolve_ptr(kGetStudio);
    g_song_audio_ctor = (SongAudioCtor_t)game::resolve_ptr(kSongAudioCtor);
    g_song_audio_class = game::find_class("RebirthClient.Common.Audio", "SongAudio");
    Il2CppClass* entry = game::find_class("RebirthCommon.Song", "SongEntry");
    Il2CppClass* info = game::find_class("RebirthCommon.Song", "SongInfo");
    int song_off = game::field(entry, "_song"), len_off = game::field(info, "SongLength");
    // SongInfo is a struct embedded in SongEntry; its own field offsets count an object header.
    if (song_off >= 0 && len_off >= 0) g_song_length_off = song_off + len_off - 0x10;
    if (!g_wait_ready || !g_get_studio || !g_song_audio_ctor || !g_song_audio_class || g_song_length_off < 0) {
        LOG("audio hooks: game types not found");
        return false;
    }
    if (g_song_length_off != 0x88) LOG("note: SongEntry song length at +0x%X (v0.4: +0x88)", g_song_length_off);
    bool ok = game::hook(kLoad, &hk_Load, &o_Load);
    LOG(ok ? "audio hooks installed" : "audio hooks FAILED");
    return ok;
}

bool test_stems(void* core_ptr, registry::Song& song) {
    auto* core = static_cast<FMOD_SYSTEM*>(core_ptr);
    if (!bind_fmod()) return false;
    SongCtx ctx;
    std::string err;
    if (!open_song(core, song, 0, ctx, &err)) {
        LOG("test: %s", err.c_str());
        return false;
    }
    FMOD_CHANNELGROUP* master = nullptr;
    FMOD_DSP* head = nullptr;
    F.FMOD5_System_GetMasterChannelGroup(core, &master);
    if (master) F.FMOD5_ChannelGroup_GetDSP(master, 0, &head);
    if (head) F.FMOD5_DSP_SetMeteringEnabled(head, 0, 1);
    // NRT output: one mix per update. The sleeps let FMOD's stream thread decode ahead.
    auto run = [&](int updates, float& rms) {
        for (int i = 0; i < updates; i++) {
            F.FMOD5_System_Update(core);
            Sleep(1);
            FMOD_DSP_METERING_INFO out = {};
            if (head && F.FMOD5_DSP_GetMeteringInfo(head, nullptr, &out) == FMOD_OK)
                for (int c = 0; c < out.numchannels && c < 32; c++) rms = std::max(rms, out.rmslevel[c]);
        }
    };
    bool ok = true;
    for (int stem = 0; stem < kStemSlots; stem++) {
        if (!ctx.sounds[stem]) continue;
        FMOD_CHANNEL* ch = nullptr;
        if (F.FMOD5_System_PlaySound(core, ctx.sounds[stem], nullptr, 0, &ch) != FMOD_OK) {
            LOG("test: %s: cannot play", kStemNames[stem]);
            ok = false;
            continue;
        }
        // Play from the start, then seek to a few points: every position must land where asked, and
        // the stem must be audible somewhere (a part can be silent for minutes, vocals especially).
        std::string report;
        bool good = true;
        float loudest = 0;
        const double points[] = {0.0, 0.3, 0.5, 0.7};
        for (double frac : points) {
            unsigned target = (unsigned)(ctx.length_ms * frac);
            if (frac > 0) F.FMOD5_Channel_SetPosition(ch, target, FMOD_TIMEUNIT_MS);
            float rms = 0;
            unsigned pos = 0;
            run(150, rms);  // about 3 s of audio
            F.FMOD5_Channel_GetPosition(ch, &pos, FMOD_TIMEUNIT_MS);
            good = good && pos > target + 1000 && pos < target + 6000;
            loudest = std::max(loudest, rms);
            char buf[64];
            snprintf(buf, sizeof buf, " %u->%u ms (rms %.3f)", target, pos, rms);
            report += buf;
        }
        int playing = 0;
        F.FMOD5_Channel_IsPlaying(ch, &playing);
        F.FMOD5_Channel_Stop(ch);
        F.FMOD5_System_Update(core);
        good = good && playing && loudest > 0.001f;
        ok = ok && good;
        LOG("test: %-8s%s: %s", kStemNames[stem], report.c_str(), good ? "ok" : "FAIL");
    }
    LOG("test: song length from stems %.1f s (song.ini %.1f s)", ctx.length_ms / 1000.0, song.meta.length_ms / 1000.0);
    return ok;
}

bool test_event(void* studio_ptr, registry::Song& song) {
    auto* studio = static_cast<FMOD_STUDIO_SYSTEM*>(studio_ptr);
    if (!bind_fmod()) return false;
    FMOD_SYSTEM* core = nullptr;
    F.FMOD_Studio_System_GetCoreSystem(studio, &core);
    auto ctx = std::make_unique<SongCtx>();
    std::string err;
    if (!open_song(core, song, 0, *ctx, &err)) {
        LOG("test: %s", err.c_str());
        return false;
    }
    int stems = 0;
    for (auto* s : ctx->sounds) stems += s != nullptr;
    const int length = (int)ctx->length_ms;
    const int handed0 = g_sounds_handed;
    FMOD_STUDIO_EVENTINSTANCE* inst = start_event(studio, std::move(ctx));
    if (!inst) return false;

    FMOD_CHANNELGROUP* master = nullptr;
    FMOD_DSP* head = nullptr;
    F.FMOD5_System_GetMasterChannelGroup(core, &master);
    if (master) F.FMOD5_ChannelGroup_GetDSP(master, 0, &head);
    if (head) F.FMOD5_DSP_SetMeteringEnabled(head, 0, 1);
    auto run = [&](int ms, float* rms) {  // what the game's main loop does: Studio update every frame
        for (auto t0 = GetTickCount64(); GetTickCount64() - t0 < (ULONGLONG)ms;) {
            F.FMOD_Studio_System_Update(studio);
            Sleep(16);
            FMOD_DSP_METERING_INFO out = {};
            if (rms && head && F.FMOD5_DSP_GetMeteringInfo(head, nullptr, &out) == FMOD_OK)
                for (int c = 0; c < out.numchannels && c < 32; c++) *rms = std::max(*rms, out.rmslevel[c]);
        }
    };
    // waitTillReady: PLAYING (0) while still paused
    int state = -1;
    auto t0 = GetTickCount64();
    while (state != 0 && GetTickCount64() - t0 < 2000) {
        run(16, nullptr);
        F.FMOD_Studio_EventInstance_GetPlaybackState(inst, &state);
    }
    const int handed_start = g_sounds_handed - handed0;
    bool ok = state == 0;
    LOG("test: event ready after %llu ms (state %d), %d of %d stems handed to FMOD", GetTickCount64() - t0, state, handed_start, stems);
    ok = ok && handed_start == stems;

    F.FMOD_Studio_EventInstance_SetPaused(inst, 0);
    float rms0 = 0, rms1 = 0;
    int pos0 = 0, pos1 = 0;
    run(3000, &rms0);
    F.FMOD_Studio_EventInstance_GetTimelinePosition(inst, &pos0);
    const int target = length / 2;
    F.FMOD_Studio_EventInstance_SetTimelinePosition(inst, target);
    run(3000, &rms1);
    F.FMOD_Studio_EventInstance_GetTimelinePosition(inst, &pos1);
    const int handed_seek = g_sounds_handed - handed0 - handed_start;
    LOG("test: played 0 -> %d ms (rms %.3f); seek to %d -> %d ms (rms %.3f), %d stems handed again", pos0, rms0, target, pos1, rms1,
        handed_seek);
    ok = ok && pos0 > 2000 && pos0 < 4500 && pos1 > target + 2000 && pos1 < target + 4500 && rms1 > 0.001f && handed_seek == stems;

    F.FMOD_Studio_EventInstance_Stop(inst, kStopImmediate);
    F.FMOD_Studio_System_FlushCommands(studio);
    run(200, nullptr);
    LOG("test: after stop: %d song contexts alive", g_live_ctx.load());
    ok = ok && g_live_ctx == 0;
    LOG("test: event %s", ok ? "ok" : "FAIL");
    return ok;
}

}  // namespace audio
