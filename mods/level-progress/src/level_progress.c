/* level-progress - the current level's gems, dragons and eggs, found/total.
 *
 * Spyro 1's per-level counters, indexed by g_LevelIndex (world * 6 + level):
 *   gems    g_LevelGemCount[i]    (int)    of g_TargetGemCounts[i]    (short)
 *   dragons g_LevelDragonCount[i] (int)    of g_TargetDragonCounts[i] (byte)
 *   eggs    g_LevelEggCount[i]    (int)    of g_TargetEggCounts[i]    (byte),
 *           which only the first three worlds have (i < 18)
 *
 * The lines appear on the pause screen, centred under the pause menu. A
 * post-hook on GamestateDraw, which runs every frame including paused
 * ones, reads the counters while the game is paused (g_Gamestate 2) and
 * draws them there, centred on the screen: a draw from tick context shows
 * for every present of that tick. The screen's aspect comes from the last
 * present (4:3 until the first one). The "During play" setting also shows them while
 * playing, at the layout position, read from CameraUpdate.
 */

#include <stdio.h>
#include <string.h>
#include <openpete_mod_api.h>
#include <openpete_sdk_symbols.h>

#if !OPENPETE_GAME_SPYRO1
#error "level-progress: written for Spyro 1's counters only"
#endif

#define LEVEL_COUNT     36
#define EGG_LEVEL_COUNT 18
#define GS_PAUSE_MENU   2

#define GOLD  0x605010u   /* the game's HUD gold */
#define GREEN 0x186018u   /* a finished count */

static const openpete_mod_api_t* g_api;
static openpete_mod_t*           g_self;

/* The host copy the present hook draws. */
typedef struct {
    int valid;            /* a level was live when sampled */
    int gems, gems_total;
    int dragons, dragons_total;
    int eggs, eggs_total; /* eggs_total 0 where the level has none */
} progress_t;

static volatile float g_aspect = 4.0f / 3.0f;   /* the last present's width / height */
static int g_logged;                              /* the first paused draw was logged */

/** @brief Read the counters for the live level into @p p. */
static void sample(progress_t* p) {
    memset(p, 0, sizeof *p);
    const int32_t i = op_read_s32(g_api, OP_GADDR_g_LevelIndex);
    if (i < 0 || i >= LEVEL_COUNT) return;
    p->gems = op_read_s32(g_api, OP_GADDR_g_LevelGemCount + 4u * (uint32_t)i);
    p->gems_total = op_read_s16(g_api, OP_GADDR_g_TargetGemCounts + 2u * (uint32_t)i);
    p->dragons = op_read_s32(g_api, OP_GADDR_g_LevelDragonCount + 4u * (uint32_t)i);
    p->dragons_total = op_read_u8(g_api, OP_GADDR_g_TargetDragonCounts + (uint32_t)i);
    if (i < EGG_LEVEL_COUNT) {
        p->eggs = op_read_s32(g_api, OP_GADDR_g_LevelEggCount + 4u * (uint32_t)i);
        p->eggs_total = op_read_u8(g_api, OP_GADDR_g_TargetEggCounts + (uint32_t)i);
    }
    p->valid = 1;
}

/** @brief Format one line; 0 when the line should not show. */
static int fmt_line(char* buf, size_t cap, const char* label, int found, int total,
                    int show_done, uint32_t* rgb) {
    if (total <= 0) return 0;
    const int done = found >= total;
    if (done && !show_done) return 0;
    snprintf(buf, cap, "%s %d/%d", label, found, total);
    *rgb = done ? GREEN : GOLD;
    return 1;
}

/** @brief Draw @p p's lines from (x, y); centre each on x when @p centre. */
static void draw(const progress_t* p, float x, float y, float cap, int centre, int show_done) {
    const struct { const char* label; int found, total; } rows[3] = {
        { "GEMS", p->gems, p->gems_total },
        { "DRAGONS", p->dragons, p->dragons_total },
        { "EGGS", p->eggs, p->eggs_total },
    };
    for (int r = 0; r < 3; r++) {
        char buf[48];
        uint32_t rgb;
        if (!fmt_line(buf, sizeof buf, rows[r].label, rows[r].found, rows[r].total, show_done, &rgb))
            continue;
        /* The game's glyphs advance about 0.8 of their cap height. */
        const float lx = centre ? x - 0.4f * cap * (float)strlen(buf) : x;
        g_api->draw_text(lx, y, cap, rgb, buf);
        y += cap * 1.6f;
    }
}

/* Post-hook on GamestateDraw: every frame, paused or not. */
static void on_gamestate_draw(CPUState* cpu) {
    g_api->base(cpu);
    if (op_read_s32(g_api, OP_GADDR_g_Gamestate) != GS_PAUSE_MENU) return;
    progress_t p;
    sample(&p);
    if (!p.valid) return;
    if (!g_logged) {
        g_logged = 1;
        g_api->log(g_self, OP_MOD_LOG_INFO, "paused: gems %d/%d, dragons %d/%d, eggs %d/%d", p.gems, p.gems_total,
                   p.dragons, p.dragons_total, p.eggs, p.eggs_total);
    }
    draw(&p, g_aspect * 0.5f, 0.785f, 0.034f, 1, g_api->config_bool(g_self, "show.complete", 1));
}

/* Post-hook on CameraUpdate: during play, only when "During play" is on. */
static void on_camera_update(CPUState* cpu) {
    g_api->base(cpu);
    if (!g_api->config_bool(g_self, "show.during_play", 0)) return;
    openpete_mod_pose_t pose = { .struct_size = sizeof pose };
    if (g_api->player_pose(g_self, cpu, &pose) != 0 || !pose.placeable) return;
    progress_t p;
    sample(&p);
    if (!p.valid) return;
    draw(&p, (float)g_api->config_float(g_self, "layout.x", 0.022),
         (float)g_api->config_float(g_self, "layout.y", 0.10),
         (float)g_api->config_float(g_self, "layout.cap_height", 0.026), 0,
         g_api->config_bool(g_self, "show.complete", 1));
}

/* Present hook: only notes the screen's aspect for centring. */
static void on_present(const openpete_present_ctx_t* ctx) {
    if (ctx->aspect > 0.1f) g_aspect = ctx->aspect;
}

/**
 * @brief Mod entry: hook GamestateDraw and CameraUpdate, and draw from a present hook.
 * @param api The engine table.
 * @param self This mod's handle.
 * @return 0 on success.
 */
int openpete_mod_entry(const openpete_mod_api_t* api, openpete_mod_t* self) {
    g_api = api; g_self = self;
    if (api->register_present_hook(self, on_present) != 0) return -1;
    if (api->override_name(self, "GamestateDraw", on_gamestate_draw) != 0) return -1;
    return api->override_name(self, "CameraUpdate", on_camera_update);
}
