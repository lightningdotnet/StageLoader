// Song sources: Clone Hero .sng packages (SNGPKG v1) and loose song folders (song.ini + files).
#pragma once
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace st {

// Case-insensitive key/value metadata (song.ini [song] section or the SNG metadata block).
class Metadata {
public:
    void set(const std::string& key, const std::string& value);
    bool has(const std::string& key) const;
    std::string get(const std::string& key, const std::string& def = "") const;
    int64_t get_int(const std::string& key, int64_t def) const;
    double get_double(const std::string& key, double def) const;
    bool get_bool(const std::string& key, bool def) const;
    const std::map<std::string, std::string>& all() const { return kv_; }
private:
    std::map<std::string, std::string> kv_;  // keys stored lower-case
};

class SongSource {
public:
    virtual ~SongSource() = default;
    virtual const Metadata& metadata() const = 0;
    // File names inside the song (no directories), as stored.
    virtual std::vector<std::string> files() const = 0;
    // Case-insensitive lookup; returns false if missing or unreadable.
    virtual bool read(const std::string& name, std::vector<uint8_t>& out) const = 0;
    virtual bool exists(const std::string& name) const = 0;
    // Stable identity for caching (path + size + mtime).
    virtual std::wstring path() const = 0;
};

// Opens a .sng file or a folder containing song.ini. Returns nullptr and sets err on failure.
std::unique_ptr<SongSource> open_song_source(const std::wstring& path, std::string* err);

}  // namespace st
