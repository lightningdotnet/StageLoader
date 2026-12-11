// Keeps custom songs away from everything online: score stream, leaderboards, rooms, Steam
// achievements and the campaign pool.
#pragma once

namespace online {

// Installs every safety hook. All-or-nothing: false means custom songs must not be injected.
bool install();

// True while a custom song is the current gameplay song (set when players spawn).
bool custom_song_active();

}  // namespace online
