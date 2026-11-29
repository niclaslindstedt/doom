#ifndef __MUS2MID__
#define __MUS2MID__

// Convert a MUS lump to a standard MIDI file in a malloc'd buffer (free() it).
// Returns NULL if the data is not MUS.
void *Mus2Mid (const unsigned char *mus, int *outlen);

#endif
