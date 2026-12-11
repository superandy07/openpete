/* PsyX_SPUFeed.h - stands in for the private PsyCross header of that name.
 *
 * The private PsyCross feeds the SPU's output to the audio device through a
 * ring with drift correction and time-stretch ("the feed"), and keeps the
 * counters and event ring that openpete's audio-feed.txt bug-report section
 * prints (core/host/audio_feed_report.c). The types below are read off that
 * file. The functions are placeholders in openpete_psycross_shim.cpp: the
 * counters stay zero (device "none") and the event ring stays empty. */
#ifndef PSYX_SPUFEED_H
#define PSYX_SPUFEED_H

#ifdef __cplusplus
extern "C" {
#endif

#define PSYX_SPUFEED_EVENTS 1024
#define PSYX_SPUFEED_PHASES 8

#define PSYX_SPUFEED_DEV_NONE      0
#define PSYX_SPUFEED_DEV_OPENAL    1
#define PSYX_SPUFEED_DEV_SYNTHETIC 2

#define PSYX_SPUFEED_EVF_HOLD    0x1u
#define PSYX_SPUFEED_EVF_PLAYING 0x2u
#define PSYX_SPUFEED_EVF_STRETCH 0x4u

typedef struct PsyX_SPUFeed_PhaseStats {
    unsigned long long pushed, held, overflow, underruns, primes;
} PsyX_SPUFeed_PhaseStats;

typedef struct PsyX_SPUFeed_Stats {
    int device, hold, playing, cur_phase, tag, queued;
    char phase_name[PSYX_SPUFEED_PHASES][16];
    unsigned int fifo;
    double depth_s, nominal, behind;
    unsigned long long slips, events;

    unsigned long long pushed, held, overflow, consumed, pulls, underruns, primes;
    unsigned long long taken, discarded, data_out, silence_out;
    int target, depth_min, depth_p01, depth_p50, depth_p99;
    double ratio, rate;

    unsigned long long pitch_n;
    double pitch_med_c, pitch_p99_c, pitch_max_c;

    double drift, speed, slips_used, slips_dropped;
    unsigned long long drift_fits, drift_refits;

    int st_on;
    double st_rate, st_corr_p01, st_corr_p50, tempo_lo, tempo_hi;
    unsigned long long st_hops, st_engages, lags;

    unsigned long long out_hash, tap_frames;
    PsyX_SPUFeed_PhaseStats phase[PSYX_SPUFEED_PHASES];
} PsyX_SPUFeed_Stats;

typedef struct PsyX_SPUFeed_Event {
    unsigned long long wall_ns;   /* SDL_GetTicksNS() clock */
    int tag, kind, phase;
    unsigned int flags;           /* PSYX_SPUFEED_EVF_* */
    unsigned long long consumed, slips, pushed;
    double ratio, speed, drift, depth_s, st_rate, behind, value;
    unsigned int fifo, underruns;
} PsyX_SPUFeed_Event;

void        PsyX_SPUFeed_GetStats(PsyX_SPUFeed_Stats* out);
/* Copy up to max events, oldest first; returns how many. */
int         PsyX_SPUFeed_GetEvents(PsyX_SPUFeed_Event* out, int max,
                                   unsigned long long* total, unsigned long long* skipped);
const char* PsyX_SPUFeed_EventName(int kind);

void      PsyX_SPUFeed_SetNominalRate(double rate);
void      PsyX_SPUFeed_NoteSimSlips(unsigned long long periods);
void      PsyX_SPUFeed_NoteSimLag(double periods);
void      PsyX_SPUFeed_SetHold(int on);
void      PsyX_SPUFeed_SetTap(const char* path);
void      PsyX_SPUFeed_SetTone(double hz);
void      PsyX_SPUFeed_Simulate(double drift, unsigned int seed, double start_stall);
void      PsyX_SPUFeed_SetPhase(int phase, const char* name, int tag);
void      PsyX_SPUFeed_SetLog(const char* path);
void      PsyX_SPUFeed_Consume(void);
int       PsyX_SPUFeed_Simulated(void);
void      PsyX_SPUFeed_SimRunTo(long long now_ns);
long long PsyX_SPUFeed_WakePeriodNs(void);
double    PsyX_SPUFeed_SimProducerDelay(long long now_ns);

#ifdef __cplusplus
}
#endif

#endif /* PSYX_SPUFEED_H */
