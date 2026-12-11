// Streaming Ogg Opus decoder backed by the game's own opus.dll (libopus).
// Keeps the compressed file in memory, decodes on demand, supports sample-accurate seeking.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace st {

class OggOpusStream {
public:
    static constexpr int kRate = 48000;

    OggOpusStream() = default;
    ~OggOpusStream();
    OggOpusStream(const OggOpusStream&) = delete;
    OggOpusStream& operator=(const OggOpusStream&) = delete;

    // Takes ownership of the file bytes. opus_dll_dir: folder holding opus.dll (empty = already loaded).
    bool open(std::vector<uint8_t> file, const std::wstring& opus_dll_dir, std::string* err);

    int channels() const { return channels_; }
    int64_t length() const { return length_; }  // samples per channel after pre-skip / end trim
    int64_t position() const { return pos_; }

    // Reads up to `frames` interleaved float frames; returns frames produced (0 at end of stream).
    size_t read(float* out, size_t frames);
    bool seek(int64_t sample);
    static void set_preroll(int samples);  // tests only

private:
    struct Packet { uint32_t offset, size; int64_t start; };  // start: decoder sample index of first sample
    bool decode_next();  // decodes packets_[next_] into buf_

    std::vector<uint8_t> data_;    // reassembled packet bytes
    std::vector<Packet> packets_;  // audio packets only
    void* dec_ = nullptr;          // OpusMSDecoder*
    int channels_ = 0;
    int pre_skip_ = 0;
    float gain_ = 1.0f;
    int64_t length_ = 0;
    int64_t pos_ = 0;              // output position (samples per channel)
    size_t next_ = 0;              // next packet to decode
    std::vector<float> buf_;       // decoded frames not yet returned
    size_t buf_off_ = 0;           // frames already consumed from buf_
    int64_t buf_start_ = 0;        // output sample index of buf_[0]
};

}  // namespace st
