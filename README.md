# DOOM for macOS and Linux (id Software GPL source)

Native macOS (Apple Silicon / x86_64) and Linux (x86_64 / aarch64) port of the
original DOOM source code released by id Software under the GPL
(https://github.com/id-Software/DOOM, commit a77dfb9: linuxdoom-1.10). The game
code in `DOOM/linuxdoom-1.10/` is unchanged except for 64-bit and compiler fixes;
the new platform layer lives in `DOOM/linuxdoom-1.10/sdl/` (SDL2 video, input,
sound, MIDI music) and is shared by both systems.

## Requirements

macOS:

    brew install sdl2

Linux (Debian/Ubuntu; gcc or clang):

    sudo apt install build-essential libsdl2-dev libsdl2-mixer-dev zlib1g-dev

Music on Linux goes through SDL2_mixer and needs a General MIDI SoundFont, e.g.
`sudo apt install fluid-soundfont-gm`. On macOS it uses the system's built-in synth.

## Game data (not included)

The game data is copyrighted and not part of this repository. Copy the IWAD from
your own copy of DOOM (`doom1.wad`, `doom.wad`, `doomu.wad`, `doom2.wad`, ...) into
`data/`:

    make data                         # from ~/Games/DOOM
    make data GAMEDIR=/path/to/DOOM

The shareware `DOOM1.WAD` (episode 1) is freely redistributable and works too.
Never commit any of it.

## Build and run

    make        # builds DOOM/linuxdoom-1.10/build-<os>/doom
    make run    # builds if needed and starts the game (ARGS="-warp 1 1 -skill 4")
    ./run.sh    # same as make run; extra args go to the game

The game runs in `data/` (config, savegames). Alt/Cmd+Enter toggles fullscreen,
Cmd+Q quits on macOS, `-1`..`-4` or `-scale N` set the window size,
`-nosound`/`-nosfx`/`-nomusic` turn sound off.

## Agent tooling

`tools/agentshot.py` runs the game hidden, places the player, captures a PNG and
writes frame-time/renderer statistics and game state as JSON; it can also dump
every mobj at given level times. See `AGENTS.md`. On a headless Linux machine no
display is needed.

    tools/agentshot.py --map e1m1 --pos 1056 -3300 --angle 90 --weapon shotgun --pause --out /tmp/shot
    tools/agentshot.py --demo demo1 --out /tmp/demo1

## License

GPL v2 — see `LICENSE`.
