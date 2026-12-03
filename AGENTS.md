# DOOM — vanilla reference

## Purpose

This directory is a **reference copy of the original DOOM (1993; id's 1997 linuxdoom-1.10 GPL
source release)**. Use it to check how the original game does things, and how it looks and
behaves: renderer (BSP, visplanes, sprites), playsim (monsters, weapons, items, specials), zone
memory, WAD loading, demos, menus, status bar, automap. Its value depends on it staying vanilla:

- **Do not "improve" the engine or the game code.** No gameplay or bug fixes, no limit removal
  (visplanes, drawsegs, savegame buffer), no renderer upgrades, no new features, no modernised
  defaults. Answer "how does DOOM do X" from the code as id wrote it.
- The only acceptable changes are those needed to compile and run on modern macOS and Linux:
  platform layer, 64-bit correctness, compiler fixes. Keep them minimal and comment them
  (`// SDL port: ...`). Add any new deviation to the list below.
- When you cite behavior, cite file and function (e.g. `DOOM/linuxdoom-1.10/p_enemy.c:A_Chase`).

## Layout

```
doom/
  Makefile           make / make data / make run / make clean  (wraps DOOM/linuxdoom-1.10/Makefile.sdl)
  run.sh             starts the game in data/ (builds first if missing); extra args are passed through
  tools/agentshot.py automation: place player, screenshot, frame stats, mobj dumps (see Agent tooling)
  tools/smoketest.py headless end-to-end checks of the engine and agentshot (run by CI on Linux)
  .github/workflows/build.yml  CI: compile on Linux (gcc, clang, x86_64 + aarch64) and macOS; on Linux
                     also tools/smoketest.py with the shareware doom1.wad (see Game data)
  data/              game data and everything the game writes: local only, git-ignored, NEVER commit
    doomu.wad        the IWAD (The Ultimate Doom here; doom1.wad shareware is there too)
    default.cfg      config written on quit (run.sh / make run pass -config default.cfg)
    doomsav0-5.dsg   savegames; DOOM00.pcx ... screenshots (F1 key in devparm mode / -devparm)
    agent/           scratch cfgs written by tools/agentshot.py
  DOOM/              source of https://github.com/id-Software/DOOM (commit a77dfb9) + SDL2 port
    linuxdoom-1.10/  the engine that is built
      sdl/           new SDL2 platform layer (macOS and Linux) and agent commands (all new code lives here)
      Makefile.sdl   build file for this port; output in build-darwin/doom or build-linux/doom
      i_video.c i_sound.c   id's X11 video and OSS sound: reference only, NOT built (replaced by sdl/)
      i_main.c i_system.c i_net.c   id's, built unchanged (main, timer, zone base, UDP network)
      Makefile       id's original X11 makefile (reference, unused)
    sndserv/         id's Linux sound server: reference only, NOT built
    ipx/ sersrc/     id's DOS IPX and serial network drivers: reference only
```

## Game data (never committed)

The repository contains **source code only**. WADs, configs, savegames, screenshots, demos and
the built binary are git-ignored (`.gitignore` ignores the whole top-level `data/` and `*.wad`).
Never add them, not even with `git add -f`. Check `git status` before committing. To set up a
checkout from your own install:

```
make data                          # GAMEDIR defaults to ~/Games/DOOM
make data GAMEDIR=/path/to/DOOM
```

This copies every IWAD it finds (case-insensitively, up to two directories deep: `doom1.wad`,
`doom.wad`, `doomu.wad`, `doom2.wad`, `tnt.wad`, `plutonia.wad`, `doom2f.wad`) into `data/` with
lowercase names, which is what `d_main.c:IdentifyVersion` looks for (the first one in that
function's order wins). linuxdoom tells the game version **by file name only**, so a `DOOM.WAD`
that contains `E4M1` (The Ultimate Doom) is copied as `doomu.wad` (retail: four episodes);
as `doom.wad` it would run as registered and hide episode 4.

On this machine the install is `~/Games/DOOM`:
- `DOOM.WAD`: **The Ultimate Doom 1.9** (md5 `c4fe9fd920207691a9f493668e0a2083`, 12408292 bytes;
  E1–E4, demos DEMO1–4, all version 109, UV) → `data/doomu.wad`. This is what the game uses.
- `doom_dos/DOOM1.WAD`: the DOS **shareware 1.9** install (md5 `f0cefca49926d00903cf57551d901abe`,
  E1 only, demos DEMO1–3) → `data/doom1.wad`. Only used if no other IWAD is in `data/`.
- `doom19/`: the shareware 1.9 installer archives (`DOOMS_19.1/.2`), not needed.

Without it (cloud, CI), use the freely redistributable shareware `DOOM1.WAD`. On Debian/Ubuntu
it is a package: `sudo apt install doom-wad-shareware`, then
`mkdir -p data && cp /usr/share/games/doom/doom1.wad data/` (md5 `f0cefca4...`, the same 1.9 file).
CI does exactly that on its Linux jobs and runs `tools/smoketest.py` headless (placement, pause,
weapon, bench, PNG sizes, repeatable fixed-step mobj dumps, a timedemo; output uploaded as an
artifact). Never commit the WAD.

## Build and run

macOS: Homebrew `sdl2` (`brew install sdl2`). Music uses Apple's built-in General MIDI synth
(AudioToolbox), so SDL2_mixer is not needed there.
Linux (Debian/Ubuntu; x86_64 and aarch64, gcc or clang):

```
sudo apt install build-essential libsdl2-dev libsdl2-mixer-dev zlib1g-dev
```

Flags come from `sdl2-config` and `pkg-config`. On Linux SDL2_mixer is optional (detected; without
it there is no music). Its MIDI needs a SoundFont or TiMidity patches: e.g.
`apt install fluid-soundfont-gm` (SDL_mixer finds `/usr/share/sounds/sf2/FluidR3_GM.sf2`), or set
`SDL_SOUNDFONTS=/path/to/font.sf2`. `make MIXER=no` builds without it; `make MIXER=yes` uses it on macOS too.

```
make                                   # build DOOM/linuxdoom-1.10/build-<os>/doom
make CC=gcc                            # pick the compiler (Linux: gcc or clang)
make run                               # build if needed, then play (fails without an IWAD in data/)
make run ARGS="-warp 1 3 -skill 4"     # pass engine args
./run.sh -timedemo demo1               # ends with "Error: timed N gametics in M realtics" (vanilla)
./run.sh -3 -nomusic                   # window scale 3, sound effects only
```

- The game runs in `data/` (`run.sh` and `make run` cd there and pass `-config default.cfg`; vanilla
  linuxdoom would use `~/.doomrc`). Delete `data/default.cfg` to get the defaults back.
  `agent_quit` does not write it.
- 320x200, 8-bit, exactly as drawn by the game. The window is scaled by an integer factor to fit
  the desktop (`-1`..`-4` as in linuxdoom, or `-scale N`), square pixels (no 4:3 stretch; that is
  what linuxdoom did too). `-fullscreen`, or Alt/Cmd+Enter to toggle. Cmd+Q quits on macOS.
- The game is capped at 35 fps (one frame per game tic, `d_net.c:TryRunTics`): vanilla.
- Mouse: captured while playing, free in menus, while paused and in demos. Buttons in DOS order
  (left 0, right 1, middle 2: the defaults are fire, strafe, forward). Keys: linuxdoom's mapping
  (`i_video.c:xlatekey`): Ctrl fire, Alt strafe, Shift run, Space use, arrows move, F11 gamma.
- Sound: `-nosound`, `-nosfx`, `-nomusic` (as in DOS DOOM). Effects are id's linuxdoom mixer
  (11025 Hz data, 8 channels). Music is the MUS lumps converted to MIDI.
- Vanilla options that are useful: `-warp e m` (`-warp m` for DOOM II), `-skill 1-5`, `-nomonsters`,
  `-fast`, `-respawn`, `-devparm`, `-playdemo demoN`, `-timedemo demoN`, `-record name`, `-file x.wad`
  (not with shareware), `-loadgame n`.

## Agent tooling

Use this to look at how the original game renders a place, or to measure it.
`screencapture` does not work from the agent sandbox, so always use these tools.

Headless Linux (no X/Wayland display): `agentshot.py` sets `SDL_VIDEODRIVER=offscreen` (and
`SDL_AUDIODRIVER=dummy`) when neither `DISPLAY` nor `WAYLAND_DISPLAY` is set; `dummy` also works,
and so does `xvfb-run`. The capture is DOOM's own 8-bit frame through the palette, so it does not
depend on the display.

### tools/agentshot.py (start here)

```
tools/agentshot.py --map e1m1 --out /tmp/doom/e1m1
tools/agentshot.py --map e1m1 --pos 1056 -3300 --angle 90 --weapon shotgun \
    --pause --bench 120 --out /tmp/doom/shot
tools/agentshot.py --map e1m3 --nohud --scale 3 --aspect --out /tmp/doom/x
tools/agentshot.py --demo demo1 --out /tmp/doom/demo1        # timedemo fps + a mid-demo screenshot
tools/agentshot.py --map e1m1 --skill 3 --fixed --ents 0,3 --ents-filter MT_POSS --out /tmp/doom/e
    # /tmp/doom/e.ents.0.json (first frame) and /tmp/doom/e.ents.3.json (level time 3 s)
```

The script runs a hidden window (`--show` to see it) with sound off (`--sound` turns it on) and a
config file that does not exist (vanilla defaults, nothing written). It starts the map with
`-warp`/`-skill`, waits until the level is drawn (wipe finished, no menu), then:

1. enables god mode as `iddqd` does (`--no-god` to skip)
2. gives the weapon and full ammo, then selects it (`give <w>`, `give ammo`, `use <w>`)
3. applies `--screenblocks`/`--nohud`/`--detail`, runs `setpos`, then any `--cmd` lines
4. waits `--settle` frames (default 40: a weapon switch takes 32 tics)
5. runs `setpos` again and, with `--pause`, pauses the game (vanilla pause, plaque hidden)
6. measures `--bench` frames (default 60), captures the screenshot, and quits

Outputs: `<out>.png` (320x200 times `--scale`, default 2; `--aspect` stretches 200 lines to 240,
as a 4:3 CRT showed it), `<out>.json` and `<out>.log` (engine output). The JSON is also printed to
stdout. Exit code 0 means success. A run takes about 3–5 s. Engine errors (`Error: ...` from
`I_Error`) are reported from the log.

- Weapons: `fist chainsaw pistol shotgun supershotgun chaingun rocketlauncher plasmagun bfg`, or
  `1`–`7`, or `saw sg ssg cg rl pg`. Shareware has no plasma gun or BFG and only DOOM II has the
  super shotgun: `use` refuses them like `p_user.c:P_PlayerThink` does.
- Other options: `--skill 0-4` (default 2 = Hurt Me Plenty; the engine's `-skill` is one higher),
  `--nomonsters`, `--args "-fast -respawn"` (extra engine arguments), `--timeout`.
- Observing outcomes (numbers, not pictures):
  - `--ents T[,T...]`: at each level time T (seconds; `0` = the first frame of the level) write
    `<out>.ents.<T>.json` (the `agent_ents` format below; T printed with `%g`). `--ents-filter PREFIX`
    keeps only mobj types starting with PREFIX (`MT_POSS`, or without `MT_`: `TROOP`). The run quits
    once the last dump is written; the result JSON lists them under `ents`. Not with `--pause`.
  - `--shot-at T`: take the screenshot at level time T with the world running. Not with `--pause`.
  - `--fixed`: one game tic per frame, as fast as possible (vanilla `singletics`, what `-timedemo`
    uses). Level times are then exact and runs repeat byte for byte (same inputs, same dumps).
    Without it the game runs in real time and may run several tics per frame, so a dump can land a
    tic or two after T (its `leveltime` says when). The result JSON gets `"fixed": true`.
  - A level time is `leveltime` (`p_tick.c:P_Ticker`) in tics of 1/35 s; it is 0 when the level
    has been set up and counts game tics, not frames.
  - DOOM has **no notarget**: with god mode on, monsters still see and attack you (no damage). Use
    `--nomonsters` or `--pause` when they get in the way.
- `--pos X Y` is the player position in map units (x east, y north). There is no z: the player
  stands on the floor (`setpos` puts it there). `--angle` is degrees: 0 = east (+x), 90 = north (+y).
  Angles are exact (32-bit BAM).
- Find coordinates with `getpos`, or read `state.setpos` from a previous run's JSON: it is a
  ready-to-paste `setpos` line. The E1M1 start is `1056 -3616 90`.

JSON fields:
- `bench.fps`: real frame rate. It is **capped at 35** (one frame per tic) unless `--fixed`, which
  is vanilla. `bench.tics` / `tics_per_frame`: game tics run during the bench.
- `bench.fps_uncapped`: 1000 / (render_ms + present_ms).
- `bench.frame_ms`, `bench.render_ms`, `bench.present_ms`: avg/min/max. `render_ms` runs from the
  start of `d_main.c:D_Display` to `I_FinishUpdate` (3D view, status bar, menus); `present_ms` is
  palette conversion + SDL.
- `bench.per_frame_avg` / `per_frame_max` / `limits`: the renderer's per-frame use of its static
  arrays: `drawsegs` (`MAXDRAWSEGS` 256), `visplanes` (`MAXVISPLANES` 128: the famous "no more
  visplanes" `I_Error`), `vissprites` (`MAXVISSPRITES` 128, extra sprites are dropped), `openings`
  (`MAXOPENINGS` 20480), plus `subsectors` visited (`sscount`) and `mobjs` in the level. Zero when
  no 3D view was drawn (automap, menus outside a level).
- `state`: map (`E1M1`/`MAP01`), episode, mapnum, gamemode, skill, gamestate, gametic, leveltime,
  time, paused, menuactive, automap, demoplayback, singletics, music_playing, screenblocks, detail,
  gamma, resolution, viewwindow; in a level also origin, angle, viewz, viewheight, momentum,
  `setpos`, health, armor, armortype, weapon, pendingweapon, weapons, ammo, maxammo, backpack,
  cards, powers, god, noclip, kills/items/secrets (`[got, total]`), subsector, sector (index, floor,
  ceiling, light, special, tag), damagecount, bonuscount, message.
- Demo mode writes `{"timedemo": {demo, gametics, realtics, seconds, fps}, "screenshot", "log"}`.

### Agent commands (sdl/agent.c; not in vanilla DOOM)

DOOM has no console. These commands come from `+command args` on the command line (a command
runs until the next argument starting with `+`; arguments starting with `-` do not end it, since
coordinates are often negative, so put engine `-options` before the `+commands`), and from files
run with `exec`. Several commands on one line are separated by `;`; quote a group to pass it as one
argument. Commands run at the start of a frame, before it is drawn.

| Command | Effect |
|---|---|
| `setpos x y [angle]` | Teleport the player: relinks it at (x, y), takes the floor/ceiling height there from `P_CheckPosition` (with `MF_PICKUP` off, so nothing is picked up), stands it on the floor, zeroes momentum, sets the view height. Unlike a teleporter there is no fog, no telefrag and no freeze. |
| `getpos` | Print the current position as a `setpos ...` line. |
| `god [0\|1]`, `noclip [0\|1]` | As `iddqd` / `idclip` (no argument toggles). |
| `give all\|weapons\|ammo\|keys\|armor\|backpack\|health [n]\|<weapon>` | `all` is `idkfa` (armor 200, all weapons, full ammo, all keys); the others give that part. |
| `use <weapon>` | Select a weapon you own (sets `pendingweapon`, the normal lower/raise follows). |
| `map E1M1\|MAP01 [skill]` | `G_DeferedInitNew` (as the New Game menu / `idclev`). |
| `pause` | Vanilla pause (sends the pause key's tic command, `g_game.c:sendpause`). |
| `screenblocks 3-11`, `detail 0\|1`, `gamma 0-4` | As the menu / `-`/`+` keys / F5 / F11. |
| `agent_hud 0\|1` | 0: full-screen view without the status bar (`screenblocks 11`); 1: restore. |
| `agent_showpause 0\|1` | Hide/show the PAUSE plaque. |
| `agent_fixed 0\|1` | `singletics`: one tic per frame, as fast as possible. |
| `agent_when_ready <cmds>` | Run `<cmds>` once a level is shown (no wipe, no menu, no pending game action) and `agent_settle` (default 10) frames have passed. |
| `agent_sleep <frames> <cmds>` | Run `<cmds>` after N frames. Quote multiple commands: `agent_sleep 10 "give all; use bfg"`. |
| `agent_at <seconds> <cmds>` | Run `<cmds>` once the level time reaches `<seconds>` (checked every frame; with `agent_fixed 1` that is every tic). Up to 64 pending commands in all. |
| `agent_key <key> [frames]` | Press a key, release it N frames later (default 1). Names: `up down left right enter escape tab space backspace pause minus equals shift ctrl alt f1`–`f12`, or one character. Drives menus and the player. |
| `agent_capture <file.png> [scale] [aspect]` | Write the next finished frame as a PNG (320x200 times scale; aspect 1 stretches to 4:3). |
| `agent_bench <frames> [file.json]` | Measure the next N frames and write bench + state JSON (also prints a summary line). |
| `agent_info [file.json]` | Write the state JSON (or print to stdout) and print a `setpos` line. |
| `agent_ents <file.json> [prefix]` | Write every mobj (only types starting with `prefix`, if given) as JSON and print `agent_ents: N mobjs -> file`. Read-only. Shape below. |
| `agent_settle <frames>` | Frames `agent_when_ready` waits (default 10). |
| `exec <file>` | Run the commands in a file (relative to `data/`). |
| `echo <text>` | Print. |
| `agent_quit` | Exit immediately: no `default.cfg` write, no quit sound. |
| `-hidden` (option) | Create the window hidden; rendering and capture still work. |

`agent_ents` JSON: `{"map", "skill", "gametic", "leveltime", "time", "mobjs": [{"id" (index in the
thinker list, used by target/tracer), "type" (`MT_*`), "doomednum", "origin" ([x,y,z]), "angle",
"momentum", "floorz", "ceilingz", "radius", "height", "health", "flags" (number), "flags_names"
(`MF_*` without the prefix), "state" (`S_*`), "sprite", "frame", "fullbright", "tics", "target",
"tracer" (id or -1), "movedir", "movecount", "reactiontime", "threshold", "lastlook", "player"
(number or -1), "sector", "spawnpoint" ({x, y, angle, type, options})}]}`. Map units are written
with 10 significant digits, enough to round-trip 16.16 fixed point.

You can also drive the engine by hand, from `data/`:
`../DOOM/linuxdoom-1.10/build-darwin/doom -config agent/none.cfg -hidden -nosound -warp 1 1 +agent_when_ready exec agent/x.cfg`.
Write the cfg into `data/agent/` and end it with `agent_quit`. Always make sure no `doom` process
is left running (`pkill -f 'build-.*/doom'`).

## Deviations from upstream id source

To see the exact edits, diff against upstream id-Software/DOOM commit a77dfb9 (`git log` here
starts with the pristine upstream import). Every edit in an id file is marked `SDL port:`.

Platform layer (new files in `DOOM/linuxdoom-1.10/sdl/`, replacing id's `i_video.c` and `i_sound.c`;
one code base for macOS and Linux, built by `Makefile.sdl`):
- `i_video_sdl.c`: SDL2 window, palette (through id's gamma table, as `i_video.c:UploadNewPalette`),
  keyboard (`i_video.c:xlatekey`'s mapping; key repeat arrives as repeated keydowns, like DOS),
  mouse (deltas `<<2` as `i_video.c:I_GetEvent`; buttons in DOS order), devparm dots. Presented with
  SDL's OpenGL render driver, vsync off (Metal waits for the display refresh), nearest scaling.
- `i_sound_sdl.c`: id's in-process mixer from `i_sound.c` (getsfx, addsfx, the mixing loop),
  run in the SDL audio callback instead of writing `/dev/dsp`; output at 11025 Hz, or 44100 Hz
  with SDL_mixer (sfx stepped 1/4, i.e. sample and hold). `I_StopSound`, `I_UpdateSoundParams`
  stay no-ops and `I_SoundIsPlaying` stays `gametic < handle`, as in `i_sound.c`.
  **Fixed:** `i_sound.c:I_InitSound` divided the linked sound's index by `sizeof(sfxinfo_t)`, so
  linked sounds (the chaingun, `chgun` → pistol) had length 0 and were silent; here they play,
  as in DOS DOOM. Sound data is cached even with `-nosound` (`s_sound.c` warns otherwise).
- Music (none in linuxdoom): `mus2mid.c` converts MUS to a MIDI file; `music_macos.c` plays it with
  Apple's DLS synth (AudioToolbox), or SDL_mixer plays it (Linux). Stands in for the DOS sound card.
- `doomdef.h`: `SNDSERV` off, `SNDINTR` on (the SDL callback is the "interrupt"), so the separate
  `sndserver` process is not used. `i_system.c`, `i_main.c`, `i_net.c` are id's, unchanged.

Agent tooling (debug aids, not original; it changes no game or renderer behavior):
- `sdl/agent.c` (commands above, PNG writer, bench, JSON), `sdl/agent_names.h` (state and mobj
  type names, generated from `info.h`).
- Hooks in id files: `d_main.c:D_Display` calls `Agent_BeginDisplay()` first, and draws the pause
  plaque only while `agent_showpause` (default on). `i_video_sdl.c:I_FinishUpdate` calls
  `Agent_FinishUpdate`.

Engine/game edits (compile and 64-bit; behavior is unchanged unless noted):
- 64-bit: `r_data.c` `maptexture_t.columndirectory` is an `int` (4 bytes on disk; was `void**`),
  pointer tables sized with `sizeof` instead of `*4` (`r_data.c:R_InitTextures`,
  `p_setup.c:P_GroupLines`), 256-byte alignment via `intptr_t` (`r_data.c:R_InitColormaps`,
  `r_draw.c:R_InitTranslationTables`), `z_zone.c:Z_Malloc` rounds sizes to 8 (was 4),
  `m_misc.c` string defaults (chat macros) stored as pointers (`intptr_t defaultvalue`),
  `p_saveg.c` pads to pointer size and casts through `intptr_t` (savegames are not compatible with
  DOS ones; they never were across the struct layouts), `d_net.c` offset casts, `z_zone.c` owner check.
- Out-of-bounds reads/writes that DOS and 32-bit Linux survived by luck, and that glibc's
  `_FORTIFY_SOURCE` (Ubuntu's gcc default) or AddressSanitizer abort on:
  `d_main.c:IdentifyVersion` allocated `doomu.wad`'s path one byte short; `info.c` `sprnames`
  had no NULL at the end although `r_things.c:R_InitSpriteDefs` counts up to one (now
  `NUMSPRITES+1` with a NULL; the count is the same).
- `g_game.c:G_DoLoadLevel`: `memset(mousebuttons/joybuttons, 0, sizeof(pointer))` cleared one
  entry on 32-bit; written as `sizeof(*mousebuttons)` to keep that.
- **Behavioral:** `g_game.c:G_DoPlayDemo` also accepts version byte 109: the 1.9 WADs' demos
  (shareware DEMO1–3 are version 109, skill 2). linuxdoom (version 110) refused them; DOS 1.9
  played them. They play without desync (shareware DEMO1 clears E1M5 down to 59 of 91 kills
  by tic 4900; Ultimate DEMO1–4 each run to the player's death on UV, where they were recorded to end).
- Compiler fixes: `<values.h>` → `doomtype.h`'s own MININT/MAXINT (`m_bbox.h`), `<malloc.h>` →
  `<stdlib.h>` (`w_wad.c`), `<alloca.h>` unconditional (`r_data.c`), implicit `int` (`am_map.c`),
  `<stdint.h>` in `doomtype.h`. `LINUX` is not defined (it only selected `<values.h>`, `<math.h>`
  for `PI`, and the serial-mouse config entries); `NORMALUNIX` is. Built with `-std=gnu99`
  (id's `boolean` enum `false/true` and unprototyped action pointers predate C23) and `-fwrapv`
  (angle and fixed-point math relies on signed overflow wrapping). Under AddressSanitizer/UBSan
  (`-fno-sanitize=alignment,shift`) E1M1 play and a full timedemo are clean apart from id's
  intended idioms: visplane `top[-1]`/`top[320]` writes land in the struct's `pad` bytes.

## Where things are

| Area | Files (in `DOOM/linuxdoom-1.10/`) |
|---|---|
| Main loop, startup, IWAD detection, demo loop | `d_main.c` (`D_DoomLoop`, `D_Display`, `IdentifyVersion`, `D_DoomMain`) |
| Tic timing, network / tic commands | `d_net.c` (`TryRunTics`, `NetUpdate`), `i_net.c`, `d_ticcmd.h` |
| Game state, input → ticcmd, demos, save/load, level start | `g_game.c` (`G_Ticker`, `G_BuildTiccmd`, `G_DoPlayDemo`, `G_DoLoadLevel`) |
| WAD / lumps, zone memory | `w_wad.c`, `z_zone.c` |
| Level loading, blockmap, reject | `p_setup.c` |
| Thinkers, mobjs, spawning | `p_tick.c`, `p_mobj.c` (`P_SpawnMapThing`, `P_XYMovement`, `P_ZMovement`) |
| Monster AI, attacks | `p_enemy.c` (`A_Look`, `A_Chase`, `P_CheckMissileRange`), `info.c` (states, mobjinfo) |
| Player movement, weapons | `p_user.c`, `p_pspr.c`, `d_items.c` |
| Collision, line of sight, hitscan | `p_map.c` (`P_TryMove`, `P_CheckPosition`, `P_LineAttack`), `p_maputl.c`, `p_sight.c` |
| Pickups, damage | `p_inter.c` (`P_TouchSpecialThing`, `P_DamageMobj`) |
| Sector specials: doors, lifts, floors, lights, switches, teleporters | `p_spec.c`, `p_doors.c`, `p_plats.c`, `p_floor.c`, `p_ceilng.c`, `p_lights.c`, `p_switch.c`, `p_telept.c` |
| Renderer: BSP, walls, planes, sprites, column/span drawers | `r_main.c` (`R_RenderPlayerView`), `r_bsp.c`, `r_segs.c`, `r_plane.c`, `r_things.c`, `r_draw.c`, `r_data.c` (textures, colormaps), `r_sky.c` |
| Status bar, HUD messages, menus, automap, intermission, finale, wipes | `st_stuff.c`, `hu_stuff.c`, `m_menu.c`, `am_map.c`, `wi_stuff.c`, `f_finale.c`, `f_wipe.c` |
| Cheats, config defaults, screenshots | `st_stuff.c:ST_Responder`, `m_cheat.c`, `m_misc.c` |
| Sound logic (positional, priorities) | `s_sound.c`, `sounds.c` |
| Fixed point, tables, random | `m_fixed.c`, `tables.c`, `m_random.c` |
