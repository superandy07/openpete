/* openpete overlay of PsyCross src/audio/PsyX_SPUSoftware.cpp
 * (SlickAmogus/PsyCross, MIT License, Copyright (c) 2020 REDRIVER2 Project).
 *
 * Unchanged except for the savestate and speculation hooks at the end of the
 * file (PsyX_SPUSoftware_Core*), which openpete_psycross_shim.cpp builds
 * PsyX_SPUAL_SnapshotState / RestoreState / Speculate on. They live here
 * because the core and its mutex are this file's own. To read the core's
 * registers they see SPUCore's private members as public: the headers it
 * pulls in are included first, so only SPUCore's own access changes, and
 * access does not change the layout on the compilers openpete builds with. */
#define PSYX_SPUAL_BACKEND_PREFIX PsyX_SPUSoftware
#include "PsyX_SPUBackendRename.h"
#include "PsyX_SPUAL_ext.h"
#include "psx/libspu.h"
#include "PsyX_IdealReverb.h"
#include "PsyX_ReferenceResampler.h"
#include "PsyX_ReferenceReverb.h"
#include "PsyX_SPUReverb.h"
#include <deque>
#include <stdint.h>
#include <stddef.h>
#include <type_traits>
#include <string.h>
#define private public
#include "PsyX_SPUCore.h"
#undef private
#include "PsyX_XAStream.h"
#include "PsyX_ReferenceXA.h"
#include "PsyX_SPUSpatial.h"
#include "PsyX/PsyX_audio.h"

#include "../PsyX_main.h"

#include <SDL.h>
#include <algorithm>
#include <vector>

#if defined(__GNUC__) && !defined(_WIN32)
#define PSX_API_EXPORT __attribute__((visibility("default")))
#else
#define PSX_API_EXPORT
#endif

namespace
{
/* Constructed on first use, not at static init: SPUCore embeds 512 KiB of SPU
 * RAM plus the Ideal (2 MiB) and Reference (~4.6 MiB) reverb delay lines, all
 * zero-filled by its ctor. As a namespace-scope object that cost was paid by
 * every launch, including the default legacy OpenAL backend which never
 * touches this TU. */
PsyX::SPUCore& g_spu()
{
	static PsyX::SPUCore instance;
	return instance;
}
PsyX_XAStream* g_xa = nullptr;
PsyX_ReferenceXA* g_referenceXa = nullptr;
SDL_mutex* g_spuMutex = nullptr;
bool g_initialized = false;
PsyXAudioConfig g_audioConfig{};
bool g_audioConfigured = false;
bool g_xaPaused = false;
PsyX::RendererMode g_renderer = PsyX::RendererMode::Exact;
PsyX::ClipMode g_clipMode = PsyX::ClipMode::None;
PsyXAudioDither g_dither = PSYX_AUDIO_DITHER_NONE;
bool g_rendererConfigValid = true;
/* Spatial output: the core still synthesises and reverbs exactly as it does
 * for the stereo sink, but its per-voice taps are placed in a speaker field
 * by OpenAL instead of being downmixed here. Opt-in via audio_spatial. */
bool g_spatialRequested = false;
int  g_spatialSpeakers = 0;

/* Emitter azimuth side-channel (PSX Q12 angle: 0 = dead ahead, positive =
 * right, 4096 = full circle). The game recovers each emitter true bearing
 * before collapsing it to an L/R balance, and hands it over here. These were
 * empty stubs, so the software SPU threw the whole thing away and the spatial
 * sink had nothing to place voices by except the L/R balance -- which only
 * spans the front arc, so nothing could ever come from behind and anything
 * near-centred collapsed into one speaker. Reported as "positional audio does
 * not work" on 5.1, 2026-10-01.
 *
 * Same claim contract as the legacy renderer: a key-on is accompanied by a
 * start-address write, and the stash is claimed there only by the thread that
 * armed it and within a short TTL. Sequencer note-ons run on another thread,
 * so they can neither steal an in-flight azimuth nor inherit an orphan. */
#define AZIMUTH_STASH_TTL_MS 100

int    g_voiceAzQ12[PsyX::kNumVoices];
int    g_voiceAzValid[PsyX::kNumVoices];
int    s_nextAzQ12    = 0;
int    s_nextAzValid  = 0;
Uint32 s_nextAzThread = 0;
Uint32 s_nextAzMs     = 0;

/* Master-exempt key-ons (SPUCore::SetVoiceMasterExempt), armed around the PC
 * pause menu's cue. Same thread contract as the azimuth stash: a sequencer
 * note-on keyed while it is armed must stay under the game's master mute. */
int    s_keyOnExempt       = 0;
Uint32 s_keyOnExemptThread = 0;
uint32_t g_idealNativePhase = 0;

void EnsureConfig()
{
    if (!g_audioConfigured)
    {
        PsyX_AudioDefaultConfig(&g_audioConfig);
        g_audioConfigured = true;
    }
}

/* Feeds the core the XA/CD frames a block is about to consume. The stereo
 * sink does this inline in its callback; the spatial pump has no callback of
 * its own, so it calls this first and the core mixes CD exactly as before. */
void SpatialXaPump(void*, int frames)
{
    static std::vector<int16_t> xa;
    xa.resize(static_cast<size_t>(frames) * 2u);
    SDL_LockMutex(g_spuMutex);
    uint32_t xaFrames = g_xa && !g_xaPaused ?
        PsyX_XAStream_Pop44100Stereo(g_xa, xa.data(), frames) : 0;
    for (uint32_t i = 0; i < xaFrames; ++i)
        g_spu().PushCdStereoFrame(xa[i * 2], xa[i * 2 + 1]);
    SDL_UnlockMutex(g_spuMutex);
}

uint32_t RenderAudio(void*, int16_t* output, uint32_t frames)
{
    SDL_LockMutex(g_spuMutex);

    static std::vector<int16_t> xa;
    xa.resize(static_cast<size_t>(frames) * 2u);
    uint32_t xaFrames = g_xa && !g_xaPaused ?
        PsyX_XAStream_Pop44100Stereo(g_xa, xa.data(), frames) : 0;
    for (uint32_t i = 0; i < xaFrames; ++i)
        g_spu().PushCdStereoFrame(xa[i * 2], xa[i * 2 + 1]);

    g_spu().RenderFrames(output, static_cast<int>(frames));
    SDL_UnlockMutex(g_spuMutex);
    return frames;
}

uint32_t RenderAudioFloat64(void*, double* output, uint32_t frames)
{
    SDL_LockMutex(g_spuMutex);
    if (g_renderer == PsyX::RendererMode::Reference)
    {
        static std::vector<double> xa;
        xa.resize(static_cast<size_t>(frames) * 2u);
        const size_t xaFrames = g_referenceXa && !g_xaPaused
            ? PsyX_ReferenceXA_PullStereo(g_referenceXa, xa.data(), frames) : 0;
        for (size_t i = 0; i < xaFrames; ++i)
            g_spu().PushCdStereoFrameDouble(xa[i * 2], xa[i * 2 + 1]);
    }
    else
    {
        uint32_t logicalFrames = 0;
        for (uint32_t i = 0; i < frames; ++i)
        {
            if (g_idealNativePhase == 0)
                ++logicalFrames;
            g_idealNativePhase = (g_idealNativePhase + 1u) & 3u;
        }
        static std::vector<int16_t> xa;
        xa.resize(static_cast<size_t>(logicalFrames) * 2u);
        const uint32_t xaFrames = g_xa && !g_xaPaused
            ? PsyX_XAStream_Pop44100Stereo(g_xa, xa.data(), logicalFrames) : 0;
        for (uint32_t i = 0; i < xaFrames; ++i)
            g_spu().PushCdStereoFrame(xa[i * 2], xa[i * 2 + 1]);
    }
    g_spu().RenderFramesDouble(output, static_cast<int>(frames));
    SDL_UnlockMutex(g_spuMutex);
    return frames;
}

PsyX::TransferMode ToTransferMode(int mode)
{
    return mode == SPU_TRANSFER_BY_IO ? PsyX::TransferMode::ManualWrite : PsyX::TransferMode::DmaWrite;
}
}

extern "C"
{

PSX_API_EXPORT void PsyX_SPUAL_ConfigureOutput(int backend, int mode, int rate, int bitPerfect)
{
    EnsureConfig();
    g_audioConfig.backend = static_cast<PsyXAudioBackend>(backend);
    g_audioConfig.mode = static_cast<PsyXAudioMode>(mode);
    g_audioConfig.allowed_rate_mask =
        rate == 88200 ? PSYX_AUDIO_RATE_88200 :
        rate == 352800 ? PSYX_AUDIO_RATE_352800 :
        rate == 176400 ? PSYX_AUDIO_RATE_176400 : PSYX_AUDIO_RATE_44100;
    g_audioConfig.flags = rate == 44100 ? 0u :
        static_cast<uint32_t>(PSYX_AUDIO_FLAG_ALLOW_FAMILY_RATE_EXPANSION);
    if (bitPerfect)
        g_audioConfig.flags |= PSYX_AUDIO_FLAG_REQUIRE_BIT_PERFECT;
}

/* Spatial output opt-in, set before SpuInit. speakers mirrors
 * PsyX_SPUAL_SetOutputMode: 0 auto, 1 stereo, 2 quad, 3 5.1, 4 7.1, 5 HRTF.
 * Ignored by the legacy backend, which already has its own layout handling. */
PSX_API_EXPORT void PsyX_SPUAL_ConfigureSpatial(int enable, int speakers)
{
    g_spatialRequested = enable != 0;
    g_spatialSpeakers  = speakers;
}

PSX_API_EXPORT int PsyX_SPUAL_ConfigureRenderer(
    int renderer, int idealClip, int referenceClip, int referenceDither)
{
    if (renderer < 0 || renderer > 2 || idealClip < 0 || idealClip > 2 ||
        referenceClip < 0 || referenceClip > 2 ||
        referenceDither < 0 || referenceDither > 1)
    {
        g_rendererConfigValid = false;
        return 0;
    }
    EnsureConfig();
    if (renderer != 0 && (g_audioConfig.flags & PSYX_AUDIO_FLAG_REQUIRE_BIT_PERFECT) != 0)
    {
        g_rendererConfigValid = false;
        return 0;
    }
    if (renderer == 0 &&
        (g_audioConfig.allowed_rate_mask & PSYX_AUDIO_RATE_352800) != 0)
    {
        g_rendererConfigValid = false;
        return 0;
    }
    if (renderer == 1 &&
        (g_audioConfig.allowed_rate_mask & PSYX_AUDIO_RATE_352800) != 0)
    {
        g_rendererConfigValid = false;
        return 0;
    }
    g_renderer = static_cast<PsyX::RendererMode>(renderer);
    g_clipMode = static_cast<PsyX::ClipMode>(
        renderer == 1 ? idealClip : renderer == 2 ? referenceClip : 1);
    g_dither = referenceDither ? PSYX_AUDIO_DITHER_TPDF : PSYX_AUDIO_DITHER_NONE;
    g_spu().SetRenderer(g_renderer, g_clipMode);
    if (g_renderer != PsyX::RendererMode::Exact)
    {
        g_audioConfig.flags |= PSYX_AUDIO_FLAG_ALLOW_FAMILY_RATE_EXPANSION |
            PSYX_AUDIO_FLAG_ALLOW_SHARED_FLOAT;
        g_audioConfig.allowed_container_mask =
            PSYX_AUDIO_CONTAINER_S16 | PSYX_AUDIO_CONTAINER_S24 |
            PSYX_AUDIO_CONTAINER_S24_IN_32 | PSYX_AUDIO_CONTAINER_S32 |
            PSYX_AUDIO_CONTAINER_F32;
    }
    g_rendererConfigValid = true;
    return 1;
}

int PsyX_SPUAL_InitSound()
{
    if (g_initialized)
        return 1;
    if (!g_rendererConfigValid)
    {
        eprinterr("Software SPU renderer configuration is unsupported\n");
        return 0;
    }

    if (!g_spuMutex)
        g_spuMutex = SDL_CreateMutex();
    if (!g_spuMutex)
        return 0;
    if (!g_xa)
        g_xa = PsyX_XAStream_Create();
    if (!g_referenceXa)
        g_referenceXa = PsyX_ReferenceXA_Create();
    if (!g_xa || !g_referenceXa)
        return 0;

    SDL_LockMutex(g_spuMutex);
    g_spu().Reset();
    g_spu().SetTransferMode(PsyX::TransferMode::DmaWrite);
    PsyX_XAStream_Reset(g_xa);
    PsyX_ReferenceXA_Reset(g_referenceXa);
    g_xaPaused = false;
    g_idealNativePhase = 0;
    SDL_UnlockMutex(g_spuMutex);

    EnsureConfig();

    if (g_spatialRequested)
    {
        PsyX_SPUSpatial_SetXaPump(SpatialXaPump, nullptr);
        if (PsyX_SPUSpatial_Start(&g_spu(), g_spuMutex, g_spatialSpeakers))
        {
            g_initialized = true;
            return 1;
        }
        /* Fall through to the ordinary stereo sink rather than losing audio. */
        eprintwarn("Spatial output unavailable; using the stereo sink\n");
    }

    const uint32_t nativeRate = g_spu().GetNativeSampleRate();
    PsyXAudioResult result = g_renderer == PsyX::RendererMode::Exact
        ? PsyX_AudioStart(&g_audioConfig, RenderAudio, nullptr)
        : PsyX_AudioStartFloat64(
            &g_audioConfig, RenderAudioFloat64, nullptr, nativeRate, g_dither);
    g_initialized = result == PSYX_AUDIO_OK || result == PSYX_AUDIO_OK_FALLBACK;
    if (!g_initialized)
    {
        eprinterr("Software SPU output failed to start (%d)\n", static_cast<int>(result));
    }
    else
    {
        if (g_renderer == PsyX::RendererMode::Ideal)
            eprintinfo("Ideal renderer limitation: XA currently uses the exact zigzag 44.1kHz path\n");
        PsyXAudioStatus status{};
        PsyX_AudioGetStatus(&status);
        eprintinfo("Software SPU output: backend=%d mode=%d rate=%u format=%d bit-perfect=%u\n",
                   static_cast<int>(status.active_backend), static_cast<int>(status.active_mode),
                   status.active_rate, static_cast<int>(status.active_format), status.bit_perfect);
    }
    return g_initialized ? 1 : 0;
}

void PsyX_SPUAL_ShutdownSound()
{
    PsyX_AudioStop();
    if (g_spuMutex)
        SDL_LockMutex(g_spuMutex);
    if (g_xa)
    {
        PsyX_XAStream_Destroy(g_xa);
        g_xa = nullptr;
    }
    if (g_referenceXa)
    {
        PsyX_ReferenceXA_Destroy(g_referenceXa);
        g_referenceXa = nullptr;
    }
    g_initialized = false;
    if (g_spuMutex)
    {
        SDL_UnlockMutex(g_spuMutex);
        SDL_DestroyMutex(g_spuMutex);
        g_spuMutex = nullptr;
    }
}

int PsyX_SPUAL_Alloc(int size)
{
    SDL_LockMutex(g_spuMutex);
    uint32_t result = g_spu().Malloc(static_cast<uint32_t>(size));
    SDL_UnlockMutex(g_spuMutex);
    return static_cast<int>(result);
}

int PsyX_SPUAL_AllocAt(u_int addr, int size)
{
    SDL_LockMutex(g_spuMutex);
    uint32_t result = g_spu().MallocWithStartAddr(addr, static_cast<uint32_t>(size));
    SDL_UnlockMutex(g_spuMutex);
    return static_cast<int>(result);
}

int PsyX_SPUAL_InitAlloc(int num, char*)
{
    SDL_LockMutex(g_spuMutex);
    g_spu().InitMalloc(num, 0x1010);
    SDL_UnlockMutex(g_spuMutex);
    return 0;
}

void PsyX_SPUAL_Free(u_int addr)
{
    SDL_LockMutex(g_spuMutex);
    g_spu().Free(addr);
    SDL_UnlockMutex(g_spuMutex);
}

u_int PsyX_SPUAL_SetTransferStartAddr(u_int addr)
{
    SDL_LockMutex(g_spuMutex);
    uint32_t result = g_spu().SetTransferStartAddr(addr);
    SDL_UnlockMutex(g_spuMutex);
    return result;
}

int PsyX_SPUAL_SetTransferMode(int mode)
{
    SDL_LockMutex(g_spuMutex);
    g_spu().SetTransferMode(ToTransferMode(mode));
    SDL_UnlockMutex(g_spuMutex);
    return mode == SPU_TRANSFER_BY_IO ? SPU_TRANSFER_BY_IO : SPU_TRANSFER_BY_DMA;
}

u_int PsyX_SPUAL_Write(u_char* addr, u_int size)
{
    SDL_LockMutex(g_spuMutex);
    uint32_t result = g_spu().Write(addr, size);
    SDL_UnlockMutex(g_spuMutex);
    return result;
}

u_int PsyX_SPUAL_Read(u_char* addr, u_int size)
{
    SDL_LockMutex(g_spuMutex);
    uint32_t result = g_spu().Read(addr, size);
    SDL_UnlockMutex(g_spuMutex);
    return result;
}

void PsyX_SPUAL_SetVoiceAttr(SpuVoiceAttr* attr)
{
    if (!attr) return;

    /* Every key-on carries a start-address write; claim or clear there so a
     * reused voice can never inherit the previous sound position. */
    if (attr->mask & SPU_VOICE_WDSA)
    {
        const int claim = s_nextAzValid &&
                          s_nextAzThread == (Uint32)SDL_ThreadID() &&
                          (Uint32)(SDL_GetTicks() - s_nextAzMs) <= AZIMUTH_STASH_TTL_MS;
        for (int v = 0; v < PsyX::kNumVoices; ++v)
        {
            if (!(attr->voice & (1u << v)))
                continue;
            g_voiceAzValid[v] = claim ? 1 : 0;
            if (claim)
                g_voiceAzQ12[v] = s_nextAzQ12;
        }
        if (claim)
            s_nextAzValid = 0;
    }

    SDL_LockMutex(g_spuMutex);
    g_spu().SetVoiceAttr(*attr);
    SDL_UnlockMutex(g_spuMutex);
}

void PsyX_SPUAL_GetVoiceAttr(SpuVoiceAttr* attr)
{
    if (!attr) return;
    SDL_LockMutex(g_spuMutex);
    g_spu().GetVoiceAttr(*attr);
    SDL_UnlockMutex(g_spuMutex);
}

void PsyX_SPUAL_SetCommonAttr(SpuCommonAttr* attr)
{
    if (!attr) return;
    SDL_LockMutex(g_spuMutex);
    g_spu().SetCommonAttr(*attr);
    SDL_UnlockMutex(g_spuMutex);
}

void PsyX_SPUAL_GetCommonAttr(SpuCommonAttr* attr)
{
    if (!attr) return;
    SDL_LockMutex(g_spuMutex);
    g_spu().GetCommonAttr(*attr);
    SDL_UnlockMutex(g_spuMutex);
}

void PsyX_SPUAL_SetKey(int onOff, u_int voiceBits)
{
    SDL_LockMutex(g_spuMutex);
    if (onOff == SPU_ON)
        g_spu().SetVoiceMasterExempt(voiceBits,
            s_keyOnExempt && s_keyOnExemptThread == (Uint32)SDL_ThreadID());
    g_spu().SetKey(onOff, voiceBits);
    SDL_UnlockMutex(g_spuMutex);
}

int PsyX_SPUAL_GetKeyStatus(u_int voiceBit)
{
    SDL_LockMutex(g_spuMutex);
    int result = g_spu().GetKeyStatus(voiceBit);
    SDL_UnlockMutex(g_spuMutex);
    return result;
}

void PsyX_SPUAL_GetAllKeysStatus(char* status)
{
    if (!status) return;
    SDL_LockMutex(g_spuMutex);
    g_spu().GetAllKeysStatus(status);
    SDL_UnlockMutex(g_spuMutex);
}

void PsyX_SPUAL_GetVoiceVolume(int voice, short* left, short* right)
{
    SDL_LockMutex(g_spuMutex);
    g_spu().GetVoiceVolume(voice, left, right);
    SDL_UnlockMutex(g_spuMutex);
}

void PsyX_SPUAL_GetVoicePitch(int voice, u_short* pitch)
{
    SDL_LockMutex(g_spuMutex);
    g_spu().GetVoicePitch(voice, pitch);
    SDL_UnlockMutex(g_spuMutex);
}

void PsyX_SPUAL_Update() {}

PSX_API_EXPORT void PsyX_SPUAL_SetAdsrEnabled(int) {}
PSX_API_EXPORT int PsyX_SPUAL_GetAdsrEnabled(void) { return 1; }

PSX_API_EXPORT void PsyX_SPUAL_SetOutputMode(int) {}
/* No live switch here: the spatial sink negotiates its layout when the OpenAL
 * context is created, so changing it needs a restart. Returning 0 is what
 * makes the console say so instead of claiming success. */
PSX_API_EXPORT int PsyX_SPUAL_ApplyOutputMode(int) { return 0; }

/* Report the spatial sink's measured layout rather than a hardcoded stereo.
 * These two fed the AUDIOOUT console readout, so it used to answer "stereo
 * active" even with 5.1 genuinely running -- which reads as the setting having
 * failed and was half of why the layout being ignored went unnoticed. With no
 * spatial sink the output really is the plain stereo one. */
PSX_API_EXPORT int PsyX_SPUAL_GetOutputMode(void)
{
    return PsyX_SPUSpatial_Active() ? PsyX_SPUSpatial_AchievedSpeakers() : 1;
}

PSX_API_EXPORT int PsyX_SPUAL_GetSurroundActive(void)
{
    return PsyX_SPUSpatial_Active() ? PsyX_SPUSpatial_SurroundActive() : 0;
}

PSX_API_EXPORT void PsyX_SPUAL_SetNextKeyOnAzimuth(int azimuthQ12)
{
    s_nextAzQ12    = azimuthQ12;
    s_nextAzValid  = 1;
    s_nextAzThread = (Uint32)SDL_ThreadID();
    s_nextAzMs     = SDL_GetTicks();
}

PSX_API_EXPORT void PsyX_SPUAL_ClearNextKeyOnAzimuth(void)
{
    s_nextAzValid = 0;
}

PSX_API_EXPORT void PsyX_SPUAL_SetKeyOnMasterExempt(int on)
{
    s_keyOnExemptThread = (Uint32)SDL_ThreadID();
    s_keyOnExempt       = on ? 1 : 0;
}

PSX_API_EXPORT void PsyX_SPUAL_SetVoiceAzimuth(int voiceIdx, int azimuthQ12)
{
    if (voiceIdx < 0 || voiceIdx >= PsyX::kNumVoices)
        return;
    g_voiceAzQ12[voiceIdx]   = azimuthQ12;
    g_voiceAzValid[voiceIdx] = 1;
}

/* Read by the spatial sink when it places a voice. */
int PsyX_SPUSoftware_VoiceAzimuth(int voiceIdx, int* azQ12)
{
    if (voiceIdx < 0 || voiceIdx >= PsyX::kNumVoices || !g_voiceAzValid[voiceIdx])
        return 0;
    if (azQ12)
        *azQ12 = g_voiceAzQ12[voiceIdx];
    return 1;
}

int PsyX_SPUAL_SetMute(int onOff)
{
    SDL_LockMutex(g_spuMutex);
    int result = g_spu().SetMute(onOff);
    SDL_UnlockMutex(g_spuMutex);
    return result;
}

int PsyX_SPUAL_SetReverb(int onOff)
{
    SDL_LockMutex(g_spuMutex);
    int previous = g_spu().GetReverbMasterEnable() ? 1 : 0;
    g_spu().SetReverbMasterEnable(onOff != 0);
    SDL_UnlockMutex(g_spuMutex);
    return previous;
}

int PsyX_SPUAL_GetReverbState()
{
    SDL_LockMutex(g_spuMutex);
    int result = g_spu().GetReverbMasterEnable() ? 1 : 0;
    SDL_UnlockMutex(g_spuMutex);
    return result;
}

u_int PsyX_SPUAL_SetReverbVoice(int onOff, u_int voiceBits)
{
    SDL_LockMutex(g_spuMutex);
    g_spu().SetVoiceReverbSend(voiceBits, onOff != 0);
    uint32_t result = g_spu().GetVoiceReverbSendMask();
    SDL_UnlockMutex(g_spuMutex);
    return result;
}

u_int PsyX_SPUAL_GetReverbVoice()
{
    SDL_LockMutex(g_spuMutex);
    uint32_t result = g_spu().GetVoiceReverbSendMask();
    SDL_UnlockMutex(g_spuMutex);
    return result;
}

void PsyX_SPUAL_SetReverbDepthMasked(int maskL, int maskR, short depthL, short depthR)
{
    SpuReverbAttr attr{};
    attr.mask = (maskL ? SPU_REV_DEPTHL : 0) | (maskR ? SPU_REV_DEPTHR : 0);
    attr.depth.left = depthL;
    attr.depth.right = depthR;
    SDL_LockMutex(g_spuMutex);
    g_spu().SetReverbModeParam(attr);
    SDL_UnlockMutex(g_spuMutex);
}

int PsyX_SPUAL_SetReverbMode(int mode)
{
    SpuReverbAttr current{};
    SDL_LockMutex(g_spuMutex);
    g_spu().GetReverbModeParam(current);
    int previous = current.mode;
    SpuReverbAttr attr{};
    attr.mask = SPU_REV_MODE;
    attr.mode = mode;
    g_spu().SetReverbModeParam(attr);
    SDL_UnlockMutex(g_spuMutex);
    return previous;
}

void PsyX_SPUAL_GetReverbModeParam(SpuReverbAttr* attr)
{
    if (!attr) return;
    SDL_LockMutex(g_spuMutex);
    g_spu().GetReverbModeParam(*attr);
    SDL_UnlockMutex(g_spuMutex);
}

void PsyX_SPUAL_SetReverbDepthScale(float) {}
float PsyX_SPUAL_GetReverbDepthScale(void) { return 1.0f; }

int PsyX_SPUAL_ClearReverbWorkArea(void)
{
    SDL_LockMutex(g_spuMutex);
    g_spu().ClearReverbWorkArea();
    SDL_UnlockMutex(g_spuMutex);
    return 0;
}

int PsyX_SPUAL_PushXaFrames(const short* samples, u_int frames, int sourceRate, int channels)
{
    if ((!g_xa && !g_referenceXa) || !samples) return 0;
    SDL_LockMutex(g_spuMutex);
    int result = g_renderer == PsyX::RendererMode::Reference
        ? PsyX_ReferenceXA_Push(g_referenceXa, samples, frames, sourceRate, channels)
        : PsyX_XAStream_Push(g_xa, samples, frames, sourceRate, channels);
    SDL_UnlockMutex(g_spuMutex);
    return result;
}

void PsyX_SPUAL_ResetXa(void)
{
    if (!g_xa && !g_referenceXa) return;
    SDL_LockMutex(g_spuMutex);
    PsyX_XAStream_Reset(g_xa);
    PsyX_ReferenceXA_Reset(g_referenceXa);
    g_spu().ClearCdQueue();
    SDL_UnlockMutex(g_spuMutex);
}

void PsyX_SPUAL_FinishXa(void)
{
    if (!g_xa && !g_referenceXa) return;
    SDL_LockMutex(g_spuMutex);
    if (g_renderer == PsyX::RendererMode::Reference)
        PsyX_ReferenceXA_Finish(g_referenceXa);
    else
        PsyX_XAStream_Drain(g_xa);
    SDL_UnlockMutex(g_spuMutex);
}

int PsyX_SPUAL_IsXaDrained(void)
{
    if (!g_xa && !g_referenceXa) return 1;
    SDL_LockMutex(g_spuMutex);
    const int result = g_renderer == PsyX::RendererMode::Reference
        ? PsyX_ReferenceXA_IsDrained(g_referenceXa)
        : PsyX_XAStream_PeekQueuedOutputFrames(g_xa) == 0;
    SDL_UnlockMutex(g_spuMutex);
    return result;
}

void PsyX_SPUAL_SetXaMasterGain(double gain)
{
    if (g_spuMutex)
        SDL_LockMutex(g_spuMutex);
    g_spu().SetXaMasterGain(gain);
    if (g_spuMutex)
        SDL_UnlockMutex(g_spuMutex);
}

void PsyX_SPUAL_SetXaPaused(int paused)
{
    SDL_LockMutex(g_spuMutex);
    g_xaPaused = paused != 0;
    SDL_UnlockMutex(g_spuMutex);
}

u_int PsyX_SPUAL_GetQueuedXaFrames(void)
{
    if (!g_xa && !g_referenceXa) return 0;
    SDL_LockMutex(g_spuMutex);
    uint32_t result;
    if (g_renderer == PsyX::RendererMode::Reference)
    {
        const size_t highRateFrames =
            PsyX_ReferenceXA_QueuedFrames(g_referenceXa);
        result = static_cast<uint32_t>(std::min<size_t>(
            highRateFrames / 8u, UINT32_MAX));
    }
    else
    {
        result = PsyX_XAStream_PeekQueuedOutputFrames(g_xa);
    }
    SDL_UnlockMutex(g_spuMutex);
    return result;
}

}

/* ---- openpete overlay: savestate and speculation hooks --------------------
 * The core's guest-visible state as one fixed-size record: every voice, the
 * transfer port, master and CD volumes, the noise generator, the reverb's
 * registers and position (its work area is in SPU RAM), and the SPU-RAM heap.
 * Not in it: SPU RAM (PsyX_SPUSoftware_CoreRam*, saved only in state files),
 * the queued CD/XA frames (the caller resets the XA stream), and the
 * Ideal/Reference renderers' delay lines (several MiB; they are only used
 * when those renderers are chosen and simply carry on). */
namespace
{
const uint32_t kCoreMagic   = 0x4F505350u; /* 'OPSP' */
const uint32_t kCoreVersion = 1u;
const uint32_t kMaxHeapBlocks = 1024u;

struct CoreRecord
{
    uint32_t magic, version;
    PsyX::SPUVoiceState voices[PsyX::kNumVoices];
    uint32_t transferStartAddr, transferCurAddr;
    int32_t  transferMode;
    int16_t  masterVolL, masterVolR;
    int32_t  masterVolModeL, masterVolModeR;
    int32_t  curMasterVolL, curMasterVolR;
    uint32_t masterSweepCounterL, masterSweepCounterR;
    int32_t  muted;
    uint8_t  reverbMasterEnable;
    SpuReverbAttr reverbAttr;
    unsigned char reverb[sizeof(PsyX_SPUReverb::Reverb)];
    int32_t  noiseClock;
    uint32_t noiseCount, noiseLevel;
    uint8_t  cdEnable, cdReverb;
    int16_t  cdVolL, cdVolR;
    uint32_t xaMasterGainQ16;
    double   xaMasterGain;
    int16_t  lastCdL, lastCdR;
    uint32_t voiceMasterExemptUnused;
    /* SPU-RAM heap (SpuMalloc bookkeeping). */
    uint8_t  heapInitialized;
    uint32_t heapBase, heapEnd;
    int32_t  heapMaxRecords;
    uint32_t heapBlocks;
    PsyX::SPUMallocState::Block heap[kMaxHeapBlocks];
};

static_assert(std::is_trivially_copyable<PsyX::SPUVoiceState>::value,
              "SPUVoiceState must copy as bytes");
static_assert(std::is_trivially_copyable<PsyX_SPUReverb::Reverb>::value,
              "the SPU reverb must copy as bytes");
static_assert(std::is_trivially_copyable<PsyX::SPUMallocState::Block>::value,
              "a heap block must copy as bytes");
}

extern "C"
{

/* The core's mutex is recursive (SDL's are), so the thread holding it can
 * still make every libspu call; the audio thread waits, rendering nothing. */
void PsyX_SPUSoftware_CoreLock(void)   { if (g_spuMutex) SDL_LockMutex(g_spuMutex); }
void PsyX_SPUSoftware_CoreUnlock(void) { if (g_spuMutex) SDL_UnlockMutex(g_spuMutex); }

unsigned int PsyX_SPUSoftware_CoreStateSize(void) { return (unsigned int)sizeof(CoreRecord); }

int PsyX_SPUSoftware_CoreSave(void* dst, unsigned int size)
{
    if (!dst || size != sizeof(CoreRecord)) return -1;
    CoreRecord* r = static_cast<CoreRecord*>(dst);
    memset(r, 0, sizeof(*r));
    PsyX_SPUSoftware_CoreLock();
    const PsyX::SPUCore& c = g_spu();
    r->magic = kCoreMagic;
    r->version = kCoreVersion;
    memcpy(r->voices, c.m_voices, sizeof(r->voices));
    for (int v = 0; v < PsyX::kNumVoices; v++)
    {
        r->voices[v].ovrPcm = nullptr;   /* a host pointer: never carried */
        r->voices[v].ovrCount = 0;
    }
    r->transferStartAddr = c.m_transferStartAddr;
    r->transferCurAddr   = c.m_transferCurAddr;
    r->transferMode      = static_cast<int32_t>(c.m_transferMode);
    r->masterVolL = c.m_masterVolL;  r->masterVolR = c.m_masterVolR;
    r->masterVolModeL = c.m_masterVolModeL;  r->masterVolModeR = c.m_masterVolModeR;
    r->curMasterVolL = c.m_curMasterVolL;    r->curMasterVolR = c.m_curMasterVolR;
    r->masterSweepCounterL = c.m_masterSweepCounterL;
    r->masterSweepCounterR = c.m_masterSweepCounterR;
    r->muted = c.m_muted;
    r->reverbMasterEnable = c.m_reverbMasterEnable ? 1 : 0;
    r->reverbAttr = c.m_reverbAttr;
    memcpy(r->reverb, &c.m_reverb, sizeof(r->reverb));
    r->noiseClock = c.m_noiseClock;
    r->noiseCount = c.m_noiseCount;
    r->noiseLevel = c.m_noiseLevel;
    r->cdEnable = c.m_cdEnable ? 1 : 0;
    r->cdReverb = c.m_cdReverb ? 1 : 0;
    r->cdVolL = c.m_cdVolL;  r->cdVolR = c.m_cdVolR;
    r->xaMasterGainQ16 = c.m_xaMasterGainQ16;
    r->xaMasterGain = c.m_xaMasterGain;
    r->lastCdL = c.m_lastCdFrame.l;  r->lastCdR = c.m_lastCdFrame.r;
    r->heapInitialized = c.m_malloc.initialized ? 1 : 0;
    r->heapBase = c.m_malloc.heapBase;
    r->heapEnd = c.m_malloc.heapEnd;
    r->heapMaxRecords = c.m_malloc.maxRecords;
    const size_t n = c.m_malloc.blocks.size();
    const int fits = n <= kMaxHeapBlocks;
    if (fits)
    {
        r->heapBlocks = static_cast<uint32_t>(n);
        if (n) memcpy(r->heap, c.m_malloc.blocks.data(), n * sizeof(r->heap[0]));
    }
    PsyX_SPUSoftware_CoreUnlock();
    return fits ? 0 : -1;
}

int PsyX_SPUSoftware_CoreRestore(const void* src, unsigned int size)
{
    if (!src || size != sizeof(CoreRecord)) return -1;
    const CoreRecord* r = static_cast<const CoreRecord*>(src);
    if (r->magic != kCoreMagic || r->version != kCoreVersion ||
        r->heapBlocks > kMaxHeapBlocks)
        return -1;
    PsyX_SPUSoftware_CoreLock();
    PsyX::SPUCore& c = g_spu();
    memcpy(c.m_voices, r->voices, sizeof(r->voices));
    c.m_transferStartAddr = r->transferStartAddr;
    c.m_transferCurAddr   = r->transferCurAddr;
    c.m_transferMode      = static_cast<PsyX::TransferMode>(r->transferMode);
    c.m_masterVolL = r->masterVolL;  c.m_masterVolR = r->masterVolR;
    c.m_masterVolModeL = r->masterVolModeL;  c.m_masterVolModeR = r->masterVolModeR;
    c.m_curMasterVolL = r->curMasterVolL;    c.m_curMasterVolR = r->curMasterVolR;
    c.m_masterSweepCounterL = r->masterSweepCounterL;
    c.m_masterSweepCounterR = r->masterSweepCounterR;
    c.m_muted = r->muted;
    c.m_reverbMasterEnable = r->reverbMasterEnable != 0;
    c.m_reverbAttr = r->reverbAttr;
    memcpy(&c.m_reverb, r->reverb, sizeof(r->reverb));
    c.m_noiseClock = r->noiseClock;
    c.m_noiseCount = r->noiseCount;
    c.m_noiseLevel = r->noiseLevel;
    c.m_cdEnable = r->cdEnable != 0;
    c.m_cdReverb = r->cdReverb != 0;
    c.m_cdVolL = r->cdVolL;  c.m_cdVolR = r->cdVolR;
    c.m_xaMasterGainQ16 = r->xaMasterGainQ16;
    c.m_xaMasterGain = r->xaMasterGain;
    c.m_lastCdFrame.l = r->lastCdL;  c.m_lastCdFrame.r = r->lastCdR;
    c.m_malloc.initialized = r->heapInitialized != 0;
    c.m_malloc.heapBase = r->heapBase;
    c.m_malloc.heapEnd = r->heapEnd;
    c.m_malloc.maxRecords = r->heapMaxRecords;
    c.m_malloc.blocks.assign(r->heap, r->heap + r->heapBlocks);
    PsyX_SPUSoftware_CoreUnlock();
    return 0;
}

unsigned int PsyX_SPUSoftware_CoreRamSize(void) { return PsyX::SPUCore::RamSize(); }

int PsyX_SPUSoftware_CoreRamSave(void* dst, unsigned int size)
{
    if (!dst || size != PsyX::SPUCore::RamSize()) return -1;
    PsyX_SPUSoftware_CoreLock();
    memcpy(dst, g_spu().RamData(), size);
    PsyX_SPUSoftware_CoreUnlock();
    return 0;
}

int PsyX_SPUSoftware_CoreRamRestore(const void* src, unsigned int size)
{
    if (!src || size != PsyX::SPUCore::RamSize()) return -1;
    PsyX_SPUSoftware_CoreLock();
    memcpy(g_spu().RamData(), src, size);
    PsyX_SPUSoftware_CoreUnlock();
    return 0;
}

} // extern "C"
