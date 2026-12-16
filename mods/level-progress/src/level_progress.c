/* level-progress - the current level's gems, dragons and eggs, found/total.
 *
 * A post-hook on CameraUpdate (once per game frame) reads Spyro 1's
 * per-level counters, indexed by g_LevelIndex (world * 6 + level):
 *   gems    g_LevelGemCount[i]    (int)    of g_TargetGemCounts[i]    (short)
 *   dragons g_LevelDragonCount[i] (int)    of g_TargetDragonCounts[i] (byte)
 *   eggs    g_LevelEggCount[i]    (int)    of g_TargetEggCounts[i]    (byte),
 *           which only the first three worlds have (i < 18)
 * and draws them from tick context, which shows them for every present of
 * that frame. Only while the player has control in a live level
 * (player_pose's `placeable`), so fly-ins, exits and menus stay clean.
 */

#include <stdio.h>
#include <openpete_mod_api.h>
#include <openpete_sdk_symbols.h>

#if !OPENPETE_GAME_SPYRO1
#error "level-progress: written for Spyro 1's counters only"
#endif

#define LEVEL_COUNT     36
#define EGG_LEVEL_COUNT 18

#define GOLD  0x605010u   /* the game's HUD gold */
#define GREEN 0x186018u   /* a finished count */

static const openpete_mod_api_t* g_api;
static openpete_mod_t*           g_self;

/** @brief Draw one "LABEL found/total" line, unless it is finished and finished lines are hidden; return whether it drew. */
static int line(float x, float y, float cap, const char* label,
                int32_t found, int32_t total, int show_done) {
    if (total <= 0) return 0;
    const int done = found >= total;
    if (done && !show_done) return 0;
    char buf[48];
    snprintf(buf, sizeof buf, "%s %d/%d", label, (int)found, (int)total);
    g_api->draw_text(x, y, cap, done ? GREEN : GOLD, buf);
    return 1;
}

static void on_camera_update(CPUState* cpu) {
    g_api->base(cpu);

    openpete_mod_pose_t pose = { .struct_size = sizeof pose };
    if (g_api->player_pose(g_self, cpu, &pose) != 0 || !pose.placeable) return;
    const int32_t i = op_read_s32(g_api, OP_GADDR_g_LevelIndex);
    if (i < 0 || i >= LEVEL_COUNT) return;

    const float x = (float)g_api->config_float(g_self, "layout.x", 0.022);
    float y = (float)g_api->config_float(g_self, "layout.y", 0.10);
    const float cap = (float)g_api->config_float(g_self, "layout.cap_height", 0.026);
    const int show_done = g_api->config_bool(g_self, "show.complete", 1);
    const float step = cap * 1.6f;

    const int32_t gems = op_read_s32(g_api, OP_GADDR_g_LevelGemCount + 4u * (uint32_t)i);
    const int32_t gems_total = op_read_s16(g_api, OP_GADDR_g_TargetGemCounts + 2u * (uint32_t)i);
    if (line(x, y, cap, "GEMS", gems, gems_total, show_done)) y += step;

    const int32_t dragons = op_read_s32(g_api, OP_GADDR_g_LevelDragonCount + 4u * (uint32_t)i);
    const int32_t dragons_total = op_read_u8(g_api, OP_GADDR_g_TargetDragonCounts + (uint32_t)i);
    if (line(x, y, cap, "DRAGONS", dragons, dragons_total, show_done)) y += step;

    if (i < EGG_LEVEL_COUNT) {
        const int32_t eggs = op_read_s32(g_api, OP_GADDR_g_LevelEggCount + 4u * (uint32_t)i);
        const int32_t eggs_total = op_read_u8(g_api, OP_GADDR_g_TargetEggCounts + (uint32_t)i);
        line(x, y, cap, "EGGS", eggs, eggs_total, show_done);
    }
}

/**
 * @brief Mod entry: hook CameraUpdate to draw the lines each frame.
 * @param api The engine table.
 * @param self This mod's handle.
 * @return 0 on success.
 */
int openpete_mod_entry(const openpete_mod_api_t* api, openpete_mod_t* self) {
    g_api = api; g_self = self;
    return api->override_name(self, "CameraUpdate", on_camera_update);
}
