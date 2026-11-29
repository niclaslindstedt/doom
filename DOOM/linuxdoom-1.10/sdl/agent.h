// Agent tooling for the SDL port: commands to place the player, capture frames,
// measure frame times and dump game state as JSON. Not part of vanilla DOOM.
// See AGENTS.md at the top of the repository.

#ifndef __AGENT__
#define __AGENT__

#include "doomtype.h"

void   Agent_Init (void);                   // from I_InitGraphics: queue +commands, -agentexec
void   Agent_BeginDisplay (void);           // from d_main.c:D_Display (start of each frame)
void   Agent_FinishUpdate (double t0, double t1);   // from I_FinishUpdate (present start/end)
double Agent_Now (void);                    // milliseconds

// d_main.c:D_Display draws the pause plaque only while this is true (agent_showpause)
extern boolean agent_showpause;

#endif
