// Custom songs in the game's song library.
//
// The songs are found by a background scan (started at startup, so it overlaps the game's own boot)
// and handed to the game's own manifest loader, SongContainer.LoadManifest, one song per call: the
// game then builds the SongEntry objects, genres, sort sections and filters exactly as for official
// songs. Rules that keep a bad custom song from emptying the whole library:
//  - IDs are unique and never collide with official ones;
//  - every genre is canonicalised by its search string against the genres already known, so two
//    spellings of one genre never reach SortByGenre's SortedDictionary.Add;
//  - every manifest carries a "Genres" scope, so each song has at least one genre filter;
//  - each call is wrapped in a C++ catch, and one song failing only drops that song.
// Campaign song pools never pick custom songs, and mod-added genre headers get readable names.
#pragma once
#include <string>
#include <vector>

namespace songlib {

bool install();

// Starts the background scan: <game>\StageLoader\Songs, the folders in StageLoader\config.ini,
// and any extra folders given (tests).
void start_scan(const std::vector<std::wstring>& extra_folders = {});

// Tests only: builds a library the way SongContainer.LoadSongs does (an "official" manifest with
// the given genres, then the custom songs), runs SortEntries and reports what the game made of it.
bool test_library(const std::vector<std::string>& official_genres);

}  // namespace songlib
