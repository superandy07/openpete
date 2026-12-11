/* SDL.h for the public PsyCross (cmake/psycross_public.cmake).
 *
 * The public PsyCross (SlickAmogus/PsyCross) is written against SDL2;
 * openpete links SDL3 statically, and the two cannot share one process.
 * This header stands in for SDL2's <SDL.h>: it loads SDL3 with
 * SDL_ENABLE_OLD_NAMES, which maps SDL2's renamed functions and types
 * (SDL_GameController* -> SDL_Gamepad*, SDL_mutex -> SDL_Mutex, ...) to their
 * SDL3 names. Calls whose signature or behaviour changed are ported in the
 * overlay copies under cmake/psycross_shim/overlay/. */
#ifndef OPENPETE_PSYCROSS_SDL2_COMPAT_SDL_H
#define OPENPETE_PSYCROSS_SDL2_COMPAT_SDL_H
#ifndef SDL_ENABLE_OLD_NAMES
#define SDL_ENABLE_OLD_NAMES
#endif
/* PsyCross's include/psx/r3000.h defines the MIPS cache mnemonics flush and
 * inval as macros; SDL3's SDL_IOStreamInterface has a member named flush. */
#pragma push_macro("flush")
#pragma push_macro("inval")
#undef flush
#undef inval
#include <SDL3/SDL.h>
#pragma pop_macro("inval")
#pragma pop_macro("flush")
/* SDL2's SDL_stdinc.h included these; SDL3's does not. */
#include <math.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------------
 * SDL2-signature wrappers for calls whose arguments or return changed in
 * SDL3. Each wrapper is defined first, calling the SDL3 function through a
 * parenthesised name so a same-named function-like macro below does not
 * expand inside it; the macro then routes PsyCross's SDL2-style call here.
 * ---------------------------------------------------------------------- */

/* SDL2: windowed fullscreen at desktop resolution. SDL3 expresses it as
 * SDL_WINDOW_FULLSCREEN with no exclusive mode set, the default. */
#ifndef SDL_WINDOW_FULLSCREEN_DESKTOP
#define SDL_WINDOW_FULLSCREEN_DESKTOP SDL_WINDOW_FULLSCREEN
#endif

/* SDL2: SDL_CreateWindow(title, x, y, w, h, flags). */
static inline SDL_Window *openpete_sdl2_CreateWindow(const char *title, int x, int y,
                                                     int w, int h, SDL_WindowFlags flags)
{
    SDL_Window *win = (SDL_CreateWindow)(title, w, h, flags);
    if (win && (x != (int)SDL_WINDOWPOS_UNDEFINED || y != (int)SDL_WINDOWPOS_UNDEFINED))
        SDL_SetWindowPosition(win, x, y);
    return win;
}
#undef SDL_CreateWindow
#define SDL_CreateWindow(title, x, y, w, h, flags) \
    openpete_sdl2_CreateWindow((title), (x), (y), (w), (h), (SDL_WindowFlags)(flags))

/* SDL2: int SDL_GetDesktopDisplayMode(int displayIndex, SDL_DisplayMode *mode),
 * 0 on success. */
static inline int openpete_sdl2_GetDesktopDisplayMode(int index, SDL_DisplayMode *mode)
{
    int n = 0;
    SDL_DisplayID *ids = SDL_GetDisplays(&n);
    const SDL_DisplayMode *m = (ids && index >= 0 && index < n)
        ? (SDL_GetDesktopDisplayMode)(ids[index]) : NULL;
    SDL_free(ids);
    if (!m) return -1;
    *mode = *m;
    return 0;
}
#undef SDL_GetDesktopDisplayMode
#define SDL_GetDesktopDisplayMode(index, mode) openpete_sdl2_GetDesktopDisplayMode((index), (mode))

/* SDL2: int SDL_GetCurrentDisplayMode(int displayIndex, SDL_DisplayMode *mode),
 * 0 on success. */
static inline int openpete_sdl2_GetCurrentDisplayMode(int index, SDL_DisplayMode *mode)
{
    int n = 0;
    SDL_DisplayID *ids = SDL_GetDisplays(&n);
    const SDL_DisplayMode *m = (ids && index >= 0 && index < n)
        ? (SDL_GetCurrentDisplayMode)(ids[index]) : NULL;
    SDL_free(ids);
    if (!m) return -1;
    *mode = *m;
    return 0;
}
#undef SDL_GetCurrentDisplayMode
#define SDL_GetCurrentDisplayMode(index, mode) openpete_sdl2_GetCurrentDisplayMode((index), (mode))

/* SDL2: int SDL_GetWindowDisplayMode(SDL_Window *, SDL_DisplayMode *), the
 * mode the window uses when fullscreen; 0 on success. SDL3 returns NULL for
 * windowed-fullscreen (desktop) use, so fall back to the desktop mode of the
 * window's display, which is what SDL2 reported in that case. */
static inline int openpete_sdl2_GetWindowDisplayMode(SDL_Window *win, SDL_DisplayMode *mode)
{
    const SDL_DisplayMode *m = SDL_GetWindowFullscreenMode(win);
    if (!m) m = (SDL_GetDesktopDisplayMode)(SDL_GetDisplayForWindow(win));
    if (!m) return -1;
    *mode = *m;
    return 0;
}
#undef SDL_GetWindowDisplayMode
#define SDL_GetWindowDisplayMode(win, mode) openpete_sdl2_GetWindowDisplayMode((win), (mode))

/* SDL2: char *SDL_GetBasePath(void), freed by the caller with SDL_free.
 * SDL3 returns a const string SDL owns, so hand back a copy. */
static inline char *openpete_sdl2_GetBasePath(void)
{
    const char *p = (SDL_GetBasePath)();
    return p ? SDL_strdup(p) : NULL;
}
#undef SDL_GetBasePath
#define SDL_GetBasePath() openpete_sdl2_GetBasePath()

#endif
