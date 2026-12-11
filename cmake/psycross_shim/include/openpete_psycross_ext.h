/* openpete_psycross_ext.h - the PsyCross interface openpete uses beyond the
 * public PsyCross.
 *
 * openpete was written against a private PsyCross fork. These are the names
 * it uses from that fork, with types read off openpete's call sites (and
 * matching the extern declarations openpete makes itself, where it makes
 * them). They are defined in openpete_psycross_shim.cpp: some for real, most
 * as placeholders that do nothing and report "nothing there". Each
 * placeholder notes what the game loses until it is written properly.
 *
 * Included at the end of the overlay PsyX/PsyX_public.h. */
#ifndef OPENPETE_PSYCROSS_EXT_H
#define OPENPETE_PSYCROSS_EXT_H

/* Every C and C++ source of openpete gets this header first (-include),
 * before its own #define _GNU_SOURCE and the like, so it includes nothing
 * that reads feature macros: stddef.h is the compiler's own. */
#include <stddef.h>
#ifdef __cplusplus
#include <algorithm>    /* std::find_if, std::remove_if: the private headers brought it in */
#endif

#if !defined(__cplusplus) && !defined(_WIN32)
/* strcasecmp, which the private headers brought in (POSIX <strings.h>). */
int strcasecmp(const char* a, const char* b);
int strncasecmp(const char* a, const char* b, size_t n);
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* ---- system ----------------------------------------------------------- */

union SDL_Event;

/* Hand PsyCross one SDL event that openpete's event pump did not consume.
 * After the first call PsyCross stops polling SDL itself. Real. */
void PsyX_Sys_HandleEvent(union SDL_Event* event);

/* 1: library only, no window or GL (set before PsyX_Initialise). */
extern int   g_psyx_null_gpu;
/* 1: present PsyCross's own raster rather than openpete's native one. */
extern int   g_psyx_present_native_raster;
/* Hor+ widescreen: the factor PsyCross projects geometry wider by. */
extern float g_psyx_render_aspect_factor;

void PsyX_SetDithering(int enable);

/* ---- pad -------------------------------------------------------------- */

/* The override channel: while active, player 1 reads these bits and axes
 * (PSX pad->analog order: RX, RY, LX, LY) instead of the live devices. */
extern unsigned short g_PsyX_Pad_InputOverride;
extern unsigned char  g_PsyX_Pad_AnalogOverride[4];
extern int            g_PsyX_Pad_OverrideActive;
/* Maps an SDL stick value (-32768..32767) to the PSX analog byte. */
extern unsigned char (*g_PsyX_Pad_StickMap)(int value);
/* Called when the game registers a rumble actuator table for a slot. */
extern void (*g_PsyX_Pad_ActuatorRegister)(int slot, unsigned char* table, int len);

void           PsyX_Pad_InternalPadUpdates(void);
/* The SDL_Gamepad* in a slot, or NULL. */
void*          PsyX_Pad_GetGamepad(int slot);
/* Decode player 1 from the keyboard and its gamepad; and one gamepad alone. */
void           PsyX_Pad_DecodeP1(unsigned short* bits, unsigned char axes[4]);
void           PsyX_Pad_DecodeGamepad(void* gamepad, unsigned short* bits, unsigned char axes[4]);
/* What player 1's pad last returned to the game. */
unsigned short PsyX_Pad_GetLastP1Bits(void);
void           PsyX_Pad_GetLastP1Analog(unsigned char axes[4]);
int            PsyX_Pad_P1Ready(void);

/* ---- CD --------------------------------------------------------------- */

#define PSYX_CDFS_READ_DATA 0
#define PSYX_CDFS_READ_XA   1

/* Serve image bytes [b, e) into dst; source is PSYX_CDFS_READ_*. */
typedef int  (*PsyX_CDFS_MemReadFn)(void* dst, size_t b, size_t e, int source);
typedef void (*PsyX_CDFS_ReadObserverFn)(size_t b, size_t e, int source);
void PsyX_CDFS_SetMemRead(PsyX_CDFS_MemReadFn fn);
void PsyX_CDFS_SetReadObserver(PsyX_CDFS_ReadObserverFn fn);

/* Where and when the current XA stream started (savestates carry them). */
extern int g_cdXaStartLBA;
extern int g_cdXaStartVBL;

int  PsyX_CD_QueuePending(void);
int  PsyX_CD_QueueStateSize(void);
void PsyX_CD_QueueSnapshot(void* dst);
void PsyX_CD_QueueRestore(const void* src);

/* ---- XA --------------------------------------------------------------- */

void PsyX_XA_Start(int sector, int file, int chan);
void PsyX_XA_Stop(void);
int  PsyX_XA_IsActive(void);
void PsyX_XA_PumpTo(int end_lba, long long head_f, int frames_per_lba);
int  PsyX_XA_GetCurrentSector(void);
void PsyX_XA_Stats(unsigned long long* sectors, unsigned long long* silence,
                   unsigned long long* late, unsigned long long* refused,
                   unsigned long long* reseeks);
void PsyX_XA_EndStats(unsigned long long* image_end_pumps, int* max_read_lba, int* image_sectors);
void PsyX_XA_ForceGain(float linear_gain);

/* ---- VRAM and present ------------------------------------------------- */

unsigned int PsyX_VRAM_GetSize(void);
int  PsyX_VRAM_Snapshot(void* dst, unsigned int size);      /* 0 on success */
int  PsyX_VRAM_Restore(const void* src, unsigned int size);
int  PsyX_VRAM_RestoreDelta(const void* src, unsigned int size);

/* Defined by core/renderer/native_vram.c, which declares it itself:
 * load(x, y, w, h, src), move(sx, sy, w, h, dx, dy), clear(x, y, w, h, r, g, b). */
typedef struct PsyX_VRAMOps PsyX_VRAMOps;
void PsyX_SetVRAMOpCallbacks(const PsyX_VRAMOps* ops);
void PsyX_SetVRAMDirtyCallback(void (*cb)(int x, int y, int w, int h));

int  GR_GetPresentSceneSize(int* out_w, int* out_h);         /* 1 if there is one */
int  GR_ReadPresentSceneRGBA(unsigned char* pixels, int w, int h, unsigned int gl_format);
void GR_PresentCroppedToWindow(void);
int  GR_PresentPBO_RingDepth(void);
int  GR_PresentPBO_Pending(void);
int  GR_PresentPBO_Submit(unsigned int gl_format, int* out_w, int* out_h);
unsigned char* GR_PresentPBO_Map(int* out_w, int* out_h);
void GR_PresentPBO_Unmap(void);

/* ---- SPU -------------------------------------------------------------- */

typedef struct PsyX_SPUAL_VoiceHead {
    unsigned int addr, loop_addr;        /* SPU RAM byte addresses */
    unsigned int decode_lo, decode_hi;   /* the span the decoder has read */
    unsigned int pitch;
    long long    dec;                    /* samples decoded since key-on */
    int          head;
    unsigned int head_block, head_in_block;
    int          key_on_pending;
    int          al_state, al_offset;    /* the OpenAL source's state and offset */
} PsyX_SPUAL_VoiceHead;
int PsyX_SPUAL_GetVoiceHead(int voice, PsyX_SPUAL_VoiceHead* out); /* 0: none */
int PsyX_SPUAL_GetVoiceEnvelope(int voice, int* keyed_on);
void PsyX_SPUAL_TickEnvelope(int samples);

/* Replace the sample a voice keys on with host PCM. */
typedef struct PsyX_SPUAL_SampleOverride PsyX_SPUAL_SampleOverride;
struct PsyX_SPUAL_SampleOverride {
    const short*   pcm;            /* int16 PCM */
    int            count;
    unsigned int   rate;
    int            loop_start, loop_len;
    int            flat;                 /* 1: play at rate, ignore the voice's pitch */
    void         (*done)(PsyX_SPUAL_SampleOverride* ov);
    int            rings_out;            /* set by PsyCross: the PCM outlasts the stock sample */
};
typedef int (*PsyX_SPUAL_SampleOverrideFn)(int voice, unsigned int addr, int stock_samples,
                                           int stock_loops, PsyX_SPUAL_SampleOverride* out);
void PsyX_SPUAL_SetSampleOverride(PsyX_SPUAL_SampleOverrideFn fn);

const unsigned char* PsyX_SPUAL_MemPtr(unsigned int* size);
int  PsyX_SPUAL_SampleByteLength(const unsigned char* adpcm, int avail);
int  PsyX_SPUAL_DecodeSample(const unsigned char* adpcm, int len, short* out,
                             int* loop_start, int* loop_len);

void PsyX_SPUAL_Speculate(int on, int commit);
void PsyX_SPUAL_StopOrphans(void);
unsigned int PsyX_SPUAL_StateSize(void);
int  PsyX_SPUAL_SnapshotState(void* dst, unsigned int size);
int  PsyX_SPUAL_RestoreState(const void* src, unsigned int size);
unsigned int PsyX_SPUAL_MemSize(void);
int  PsyX_SPUAL_SnapshotMem(void* dst, unsigned int size);
int  PsyX_SPUAL_RestoreMem(const void* src, unsigned int size);

void PsyX_SPUAL_SetCapture(int on);
int  PsyX_SPUAL_CaptureActive(void);
int  PsyX_SPUAL_CaptureDrain(short* out, int max_frames);
void PsyX_SPUAL_CaptureStats(unsigned long long* produced, unsigned long long* dropped);
void PsyX_SPUAL_CaptureResetStats(void);
void PsyX_SPUAL_CDInputStats(unsigned long long* frames, unsigned long long* starved);

int  PsyX_SPUAL_HostBufferCreate(const short* pcm, int frames, int channels, unsigned int rate);
int  PsyX_SPUAL_HostPlay(int buffer, float gain, int persist);
void PsyX_SPUAL_HostStopAll(void);
void PsyX_SPUAL_HostStreamStart(int channels, unsigned int rate);
void PsyX_SPUAL_HostStreamStop(void);
int  PsyX_SPUAL_HostStreamSpace(void);
int  PsyX_SPUAL_HostStreamPush(const short* pcm, int frames);
void PsyX_SPUAL_HostStreamSetGain(float gain);

#ifdef __cplusplus
}
#endif

#endif /* OPENPETE_PSYCROSS_EXT_H */
