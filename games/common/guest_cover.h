/* games/common/guest_cover.h - the set of recompiled guest functions a run enters.
 *
 * OPENPETE_GUEST_COVER=<path> counts every translated-function entry the
 * dispatch preamble sees (game_dispatch_preamble runs at the head of every
 * recompiled body, through psx_override_dispatch, for a direct C call and
 * a dispatched call alike) under the key (resident overlay id, guest
 * address), and writes the table to <path> at process exit, at a fatal
 * exit that runs the exit flushes (the hang watchdog) and at a frame-limit
 * or runtime exit. The resident overlay id is the dispatcher's tracker
 * (spyro_get_active_overlay_magic), which psx_dispatch_compiled re-derives
 * from the id word at the overlay base before any call into the overlay
 * window, so an overlay function entered by a direct call from its own
 * overlay is keyed under that overlay. A main-executable function is keyed
 * under whichever overlay is resident; the report tool folds those rows by
 * address.
 *
 * File format, text, one record per line, tab-separated:
 *
 *   # openpete guest-cover 1
 *   game\t<game id>
 *   entries\t<total entries counted>
 *   dropped\t<entries whose key found no free slot>
 *   keys\t<rows that follow>
 *   <overlay id hex>\t<overlay name or ->\t0x<guest address>\t<entry count>
 *
 * The instrument reads no guest memory and writes none; off, it costs one
 * pointer test per function entry. */
#ifndef OPENPETE_GUEST_COVER_H
#define OPENPETE_GUEST_COVER_H

#include <stdint.h>
#include "openpete_thread_roles.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The instrument's state, allocated by guest_cover_install. */
typedef struct guest_cover_state guest_cover_state_t;

/* NULL until guest_cover_install found OPENPETE_GUEST_COVER set; written
 * once, before the first guest instruction. */
extern OP_ROLE_ATOMIC(guest_cover_state_t*) guest_cover_state;

#ifndef __cplusplus
/** @brief Return the armed instrument's state, or NULL while it is off.
 *
 * A relaxed load: the pointer is written once at boot, before the guest runs.
 * @return The state, or NULL. */
static inline guest_cover_state_t* guest_cover_active(void) {
    return atomic_load_explicit(&guest_cover_state, memory_order_relaxed);
}
#endif

/** @brief Arm the instrument when OPENPETE_GUEST_COVER names an output path.
 *
 * Allocates the state, registers the writer with atexit and as the exit
 * flush of a fatal exit, and publishes guest_cover_state. A second call
 * does nothing. */
void guest_cover_install(void);

/** @brief Count one entry of the function at @p addr under the resident overlay.
 *
 * @param st The armed state (guest_cover_active).
 * @param addr The entered function's guest address. */
void guest_cover_note(guest_cover_state_t* st, uint32_t addr);

/** @brief Write the table to the OPENPETE_GUEST_COVER path; later calls rewrite it with the counts at that time. */
void guest_cover_write(void);

#ifdef __cplusplus
}
#endif

#endif /* OPENPETE_GUEST_COVER_H */
