#ifndef __MUSIC_MACOS__
#define __MUSIC_MACOS__

// MIDI playback with Apple's built-in synth (sdl/music_macos.c)
int  MacMusic_Init (void);
void MacMusic_Shutdown (void);
int  MacMusic_Load (const void *midi, int len);
void MacMusic_Play (int looping);
void MacMusic_Pause (void);
void MacMusic_Resume (void);
void MacMusic_Stop (void);
void MacMusic_Free (void);
void MacMusic_SetVolume (float v);     // 0..1
int  MacMusic_Playing (void);

#endif
