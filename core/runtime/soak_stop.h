// core/runtime/soak_stop.h - OPENPETE_SOAK_STOP: a harness's end of a free
// run a fixed number of VBLs after the level it loaded became playable.
//
// OPENPETE_SOAK_STOP=<addr>:<level>:<vbls> names the game's level word (hex
// guest address), the level the session's card enters, and the span. At the
// first host iteration where game_is_gameplay_live holds, the module reads
// the word:
//   - equal to <level>: logs "soak-stop: live level=L vbl=V anchor_ticks=A
//     stop_vbl=S" and ends the run with reason "soak-stop" once openpete_vbl
//     reaches S = V + <vbls>, logging "soak-stop: stop vbl=V level=W
//     anchor_ticks=A" (W the level word then, A the loop anchor's entries
//     since boot: the records a reference capture of the run holds);
//   - otherwise: logs "soak-stop: REFUSED level word=W at the first live
//     tick (vbl=V), expected L" and ends the run with reason
//     "soak-stop-refused" and exit status OPENPETE_EXIT_SETUP_ERROR.
// Reads guest RAM only. Harness-only; inert unless the variable is set; a
// malformed value is logged and leaves the module off.
//
// OPENPETE_SOAK_LEVEL_ROWS=<addr>:<path> (a --psxtrace-verify run) writes
// one row per trace record:
//   <record> <openpete_vbl> <level word> <game_is_gameplay_live>
//   <game_is_level_resident>
// sampled at the end of the host iteration whose tick consumed the record
// (every record a tick consumed gets that iteration's sample), so a harness
// counts the records played in a level by the game's own load stage.

#ifndef OPENPETE_SOAK_STOP_H
#define OPENPETE_SOAK_STOP_H

#include "openpete_thread_roles.h"   /* OP_REQUIRES */

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Return the exit reason OPENPETE_SOAK_STOP asks for at this host iteration.
 *
 * Called once per host iteration on the sim thread, after the tick. Parses
 * the variable on the first call.
 * @return "soak-stop", "soak-stop-refused", or NULL to keep running. */
const char* soak_stop_reason(void) OP_REQUIRES(sim);

/** @brief Return whether the session was refused for entering another level than the one named.
 *
 * @return 1 after a refusal, else 0. */
int soak_stop_refused(void) OP_REQUIRES(sim);

/** @brief Write the OPENPETE_SOAK_LEVEL_ROWS rows of the trace records consumed since the last call.
 *
 * Called once per host iteration on the sim thread, after the tick; inert
 * unless the variable is set. Parses it on the first call. */
void soak_level_rows_tick(void) OP_REQUIRES(sim);

#ifdef __cplusplus
}
#endif

#endif /* OPENPETE_SOAK_STOP_H */
