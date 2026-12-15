// games/spyro-2/skip_to_level.h - --skip-to-level for Spyro 2 (skip_to_level.c).
#ifndef SPYRO2_SKIP_TO_LEVEL_H
#define SPYRO2_SKIP_TO_LEVEL_H

#include "openpete_psx.h"
#include "features/level_table.h"

#include <stddef.h>
#include <stdint.h>

struct level_skip_game;

/* The 29 selectable levels, in level-number order: the one list
 * --skip-to-level, the dev-overlay level warp and the terrain feeder's
 * level names resolve against. */
extern const game_level_table_t spyro2_levels;

/* The level skip's per-game steps (skip_to_level.c), for the shared
 * driver (games/common/features/level_skip.h). */
extern const struct level_skip_game spyro2_level_skip;

/** @brief Resolves a --skip-to-level argument to a level number (game_resolve_level_arg).
 *
 * Accepts a level number or a lower_snake_case name. A number is accepted only
 * when the table holds it: an unknown number would index the game's level
 * table past its end. An empty or unknown argument prints the valid names.
 * @param arg The command-line value, or NULL.
 * @return The level number, or -1. */
int spyro2_level_resolve(const char* arg);

/** @brief Arms the skip to a level number, or disarms it with 0 or less (game_set_skip_to_level).
 *
 * Arming in a windowed run also sets openpete_skip_present_until_level, so
 * presents fast-forward until the release in the per-tick driver, and resets
 * that release's fail-safe deadline.
 * @param number The level number (10..66), or 0 or less to disarm. */
void spyro2_skip_set(int number);

/** @brief Returns the armed --skip-to-level target.
 *
 * @return The level number, or 0 when none is armed or the skip has ended. */
int spyro2_skip_target(void);

/** @brief Advances the skip one tick; called from game_on_frame_pre.
 *
 * Armed, it waits for the title's press-start idle sub-state (2), writes the
 * target into the demo level list at g_DemoIndex and forces the demo-timeout
 * sub-state (6) with the title timer zeroed. Seeded, it waits for the loader to
 * take the target (loader state 2 with g_NextLevelNum equal to it). Picked, it
 * holds g_DemoMode at 0 so the pad path reads the controller and the demo-end
 * check never fires, until the loader state returns to 0 (the title). Every
 * tick it then runs the release check that ends the present fast-forward or a
 * cutscene watch. Each transition logs one line.
 * @param cpu The guest CPU state.
 * @param frame_counter The openpete_frame counter, for the log lines and the
 *     fail-safe deadline. */
void spyro2_skip_on_tick(CPUState* cpu, uint32_t frame_counter);

/** @brief Reports whether a level overlay is resident and the level has run its first tick.
 *
 * The loader state reads -1 (resident) about 45 VBLs before the level's first
 * tick, so the level tick counter (0x80067008) must also be nonzero. Title,
 * loading and the exit transition report not live.
 * @param cpu The guest CPU state.
 * @return 1 when gameplay is live, else 0. */
int spyro2_skip_gameplay_live(CPUState* cpu);

/** @brief Reports whether g_LoaderState (0x80066EEC) reads -1, a level overlay resident.
 *
 * @param cpu The guest CPU state.
 * @return 1 when the loader state reads -1, else 0. */
int spyro2_skip_level_resident(CPUState* cpu);

/** @brief Marks visited the home world of every guidebook page up to the one the guidebook opens on, as far as each page's cursor search needs.
 *
 * Runs on a --skip-to-level arrival's playable edge, or on a theater
 * --skip-to-cutscene row's return to Dragon Shores. The guidebook's Up/Down
 * handler (func_800176A4, 0x80018848-0x800188B4) steps the cursor through the page
 * until it lands on an entry whose D_8006B084 byte is nonzero and has no
 * other exit, and Left moves to the previous page unchecked, so a page with
 * no visited level spins forever. Play reaches a page only after entering
 * the home worlds of the pages before it, each the first entry of its page;
 * the level load (func_8001C734, 0x8001C784) is the byte's only writer and
 * stores 1. Every page before the open page gets its home world marked. The
 * open page lists the current level, which its load marked, except Dragon
 * Shores (index 27), which no page lists: an open page with no visited
 * entry gets its home world marked too. An open page with a visited entry
 * keeps its home world's byte as the load left it: leaving Glimmer with
 * Summer Forest's byte clear is the game's own route to a story cutscene.
 * Only home worlds are marked: a level intro row's target is none, and
 * Summer Forest (page 0's home) is marked only from a level on a later page,
 * so the intro row's unvisited test and the exit row's Summer Forest test
 * from Glimmer read the bytes the level loads left.
 * @param cpu The guest CPU state.
 * @param target The level number, for the log line. */
void spyro2_skip_mark_progress(CPUState* cpu, int target);

#endif
