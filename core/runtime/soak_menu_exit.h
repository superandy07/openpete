// core/runtime/soak_menu_exit.h - OPENPETE_SOAK_MENU_EXIT: a harness's
// closed-loop exit from a menu its open-loop input left open.
//
// OPENPETE_SOAK_MENU_EXIT=<addr>:<value>=<button>[/<button>...][,<value>=...]
// names a guest word (hex address) and, per value of it, the buttons that
// leave that screen (tri, sel, start, cross, circle). While the word holds
// a listed value unchanged for SOAK_MENU_AFTER yields of openpete_frame,
// the module presses the value's buttons in turn, one per SOAK_MENU_GAP
// yields, each held for SOAK_MENU_HOLD yields through openpete_pad_inject,
// until the word changes; the cycle then starts again. Each press is
// logged ("soak-menu-exit: frame=F vbl=V state=S press=B n=N"). The word is
// read at the latch, between yields, so a run replays the same presses.
// Harness-only; inert unless the variable is set.

#ifndef OPENPETE_SOAK_MENU_EXIT_H
#define OPENPETE_SOAK_MENU_EXIT_H

#include "openpete_thread_roles.h"   /* OP_REQUIRES */

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Read the watched word and request the next close press when its screen has stayed up past the bound.
 *
 * Called once per latch on the sim thread, before the pad injection's
 * stamp. Parses OPENPETE_SOAK_MENU_EXIT on the first call; returns at once
 * when it is unset or malformed. */
void soak_menu_exit_latch(void) OP_REQUIRES(sim);

#ifdef __cplusplus
}
#endif

#endif /* OPENPETE_SOAK_MENU_EXIT_H */
