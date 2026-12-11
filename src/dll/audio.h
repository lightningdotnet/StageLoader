// Custom song audio. BankSongAudio.Load is the game's single entry point for song audio (gameplay
// and the library preview). For a custom song the mod builds the same FMOD Studio event the game uses
// ("event:/Music/SongInstance", one programmer instrument per stem) with its own stem sounds, and
// returns a real SongAudio around it, so the game's speed, pitch, seeking and muting all work as for
// official songs.
//
// Stems: Opus is decoded with the game's opus.dll; other formats are decoded by FMOD itself. A stem
// made of several files (drums_1..4, vocals_1..2) is mixed by the mod. The crowd track is not used
// (the event has no crowd instrument) and the count-in stays silent.
#pragma once
#include <string>

namespace registry {
struct Song;
}

namespace audio {

bool install();

// Tests only (modhost): opens every stem of a song on the given FMOD core system and plays it with
// the NOSOUND_NRT output, checking that each one produces audio and seeks.
bool test_stems(void* fmod_core_system, registry::Song& song);

// Tests only (modhost): the game's song event with the song's stems on a Studio system that has the
// game's banks loaded: programmer sounds at start and after a seek, audible output, and cleanup.
bool test_event(void* fmod_studio_system, registry::Song& song);

}  // namespace audio
