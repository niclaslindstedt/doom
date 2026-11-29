// macOS music for the SDL port: plays the MIDI from sdl/mus2mid.c with Apple's
// built-in General MIDI synth (AudioToolbox MusicPlayer + DLS synth), so music
// works without SDL_mixer or a soundfont. New code (not from id).

#ifdef __APPLE__

#include <AudioToolbox/AudioToolbox.h>

#include "music_macos.h"

static MusicPlayer   player;
static MusicSequence sequence;
static MusicTimeStamp seqlength;
static AudioUnit     output;
static float         volume = 1.0f;
static int           playing;

static void ApplyVolume (void)
{
    if (output)
        AudioUnitSetParameter (output, kHALOutputParam_Volume, kAudioUnitScope_Global, 0,
                               volume, 0);
}

static void FindOutput (void)
{
    AUGraph graph;
    UInt32  i, n;

    output = NULL;
    if (MusicSequenceGetAUGraph (sequence, &graph) || AUGraphGetNodeCount (graph, &n))
        return;
    for (i = 0; i < n; i++)
    {
        AUNode                    node;
        AudioComponentDescription desc;
        AudioUnit                 unit;

        if (AUGraphGetIndNode (graph, i, &node)
            || AUGraphNodeInfo (graph, node, &desc, &unit))
            continue;
        if (desc.componentType == kAudioUnitType_Output)
        {
            output = unit;
            break;
        }
    }
}

static MusicTimeStamp SequenceLength (int loop)
{
    UInt32         i, ntracks;
    MusicTimeStamp longest = 0;

    if (MusicSequenceGetTrackCount (sequence, &ntracks))
        return 0;
    for (i = 0; i < ntracks; i++)
    {
        MusicTrack     track;
        MusicTimeStamp len = 0;
        UInt32         size = sizeof (len);

        if (MusicSequenceGetIndTrack (sequence, i, &track)
            || MusicTrackGetProperty (track, kSequenceTrackProperty_TrackLength, &len, &size))
            continue;
        if (len > longest)
            longest = len;
    }
    if (loop)
    {
        // loop every track over the whole song, forever
        for (i = 0; i < ntracks; i++)
        {
            MusicTrack         track;
            MusicTrackLoopInfo li;

            if (MusicSequenceGetIndTrack (sequence, i, &track))
                continue;
            li.loopDuration = longest;
            li.numberOfLoops = 0;
            MusicTrackSetProperty (track, kSequenceTrackProperty_LoopInfo, &li, sizeof (li));
        }
    }
    return longest;
}

int MacMusic_Init (void)
{
    return NewMusicPlayer (&player) == noErr;
}

void MacMusic_Shutdown (void)
{
    MacMusic_Free ();
    if (player)
        DisposeMusicPlayer (player);
    player = NULL;
}

int MacMusic_Load (const void *midi, int len)
{
    CFDataRef data;

    MacMusic_Free ();
    if (!player || NewMusicSequence (&sequence))
        return 0;
    data = CFDataCreate (NULL, (const UInt8 *)midi, len);
    if (!data || MusicSequenceFileLoadData (sequence, data, kMusicSequenceFile_MIDIType, 0))
    {
        if (data)
            CFRelease (data);
        DisposeMusicSequence (sequence);
        sequence = NULL;
        return 0;
    }
    CFRelease (data);
    return 1;
}

void MacMusic_Play (int looping)
{
    if (!sequence)
        return;
    seqlength = SequenceLength (looping);
    MusicPlayerSetSequence (player, sequence);
    MusicPlayerPreroll (player);
    FindOutput ();
    ApplyVolume ();
    MusicPlayerSetTime (player, 0);
    MusicPlayerStart (player);
    playing = 1;
}

void MacMusic_Pause (void)
{
    if (sequence && playing)
        MusicPlayerStop (player);
}

void MacMusic_Resume (void)
{
    if (sequence && playing)
        MusicPlayerStart (player);
}

void MacMusic_Stop (void)
{
    if (sequence)
        MusicPlayerStop (player);
    playing = 0;
}

void MacMusic_Free (void)
{
    if (!sequence)
        return;
    MusicPlayerStop (player);
    MusicPlayerSetSequence (player, NULL);
    DisposeMusicSequence (sequence);
    sequence = NULL;
    output = NULL;
    playing = 0;
}

void MacMusic_SetVolume (float v)
{
    volume = v;
    ApplyVolume ();
}

int MacMusic_Playing (void)
{
    MusicTimeStamp t;
    if (!sequence || !playing)
        return 0;
    if (MusicPlayerGetTime (player, &t))
        return 0;
    return t < seqlength;
}

#endif
