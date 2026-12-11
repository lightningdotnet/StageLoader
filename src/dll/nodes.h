// Serves custom songs through the game's own SongNode pipeline:
//  - SongManager.GetSongNode returns a mod-made stub SongNode for custom IDs (official IDs untouched);
//  - SongNode.LoadChart on a stub hands an STSG container with the compiled chart to the game's own
//    static loader (SongFile.ReadHeader -> Chart.LoadCompiled);
//  - SongNode.LoadLipSync on a stub returns null, which the game replaces with empty lip sync.
#pragma once

namespace registry {
struct Song;
}

namespace nodes {

bool install();

// The SongNode object for a custom song (created on first use). Null on failure.
void* node_for(registry::Song& s);

// Tests only: runs the hooked SongNode.LoadChart path for a song and returns the game's Chart.
void* chart_for_test(registry::Song& s);

}  // namespace nodes
