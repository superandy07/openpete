// core/include/openpete_pad_inject.h - scripted presses merged into player 1's pad.
//
// A feature or a harness module asks for a button mask to be held on
// player 1's pad for the next N yields of openpete_frame. The host merges
// the mask into the override channel after every other writer (bk2 replay,
// the overlays' neutral stamp, the live latch) has stamped it and before
// PsyCross writes the channel into the guest's pad buffer, so the guest
// reads the writer's bits with the mask's buttons also pressed. The window
// is keyed on openpete_frame, so a run replays it at the same yields and a
// speculative (runahead) VBL applies the same window. The bk2 recorder
// and the input log read the pad back from the buffer the guest read
// (feed_pad_capture, pad_p1_readback), so a recorded movie carries the
// injected presses as ordinary input; replaying it with the requester
// armed again ORs the same bits and changes nothing. Until the first
// request the stamp writes nothing.

#ifndef OPENPETE_PAD_INJECT_H
#define OPENPETE_PAD_INJECT_H

#include <stdint.h>

#include "openpete_thread_roles.h"   /* OP_REQUIRES */

#ifdef __cplusplus
extern "C" {
#endif

/* Player 1 button bits in the PSX pad word's positions (the word is active
 * low; the request mask is active high). */
#define OPENPETE_PAD_SELECT   0x0001u
#define OPENPETE_PAD_START    0x0008u
#define OPENPETE_PAD_TRIANGLE 0x1000u
#define OPENPETE_PAD_CROSS    0x4000u

/** @brief Hold the pressed buttons on player 1's pad at the latches of the next yields of openpete_frame.
 *
 * With F = openpete_frame at the call, the latch made while openpete_frame
 * is in F+1 .. F+yields presses every bit of pressed on top of the
 * channel's other writer. Called from a pre-tick hook (which runs after
 * the iteration's latch, with openpete_frame = F), the first pressed
 * latch is the next tick's. A new request replaces the previous one;
 * yields 0 or pressed 0 cancels it; yields above 32767 is clamped to it.
 * Runs on the sim thread.
 * @param pressed Button bits to press, active high (OPENPETE_PAD_*).
 * @param yields The window's length in yields of openpete_frame. */
void openpete_pad_inject(uint16_t pressed, unsigned yields);

/** @brief Merge the pending request into the override channel at a latch.
 *
 * Called by the host after the channel's writer for this latch has
 * stamped it and before PsyCross writes it to the pad buffer. With fresh
 * 1 the channel's bits are the writer's and are kept as the base; with
 * fresh 0 (a speculative VBL with no movie row) the base is put back
 * first, so a window that ends inside a speculation releases its buttons
 * there too. Inside the window the mask's bits are cleared (pressed) and
 * the channel made active (centred sticks when it was inactive). No-op
 * until the first request.
 * @param fresh 1 when a writer stamped the channel for this latch.
 * @return 1 when the mask was applied, else 0. */
int openpete_pad_inject_stamp(int fresh) OP_REQUIRES(sim);

#ifdef __cplusplus
}
#endif

#endif /* OPENPETE_PAD_INJECT_H */
