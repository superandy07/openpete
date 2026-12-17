/* fast-intros - less waiting in Spyro 1: the start-up logos, the opening
 * cutscene and, optionally, the trips between levels.
 *
 *  - Start-up logos: the game's start-up routine (Initialize) shows the
 *    Sony and Universal logos, each held for a fixed number of vertical
 *    blanks while the title loads behind them. While that routine runs
 *    the mod holds the engine's turbo, so the blanks pass as fast as the
 *    machine allows; the game itself runs exactly as it would.
 *
 *  - Opening cutscene: holding Start or X already ends it, but only once
 *    it has played its first 241 ticks. With Start or X held before that,
 *    the mod moves the cutscene's clock to that point, and the game's own
 *    skip takes over from there with its usual fade.
 *
 *  - Level travel (setting, off by default): turbo is held through the
 *    flight and loading between levels and the return-home exit.
 *
 * Turbo is a pace control: it changes how quickly ticks run, never what a
 * tick computes. The only guest write is the cutscene clock, made from the
 * logged pad in a committed tick, so replays and savestates see it too.
 */

#include <openpete_mod_api.h>
#include <openpete_sdk_symbols.h>

#if !OPENPETE_GAME_SPYRO1
#error "fast-intros: written for Spyro 1"
#endif

#define GS_LEVEL_TRANSITION 1u
#define GS_EXIT_LEVEL       10u

#define PAD_HELD     (OP_GADDR_g_Pad + 0x8u)   /* Gamepad.m_Held */
#define PAD_CROSS    0x0040u
#define PAD_START    0x0800u

#define INTRO_CUTSCENE   1        /* g_CutsceneIdx of the opening cutscene */
#define INTRO_SKIP_TICK  241      /* the first tick the game's own skip accepts */

static const openpete_mod_api_t* g_api;
static openpete_mod_t*           g_self;
static openpete_mod_hc_t         h_turbo = -1;

/* Who wants turbo now. */
static int s_boot;       /* inside the start-up routine */
static int s_travel;     /* in a level trip */
static int s_release;    /* release writes still to send */
static int s_logged;     /* the state last logged */

/* A pace write on a runahead preview tick is accepted and dropped, so the
 * hold is restated on every tick that wants it, and the release is sent for
 * several ticks: each frame has one committed tick among them. */
#define RELEASE_TICKS 8

/** @brief Hold or release turbo for the current wanted state. */
static void turbo_sync(void) {
    const int want = s_boot || s_travel;
    if (h_turbo < 0) return;
    if (want) {
        g_api->host_control_set_num(g_self, h_turbo, 1.0);
        s_release = RELEASE_TICKS;
    } else if (s_release > 0) {
        g_api->host_control_set_num(g_self, h_turbo, 0.0);
        s_release--;
    }
    if (want != s_logged) {
        s_logged = want;
        g_api->log(g_self, OP_MOD_LOG_INFO, "fast-intros: turbo %s (%s)", want ? "on" : "off",
                   s_boot ? "start-up logos" : s_travel ? "level travel" : "done");
    }
}

/* Override on Initialize: the start-up routine with both logos. */
static void on_initialize(CPUState* cpu) {
    s_boot = g_api->config_bool(g_self, "boot.fast_logos", 1);
    turbo_sync();
    g_api->base(cpu);
    s_boot = 0;
    turbo_sync();
}

/* Pre-hook on GamestateCutsceneUpdate: let Start or X end the opening
 * cutscene from its first tick. */
static void on_cutscene_update(CPUState* cpu) {
    if (g_api->config_bool(g_self, "intro.skip_anytime", 1) &&
        op_read_s32(g_api, OP_GADDR_g_CutsceneIdx) == INTRO_CUTSCENE &&
        (op_read_u32(g_api, PAD_HELD) & (PAD_START | PAD_CROSS))) {
        const uint32_t layout = op_read_u32(g_api, OP_GADDR_g_CutsceneLayout);
        if (layout) {
            const int32_t tick = op_read_s32(g_api, layout);   /* m_CurrentTick */
            if (tick >= 0 && tick < INTRO_SKIP_TICK)
                op_write_s32(g_api, layout, INTRO_SKIP_TICK);
        }
    }
    g_api->base(cpu);
}

/* Pre-hook on GamestateUpdate: hold turbo through level trips when asked. */
static void on_gamestate_update(CPUState* cpu) {
    const uint32_t gs = op_read_u32(g_api, OP_GADDR_g_Gamestate);
    s_travel = g_api->config_bool(g_self, "travel.fast", 0) &&
               (gs == GS_LEVEL_TRANSITION || gs == GS_EXIT_LEVEL);
    turbo_sync();
    g_api->base(cpu);
}

/**
 * @brief Mod entry: find the turbo control and hook the start-up routine, the cutscene update and the game-state update.
 * @param api The engine table.
 * @param self This mod's handle.
 * @return 0 on success.
 */
int openpete_mod_entry(const openpete_mod_api_t* api, openpete_mod_t* self) {
    g_api = api;
    g_self = self;
    h_turbo = api->host_control_find(self, "turbo");
    if (h_turbo < 0)
        api->log(self, OP_MOD_LOG_INFO, "fast-intros: no turbo control in this build; only the cutscene skip works");
    if (api->override_name(self, "Initialize", on_initialize) != 0) return -1;
    if (api->override_name(self, "GamestateCutsceneUpdate", on_cutscene_update) != 0) return -1;
    return api->override_name(self, "GamestateUpdate", on_gamestate_update);
}
