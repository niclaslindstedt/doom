# DOOM (id Software GPL release, linuxdoom-1.10) -- SDL2 build for macOS and Linux, kept as a vanilla reference.
#   make              build DOOM/linuxdoom-1.10/build-$(OS)/doom
#   make data         copy the IWAD(s) from your own DOOM install (GAMEDIR) into data/
#   make run          build (if needed) and start the game in data/
#   make clean        remove build output
# Pass engine arguments with ARGS, e.g.  make run ARGS="-warp 1 1 -skill 4"
# Game data is copyrighted and is never part of this repository.

SRC      := DOOM/linuxdoom-1.10
GAMEDIR  ?= $(HOME)/Games/DOOM
ARGS     ?=

ifeq ($(shell uname -s),Darwin)
OS        = darwin
else
OS        = linux
endif
BIN      := $(SRC)/build-$(OS)/doom
IWADS    := doom2f.wad doom2.wad plutonia.wad tnt.wad doomu.wad doom.wad doom1.wad

all:
	$(MAKE) -s -C $(SRC) -f Makefile.sdl

# IWADs are looked up case-insensitively up to two directories below GAMEDIR
# (e.g. ~/Games/DOOM/doom_dos/DOOM1.WAD) and copied with lowercase names,
# which is what linuxdoom's d_main.c:IdentifyVersion looks for. It tells the game
# version by file name only, so The Ultimate Doom's DOOM.WAD (it has E4M1) becomes doomu.wad.
data:
	@mkdir -p data
	@set -e; found=0; for w in $(IWADS); do \
		f=$$(find "$(GAMEDIR)" -maxdepth 3 -type f -iname "$$w" 2>/dev/null | head -n 1); \
		[ -n "$$f" ] || continue; found=1; d=$$w; \
		if [ $$w = doom.wad ] && LC_ALL=C grep -q E4M1 "$$f"; then d=doomu.wad; fi; \
		echo "copy $$f -> data/$$d"; cp -p "$$f" "data/$$d"; done; \
	[ $$found = 1 ] || { echo "no IWAD (doom1.wad, doom.wad, doom2.wad, ...) under $(GAMEDIR) (set GAMEDIR=...)"; exit 1; }

run: all
	@ls data/*.wad >/dev/null 2>&1 || { echo "no IWAD in data/: run 'make data' (GAMEDIR=/path/to/DOOM)"; exit 1; }
	cd data && ../$(BIN) $(ARGS) -config default.cfg

clean:
	$(MAKE) -s -C $(SRC) -f Makefile.sdl clean

.PHONY: all data run clean
