/* launcher_mods.h - the launcher's mod switches: a panel on the game page,
 * opened by the Mods chip, listing every mod installed in the mods folder
 * with an on/off switch, and a last row that opens the folder. A switch
 * rewrites the folder's enabled.txt, which the next game start reads: a mod
 * switched off keeps its line as a comment ("# id"), one switched back on
 * loses the "#", and one never listed is added at the end. Without an
 * enabled.txt every installed mod is on (as the loader treats it), and the
 * first switch writes one listing them all in name order. Driven by the
 * launcher's commands (keys, pad) and the mouse. Launcher thread only; the
 * draw runs inside a present's imgui callback. */
#ifndef OPENPETE_LAUNCHER_MODS_H
#define OPENPETE_LAUNCHER_MODS_H

#include "openpete.h"

/* A command the panel takes, mapped from the page's commands. */
enum launcher_mods_cmd {
    LAUNCHER_MODS_UP,        /* the row above */
    LAUNCHER_MODS_DOWN,      /* the row below */
    LAUNCHER_MODS_ACTIVATE,  /* switch the selected mod, or open the folder from the last row */
    LAUNCHER_MODS_ON,        /* switch the selected mod on */
    LAUNCHER_MODS_OFF,       /* switch the selected mod off */
    LAUNCHER_MODS_CLOSE      /* close the panel */
};

/** @brief Open the panel: scan the mods folder the options resolve (--mods-dir, OPENPETE_MODS_DIR, else the data location) and read its enabled.txt, the first row selected.
 *
 * An open panel is rescanned.
 * @param opts The launcher's options, or NULL. */
void launcher_mods_open(const openpete_options_t* opts);

/** @brief Report whether the panel is open.
 *
 * @return true while it is open. */
bool launcher_mods_shown(void);

/** @brief Take one command.
 *
 * @param c The command. */
void launcher_mods_command(launcher_mods_cmd c);

/** @brief Draw the open panel into the current imgui window: the header, one row per mod (its switch, name and games), and the folder row, the selected row in orange; a click on a row selects and activates it, a click outside the panel closes it, the wheel moves the selection.
 *
 * Recorded in the element manifest as mods.panel, mods.header and
 * mods.row.<n> (n the visible row, from 0).
 * @param scale Window pixels per layout pixel.
 * @param ox The layout origin's x in window coordinates.
 * @param oy Its y. */
void launcher_mods_draw(float scale, float ox, float oy);

#endif /* OPENPETE_LAUNCHER_MODS_H */
