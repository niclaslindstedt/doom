// Agent tooling for the SDL port (not part of vanilla DOOM): a small command
// language, run from +command-line arguments and exec'd files, to place the
// player, give items, take screenshots, measure frame times and dump state.
//
// Commands run at the start of a frame (Agent_BeginDisplay, called from
// D_Display), so the frame drawn right after a command shows its effect.
// See AGENTS.md for the command list. The commands only touch state the way
// id's cheat codes do (st_stuff.c:ST_Responder) or read it; they print to
// stdout instead of setting player messages, so screenshots stay clean.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <math.h>

#include <SDL.h>
#include <zlib.h>

#include "doomdef.h"
#include "doomstat.h"
#include "d_event.h"
#include "d_main.h"
#include "d_player.h"
#include "g_game.h"
#include "i_system.h"
#include "m_argv.h"
#include "p_mobj.h"
#include "r_local.h"
#include "r_bsp.h"
#include "r_plane.h"
#include "r_things.h"
#include "info.h"
#include "z_zone.h"
#include "w_wad.h"
#include "i_video.h"
#include "v_video.h"

#include "agent.h"
#include "agent_names.h"

// game globals that have no header
extern boolean  menuactive;         // m_menu.c
extern int      screenblocks;       // m_menu.c
extern int      screenSize;         // m_menu.c
extern int      detailLevel;        // m_menu.c
extern boolean  sendpause;          // g_game.c
extern boolean  automapactive;      // am_map.c
extern gamestate_t wipegamestate;   // d_main.c
extern int      sscount;            // r_main.c
extern visplane_t visplanes[];      // r_plane.c
extern visplane_t *lastvisplane;
extern short    openings[];
extern fixed_t  tmfloorz, tmceilingz;   // p_map.c
// from p_local.h, which can't be included next to <unistd.h> (its vldoor_e has "close")
extern thinker_t thinkercap;
void    P_MobjThinker (mobj_t* mobj);
boolean P_CheckPosition (mobj_t *thing, fixed_t x, fixed_t y);
void    P_UnsetThingPosition (mobj_t* thing);
void    P_SetThingPosition (mobj_t* thing);

Uint32 *I_FrameRGB (void);          // i_video_sdl.c: last presented frame, 0xAARRGGBB
int     I_QrySongPlaying (int handle);  // i_sound_sdl.c

#define MAXVISPLANES    128         // r_plane.c
#define MAXOPENINGS     (SCREENWIDTH*64)

boolean agent_showpause = true;

static int  settle_frames = 10;     // agent_settle
static int  ready_frames;           // consecutive frames in a level
static int  frame_count;            // D_Display calls

//
// time
//
double Agent_Now (void)
{
    static Uint64 base, freq;
    if (!freq)
    {
        freq = SDL_GetPerformanceFrequency ();
        base = SDL_GetPerformanceCounter ();
    }
    return (double)(SDL_GetPerformanceCounter () - base) * 1000.0 / (double)freq;
}

//
// pending commands
//
enum { W_SLEEP, W_AT, W_READY, W_KEYUP };

typedef struct
{
    int     kind;
    int     n;          // frames (W_SLEEP, W_KEYUP) or level tic (W_AT)
    char   *cmd;        // command text, or NULL (W_KEYUP)
    int     key;
} pending_t;

#define MAXPENDING 64
static pending_t pending[MAXPENDING];
static int       numpending;

static void Agent_Exec (const char *text);

static void AddPending (int kind, int n, const char *cmd, int key)
{
    if (numpending == MAXPENDING)
    {
        printf ("agent: too many pending commands, dropped: %s\n", cmd ? cmd : "key");
        return;
    }
    pending[numpending].kind = kind;
    pending[numpending].n = n;
    pending[numpending].cmd = cmd ? strdup (cmd) : NULL;
    pending[numpending].key = key;
    numpending++;
}

//
// tokenizer: commands are separated by ';' or newlines outside quotes,
// "//" and "#" start a comment at the beginning of a command
//
#define MAXARGS 64
static int   cmd_argc;
static char *cmd_argv[MAXARGS];

static void Tokenize (char *s)
{
    cmd_argc = 0;
    while (*s && cmd_argc < MAXARGS)
    {
        while (*s && isspace ((unsigned char)*s))
            s++;
        if (!*s)
            break;
        if (*s == '"')
        {
            cmd_argv[cmd_argc++] = ++s;
            while (*s && *s != '"')
                s++;
        }
        else
        {
            cmd_argv[cmd_argc++] = s;
            while (*s && !isspace ((unsigned char)*s))
                s++;
        }
        if (*s)
            *s++ = 0;
    }
}

// the arguments from argv[start] on as one command string
static char *JoinArgs (int start)
{
    static char buf[4096];
    int         i;

    if (start == cmd_argc - 1)
        return cmd_argv[start];
    buf[0] = 0;
    for (i = start; i < cmd_argc; i++)
    {
        boolean q = strpbrk (cmd_argv[i], " \t;") != NULL;
        if (i > start)
            strncat (buf, " ", sizeof (buf) - strlen (buf) - 1);
        if (q) strncat (buf, "\"", sizeof (buf) - strlen (buf) - 1);
        strncat (buf, cmd_argv[i], sizeof (buf) - strlen (buf) - 1);
        if (q) strncat (buf, "\"", sizeof (buf) - strlen (buf) - 1);
    }
    return buf;
}

//
// helpers
//
static double FixedToD (fixed_t f) { return f / (double)FRACUNIT; }
static fixed_t DToFixed (double d) { return (fixed_t)floor (d * FRACUNIT + 0.5); }
static double AngleToDeg (angle_t a) { return a * (360.0 / 4294967296.0); }
static angle_t DegToAngle (double d)
{
    d = fmod (d, 360.0);
    if (d < 0)
        d += 360.0;
    return (angle_t)(long long)floor (d * (4294967296.0 / 360.0) + 0.5);
}

static player_t *Player (void)
{
    if (gamestate != GS_LEVEL || !players[consoleplayer].mo)
    {
        printf ("agent: not in a level\n");
        return NULL;
    }
    return &players[consoleplayer];
}

static const char *MapName (void)
{
    static char name[16];
    if (gamemode == commercial)
        sprintf (name, "MAP%02d", gamemap);
    else
        sprintf (name, "E%dM%d", gameepisode, gamemap);
    return name;
}

static const char *weaponnames[NUMWEAPONS] =
{
    "fist", "pistol", "shotgun", "chaingun", "rocketlauncher", "plasmagun", "bfg",
    "chainsaw", "supershotgun"
};
static const char *ammonames[NUMAMMO] = { "clip", "shell", "cell", "misl" };
static const char *cardnames[NUMCARDS] =
{
    "bluecard", "yellowcard", "redcard", "blueskull", "yellowskull", "redskull"
};
static const char *powernames[NUMPOWERS] =
{
    "invulnerability", "strength", "invisibility", "ironfeet", "allmap", "infrared"
};

static int WeaponByName (const char *name)
{
    static const struct { const char *alias; int w; } aliases[] =
    {
        { "1", wp_fist }, { "2", wp_pistol }, { "3", wp_shotgun }, { "4", wp_chaingun },
        { "5", wp_missile }, { "6", wp_plasma }, { "7", wp_bfg },
        { "saw", wp_chainsaw }, { "sg", wp_shotgun }, { "ssg", wp_supershotgun },
        { "cg", wp_chaingun }, { "rl", wp_missile }, { "rocket", wp_missile },
        { "missile", wp_missile }, { "pg", wp_plasma }, { "plasma", wp_plasma },
        { "bfg9000", wp_bfg },
    };
    int i;
    for (i = 0; i < NUMWEAPONS; i++)
        if (!strcasecmp (name, weaponnames[i]))
            return i;
    for (i = 0; i < (int)(sizeof (aliases) / sizeof (aliases[0])); i++)
        if (!strcasecmp (name, aliases[i].alias))
            return aliases[i].w;
    return -1;
}

static void JsonString (FILE *f, const char *s)
{
    if (!s)
    {
        fputs ("null", f);
        return;
    }
    fputc ('"', f);
    for (; *s; s++)
    {
        if (*s == '"' || *s == '\\')
            fprintf (f, "\\%c", *s);
        else if ((unsigned char)*s < 0x20)
            fprintf (f, "\\u%04x", *s);
        else
            fputc (*s, f);
    }
    fputc ('"', f);
}

//
// key names for agent_key
//
static int KeyByName (const char *n)
{
    static const struct { const char *name; int key; } keys[] =
    {
        { "right", KEY_RIGHTARROW }, { "left", KEY_LEFTARROW }, { "up", KEY_UPARROW },
        { "down", KEY_DOWNARROW }, { "escape", KEY_ESCAPE }, { "esc", KEY_ESCAPE },
        { "enter", KEY_ENTER }, { "return", KEY_ENTER }, { "tab", KEY_TAB },
        { "f1", KEY_F1 }, { "f2", KEY_F2 }, { "f3", KEY_F3 }, { "f4", KEY_F4 },
        { "f5", KEY_F5 }, { "f6", KEY_F6 }, { "f7", KEY_F7 }, { "f8", KEY_F8 },
        { "f9", KEY_F9 }, { "f10", KEY_F10 }, { "f11", KEY_F11 }, { "f12", KEY_F12 },
        { "backspace", KEY_BACKSPACE }, { "pause", KEY_PAUSE }, { "equals", KEY_EQUALS },
        { "minus", KEY_MINUS }, { "shift", KEY_RSHIFT }, { "ctrl", KEY_RCTRL },
        { "alt", KEY_RALT }, { "space", ' ' },
    };
    int i;
    for (i = 0; i < (int)(sizeof (keys) / sizeof (keys[0])); i++)
        if (!strcasecmp (n, keys[i].name))
            return keys[i].key;
    if (strlen (n) == 1 && n[0] > ' ' && n[0] <= '~')
        return tolower ((unsigned char)n[0]);
    return 0;
}

//
// state JSON
//
static void WriteState (FILE *f)
{
    player_t *p = &players[displayplayer];
    mobj_t   *mo = p->mo;
    int       i, first;
    boolean   inlevel = gamestate == GS_LEVEL && mo;
    static const char *gsnames[] = { "level", "intermission", "finale", "demoscreen" };

    fprintf (f, "{\n    \"map\": ");
    JsonString (f, gamestate == GS_DEMOSCREEN && !demoplayback ? NULL : MapName ());
    fprintf (f, ",\n    \"episode\": %d,\n    \"mapnum\": %d,\n", gameepisode, gamemap);
    fprintf (f, "    \"gamemode\": \"%s\",\n",
             gamemode == shareware ? "shareware" : gamemode == registered ? "registered"
             : gamemode == commercial ? "commercial" : gamemode == retail ? "retail" : "indetermined");
    fprintf (f, "    \"skill\": %d,\n    \"gamestate\": \"%s\",\n", gameskill,
             gamestate >= 0 && gamestate <= 3 ? gsnames[gamestate] : "?");
    fprintf (f, "    \"gametic\": %d,\n    \"leveltime\": %d,\n    \"time\": %.10g,\n",
             gametic, leveltime, leveltime / (double)TICRATE);
    fprintf (f, "    \"paused\": %s,\n    \"menuactive\": %s,\n    \"automap\": %s,\n"
                "    \"demoplayback\": %s,\n    \"singletics\": %s,\n",
             paused ? "true" : "false", menuactive ? "true" : "false",
             automapactive ? "true" : "false", demoplayback ? "true" : "false",
             singletics ? "true" : "false");
    fprintf (f, "    \"music_playing\": %s,\n", I_QrySongPlaying (0) ? "true" : "false");
    fprintf (f, "    \"screenblocks\": %d,\n    \"detail\": %d,\n    \"gamma\": %d,\n",
             screenblocks, detailLevel, usegamma);
    fprintf (f, "    \"resolution\": [%d, %d],\n    \"viewwindow\": [%d, %d, %d, %d]",
             SCREENWIDTH, SCREENHEIGHT, viewwindowx, viewwindowy, scaledviewwidth, viewheight);

    if (!inlevel)
    {
        fprintf (f, "\n}");
        return;
    }

    fprintf (f, ",\n    \"origin\": [%.10g, %.10g, %.10g],\n", FixedToD (mo->x),
             FixedToD (mo->y), FixedToD (mo->z));
    fprintf (f, "    \"angle\": %.10g,\n", AngleToDeg (mo->angle));
    fprintf (f, "    \"viewz\": %.10g,\n    \"viewheight\": %.10g,\n", FixedToD (p->viewz),
             FixedToD (p->viewheight));
    fprintf (f, "    \"momentum\": [%.10g, %.10g, %.10g],\n", FixedToD (mo->momx),
             FixedToD (mo->momy), FixedToD (mo->momz));
    fprintf (f, "    \"setpos\": \"setpos %.10g %.10g %.10g\",\n", FixedToD (mo->x),
             FixedToD (mo->y), AngleToDeg (mo->angle));
    fprintf (f, "    \"health\": %d,\n    \"armor\": %d,\n    \"armortype\": %d,\n",
             p->health, p->armorpoints, p->armortype);
    fprintf (f, "    \"weapon\": \"%s\",\n    \"pendingweapon\": ", weaponnames[p->readyweapon]);
    JsonString (f, p->pendingweapon == wp_nochange ? NULL : weaponnames[p->pendingweapon]);
    fprintf (f, ",\n    \"weapons\": [");
    for (i = 0, first = 1; i < NUMWEAPONS; i++)
        if (p->weaponowned[i])
        {
            fprintf (f, "%s\"%s\"", first ? "" : ", ", weaponnames[i]);
            first = 0;
        }
    fprintf (f, "],\n    \"ammo\": {");
    for (i = 0; i < NUMAMMO; i++)
        fprintf (f, "%s\"%s\": %d", i ? ", " : "", ammonames[i], p->ammo[i]);
    fprintf (f, "},\n    \"maxammo\": {");
    for (i = 0; i < NUMAMMO; i++)
        fprintf (f, "%s\"%s\": %d", i ? ", " : "", ammonames[i], p->maxammo[i]);
    fprintf (f, "},\n    \"backpack\": %s,\n    \"cards\": [", p->backpack ? "true" : "false");
    for (i = 0, first = 1; i < NUMCARDS; i++)
        if (p->cards[i])
        {
            fprintf (f, "%s\"%s\"", first ? "" : ", ", cardnames[i]);
            first = 0;
        }
    fprintf (f, "],\n    \"powers\": {");
    for (i = 0, first = 1; i < NUMPOWERS; i++)
        if (p->powers[i])
        {
            fprintf (f, "%s\"%s\": %d", first ? "" : ", ", powernames[i], p->powers[i]);
            first = 0;
        }
    fprintf (f, "},\n    \"god\": %s,\n    \"noclip\": %s,\n",
             (p->cheats & CF_GODMODE) ? "true" : "false", (p->cheats & CF_NOCLIP) ? "true" : "false");
    fprintf (f, "    \"kills\": [%d, %d],\n    \"items\": [%d, %d],\n    \"secrets\": [%d, %d],\n",
             p->killcount, totalkills, p->itemcount, totalitems, p->secretcount, totalsecret);
    {
        sector_t *s = mo->subsector->sector;
        fprintf (f, "    \"subsector\": %d,\n", (int)(mo->subsector - subsectors));
        fprintf (f, "    \"sector\": {\"index\": %d, \"floor\": %.10g, \"ceiling\": %.10g, "
                    "\"light\": %d, \"special\": %d, \"tag\": %d},\n",
                 (int)(s - sectors), FixedToD (s->floorheight), FixedToD (s->ceilingheight),
                 s->lightlevel, s->special, s->tag);
    }
    fprintf (f, "    \"damagecount\": %d,\n    \"bonuscount\": %d,\n    \"message\": ",
             p->damagecount, p->bonuscount);
    JsonString (f, p->message);
    fprintf (f, "\n}");
}

//
// PNG capture (from the presented 32-bit frame, i.e. through the palette)
//
static char capture_file[1024];
static int  capture_scale = 1;
static int  capture_aspect;

static void put32 (unsigned char *p, unsigned v)
{
    p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v;
}

static void WriteChunk (FILE *f, const char *type, const unsigned char *data, unsigned len)
{
    unsigned char hdr[8];
    uLong         crc;

    put32 (hdr, len);
    memcpy (hdr + 4, type, 4);
    fwrite (hdr, 1, 8, f);
    if (len)
        fwrite (data, 1, len, f);
    crc = crc32 (0, hdr + 4, 4);
    if (len)
        crc = crc32 (crc, data, len);
    put32 (hdr, (unsigned)crc);
    fwrite (hdr, 1, 4, f);
}

static int WritePNG (const char *file, const Uint32 *rgb, int scale, int aspect)
{
    int            w = SCREENWIDTH * scale;
    int            h = (aspect ? SCREENHEIGHT * 6 / 5 : SCREENHEIGHT) * scale;
    unsigned long  rawlen = (unsigned long)(w * 3 + 1) * h;
    unsigned char *raw = malloc (rawlen);
    uLongf         zlen = compressBound (rawlen);
    unsigned char *z = malloc (zlen);
    unsigned char  ihdr[13];
    unsigned char *o = raw;
    FILE          *f;
    int            x, y;

    for (y = 0; y < h; y++)
    {
        const Uint32 *src = rgb + (y * SCREENHEIGHT / h) * SCREENWIDTH;
        *o++ = 0;
        for (x = 0; x < w; x++)
        {
            Uint32 c = src[x / scale];
            *o++ = (c >> 16) & 0xff;
            *o++ = (c >> 8) & 0xff;
            *o++ = c & 0xff;
        }
    }
    compress2 (z, &zlen, raw, rawlen, 6);
    free (raw);

    f = fopen (file, "wb");
    if (!f)
    {
        free (z);
        return 0;
    }
    fwrite ("\x89PNG\r\n\x1a\n", 1, 8, f);
    put32 (ihdr, w);
    put32 (ihdr + 4, h);
    ihdr[8] = 8; ihdr[9] = 2; ihdr[10] = 0; ihdr[11] = 0; ihdr[12] = 0;
    WriteChunk (f, "IHDR", ihdr, 13);
    WriteChunk (f, "IDAT", z, (unsigned)zlen);
    WriteChunk (f, "IEND", NULL, 0);
    fclose (f);
    free (z);
    return 1;
}

//
// bench
//
typedef struct { double sum, min, max; } stat_t;

static void StatAdd (stat_t *s, double v, int first)
{
    if (first) { s->sum = 0; s->min = s->max = v; }
    s->sum += v;
    if (v < s->min) s->min = v;
    if (v > s->max) s->max = v;
}

enum { C_DRAWSEGS, C_VISPLANES, C_VISSPRITES, C_OPENINGS, C_SUBSECTORS, C_MOBJS, NUMCOUNTERS };
static const char *counternames[NUMCOUNTERS] =
{
    "drawsegs", "visplanes", "vissprites", "openings", "subsectors", "mobjs"
};
static const int counterlimits[NUMCOUNTERS] =
{
    MAXDRAWSEGS, MAXVISPLANES, MAXVISSPRITES, MAXOPENINGS, 0, 0
};

static char    bench_file[1024];
static int     bench_frames;        // requested
static int     bench_active;
static int     bench_done;          // frames measured
static int     bench_tic0;
static double  bench_t0, bench_last;
static stat_t  st_frame, st_render, st_present, st_counters[NUMCOUNTERS];

static double  display_t;           // start of the current D_Display
static int     finishes;            // I_FinishUpdate calls in this D_Display (wipes: many)
static double  last_finish;

static int CountMobjs (void)
{
    thinker_t *th;
    int        n = 0;
    for (th = thinkercap.next; th && th != &thinkercap; th = th->next)
        if (th->function.acp1 == (actionf_p1)P_MobjThinker)
            n++;
    return n;
}

static void WriteBench (void)
{
    FILE  *f;
    double secs = (bench_last - bench_t0) / 1000.0;
    int    n = bench_done, i;
    double fps = secs > 0 ? n / secs : 0;
    double avg_r = st_render.sum / n, avg_p = st_present.sum / n;

    printf ("agent_bench: %d frames, %.3f s, %.1f fps (render %.3f ms, present %.3f ms)\n",
            n, secs, fps, avg_r, avg_p);
    if (!bench_file[0])
        return;
    f = fopen (bench_file, "w");
    if (!f)
    {
        printf ("agent_bench: can't write %s\n", bench_file);
        return;
    }
    fprintf (f, "{\n\"bench\": {\n    \"frames\": %d,\n    \"seconds\": %.6f,\n", n, secs);
    fprintf (f, "    \"fps\": %.3f,\n    \"fps_uncapped\": %.3f,\n", fps,
             avg_r + avg_p > 0 ? 1000.0 / (avg_r + avg_p) : 0);
    fprintf (f, "    \"tics\": %d,\n    \"tics_per_frame\": %.4f,\n", gametic - bench_tic0,
             (gametic - bench_tic0) / (double)n);
#define STAT(name, s) fprintf (f, "    \"" name "\": {\"avg\": %.4f, \"min\": %.4f, \"max\": %.4f},\n", \
                               (s).sum / n, (s).min, (s).max)
    STAT ("frame_ms", st_frame);
    STAT ("render_ms", st_render);
    STAT ("present_ms", st_present);
#undef STAT
    fprintf (f, "    \"per_frame_avg\": {");
    for (i = 0; i < NUMCOUNTERS; i++)
        fprintf (f, "%s\"%s\": %.3f", i ? ", " : "", counternames[i], st_counters[i].sum / n);
    fprintf (f, "},\n    \"per_frame_max\": {");
    for (i = 0; i < NUMCOUNTERS; i++)
        fprintf (f, "%s\"%s\": %d", i ? ", " : "", counternames[i], (int)st_counters[i].max);
    fprintf (f, "},\n    \"limits\": {");
    for (i = 0, n = 0; i < NUMCOUNTERS; i++)
        if (counterlimits[i])
            fprintf (f, "%s\"%s\": %d", n++ ? ", " : "", counternames[i], counterlimits[i]);
    fprintf (f, "}\n},\n\"state\": ");
    WriteState (f);
    fprintf (f, "\n}\n");
    fclose (f);
}

//
// entity dump
//
static const struct { int bit; const char *name; } mflags[] =
{
    { MF_SPECIAL, "SPECIAL" }, { MF_SOLID, "SOLID" }, { MF_SHOOTABLE, "SHOOTABLE" },
    { MF_NOSECTOR, "NOSECTOR" }, { MF_NOBLOCKMAP, "NOBLOCKMAP" }, { MF_AMBUSH, "AMBUSH" },
    { MF_JUSTHIT, "JUSTHIT" }, { MF_JUSTATTACKED, "JUSTATTACKED" },
    { MF_SPAWNCEILING, "SPAWNCEILING" }, { MF_NOGRAVITY, "NOGRAVITY" },
    { MF_DROPOFF, "DROPOFF" }, { MF_PICKUP, "PICKUP" }, { MF_NOCLIP, "NOCLIP" },
    { MF_SLIDE, "SLIDE" }, { MF_FLOAT, "FLOAT" }, { MF_TELEPORT, "TELEPORT" },
    { MF_MISSILE, "MISSILE" }, { MF_DROPPED, "DROPPED" }, { MF_SHADOW, "SHADOW" },
    { MF_NOBLOOD, "NOBLOOD" }, { MF_CORPSE, "CORPSE" }, { MF_INFLOAT, "INFLOAT" },
    { MF_COUNTKILL, "COUNTKILL" }, { MF_COUNTITEM, "COUNTITEM" }, { MF_SKULLFLY, "SKULLFLY" },
    { MF_NOTDMATCH, "NOTDMATCH" },
};

static int MatchType (int type, const char *prefix)
{
    const char *name = agent_mobjnames[type];
    if (!prefix)
        return 1;
    if (strncasecmp (prefix, "MT_", 3))
        name += 3;
    return !strncasecmp (name, prefix, strlen (prefix));
}

static void DumpEnts (const char *file, const char *prefix)
{
    thinker_t *th;
    mobj_t   **list;
    int        n = 0, i, j, k, written = 0;
    FILE      *f;

    if (gamestate != GS_LEVEL)
    {
        printf ("agent_ents: not in a level\n");
        return;
    }
    for (th = thinkercap.next; th != &thinkercap; th = th->next)
        if (th->function.acp1 == (actionf_p1)P_MobjThinker)
            n++;
    list = malloc ((n ? n : 1) * sizeof (*list));
    n = 0;
    for (th = thinkercap.next; th != &thinkercap; th = th->next)
        if (th->function.acp1 == (actionf_p1)P_MobjThinker)
            list[n++] = (mobj_t *)th;

    f = fopen (file, "w");
    if (!f)
    {
        printf ("agent_ents: can't write %s\n", file);
        free (list);
        return;
    }
    fprintf (f, "{\"map\": \"%s\", \"skill\": %d, \"gametic\": %d, \"leveltime\": %d, "
                "\"time\": %.10g,\n \"mobjs\": [", MapName (), gameskill, gametic, leveltime,
             leveltime / (double)TICRATE);
    for (i = 0; i < n; i++)
    {
        mobj_t *mo = list[i];
        int     target = -1, tracer = -1;

        if (!MatchType (mo->type, prefix))
            continue;
        for (j = 0; j < n; j++)
        {
            if (list[j] == mo->target) target = j;
            if (list[j] == mo->tracer) tracer = j;
        }
        fprintf (f, "%s\n  {\"id\": %d, \"type\": \"%s\", \"doomednum\": %d, ", written++ ? "," : "",
                 i, agent_mobjnames[mo->type], mo->info->doomednum);
        fprintf (f, "\"origin\": [%.10g, %.10g, %.10g], \"angle\": %.10g, ", FixedToD (mo->x),
                 FixedToD (mo->y), FixedToD (mo->z), AngleToDeg (mo->angle));
        fprintf (f, "\"momentum\": [%.10g, %.10g, %.10g], ", FixedToD (mo->momx),
                 FixedToD (mo->momy), FixedToD (mo->momz));
        fprintf (f, "\"floorz\": %.10g, \"ceilingz\": %.10g, \"radius\": %.10g, \"height\": %.10g, ",
                 FixedToD (mo->floorz), FixedToD (mo->ceilingz), FixedToD (mo->radius),
                 FixedToD (mo->height));
        fprintf (f, "\"health\": %d, \"flags\": %d, \"flags_names\": [", mo->health, mo->flags);
        for (j = 0, k = 0; j < (int)(sizeof (mflags) / sizeof (mflags[0])); j++)
            if (mo->flags & mflags[j].bit)
                fprintf (f, "%s\"%s\"", k++ ? ", " : "", mflags[j].name);
        fprintf (f, "], \"state\": \"%s\", \"sprite\": \"%s\", \"frame\": %d, \"fullbright\": %s, "
                    "\"tics\": %d, ",
                 mo->state ? agent_statenames[mo->state - states] : "S_NULL",
                 sprnames[mo->sprite], mo->frame & FF_FRAMEMASK,
                 (mo->frame & FF_FULLBRIGHT) ? "true" : "false", mo->tics);
        fprintf (f, "\"target\": %d, \"tracer\": %d, \"movedir\": %d, \"movecount\": %d, "
                    "\"reactiontime\": %d, \"threshold\": %d, \"lastlook\": %d, ",
                 target, tracer, mo->movedir, mo->movecount, mo->reactiontime, mo->threshold,
                 mo->lastlook);
        fprintf (f, "\"player\": %d, \"sector\": %d, ",
                 mo->player ? (int)(mo->player - players) : -1,
                 mo->subsector ? (int)(mo->subsector->sector - sectors) : -1);
        fprintf (f, "\"spawnpoint\": {\"x\": %d, \"y\": %d, \"angle\": %d, \"type\": %d, \"options\": %d}}",
                 mo->spawnpoint.x, mo->spawnpoint.y, mo->spawnpoint.angle, mo->spawnpoint.type,
                 mo->spawnpoint.options);
    }
    fprintf (f, "\n ]}\n");
    fclose (f);
    free (list);
    printf ("agent_ents: %d mobjs -> %s\n", written, file);
}

//
// commands
//
static void Cmd_Setpos (void)
{
    player_t *p;
    mobj_t   *mo;
    int       flags;

    if (cmd_argc < 3)
    {
        printf ("usage: setpos x y [angle]\n");
        return;
    }
    if (!(p = Player ()))
        return;
    mo = p->mo;

    P_UnsetThingPosition (mo);
    mo->x = DToFixed (atof (cmd_argv[1]));
    mo->y = DToFixed (atof (cmd_argv[2]));
    P_SetThingPosition (mo);

    // floor/ceiling heights at the new spot, as a move would find them
    // (MF_PICKUP off so nothing is picked up by the check)
    flags = mo->flags;
    mo->flags &= ~MF_PICKUP;
    P_CheckPosition (mo, mo->x, mo->y);
    mo->flags = flags;
    mo->floorz = tmfloorz;
    mo->ceilingz = tmceilingz;
    mo->z = mo->floorz;
    mo->momx = mo->momy = mo->momz = 0;
    if (cmd_argc > 3)
        mo->angle = DegToAngle (atof (cmd_argv[3]));
    p->viewz = mo->z + p->viewheight;
    p->deltaviewheight = 0;
}

static void Cmd_Getpos (void)
{
    player_t *p;
    if (!(p = Player ()))
        return;
    printf ("setpos %.10g %.10g %.10g\n", FixedToD (p->mo->x), FixedToD (p->mo->y),
            AngleToDeg (p->mo->angle));
}

static int OnOff (int current)
{
    if (cmd_argc > 1)
        return atoi (cmd_argv[1]) != 0;
    return !current;
}

static void Cmd_God (void)
{
    player_t *p;
    if (!(p = Player ()))
        return;
    // as iddqd (st_stuff.c)
    if (OnOff (p->cheats & CF_GODMODE))
    {
        p->cheats |= CF_GODMODE;
        p->mo->health = 100;
        p->health = 100;
    }
    else
        p->cheats &= ~CF_GODMODE;
    printf ("god %s\n", (p->cheats & CF_GODMODE) ? "on" : "off");
}

static void Cmd_Noclip (void)
{
    player_t *p;
    if (!(p = Player ()))
        return;
    // as idclip
    if (OnOff (p->cheats & CF_NOCLIP))
        p->cheats |= CF_NOCLIP;
    else
        p->cheats &= ~CF_NOCLIP;
    printf ("noclip %s\n", (p->cheats & CF_NOCLIP) ? "on" : "off");
}

static void Cmd_Give (void)
{
    player_t   *p;
    const char *what;
    int         i, w;
    boolean     all;

    if (cmd_argc < 2)
    {
        printf ("usage: give all|weapons|ammo|keys|armor|health [n]|backpack|<weapon>\n");
        return;
    }
    if (!(p = Player ()))
        return;
    what = cmd_argv[1];
    all = !strcasecmp (what, "all");

    if (all || !strcasecmp (what, "weapons"))
        for (i = 0; i < NUMWEAPONS; i++)
            p->weaponowned[i] = true;
    if (!strcasecmp (what, "backpack"))
    {
        if (!p->backpack)
        {
            for (i = 0; i < NUMAMMO; i++)
                p->maxammo[i] *= 2;
            p->backpack = true;
        }
    }
    if (all || !strcasecmp (what, "ammo"))
        for (i = 0; i < NUMAMMO; i++)
            p->ammo[i] = p->maxammo[i];
    if (all || !strcasecmp (what, "keys"))
        for (i = 0; i < NUMCARDS; i++)
            p->cards[i] = true;
    if (all || !strcasecmp (what, "armor"))
    {
        p->armorpoints = 200;
        p->armortype = 2;
    }
    if (!strcasecmp (what, "health"))
    {
        p->health = p->mo->health = cmd_argc > 2 ? atoi (cmd_argv[2]) : 100;
    }
    if (all || !strcasecmp (what, "weapons") || !strcasecmp (what, "backpack")
        || !strcasecmp (what, "ammo") || !strcasecmp (what, "keys")
        || !strcasecmp (what, "armor") || !strcasecmp (what, "health"))
    {
        printf ("give %s\n", what);
        return;
    }
    w = WeaponByName (what);
    if (w < 0)
    {
        printf ("give: unknown item %s\n", what);
        return;
    }
    p->weaponowned[w] = true;
    printf ("give %s\n", weaponnames[w]);
}

static void Cmd_Use (void)
{
    player_t *p;
    int       w;

    if (cmd_argc < 2)
    {
        printf ("usage: use <weapon>\n");
        return;
    }
    if (!(p = Player ()))
        return;
    w = WeaponByName (cmd_argv[1]);
    if (w < 0)
    {
        printf ("use: unknown weapon %s\n", cmd_argv[1]);
        return;
    }
    if (!p->weaponowned[w])
    {
        printf ("use: %s not owned (give it first)\n", weaponnames[w]);
        return;
    }
    // the rules of p_user.c:P_PlayerThink
    if ((w == wp_plasma || w == wp_bfg) && gamemode == shareware)
    {
        printf ("use: no %s in shareware\n", weaponnames[w]);
        return;
    }
    if (w == wp_supershotgun && gamemode != commercial)
    {
        printf ("use: no super shotgun outside DOOM II\n");
        return;
    }
    if (w != p->readyweapon)
        p->pendingweapon = w;
    printf ("use %s\n", weaponnames[w]);
}

static void Cmd_Map (void)
{
    int ep = 1, map = 1, skill = gameskill;
    const char *n;

    if (cmd_argc < 2)
    {
        printf ("usage: map E1M1|MAP01 [skill 0-4]\n");
        return;
    }
    n = cmd_argv[1];
    if ((n[0] == 'e' || n[0] == 'E') && (n[2] == 'm' || n[2] == 'M'))
    {
        ep = n[1] - '0';
        map = atoi (n + 3);
    }
    else if (!strncasecmp (n, "map", 3))
        map = atoi (n + 3);
    else
    {
        printf ("map: bad map name %s\n", n);
        return;
    }
    if (cmd_argc > 2)
        skill = atoi (cmd_argv[2]);
    if (skill < sk_baby || skill > sk_nightmare)
        skill = sk_medium;
    if (gamemode == commercial)
        ep = 1;
    // D_DoomMain refuses these with -warp too; let the game decide the rest
    G_DeferedInitNew (skill, ep, map);
}

static void Cmd_Screenblocks (int n)
{
    if (n < 3) n = 3;
    if (n > 11) n = 11;
    screenblocks = n;
    screenSize = n - 3;
    R_SetViewSize (screenblocks, detailLevel);
}

static int saved_screenblocks = -1;

static void Cmd_Hud (void)
{
    if (cmd_argc < 2 || atoi (cmd_argv[1]))
    {
        if (saved_screenblocks >= 0)
            Cmd_Screenblocks (saved_screenblocks);
        saved_screenblocks = -1;
    }
    else
    {
        if (saved_screenblocks < 0)
            saved_screenblocks = screenblocks;
        Cmd_Screenblocks (11);
    }
}

static void Cmd_Exec (const char *file)
{
    FILE *f = fopen (file, "rb");
    long  len;
    char *buf;

    if (!f)
    {
        printf ("exec: can't open %s\n", file);
        return;
    }
    fseek (f, 0, SEEK_END);
    len = ftell (f);
    fseek (f, 0, SEEK_SET);
    buf = malloc (len + 1);
    len = (long)fread (buf, 1, len, f);
    buf[len] = 0;
    fclose (f);
    Agent_Exec (buf);
    free (buf);
}

static void PostKey (int type, int key)
{
    event_t ev;
    ev.type = type;
    ev.data1 = key;
    ev.data2 = ev.data3 = 0;
    D_PostEvent (&ev);
}

static void Agent_Quit (void)
{
    fflush (stdout);
    fflush (stderr);
    SDL_Quit ();
    exit (0);
}

static void RunCommand (void)
{
    const char *c;

    if (!cmd_argc)
        return;
    c = cmd_argv[0];
    if (c[0] == '/' && c[1] == '/')
        return;
    if (c[0] == '#')
        return;

    if (!strcmp (c, "setpos"))                  Cmd_Setpos ();
    else if (!strcmp (c, "getpos"))             Cmd_Getpos ();
    else if (!strcmp (c, "god"))                Cmd_God ();
    else if (!strcmp (c, "noclip"))             Cmd_Noclip ();
    else if (!strcmp (c, "notarget"))
        printf ("notarget: DOOM has no notarget (use -nomonsters)\n");
    else if (!strcmp (c, "give"))               Cmd_Give ();
    else if (!strcmp (c, "use"))                Cmd_Use ();
    else if (!strcmp (c, "map"))                Cmd_Map ();
    else if (!strcmp (c, "pause"))              sendpause = true;
    else if (!strcmp (c, "screenblocks") && cmd_argc > 1)
        Cmd_Screenblocks (atoi (cmd_argv[1]));
    else if (!strcmp (c, "detail") && cmd_argc > 1)
    {
        detailLevel = atoi (cmd_argv[1]) ? 1 : 0;
        R_SetViewSize (screenblocks, detailLevel);
    }
    else if (!strcmp (c, "gamma") && cmd_argc > 1)
    {
        usegamma = atoi (cmd_argv[1]);
        if (usegamma < 0) usegamma = 0;
        if (usegamma > 4) usegamma = 4;
        I_SetPalette (W_CacheLumpName ("PLAYPAL", PU_CACHE));
    }
    else if (!strcmp (c, "echo"))               printf ("%s\n", cmd_argc > 1 ? JoinArgs (1) : "");
    else if (!strcmp (c, "exec") && cmd_argc > 1)
    {
        char file[1024];
        strncpy (file, cmd_argv[1], sizeof (file) - 1);
        file[sizeof (file) - 1] = 0;
        Cmd_Exec (file);
    }
    else if (!strcmp (c, "agent_hud"))          Cmd_Hud ();
    else if (!strcmp (c, "agent_showpause"))    agent_showpause = cmd_argc < 2 || atoi (cmd_argv[1]);
    else if (!strcmp (c, "agent_fixed"))        singletics = cmd_argc < 2 || atoi (cmd_argv[1]);
    else if (!strcmp (c, "agent_settle") && cmd_argc > 1)
        settle_frames = atoi (cmd_argv[1]);
    else if (!strcmp (c, "agent_when_ready") && cmd_argc > 1)
        AddPending (W_READY, 0, JoinArgs (1), 0);
    else if (!strcmp (c, "agent_sleep") && cmd_argc > 2)
        AddPending (W_SLEEP, atoi (cmd_argv[1]), JoinArgs (2), 0);
    else if (!strcmp (c, "agent_at") && cmd_argc > 2)
        AddPending (W_AT, (int)floor (atof (cmd_argv[1]) * TICRATE + 0.5), JoinArgs (2), 0);
    else if (!strcmp (c, "agent_key") && cmd_argc > 1)
    {
        int key = KeyByName (cmd_argv[1]);
        int frames = cmd_argc > 2 ? atoi (cmd_argv[2]) : 1;
        if (!key)
            printf ("agent_key: unknown key %s\n", cmd_argv[1]);
        else
        {
            PostKey (ev_keydown, key);
            AddPending (W_KEYUP, frames < 1 ? 1 : frames, NULL, key);
        }
    }
    else if (!strcmp (c, "agent_capture") && cmd_argc > 1)
    {
        strncpy (capture_file, cmd_argv[1], sizeof (capture_file) - 1);
        capture_scale = cmd_argc > 2 ? atoi (cmd_argv[2]) : 1;
        if (capture_scale < 1) capture_scale = 1;
        if (capture_scale > 8) capture_scale = 8;
        capture_aspect = cmd_argc > 3 && atoi (cmd_argv[3]);
    }
    else if (!strcmp (c, "agent_bench") && cmd_argc > 1)
    {
        bench_frames = atoi (cmd_argv[1]);
        if (bench_frames < 1) bench_frames = 1;
        bench_file[0] = 0;
        if (cmd_argc > 2)
            strncpy (bench_file, cmd_argv[2], sizeof (bench_file) - 1);
        bench_active = 0;
    }
    else if (!strcmp (c, "agent_info"))
    {
        FILE *f = cmd_argc > 1 ? fopen (cmd_argv[1], "w") : stdout;
        if (!f)
            printf ("agent_info: can't write %s\n", cmd_argv[1]);
        else
        {
            WriteState (f);
            fputc ('\n', f);
            if (f != stdout)
                fclose (f);
        }
        if (gamestate == GS_LEVEL && players[consoleplayer].mo)
            Cmd_Getpos ();
    }
    else if (!strcmp (c, "agent_ents") && cmd_argc > 1)
    {
        char file[1024];
        strncpy (file, cmd_argv[1], sizeof (file) - 1);
        file[sizeof (file) - 1] = 0;
        DumpEnts (file, cmd_argc > 2 ? cmd_argv[2] : NULL);
    }
    else if (!strcmp (c, "agent_quit"))         Agent_Quit ();
    else
        printf ("agent: unknown command \"%s\"\n", c);
    fflush (stdout);
}

// Split text into commands at ';' and newlines (outside quotes) and run them.
static void Agent_Exec (const char *text)
{
    char       *buf = strdup (text), *s = buf, *start;
    int         inquote = 0;

    start = s;
    for (;; s++)
    {
        if (*s == '"')
            inquote = !inquote;
        if (*s == 0 || ((*s == ';' || *s == '\n' || *s == '\r') && !inquote))
        {
            int end = *s == 0;
            *s = 0;
            Tokenize (start);
            RunCommand ();
            if (end)
                break;
            start = s + 1;
            inquote = 0;
        }
    }
    free (buf);
}

//
// hooks
//
void Agent_Init (void)
{
    int   i;
    char  cmd[4096];

    Agent_Now ();
    setvbuf (stdout, NULL, _IOLBF, 0);

    // "+command arg arg" on the command line, up to the next "+"
    // (only "+" ends a command: negative numbers are common arguments)
    for (i = 1; i < myargc; i++)
    {
        if (myargv[i][0] != '+')
            continue;
        cmd[0] = 0;
        strncat (cmd, myargv[i] + 1, sizeof (cmd) - 1);
        while (i + 1 < myargc && myargv[i+1][0] != '+')
        {
            boolean q = strpbrk (myargv[i+1], " \t;") != NULL;
            strncat (cmd, q ? " \"" : " ", sizeof (cmd) - strlen (cmd) - 1);
            strncat (cmd, myargv[++i], sizeof (cmd) - strlen (cmd) - 1);
            if (q)
                strncat (cmd, "\"", sizeof (cmd) - strlen (cmd) - 1);
        }
        Agent_Exec (cmd);
    }
}

static int LevelReady (void)
{
    return gamestate == GS_LEVEL && gameaction == ga_nothing && players[consoleplayer].mo
        && !menuactive && wipegamestate == gamestate;
}

void Agent_BeginDisplay (void)
{
    int i;

    display_t = Agent_Now ();
    finishes = 0;
    frame_count++;

    if (bench_frames && !bench_active)
    {
        bench_active = 1;
        bench_done = 0;
        bench_t0 = display_t;
        bench_tic0 = gametic;
    }

    ready_frames = LevelReady () ? ready_frames + 1 : 0;

    // run what is due; commands may queue new ones (those wait for the next frame)
    {
        int n = numpending;
        for (i = 0; i < n && i < numpending; )
        {
            pending_t *p = &pending[i];
            int due = 0;

            switch (p->kind)
            {
              case W_SLEEP:
              case W_KEYUP:
                due = --p->n <= 0;
                break;
              case W_AT:
                due = gamestate == GS_LEVEL && gameaction == ga_nothing && leveltime >= p->n;
                break;
              case W_READY:
                due = ready_frames > settle_frames;
                break;
            }
            if (!due)
            {
                i++;
                continue;
            }
            {
                pending_t done = *p;
                memmove (p, p + 1, (numpending - i - 1) * sizeof (*p));
                numpending--;
                n--;
                if (done.kind == W_KEYUP)
                    PostKey (ev_keyup, done.key);
                else
                {
                    Agent_Exec (done.cmd);
                    free (done.cmd);
                }
            }
        }
    }
}

void Agent_FinishUpdate (double t0, double t1)
{
    int first = finishes++ == 0;

    if (capture_file[0])
    {
        if (WritePNG (capture_file, I_FrameRGB (), capture_scale, capture_aspect))
            printf ("agent_capture: %s\n", capture_file);
        else
            printf ("agent_capture: can't write %s\n", capture_file);
        capture_file[0] = 0;
    }

    if (bench_active && first)
    {
        boolean view = gamestate == GS_LEVEL && !automapactive && gametic;
        int     c[NUMCOUNTERS], i;
        int     firstframe = bench_done == 0;

        c[C_DRAWSEGS] = view ? (int)(ds_p - drawsegs) : 0;
        c[C_VISPLANES] = view ? (int)(lastvisplane - visplanes) : 0;
        c[C_VISSPRITES] = view ? (int)(vissprite_p - vissprites) : 0;
        c[C_OPENINGS] = view ? (int)(lastopening - openings) : 0;
        c[C_SUBSECTORS] = view ? sscount : 0;
        c[C_MOBJS] = gamestate == GS_LEVEL ? CountMobjs () : 0;

        StatAdd (&st_frame, t1 - (firstframe ? display_t : last_finish), firstframe);
        StatAdd (&st_render, t0 - display_t, firstframe);
        StatAdd (&st_present, t1 - t0, firstframe);
        for (i = 0; i < NUMCOUNTERS; i++)
            StatAdd (&st_counters[i], c[i], firstframe);
        bench_done++;
        bench_last = t1;
        if (bench_done >= bench_frames)
        {
            WriteBench ();
            bench_active = 0;
            bench_frames = 0;
        }
    }
    last_finish = t1;
}
