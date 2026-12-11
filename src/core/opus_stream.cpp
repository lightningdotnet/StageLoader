#include "opus_stream.h"

#define NOMINMAX
#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace st {
namespace {

using ms_create_t = void* (*)(int32_t fs, int channels, int streams, int coupled, const unsigned char* mapping, int* error);
using ms_decode_float_t = int (*)(void* st, const unsigned char* data, int32_t len, float* pcm, int frame_size, int decode_fec);
using ms_ctl_t = int (*)(void* st, int request, ...);
using ms_destroy_t = void (*)(void* st);
using packet_nb_samples_t = int (*)(const unsigned char* packet, int32_t len, int32_t fs);

struct OpusApi {
    ms_create_t create = nullptr;
    ms_decode_float_t decode = nullptr;
    ms_ctl_t ctl = nullptr;
    ms_destroy_t destroy = nullptr;
    packet_nb_samples_t nb_samples = nullptr;
    bool ok() const { return create && decode && ctl && destroy && nb_samples; }
};

OpusApi& api() {
    static OpusApi a;
    return a;
}

bool load_api(const std::wstring& dir) {
    OpusApi& a = api();
    if (a.ok()) return true;
    HMODULE h = GetModuleHandleW(L"opus.dll");
    if (!h && !dir.empty()) h = LoadLibraryExW((dir + L"\\opus.dll").c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!h) h = LoadLibraryW(L"opus.dll");
    if (!h) return false;
    a.create = (ms_create_t)GetProcAddress(h, "opus_multistream_decoder_create");
    a.decode = (ms_decode_float_t)GetProcAddress(h, "opus_multistream_decode_float");
    a.ctl = (ms_ctl_t)GetProcAddress(h, "opus_multistream_decoder_ctl");
    a.destroy = (ms_destroy_t)GetProcAddress(h, "opus_multistream_decoder_destroy");
    a.nb_samples = (packet_nb_samples_t)GetProcAddress(h, "opus_packet_get_nb_samples");
    return a.ok();
}

constexpr int OPUS_RESET_STATE = 4028;
constexpr int kMaxFrame = 5760;      // 120 ms at 48 kHz
// Seek pre-roll. RFC 7845 suggests 80 ms, but measured on real .sng files the decoder only becomes
// bit-exact with a linear decode after ~500 ms (CELT carries energy prediction across frames).
int kPreroll = 24000;

uint16_t rd16(const uint8_t* p) { return uint16_t(p[0] | (p[1] << 8)); }
uint32_t rd32(const uint8_t* p) { return uint32_t(p[0] | (p[1] << 8) | (p[2] << 16) | (uint32_t(p[3]) << 24)); }

}  // namespace

OggOpusStream::~OggOpusStream() {
    if (dec_) api().destroy(dec_);
}

bool OggOpusStream::open(std::vector<uint8_t> file, const std::wstring& opus_dll_dir, std::string* err) {
    auto fail = [&](const char* m) { if (err) *err = m; return false; };
    if (!load_api(opus_dll_dir)) return fail("opus.dll not available");

    // Demux the first logical stream: reassemble packets, remember the last granule position.
    std::vector<std::pair<uint32_t, uint32_t>> raw;  // (offset, size) in data_
    uint32_t serial = 0;
    bool have_serial = false, in_packet = false;
    int64_t last_granule = -1;
    size_t p = 0;
    data_.reserve(file.size());
    while (p + 27 <= file.size()) {
        if (memcmp(&file[p], "OggS", 4) != 0) {  // resync
            p++;
            continue;
        }
        const uint8_t* h = &file[p];
        uint8_t nseg = h[26];
        if (p + 27 + nseg > file.size()) break;
        uint32_t page_serial = rd32(h + 14);
        int64_t granule = (int64_t)(uint64_t(rd32(h + 6)) | (uint64_t(rd32(h + 10)) << 32));
        const uint8_t* lace = h + 27;
        size_t body = 0;
        for (int i = 0; i < nseg; i++) body += lace[i];
        size_t data_at = p + 27 + nseg;
        if (data_at + body > file.size()) break;
        if (!have_serial) { serial = page_serial; have_serial = true; }
        if (page_serial == serial) {
            bool continued = (h[5] & 1) != 0;
            if (!continued && in_packet) in_packet = false;  // drop an unterminated packet
            size_t q = data_at;
            for (int i = 0; i < nseg; i++) {
                if (!in_packet) {
                    raw.push_back({(uint32_t)data_.size(), 0});
                    in_packet = true;
                }
                data_.insert(data_.end(), file.begin() + q, file.begin() + q + lace[i]);
                raw.back().second += lace[i];
                q += lace[i];
                if (lace[i] < 255) in_packet = false;
            }
            if (granule != -1) last_granule = granule;
        }
        p = data_at + body;
    }
    file.clear();
    file.shrink_to_fit();
    if (raw.size() < 3) return fail("not an Ogg Opus stream");

    const uint8_t* head = &data_[raw[0].first];
    if (raw[0].second < 19 || memcmp(head, "OpusHead", 8) != 0) return fail("missing OpusHead");
    channels_ = head[9];
    pre_skip_ = rd16(head + 10);
    int16_t gain_q8 = (int16_t)rd16(head + 16);
    gain_ = (float)std::pow(10.0, gain_q8 / (20.0 * 256.0));
    int family = head[18];
    int streams = 1, coupled = channels_ == 2 ? 1 : 0;
    unsigned char mapping[255] = {0, 1};
    if (family != 0) {
        if (raw[0].second < 21u + channels_) return fail("bad channel mapping");
        streams = head[19];
        coupled = head[20];
        memcpy(mapping, head + 21, channels_);
    } else if (channels_ < 1 || channels_ > 2) {
        return fail("bad channel count");
    }
    int e = 0;
    dec_ = api().create(kRate, channels_, streams, coupled, mapping, &e);
    if (!dec_ || e != 0) return fail("opus decoder create failed");

    // raw[1] is OpusTags; the rest are audio packets.
    int64_t start = 0;
    for (size_t i = 2; i < raw.size(); i++) {
        if (raw[i].second == 0) continue;
        int n = api().nb_samples(&data_[raw[i].first], (int32_t)raw[i].second, kRate);
        if (n <= 0) continue;
        packets_.push_back({raw[i].first, raw[i].second, start});
        start += n;
    }
    int64_t total = last_granule > 0 ? std::min<int64_t>(last_granule, start) : start;
    length_ = std::max<int64_t>(0, total - pre_skip_);
    buf_.reserve((size_t)kMaxFrame * channels_);
    return seek(0);
}

bool OggOpusStream::decode_next() {
    if (next_ >= packets_.size()) return false;
    const Packet& pk = packets_[next_++];
    buf_.resize((size_t)kMaxFrame * channels_);
    int n = api().decode(dec_, &data_[pk.offset], (int32_t)pk.size, buf_.data(), kMaxFrame, 0);
    if (n < 0) n = 0;  // corrupt packet: emit nothing
    buf_.resize((size_t)n * channels_);
    if (gain_ != 1.0f)
        for (auto& s : buf_) s *= gain_;
    buf_off_ = 0;
    buf_start_ = pk.start - pre_skip_;
    return true;
}

bool OggOpusStream::seek(int64_t sample) {
    sample = std::clamp<int64_t>(sample, 0, length_);
    // Decoder sample index we want, minus pre-roll so the decoder converges.
    int64_t want = sample + pre_skip_;
    int64_t from = std::max<int64_t>(0, want - kPreroll);
    size_t lo = 0, hi = packets_.size();
    while (lo + 1 < hi) {
        size_t mid = (lo + hi) / 2;
        if (packets_[mid].start <= from) lo = mid; else hi = mid;
    }
    api().ctl(dec_, OPUS_RESET_STATE);
    next_ = lo;
    buf_.clear();
    buf_off_ = 0;
    buf_start_ = packets_.empty() ? 0 : packets_[lo].start - pre_skip_;
    // Decode forward, discarding output before `sample`.
    while (true) {
        size_t frames = buf_.size() / (channels_ ? channels_ : 1);
        if (buf_start_ + (int64_t)frames > sample) {
            buf_off_ = (size_t)std::max<int64_t>(0, sample - buf_start_);
            break;
        }
        if (!decode_next()) { buf_.clear(); buf_off_ = 0; break; }
    }
    pos_ = sample;
    return true;
}

size_t OggOpusStream::read(float* out, size_t frames) {
    size_t done = 0;
    while (done < frames && pos_ < length_) {
        size_t avail = buf_.size() / channels_ - buf_off_;
        if (avail == 0) {
            if (!decode_next()) break;
            // Skip samples before output position 0 (pre-skip) or already consumed.
            if (buf_start_ < pos_) buf_off_ = (size_t)std::min<int64_t>(pos_ - buf_start_, (int64_t)(buf_.size() / channels_));
            continue;
        }
        size_t n = std::min<size_t>({avail, frames - done, (size_t)(length_ - pos_)});
        memcpy(out + done * channels_, &buf_[buf_off_ * channels_], n * channels_ * sizeof(float));
        buf_off_ += n;
        done += n;
        pos_ += n;
    }
    return done;
}

}  // namespace st

namespace st {
void OggOpusStream::set_preroll(int samples) { kPreroll = samples; }
}  // namespace st
