// core/runtime/soak_stop.c - OPENPETE_SOAK_STOP; see soak_stop.h.

#include "soak_stop.h"

#include "game_extras.h"             /* game_is_gameplay_live, game_is_level_resident */
#include "openpete_env_rows.h"
#include "openpete_fiber.h"          /* openpete_vbl */
#include "openpete_log.h"
#include "openpete_psx.h"            /* openpete_loop_anchor_ticks */
#include "openpete_psxtrace.h"       /* openpete_psxtrace_current_record */
#include "run_internal.h"            /* g_game */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

typedef enum {
    SOAK_STOP_OFF = 0,
    SOAK_STOP_WAITING,   /* parsed; the level not yet live */
    SOAK_STOP_ARMED,     /* live on the named level; stopping at stop_vbl */
    SOAK_STOP_REFUSED,   /* live on another level */
} soak_stop_phase_t;

static struct {
    int               parsed;
    soak_stop_phase_t phase;
    uint32_t          addr;
    int32_t           level;
    uint32_t          span;
    uint32_t          stop_vbl;
} s_ss OP_GUARDED_BY(sim);

/** @brief Parse OPENPETE_SOAK_STOP once; a malformed value leaves the module off and logs why. */
static void ss_parse(void) OP_REQUIRES(sim) {
    s_ss.parsed = 1;
    s_ss.phase = SOAK_STOP_OFF;
    const char* env = op_envrow_get("OPENPETE_SOAK_STOP");
    if (!env || !*env) return;
    unsigned long addr = 0;
    long level = 0;
    unsigned long span = 0;
    char tail = '\0';
    if (sscanf(env, "%lx:%ld:%lu%c", &addr, &level, &span, &tail) != 3 || span == 0u) {
        OPL_ERROR_F("soak", "OPENPETE_SOAK_STOP: malformed value '%s' (addr:level:vbls); off", env);
        return;
    }
    s_ss.addr = (uint32_t)addr;
    s_ss.level = (int32_t)level;
    s_ss.span = (uint32_t)span;
    s_ss.phase = SOAK_STOP_WAITING;
    OPL_INFO_F("soak", "soak-stop: watching 0x%08X for level %d, stopping %u VBLs after it is live",
               (unsigned)s_ss.addr, (int)s_ss.level, (unsigned)s_ss.span);
}

/** @brief Test the first live iteration's level word: arm the stop on the named level, refuse any other.
 *
 * @param vbl openpete_vbl at this iteration. */
static void ss_wait(uint32_t vbl) OP_REQUIRES(sim) {
    if (!game_is_gameplay_live(&g_game.cpu)) return;
    const int32_t w = (int32_t)g_game.cpu.read_word(s_ss.addr);
    if (w != s_ss.level) {
        s_ss.phase = SOAK_STOP_REFUSED;
        OPL_ERROR_F("soak", "soak-stop: REFUSED level word=%d at the first live tick (vbl=%u), expected %d",
                    (int)w, (unsigned)vbl, (int)s_ss.level);
        return;
    }
    s_ss.phase = SOAK_STOP_ARMED;
    s_ss.stop_vbl = vbl + s_ss.span;
    OPL_INFO_F("soak", "soak-stop: live level=%d vbl=%u anchor_ticks=%u stop_vbl=%u", (int)w,
               (unsigned)vbl, (unsigned)openpete_loop_anchor_ticks(), (unsigned)s_ss.stop_vbl);
}

const char* soak_stop_reason(void) OP_REQUIRES(sim) {
    if (!s_ss.parsed) ss_parse();
    const uint32_t vbl = (uint32_t)SDL_GetAtomicInt(&openpete_vbl);
    if (s_ss.phase == SOAK_STOP_WAITING) ss_wait(vbl);
    if (s_ss.phase == SOAK_STOP_REFUSED) return "soak-stop-refused";
    if (s_ss.phase != SOAK_STOP_ARMED || (int32_t)(vbl - s_ss.stop_vbl) < 0) return NULL;
    OPL_INFO_F("soak", "soak-stop: stop vbl=%u level=%d anchor_ticks=%u", (unsigned)vbl,
               (int)g_game.cpu.read_word(s_ss.addr), (unsigned)openpete_loop_anchor_ticks());
    s_ss.phase = SOAK_STOP_OFF;
    return "soak-stop";
}

int soak_stop_refused(void) OP_REQUIRES(sim) {
    return s_ss.phase == SOAK_STOP_REFUSED;
}

/* OPENPETE_SOAK_LEVEL_ROWS: parsed on the first call; the rows' file; the
 * next record without a row. */
static struct {
    int      parsed;
    FILE*    fp;
    unsigned addr;
    uint32_t next;
} s_lr OP_GUARDED_BY(sim);

void soak_level_rows_tick(void) OP_REQUIRES(sim) {
    if (!s_lr.parsed) {
        s_lr.parsed = 1;
        const char* e = op_envrow_get("OPENPETE_SOAK_LEVEL_ROWS");
        char path[512];
        if (e && *e && sscanf(e, "%x:%511s", &s_lr.addr, path) == 2) {
            s_lr.fp = fopen(path, "w");
            if (s_lr.fp) fprintf(s_lr.fp, "# soak level rows: record vbl level_word(0x%08X) live resident\n", s_lr.addr);
            OPL_INFO_F("soak", "soak-level-rows: 0x%08X -> %s%s", s_lr.addr, path, s_lr.fp ? "" : " (open failed)");
        } else if (e && *e) {
            OPL_ERROR_F("soak", "OPENPETE_SOAK_LEVEL_ROWS: expected HEX:PATH, got %s", e);
        }
    }
    if (!s_lr.fp) return;
    const uint32_t consumed = openpete_psxtrace_current_record();
    if (s_lr.next >= consumed) return;
    const int vbl = SDL_GetAtomicInt(&openpete_vbl);
    const int word = (int)(int32_t)g_game.cpu.read_word(s_lr.addr);
    const int live = game_is_gameplay_live(&g_game.cpu) ? 1 : 0;
    const int resident = game_is_level_resident(&g_game.cpu) ? 1 : 0;
    for (; s_lr.next < consumed; s_lr.next++)
        fprintf(s_lr.fp, "%u %d %d %d %d\n", (unsigned)s_lr.next, vbl, word, live, resident);
    fflush(s_lr.fp);
}
