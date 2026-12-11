# psycross-shim: openpete on the public PsyCross

openpete is built against a private PsyCross fork (`tyscorp/PsyCross`,
branch `openpete`). This branch builds it against a public one instead:
[SlickAmogus/PsyCross](https://github.com/SlickAmogus/PsyCross) (MIT, from
the sh1pc Silent Hill port, and it builds on macOS). The submodule stays as
published. Everything that differs is here.

## What's here

| Path | What it is |
|---|---|
| `../psycross_public.cmake` | Builds `psycross_static` from the submodule, swapping in the overlays |
| `../psycross_sdl2_compat/` | Lets PsyCross's SDL2 code compile against openpete's SDL3: the old names, plus wrappers where a signature changed |
| `third_party/PsyCross/src/...` | Overlays: SDL3 ports of the files that needed more than renames (main/events, pad, SDL audio). Each file says at its top what changed |
| `include/PsyX/PsyX_public.h` | Overlay of the public header: left-stick keys and openpete's `PsyX_Initialise` |
| `include/openpete_psycross_ext.h` | Declares the ~100 names openpete uses that only the private fork had. Every openpete source gets it via `-include` |
| `openpete_psycross_shim.cpp` | Defines them. Most are placeholders |
| `feed_root/` | Lets openpete's relative include of the private `PsyX_SPUFeed.h` resolve (see its README) |

## Stages

1. **Link** (this commit). openpete compiles against the public PsyCross,
   and every PsyCross name it uses is defined. Real so far:
   `PsyX_Sys_HandleEvent`, the SDL3 port, `PsyX_Initialise`'s int result and
   hidden start, and the SPU ADPCM length and decode functions.
2. **Boot and draw.** The disc read callback (`PsyX_CDFS_SetMemRead`): until
   it's wired, no disc loads. Then the pad override channel and decode
   (recorded input, run-ahead), VRAM snapshot and op callbacks (savestates,
   the native renderer's VRAM mirror), present read-back (screenshots,
   recording), and `g_psyx_null_gpu`.
3. **Sound.** XA streaming (music, speech), SPU savestate, speculation and
   capture, sample replacement, host buffers and streams, the device feed.

Each placeholder in `openpete_psycross_shim.cpp` says what's missing until
it's written. Placeholders answer "nothing there" (size 0, inactive, no
frame), which openpete's callers already handle.

## Checked so far

Linux (Ubuntu 24.04, GCC): the core, the RHI and the shared game code build
with openpete's strict warnings. Nothing a game build needs is left
unresolved. A game executable can't be built without its recompiled code,
which comes from your own disc (`scripts/regen-recomp.sh`), so linking a game
and running it is the next check, on a Mac.
