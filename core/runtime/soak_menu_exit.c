// core/runtime/soak_menu_exit.c - OPENPETE_SOAK_MENU_EXIT; see
// soak_menu_exit.h.

#include "soak_menu_exit.h"

#include "openpete_env_rows.h"
#include "openpete_fiber.h"          /* openpete_frame, openpete_vbl */
#include "openpete_log.h"
#include "openpete_pad_inject.h"
#include "run_internal.h"            /* g_game */

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* Yields of openpete_frame (on Spyro 3 openpete_frame and the VBL count
 * advance together in play): the bound a screen stays up before the first press,
 * above the longest pause-menu visit the soak generator makes (about 480
 * VBLs), so the movie's own visits are left alone; the gap between presses,
 * above the 120 VBLs a pause menu ignores Triangle while it opens and the
 * Spyro 3 Atlas's close about 150 VBLs after its Select; and each press's
 * hold. */
#define SOAK_MENU_AFTER 600u
#define SOAK_MENU_GAP   150u
#define SOAK_MENU_HOLD  3u

#define SOAK_MENU_STATES  8
#define SOAK_MENU_BUTTONS 4

typedef struct {
    int32_t  value;
    int      n;
    uint16_t mask[SOAK_MENU_BUTTONS];
    char     name[SOAK_MENU_BUTTONS][8];
} soak_menu_state_t;

static struct {
    int               parsed;    /* 1 once the variable has been read */
    int               n;         /* listed states; 0 off */
    uint32_t          addr;
    soak_menu_state_t st[SOAK_MENU_STATES];
    int32_t           cur;       /* the word at the last latch */
    int               cur_valid;
    unsigned          next;      /* openpete_frame of the next press */
    unsigned          idx;       /* presses made on this screen */
} s_sme OP_GUARDED_BY(sim);

static const struct { const char* name; uint16_t mask; } k_buttons[] = {
    { "tri",    OPENPETE_PAD_TRIANGLE },
    { "sel",    OPENPETE_PAD_SELECT },
    { "start",  OPENPETE_PAD_START },
    { "cross",  OPENPETE_PAD_CROSS },
    { "circle", 0x2000u },
};

/** @brief Parse one entry of the variable: a state value, then its buttons.
 *
 * The entry is value=button[/button]..., buttons named as in k_buttons.
 * @param text The entry, NUL-terminated; modified.
 * @param out The state parsed.
 * @return 1 on success, 0 on a malformed entry. */
static int sme_parse_state(char* text, soak_menu_state_t* out) {
    char* eq = strchr(text, '=');
    if (!eq || eq == text) return 0;
    *eq = '\0';
    char* end = NULL;
    out->value = (int32_t)strtol(text, &end, 0);
    if (*end != '\0') return 0;
    out->n = 0;
    for (char* save = NULL, *b = strtok_r(eq + 1, "/", &save); b; b = strtok_r(NULL, "/", &save)) {
        size_t k = 0;
        while (k < sizeof k_buttons / sizeof k_buttons[0] && strcmp(b, k_buttons[k].name) != 0) k++;
        if (k == sizeof k_buttons / sizeof k_buttons[0] || out->n == SOAK_MENU_BUTTONS) return 0;
        out->mask[out->n] = k_buttons[k].mask;
        strncpy(out->name[out->n], k_buttons[k].name, sizeof out->name[0] - 1u);
        out->name[out->n][sizeof out->name[0] - 1u] = '\0';
        out->n++;
    }
    return out->n > 0;
}

/** @brief Parse OPENPETE_SOAK_MENU_EXIT once; a malformed value turns the module off and logs why. */
static void sme_parse(void) OP_REQUIRES(sim) {
    s_sme.parsed = 1;
    s_sme.n = 0;
    const char* env = op_envrow_get("OPENPETE_SOAK_MENU_EXIT");
    if (!env || !*env) return;
    char buf[512];
    strncpy(buf, env, sizeof buf - 1u);
    buf[sizeof buf - 1u] = '\0';
    char* colon = strchr(buf, ':');
    char* end = NULL;
    if (!colon) goto bad;
    *colon = '\0';
    s_sme.addr = (uint32_t)strtoul(buf, &end, 16);
    if (*end != '\0') goto bad;
    for (char* save = NULL, *e = strtok_r(colon + 1, ",", &save); e; e = strtok_r(NULL, ",", &save)) {
        if (s_sme.n == SOAK_MENU_STATES || !sme_parse_state(e, &s_sme.st[s_sme.n])) goto bad;
        s_sme.n++;
    }
    OPL_INFO_F("soak", "soak-menu-exit: watching 0x%08X, %d state(s), first press after %u "
               "yields, then one per %u", (unsigned)s_sme.addr, s_sme.n, SOAK_MENU_AFTER,
               SOAK_MENU_GAP);
    return;
bad:
    s_sme.n = 0;
    OPL_ERROR_F("soak", "OPENPETE_SOAK_MENU_EXIT: malformed value '%s'; off", env);
}

void soak_menu_exit_latch(void) OP_REQUIRES(sim) {
    if (!s_sme.parsed) sme_parse();
    if (!s_sme.n) return;
    const int32_t w = (int32_t)g_game.cpu.read_word(s_sme.addr);
    const unsigned f = openpete_frame;
    if (!s_sme.cur_valid || w != s_sme.cur) {
        s_sme.cur = w;
        s_sme.cur_valid = 1;
        s_sme.next = f + SOAK_MENU_AFTER;
        s_sme.idx = 0u;
        return;
    }
    if ((int)(f - s_sme.next) < 0) return;
    const soak_menu_state_t* st = NULL;
    for (int i = 0; i < s_sme.n; i++)
        if (s_sme.st[i].value == w) st = &s_sme.st[i];
    if (!st) return;
    const int b = (int)(s_sme.idx % (unsigned)st->n);
    openpete_pad_inject(st->mask[b], SOAK_MENU_HOLD);
    s_sme.idx++;
    s_sme.next = f + SOAK_MENU_GAP;
    OPL_INFO_F("soak", "soak-menu-exit: frame=%u vbl=%d state=%d press=%s n=%u", f,
               SDL_GetAtomicInt(&openpete_vbl), (int)w, st->name[b], s_sme.idx);
}
