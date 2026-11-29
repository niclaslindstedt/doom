// SDL2 sound for DOOM (macOS and Linux). Replaces id's OSS i_sound.c.
//
// Sound effects: id's own in-process mixer from i_sound.c (getsfx, addsfx,
// I_SetChannels, the mixing loop of I_UpdateSound), unchanged in what it
// computes: 8 channels, 8-bit samples through vol_lookup, x^2 stereo
// separation, steptable pitch. Instead of the synchronous write to /dev/dsp
// (or the SNDINTR timer), the mixing loop runs in the SDL audio callback.
//
// Music: linuxdoom had none (I_RegisterSong etc. were dummies). Here the MUS
// lumps are converted to MIDI (sdl/mus2mid.c) and played with Apple's
// built-in synth on macOS (sdl/music_macos.c) or SDL_mixer on Linux, standing
// in for the DOS sound card. Linux without SDL_mixer: no music.
//
// Command-line options (as in DOS DOOM): -nosound, -nosfx, -nomusic.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#include <SDL.h>
#ifdef HAVE_MIXER
#include <SDL_mixer.h>
#endif

#include "z_zone.h"
#include "i_system.h"
#include "i_sound.h"
#include "m_argv.h"
#include "m_misc.h"
#include "w_wad.h"
#include "doomdef.h"

#include "mus2mid.h"

#if defined(__APPLE__) && !defined(HAVE_MIXER)
#define MUSIC_MACOS
#include "music_macos.h"
#endif

#define SAMPLECOUNT		512
#define NUM_CHANNELS		8
#define SAMPLERATE		11025	// Hz, rate of the raw sfx data

static int		lengths[NUMSFX];

static unsigned int	channelstep[NUM_CHANNELS];
static unsigned int	channelstepremainder[NUM_CHANNELS];
static unsigned char*	channels[NUM_CHANNELS];
static unsigned char*	channelsend[NUM_CHANNELS];
static int		channelstart[NUM_CHANNELS];
static int		channelhandles[NUM_CHANNELS];
static int		channelids[NUM_CHANNELS];
static int		steptable[256];
static int		vol_lookup[128*256];
static int*		channelleftvol_lookup[NUM_CHANNELS];
static int*		channelrightvol_lookup[NUM_CHANNELS];

static SDL_SpinLock	mixlock;
static int		outrate = SAMPLERATE;
static boolean		sfx_on;
static boolean		music_on;
static SDL_AudioDeviceID audiodev;	// without SDL_mixer

//
// getsfx: as i_sound.c (load the lump, pad it, keep it static)
//
static void* getsfx (char* sfxname, int* len)
{
    unsigned char*	sfx;
    unsigned char*	paddedsfx;
    int			i;
    int			size;
    int			paddedsize;
    char		name[20];
    int			sfxlump;

    sprintf(name, "ds%s", sfxname);

    // Sounds missing from the IWAD (e.g. DOOM II sounds with shareware) use
    // the pistol, as in i_sound.c.
    if ( W_CheckNumForName(name) == -1 )
      sfxlump = W_GetNumForName("dspistol");
    else
      sfxlump = W_GetNumForName(name);

    size = W_LumpLength( sfxlump );
    sfx = (unsigned char*)W_CacheLumpNum( sfxlump, PU_STATIC );

    paddedsize = ((size-8 + (SAMPLECOUNT-1)) / SAMPLECOUNT) * SAMPLECOUNT;
    paddedsfx = (unsigned char*)Z_Malloc( paddedsize+8, PU_STATIC, 0 );
    memcpy(  paddedsfx, sfx, size );
    for (i=size ; i<paddedsize+8 ; i++)
        paddedsfx[i] = 128;

    Z_Free( sfx );
    *len = paddedsize;
    return (void *) (paddedsfx + 8);
}

//
// addsfx: as i_sound.c
//
static int addsfx (int sfxid, int volume, int step, int seperation)
{
    static unsigned short	handlenums = 0;
    int		i;
    int		rc = -1;
    int		oldest = gametic;
    int		oldestnum = 0;
    int		slot;
    int		rightvol;
    int		leftvol;

    // Chainsaw troubles.
    // Play these sound effects only one at a time.
    if ( sfxid == sfx_sawup
	 || sfxid == sfx_sawidl
	 || sfxid == sfx_sawful
	 || sfxid == sfx_sawhit
	 || sfxid == sfx_stnmov
	 || sfxid == sfx_pistol	 )
    {
	for (i=0 ; i<NUM_CHANNELS ; i++)
	{
	    if ( (channels[i]) && (channelids[i] == sfxid) )
	    {
		channels[i] = 0;
		break;
	    }
	}
    }

    // Loop all channels to find oldest SFX.
    for (i=0; (i<NUM_CHANNELS) && (channels[i]); i++)
    {
	if (channelstart[i] < oldest)
	{
	    oldestnum = i;
	    oldest = channelstart[i];
	}
    }

    if (i == NUM_CHANNELS)
	slot = oldestnum;
    else
	slot = i;

    channels[slot] = (unsigned char *) S_sfx[sfxid].data;
    channelsend[slot] = channels[slot] + lengths[sfxid];

    if (!handlenums)
	handlenums = 100;
    channelhandles[slot] = rc = handlenums++;

    // SDL port: the step is per output sample; output may run faster than 11025 Hz
    channelstep[slot] = (unsigned int)(((unsigned long long)step * SAMPLERATE) / outrate);
    channelstepremainder[slot] = 0;
    channelstart[slot] = gametic;

    seperation += 1;
    leftvol = volume - ((volume*seperation*seperation) >> 16);
    seperation = seperation - 257;
    rightvol = volume - ((volume*seperation*seperation) >> 16);

    if (rightvol < 0 || rightvol > 127)
	I_Error("rightvol out of bounds");
    if (leftvol < 0 || leftvol > 127)
	I_Error("leftvol out of bounds");

    channelleftvol_lookup[slot] = &vol_lookup[leftvol*256];
    channelrightvol_lookup[slot] = &vol_lookup[rightvol*256];
    channelids[slot] = sfxid;

    return rc;
}

//
// Mixing loop of i_sound.c:I_UpdateSound, writing (adding) to an SDL buffer.
//
static void MixSfx (Sint16 *out, int frames, boolean add)
{
    unsigned int	sample;
    int			dl, dr;
    int			chan;

    SDL_AtomicLock (&mixlock);
    while (frames--)
    {
	dl = add ? out[0] : 0;
	dr = add ? out[1] : 0;

	for ( chan = 0; chan < NUM_CHANNELS; chan++ )
	{
	    if (channels[ chan ])
	    {
		sample = *channels[ chan ];
		dl += channelleftvol_lookup[ chan ][sample];
		dr += channelrightvol_lookup[ chan ][sample];
		channelstepremainder[ chan ] += channelstep[ chan ];
		channels[ chan ] += channelstepremainder[ chan ] >> 16;
		channelstepremainder[ chan ] &= 65536-1;

		if (channels[ chan ] >= channelsend[ chan ])
		    channels[ chan ] = 0;
	    }
	}

	if (dl > 0x7fff) dl = 0x7fff; else if (dl < -0x8000) dl = -0x8000;
	if (dr > 0x7fff) dr = 0x7fff; else if (dr < -0x8000) dr = -0x8000;
	out[0] = dl;
	out[1] = dr;
	out += 2;
    }
    SDL_AtomicUnlock (&mixlock);
}

static void SDLCALL AudioCallback (void *udata, Uint8 *stream, int len)
{
    MixSfx ((Sint16 *)stream, len / 4, (boolean)(intptr_t)udata);
}

//
// SFX API
//
void I_SetChannels (void)
{
  int		i;
  int		j;
  int*	steptablemid = steptable + 128;

  for (i=-128 ; i<128 ; i++)
    steptablemid[i] = (int)(pow(2.0, (i/64.0))*65536.0);

  for (i=0 ; i<128 ; i++)
    for (j=0 ; j<256 ; j++)
      vol_lookup[i*256+j] = (i*(j-128)*256)/127;
}

void I_SetSfxVolume (int volume)
{
  snd_SfxVolume = volume;
}

int I_GetSfxLumpNum (sfxinfo_t* sfx)
{
    char namebuf[9];
    sprintf(namebuf, "ds%s", sfx->name);
    return W_GetNumForName(namebuf);
}

int I_StartSound (int id, int vol, int sep, int pitch, int priority)
{
    priority = 0;
    if (!sfx_on)
	return id;
    SDL_AtomicLock (&mixlock);
    id = addsfx( id, vol, steptable[pitch], sep );
    SDL_AtomicUnlock (&mixlock);
    return id;
}

// As i_sound.c: not implemented there either (sounds play to their end).
void I_StopSound (int handle)
{
  handle = 0;
}

int I_SoundIsPlaying (int handle)
{
    return gametic < handle;
}

// Mixing happens in the audio callback.
void I_UpdateSound (void)
{
}

void I_SubmitSound (void)
{
}

void I_UpdateSoundParams (int handle, int vol, int sep, int pitch)
{
  handle = vol = sep = pitch = 0;
}

void I_ShutdownSound (void)
{
#ifdef HAVE_MIXER
    if (sfx_on || music_on)
    {
	Mix_HaltMusic ();
	Mix_CloseAudio ();
    }
#else
    if (audiodev)
	SDL_CloseAudioDevice (audiodev);
    audiodev = 0;
#endif
    sfx_on = music_on = false;
}

void I_InitSound (void)
{
    int		i;
    boolean	want_sfx, want_music;

    // Pre-cache all sound data, even with sound off: s_sound.c expects it
    // (it complains about every sound that is not cached).
    for (i=1 ; i<NUMSFX ; i++)
    {
	// Alias? Example is the chaingun sound linked to pistol.
	if (!S_sfx[i].link)
	{
	    S_sfx[i].data = getsfx( S_sfx[i].name, &lengths[i] );
	}
	else
	{
	    S_sfx[i].data = S_sfx[i].link->data;
	    // SDL port: i_sound.c divided the index by sizeof(sfxinfo_t) here,
	    // which gave the linked sounds (chaingun) length 0: silent.
	    lengths[i] = lengths[S_sfx[i].link - S_sfx];
	}
    }

    want_sfx = !M_CheckParm ("-nosound") && !M_CheckParm ("-nosfx");
    want_music = !M_CheckParm ("-nosound") && !M_CheckParm ("-nomusic");
#if !defined(HAVE_MIXER) && !defined(MUSIC_MACOS)
    want_music = false;
#endif
    if (!want_sfx && !want_music)
    {
	fprintf (stderr, "I_InitSound: sound disabled\n");
	return;
    }

    if (SDL_InitSubSystem (SDL_INIT_AUDIO) < 0)
    {
	fprintf (stderr, "I_InitSound: SDL audio: %s\n", SDL_GetError ());
	return;
    }

#ifdef HAVE_MIXER
    // 44.1 kHz for the MIDI synth; sfx are stepped at 11025/44100 (sample and hold)
    outrate = 44100;
    if (Mix_OpenAudio (outrate, AUDIO_S16SYS, 2, 1024) < 0)
    {
	fprintf (stderr, "I_InitSound: Mix_OpenAudio: %s\n", Mix_GetError ());
	return;
    }
    {
	int freq, chans;
	Uint16 fmt;
	Mix_QuerySpec (&freq, &fmt, &chans);
	if (fmt != AUDIO_S16SYS || chans != 2)
	{
	    fprintf (stderr, "I_InitSound: unexpected mixer format\n");
	    Mix_CloseAudio ();
	    return;
	}
	outrate = freq;
    }
    if (want_sfx)
	Mix_SetPostMix (AudioCallback, (void *)1);
    music_on = want_music;
#else
    if (want_sfx)
    {
	SDL_AudioSpec want, have;
	SDL_zero (want);
	want.freq = SAMPLERATE;
	want.format = AUDIO_S16SYS;
	want.channels = 2;
	want.samples = SAMPLECOUNT;
	want.callback = AudioCallback;
	want.userdata = (void *)0;
	audiodev = SDL_OpenAudioDevice (NULL, 0, &want, &have, SDL_AUDIO_ALLOW_FREQUENCY_CHANGE);
	if (!audiodev)
	{
	    fprintf (stderr, "I_InitSound: SDL_OpenAudioDevice: %s\n", SDL_GetError ());
	    return;
	}
	outrate = have.freq;
    }
#endif

    sfx_on = want_sfx;
#ifndef HAVE_MIXER
    if (audiodev)
	SDL_PauseAudioDevice (audiodev, 0);
#endif
#ifdef MUSIC_MACOS
    if (want_music)
	music_on = MacMusic_Init ();
#endif
    fprintf (stderr, "I_InitSound: sound module ready, %d Hz (sfx %s, music %s)\n", outrate,
	     sfx_on ? "on" : "off", music_on ? "on" : "off");
}

//
// MUSIC API: MUS -> MIDI (sdl/mus2mid.c), played with SDL_mixer (Linux) or
// Apple's built-in synth (macOS, sdl/music_macos.c).
//
#ifdef HAVE_MIXER
static Mix_Music*	song;
#endif
static void*		songmidi;

void I_InitMusic (void)
{
}

void I_ShutdownMusic (void)
{
    I_UnRegisterSong (1);
#ifdef MUSIC_MACOS
    if (music_on)
	MacMusic_Shutdown ();
    music_on = false;
#endif
}

void I_SetMusicVolume (int volume)
{
    // Internal state variable (as i_sound.c).
    snd_MusicVolume = volume;
    if (!music_on)
	return;
    // the menu slider is 0-15
    if (volume > 15)
	volume = 15;
#ifdef HAVE_MIXER
    Mix_VolumeMusic (volume * MIX_MAX_VOLUME / 15);
#elif defined(MUSIC_MACOS)
    MacMusic_SetVolume (volume / 15.0f);
#endif
}

void I_PauseSong (int handle)
{
    handle = 0;
    if (!music_on)
	return;
#ifdef HAVE_MIXER
    Mix_PauseMusic ();
#elif defined(MUSIC_MACOS)
    MacMusic_Pause ();
#endif
}

void I_ResumeSong (int handle)
{
    handle = 0;
    if (!music_on)
	return;
#ifdef HAVE_MIXER
    Mix_ResumeMusic ();
#elif defined(MUSIC_MACOS)
    MacMusic_Resume ();
#endif
}

void I_PlaySong (int handle, int looping)
{
    handle = 0;
    if (!music_on || !songmidi)
	return;
#ifdef HAVE_MIXER
    if (song)
	Mix_PlayMusic (song, looping ? -1 : 1);
#elif defined(MUSIC_MACOS)
    MacMusic_Play (looping);
#endif
    I_SetMusicVolume (snd_MusicVolume);
}

void I_StopSong (int handle)
{
    handle = 0;
    if (!music_on)
	return;
#ifdef HAVE_MIXER
    Mix_HaltMusic ();
#elif defined(MUSIC_MACOS)
    MacMusic_Stop ();
#endif
}

void I_UnRegisterSong (int handle)
{
    handle = 0;
#ifdef HAVE_MIXER
    if (song)
    {
	Mix_HaltMusic ();
	Mix_FreeMusic (song);
    }
    song = NULL;
#elif defined(MUSIC_MACOS)
    if (music_on)
	MacMusic_Free ();
#endif
    free (songmidi);
    songmidi = NULL;
}

int I_RegisterSong (void* data)
{
    int		midilen;

    if (!music_on)
	return 1;
    I_UnRegisterSong (1);
    songmidi = Mus2Mid ((const unsigned char *)data, &midilen);
    if (!songmidi)
    {
	fprintf (stderr, "I_RegisterSong: not a MUS lump\n");
	return 1;
    }
#ifdef HAVE_MIXER
    song = Mix_LoadMUSType_RW (SDL_RWFromConstMem (songmidi, midilen), MUS_MID, 1);
    if (!song)
	fprintf (stderr, "I_RegisterSong: %s (FluidSynth needs a SoundFont: set SDL_SOUNDFONTS)\n",
		 Mix_GetError ());
#elif defined(MUSIC_MACOS)
    if (!MacMusic_Load (songmidi, midilen))
	fprintf (stderr, "I_RegisterSong: can't load the MIDI data\n");
#endif
    return 1;
}

int I_QrySongPlaying (int handle)
{
    handle = 0;
    if (!music_on)
	return 0;
#ifdef HAVE_MIXER
    return Mix_PlayingMusic ();
#elif defined(MUSIC_MACOS)
    return MacMusic_Playing ();
#else
    return 0;
#endif
}
