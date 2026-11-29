#!/bin/sh
# Launch DOOM (id Software GPL source, SDL2 port for macOS and Linux). Runs in data/ (IWAD,
# default.cfg, savegames, screenshots). Extra args go to the engine, e.g.
#   ./run.sh -warp 1 1 -skill 4      ./run.sh -timedemo demo1      ./run.sh -3 -nomusic
cd "$(dirname "$0")" || exit 1
case "$(uname -s)" in Darwin) os=darwin ;; *) os=linux ;; esac
bin=DOOM/linuxdoom-1.10/build-$os/doom
[ -x "$bin" ] || make || exit 1
ls data/*.wad >/dev/null 2>&1 || { echo "no IWAD in data/: run 'make data'" >&2; exit 1; }
cd data || exit 1
exec "../$bin" "$@" -config default.cfg
