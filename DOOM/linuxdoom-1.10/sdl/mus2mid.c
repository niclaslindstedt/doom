// MUS -> standard MIDI file (format 0) for the SDL port's music.
// New code (not from id). MUS plays at 140 ticks per second; the MIDI file uses
// 70 ticks per quarter note at 500000 us per quarter, which is the same rate.
// MUS channel 15 is percussion (MIDI channel 9); the other MUS channels get
// MIDI channels in order of first use, skipping 9.

#include <stdlib.h>
#include <string.h>

#include "mus2mid.h"

typedef struct
{
    unsigned char *data;
    int            len, cap;
} buf_t;

static void put (buf_t *b, int c)
{
    if (b->len == b->cap)
    {
        b->cap = b->cap ? b->cap * 2 : 4096;
        b->data = realloc (b->data, b->cap);
    }
    b->data[b->len++] = (unsigned char)c;
}

static void put_varlen (buf_t *b, unsigned int v)
{
    unsigned char tmp[5];
    int           n = 0;

    tmp[n++] = v & 0x7f;
    while ((v >>= 7))
        tmp[n++] = (v & 0x7f) | 0x80;
    while (n--)
        put (b, tmp[n]);
}

static void put_event (buf_t *b, unsigned int *delay, int status, int d1, int d2)
{
    put_varlen (b, *delay);
    *delay = 0;
    put (b, status);
    put (b, d1 & 0x7f);
    if (d2 >= 0)
        put (b, d2 & 0x7f);
}

// MUS controller numbers 1-9 -> MIDI controllers (0 is the program change)
static const int ctrlmap[10] = { -1, 0, 1, 7, 10, 11, 91, 93, 64, 67 };
// MUS system events 10-14 -> MIDI channel mode messages
static const int sysmap[15] = { -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, 120, 123, 126, 127, 121 };

void *Mus2Mid (const unsigned char *mus, int *outlen)
{
    buf_t          trk = { 0 }, out = { 0 };
    const unsigned char *p, *end;
    int            scorelen, scorestart;
    int            chanmap[16], volume[16], nextchan = 0;
    unsigned int   delay = 0;
    int            i, done = 0;

    if (memcmp (mus, "MUS\x1a", 4))
        return NULL;
    scorelen = mus[4] | (mus[5] << 8);
    scorestart = mus[6] | (mus[7] << 8);
    p = mus + scorestart;
    end = p + scorelen;

    for (i = 0; i < 16; i++)
    {
        chanmap[i] = -1;
        volume[i] = 127;
    }

    // tempo: 500000 us per quarter note
    put_varlen (&trk, 0);
    put (&trk, 0xff); put (&trk, 0x51); put (&trk, 3);
    put (&trk, 0x07); put (&trk, 0xa1); put (&trk, 0x20);

    while (!done && p < end)
    {
        int desc = *p++;
        int type = (desc >> 4) & 7;
        int mch = desc & 15;
        int ch;

        if (chanmap[mch] < 0)
        {
            if (mch == 15)
                chanmap[mch] = 9;
            else
            {
                if (nextchan == 9)
                    nextchan++;
                chanmap[mch] = nextchan++ & 15;
            }
        }
        ch = chanmap[mch];

        switch (type)
        {
          case 0:   // release note
            put_event (&trk, &delay, 0x80 | ch, *p++, 64);
            break;
          case 1:   // play note
          {
            int note = *p++;
            if (note & 0x80)
                volume[mch] = *p++ & 0x7f;
            put_event (&trk, &delay, 0x90 | ch, note & 0x7f, volume[mch]);
            break;
          }
          case 2:   // pitch wheel: 0-255, 128 is centre
          {
            int v = *p++ * 64;
            put_event (&trk, &delay, 0xe0 | ch, v & 0x7f, (v >> 7) & 0x7f);
            break;
          }
          case 3:   // system event
          {
            int c = *p++;
            if (c < 15 && sysmap[c] >= 0)
                put_event (&trk, &delay, 0xb0 | ch, sysmap[c], 0);
            break;
          }
          case 4:   // change controller
          {
            int c = *p++;
            int v = *p++;
            if (v > 127)
                v = 127;
            if (c == 0)
                put_event (&trk, &delay, 0xc0 | ch, v, -1);
            else if (c < 10)
                put_event (&trk, &delay, 0xb0 | ch, ctrlmap[c], v);
            break;
          }
          case 5:   // end of measure
            break;
          case 6:   // score end
            done = 1;
            break;
          default:  // unused
            done = 1;
            break;
        }

        if (desc & 0x80)
        {
            unsigned int t = 0;
            int          c;
            do
            {
                c = *p++;
                t = (t << 7) | (c & 0x7f);
            } while ((c & 0x80) && p < end);
            delay += t;
        }
    }

    // end of track
    put_varlen (&trk, delay);
    put (&trk, 0xff); put (&trk, 0x2f); put (&trk, 0);

    // header: format 0, 1 track, 70 ticks per quarter note
    {
        static const unsigned char hdr[] = { 'M','T','h','d', 0,0,0,6, 0,0, 0,1, 0,70, 'M','T','r','k' };
        for (i = 0; i < (int)sizeof (hdr); i++)
            put (&out, hdr[i]);
        put (&out, (trk.len >> 24) & 0xff);
        put (&out, (trk.len >> 16) & 0xff);
        put (&out, (trk.len >> 8) & 0xff);
        put (&out, trk.len & 0xff);
        for (i = 0; i < trk.len; i++)
            put (&out, trk.data[i]);
    }
    free (trk.data);
    *outlen = out.len;
    return out.data;
}
