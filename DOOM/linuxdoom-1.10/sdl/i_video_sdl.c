// SDL2 video and input for DOOM (macOS and Linux). Replaces id's X11 i_video.c.
//
// The game draws its 320x200 8-bit frame into screens[0] exactly as before.
// I_FinishUpdate converts it through the current palette (which already has
// id's gamma table applied, as in i_video.c:UploadNewPalette) and presents it
// scaled with nearest-neighbour filtering. Key translation follows
// i_video.c:xlatekey. Mouse deltas are scaled <<2 like i_video.c:I_GetEvent.
//
// Command-line options (platform layer, not in vanilla linuxdoom unless noted):
//   -1 -2 -3 -4      window scale (linuxdoom options; default: fit the desktop)
//   -scale N         window scale N
//   -fullscreen      start fullscreen (Alt/Cmd+Enter toggles)
//   -hidden          create the window hidden (agent tooling; rendering and capture still work)
//   -nograbmouse     never capture the mouse

#include <stdlib.h>
#include <string.h>

#include <SDL.h>

#include "doomstat.h"
#include "i_system.h"
#include "v_video.h"
#include "m_argv.h"
#include "d_main.h"
#include "doomdef.h"

#include "agent.h"

extern boolean menuactive;          // m_menu.c
extern int     usemouse;            // m_misc.c / g_game.c

static SDL_Window   *window;
static SDL_Renderer *renderer;
static SDL_Texture  *texture;
static Uint32        palette32[256];
static Uint32        rgbbuf[SCREENWIDTH*SCREENHEIGHT];
static int           scale = 1;
static boolean       fullscreen;
static boolean       hidden;
static boolean       nograb;
static boolean       grabbed;

Uint32 *I_FrameRGB (void) { return rgbbuf; }

//
// Key translation (see i_video.c:xlatekey)
//
static int xlatekey (SDL_Keysym *k)
{
    switch (k->sym)
    {
      case SDLK_LEFT:      return KEY_LEFTARROW;
      case SDLK_RIGHT:     return KEY_RIGHTARROW;
      case SDLK_DOWN:      return KEY_DOWNARROW;
      case SDLK_UP:        return KEY_UPARROW;
      case SDLK_ESCAPE:    return KEY_ESCAPE;
      case SDLK_RETURN:
      case SDLK_KP_ENTER:  return KEY_ENTER;
      case SDLK_TAB:       return KEY_TAB;
      case SDLK_F1:        return KEY_F1;
      case SDLK_F2:        return KEY_F2;
      case SDLK_F3:        return KEY_F3;
      case SDLK_F4:        return KEY_F4;
      case SDLK_F5:        return KEY_F5;
      case SDLK_F6:        return KEY_F6;
      case SDLK_F7:        return KEY_F7;
      case SDLK_F8:        return KEY_F8;
      case SDLK_F9:        return KEY_F9;
      case SDLK_F10:       return KEY_F10;
      case SDLK_F11:       return KEY_F11;
      case SDLK_F12:       return KEY_F12;
      case SDLK_BACKSPACE:
      case SDLK_DELETE:    return KEY_BACKSPACE;
      case SDLK_PAUSE:     return KEY_PAUSE;
      case SDLK_KP_EQUALS:
      case SDLK_EQUALS:    return KEY_EQUALS;
      case SDLK_KP_MINUS:
      case SDLK_MINUS:     return KEY_MINUS;
      case SDLK_LSHIFT:
      case SDLK_RSHIFT:    return KEY_RSHIFT;
      case SDLK_LCTRL:
      case SDLK_RCTRL:     return KEY_RCTRL;
      case SDLK_LALT:
      case SDLK_RALT:      return KEY_RALT;
      default:
        if (k->sym >= ' ' && k->sym <= '~')
        {
            int rc = k->sym;
            if (rc >= 'A' && rc <= 'Z')
                rc = rc - 'A' + 'a';
            return rc;
        }
        return 0;
    }
}

static void ToggleFullscreen (void)
{
    fullscreen = !fullscreen;
    SDL_SetWindowFullscreen (window, fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0);
}

// Capture the mouse while playing; free it in menus, while paused and in demos
// (always captured in fullscreen).
static void UpdateGrab (void)
{
    boolean want;

    want = !nograb && !hidden && usemouse
        && (SDL_GetWindowFlags (window) & SDL_WINDOW_INPUT_FOCUS)
        && (fullscreen || (gamestate == GS_LEVEL && !menuactive && !paused && !demoplayback));
    if (want != grabbed)
    {
        SDL_SetRelativeMouseMode (want ? SDL_TRUE : SDL_FALSE);
        grabbed = want;
    }
}

static int MouseButtons (Uint32 state)
{
    // DOS order: left = button 0, right = button 1, middle = button 2
    // (the defaults mouseb_fire 0, mouseb_strafe 1, mouseb_forward 2 refer to these)
    return ((state & SDL_BUTTON_LMASK) ? 1 : 0)
         | ((state & SDL_BUTTON_RMASK) ? 2 : 0)
         | ((state & SDL_BUTTON_MMASK) ? 4 : 0);
}

//
// I_StartTic: post the pending input events.
//
void I_StartTic (void)
{
    SDL_Event ev;
    event_t   event;
    int       dx = 0, dy = 0;
    boolean   moved = false;

    if (!window)
        return;

    while (SDL_PollEvent (&ev))
    {
        switch (ev.type)
        {
          case SDL_QUIT:
            I_Quit ();
            break;

          case SDL_KEYDOWN:
          case SDL_KEYUP:
            if (ev.type == SDL_KEYDOWN
                && (ev.key.keysym.sym == SDLK_RETURN || ev.key.keysym.sym == SDLK_KP_ENTER)
                && (ev.key.keysym.mod & (KMOD_ALT | KMOD_GUI)))
            {
                if (!ev.key.repeat)
                    ToggleFullscreen ();
                break;
            }
#ifdef __APPLE__
            if (ev.type == SDL_KEYDOWN && ev.key.keysym.sym == SDLK_q
                && (ev.key.keysym.mod & KMOD_GUI))
            {
                I_Quit ();
                break;
            }
#endif
            // key repeat arrives as repeated keydowns, like the DOS keyboard handler
            event.type = ev.type == SDL_KEYDOWN ? ev_keydown : ev_keyup;
            event.data1 = xlatekey (&ev.key.keysym);
            event.data2 = event.data3 = 0;
            if (event.data1)
                D_PostEvent (&event);
            break;

          case SDL_MOUSEBUTTONDOWN:
          case SDL_MOUSEBUTTONUP:
            if (!grabbed)
                break;
            event.type = ev_mouse;
            event.data1 = MouseButtons (SDL_GetMouseState (NULL, NULL));
            event.data2 = event.data3 = 0;
            D_PostEvent (&event);
            break;

          case SDL_MOUSEMOTION:
            if (!grabbed)
                break;
            dx += ev.motion.xrel;
            dy += ev.motion.yrel;
            moved = true;
            break;

          case SDL_WINDOWEVENT:
            if (ev.window.event == SDL_WINDOWEVENT_FOCUS_LOST && grabbed)
            {
                SDL_SetRelativeMouseMode (SDL_FALSE);
                grabbed = false;
            }
            break;
        }
    }

    if (moved && (dx || dy))
    {
        event.type = ev_mouse;
        event.data1 = MouseButtons (SDL_GetMouseState (NULL, NULL));
        event.data2 = dx << 2;
        event.data3 = -dy << 2;
        D_PostEvent (&event);
    }

    UpdateGrab ();
}

void I_StartFrame (void)
{
}

void I_UpdateNoBlit (void)
{
}

//
// I_FinishUpdate: present screens[0].
//
void I_FinishUpdate (void)
{
    static int lasttic;
    int        tics;
    int        i;
    double     t0;

    t0 = Agent_Now ();

    // draws little dots on the bottom of the screen (as i_video.c)
    if (devparm)
    {
        i = I_GetTime();
        tics = i - lasttic;
        lasttic = i;
        if (tics > 20) tics = 20;

        for (i=0 ; i<tics*2 ; i+=2)
            screens[0][ (SCREENHEIGHT-1)*SCREENWIDTH + i] = 0xff;
        for ( ; i<20*2 ; i+=2)
            screens[0][ (SCREENHEIGHT-1)*SCREENWIDTH + i] = 0x0;
    }

    for (i = 0; i < SCREENWIDTH*SCREENHEIGHT; i++)
        rgbbuf[i] = palette32[screens[0][i]];

    if (renderer)
    {
        SDL_UpdateTexture (texture, NULL, rgbbuf, SCREENWIDTH * 4);
        SDL_RenderClear (renderer);
        SDL_RenderCopy (renderer, texture, NULL, NULL);
        SDL_RenderPresent (renderer);
    }

    Agent_FinishUpdate (t0, Agent_Now ());
}

void I_ReadScreen (byte* scr)
{
    memcpy (scr, screens[0], SCREENWIDTH*SCREENHEIGHT);
}

//
// I_SetPalette: 768 bytes of RGB, through id's gamma table (i_video.c:UploadNewPalette)
//
void I_SetPalette (byte* palette)
{
    int i, r, g, b;

    for (i = 0; i < 256; i++)
    {
        r = gammatable[usegamma][*palette++];
        g = gammatable[usegamma][*palette++];
        b = gammatable[usegamma][*palette++];
        palette32[i] = 0xff000000u | (r << 16) | (g << 8) | b;
    }
}

void I_ShutdownGraphics (void)
{
    if (!window)
        return;
    SDL_SetRelativeMouseMode (SDL_FALSE);
    if (texture)  SDL_DestroyTexture (texture);
    if (renderer) SDL_DestroyRenderer (renderer);
    SDL_DestroyWindow (window);
    texture = NULL;
    renderer = NULL;
    window = NULL;
    SDL_QuitSubSystem (SDL_INIT_VIDEO);
}

void I_InitGraphics (void)
{
    static int    firsttime = 1;
    int           p;
    Uint32        flags;
    SDL_DisplayMode dm;

    if (!firsttime)
        return;
    firsttime = 0;

    if (SDL_InitSubSystem (SDL_INIT_VIDEO) < 0)
        I_Error ("SDL_Init video: %s", SDL_GetError ());

    hidden = M_CheckParm ("-hidden") != 0;
    fullscreen = M_CheckParm ("-fullscreen") != 0 && !hidden;
    nograb = M_CheckParm ("-nograbmouse") != 0;

    // default: the largest integer scale that fits the desktop
    scale = 1;
    if (SDL_GetDesktopDisplayMode (0, &dm) == 0)
        while ((scale + 1) * SCREENWIDTH <= dm.w * 9 / 10
               && (scale + 1) * SCREENHEIGHT <= dm.h * 85 / 100 && scale < 8)
            scale++;
    else
        scale = 2;
    if (M_CheckParm ("-1")) scale = 1;
    if (M_CheckParm ("-2")) scale = 2;
    if (M_CheckParm ("-3")) scale = 3;
    if (M_CheckParm ("-4")) scale = 4;
    p = M_CheckParm ("-scale");
    if (p && p < myargc - 1 && atoi (myargv[p+1]) > 0)
        scale = atoi (myargv[p+1]);

    flags = SDL_WINDOW_ALLOW_HIGHDPI;
    if (hidden)     flags |= SDL_WINDOW_HIDDEN;
    if (fullscreen) flags |= SDL_WINDOW_FULLSCREEN_DESKTOP;
    if (!hidden)    flags |= SDL_WINDOW_RESIZABLE;

    window = SDL_CreateWindow ("DOOM", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                               SCREENWIDTH * scale, SCREENHEIGHT * scale, flags);
    if (!window)
        I_Error ("SDL_CreateWindow: %s", SDL_GetError ());

    // vsync off: the game paces itself at 35 Hz (TICRATE) like the original
    // (OpenGL render driver: Metal waits for the display refresh even without vsync;
    // SDL falls back to its other drivers, e.g. software when headless)
    SDL_SetHint (SDL_HINT_RENDER_VSYNC, "0");
    SDL_SetHint (SDL_HINT_RENDER_DRIVER, "opengl");
    SDL_SetHint (SDL_HINT_RENDER_SCALE_QUALITY, "nearest");
    renderer = SDL_CreateRenderer (window, -1, 0);
    if (!renderer)
        fprintf (stderr, "I_InitGraphics: no SDL renderer (%s); frames are not presented\n",
                 SDL_GetError ());
    else
    {
        SDL_RendererInfo ri;
        SDL_RenderSetLogicalSize (renderer, SCREENWIDTH, SCREENHEIGHT);
        SDL_SetRenderDrawColor (renderer, 0, 0, 0, 255);
        texture = SDL_CreateTexture (renderer, SDL_PIXELFORMAT_ARGB8888,
                                     SDL_TEXTUREACCESS_STREAMING, SCREENWIDTH, SCREENHEIGHT);
        if (!texture)
            I_Error ("SDL_CreateTexture: %s", SDL_GetError ());
        SDL_GetRendererInfo (renderer, &ri);
        printf ("I_InitGraphics: SDL video driver %s, renderer %s, %dx%d (scale %d)%s\n",
                SDL_GetCurrentVideoDriver (), ri.name, SCREENWIDTH * scale,
                SCREENHEIGHT * scale, scale, hidden ? ", hidden" : "");
    }

    Agent_Init ();
}
