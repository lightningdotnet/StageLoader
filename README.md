# StageLoader

Loads custom songs into Stage Tour. Takes Clone Hero songs, either `.sng` files or folders with `song.ini` and `notes.mid` or `notes.chart`.

Early version, so expect bugs.

## Install

1. Copy `version.dll` into the game folder, next to `StageTour.exe` (in Steam: right-click Stage Tour, Manage, Browse local files).
2. Run the game once. This creates a `StageLoader` folder.
3. Put songs in `StageLoader\Songs`. To use an existing Clone Hero library, add a line like `folder = D:\Clone Hero\Songs` to `StageLoader\config.ini`.

Songs show up in the music library under Custom Songs. They're kept out of leaderboards, online multiplayer, achievements and stats.

If something doesn't load, check `StageLoader\log.txt`. To uninstall, delete `version.dll`.

Not done yet: album art, gamepad charts, lip sync, crowd audio, the song.ini `delay` setting, saving scores.

## Building

Run `build.cmd` (needs Visual Studio 2022 or newer with C++). Output goes to `build\`.

Made for Stage Tour v0.4 on Steam. If a game update breaks it, it switches itself off and logs why. Not affiliated with RedOctane Games.
