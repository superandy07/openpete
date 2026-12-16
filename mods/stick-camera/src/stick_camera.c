/* stick-camera - drive Spyro 1's own camera controls with the right stick.
 *
 * The mod adds no camera behaviour of its own. It feeds the right stick
 * into the two places the game already turns the camera from the pad:
 *
 *  - The L2/R2 turn. Each frame the game zeroes a turn-speed value
 *    (D_80075924) and, unless Spyro is off-centre or his state skips
 *    camera centring, sets it to a fixed speed while L2 or R2 is held.
 *    A post-hook on that function sets the same value from the stick's
 *    left/right deflection, so a light push turns slowly and a full push
 *    turns at the shoulder buttons' speed (or faster, by setting). It
 *    only does so when the game left the value at zero with no shoulder
 *    button held, under the game's own conditions.
 *
 *  - The camera's height. When the game picks its camera target from a
 *    preset (ApplySphericalPreset), a post-hook adds the player's height
 *    offset to the target's elevation, so the game's own smoothing and
 *    collision move the camera there. Stick up tilts the view up (the
 *    camera drops); the offset holds when the stick is released and
 *    eases back to the game's height while Spyro runs, the way the game
 *    swings the camera back behind him. The offset lives in the guest
 *    scratch arena, so savestates and rewind carry it.
 *
 *  - The triangle look. While triangle is held the game's look camera
 *    adds the left stick (or the d-pad) to its look angles each frame and
 *    clamps them. A pre-hook on the camera update adds the right stick the
 *    same way, before the game's clamp, so it can look around too.
 *
 * With the stick at rest nothing is written, and the camera behaves
 * exactly as it does without the mod, including its auto-reset behind
 * Spyro when he runs. Every write is a function of the logged pad record
 * and guest RAM, so replay, rewind and runahead are unaffected.
 */

#include <math.h>
#include <openpete_mod_api.h>
#include <openpete_sdk_symbols.h>

#if !OPENPETE_GAME_SPYRO1
#error "stick-camera: written for Spyro 1's camera only"
#endif

#define PAD_L2       0x0001u
#define PAD_R2       0x0002u
#define PAD_TRIANGLE 0x0010u

#define PAD_HELD          (OP_GADDR_g_Pad + 0x8u)        /* Gamepad.m_Held */
#define SPYRO_CTRL_FLAGS  (OP_GADDR_g_Spyro + 0x1F4u)    /* Spyro.m_ControlFlags */
#define CTRL_SKIP_CAMERA_CENTER 0x1000u
#define CAM_OFF_CENTRE    (OP_GADDR_g_Camera + 0xC8u)    /* m_SpyroOffCenterFrames */
#define CAM_PRESET_PTR    (OP_GADDR_g_Camera + 0xD8u)    /* m_SphericalPreset */
#define CAM_LOOK_YAW      (OP_GADDR_g_Camera + 0xDCu)    /* look-mode yaw offset */
#define CAM_LOOK_PITCH    (OP_GADDR_g_Camera + 0xE0u)    /* look-mode pitch offset */
#define TURN_SPEED        OP_GADDR_D_80075924            /* L2/R2 turn speed */
#define LOOK_PRESET       OP_GADDR_D_8006CA0C            /* the look camera's preset */

#define PAD_NO_MOVEMENT   (OP_GADDR_g_Pad + 0x1Cu)       /* Gamepad.m_NoMovementButtonPressed */
#define SPYRO_TRUE_SPEED  (OP_GADDR_g_Spyro + 0xC8u + 0x60u) /* m_Physics.m_TrueSpeed */
#define CAM_TARGET_ELEV   (OP_GADDR_g_Camera + 0x64u)    /* m_LastSimulation.m_Coords.elevation */

/* Elevation is 4096 per turn; positive puts the camera above Spyro.
 * The target never leaves this band: from a little below level to
 * steeply overhead. */
#define ELEV_MIN  (-0x80)
#define ELEV_MAX  ( 0x380)
#define ELEV_PER_FRAME 24.0   /* at full stick and speed 1.0: about 60 degrees a second */

#define SHOULDER_SPEED 1024.0   /* the value L2/R2 set */
#define LOOK_FULL      64.0     /* what the game adds per frame at full left-stick tilt */

static const openpete_mod_api_t* g_api;
static openpete_mod_t*           g_self;

/* Timeline state, in the guest scratch arena: the player's height
 * offset and the part of it already added to the current target. */
typedef struct { int32_t offset; int32_t applied; } height_state;
static uint32_t g_state_va;

static int32_t st_get(uint32_t field) { return op_read_s32(g_api, g_state_va + field); }
static void st_set(uint32_t field, int32_t v) { op_write_s32(g_api, g_state_va + field, v); }
#define ST_OFFSET  0u
#define ST_APPLIED 4u

/** @brief Map a stick axis byte to -1..1 with a rescaled dead zone. */
static double axis(uint8_t raw, double dead) {
    double v = ((double)raw - 128.0) / 127.0;
    if (v > 1.0) v = 1.0;
    if (v < -1.0) v = -1.0;
    double a = fabs(v);
    if (a <= dead) return 0.0;
    a = (a - dead) / (1.0 - dead);
    return v < 0 ? -a : a;
}

/** @brief Read the right stick for this tick; 0 when no pad drives slot 0. */
static int right_stick(double* sx, double* sy) {
    openpete_mod_pad_t pad = { .struct_size = sizeof pad };
    if (g_api->pad_read(g_self, 0, &pad) != 0 || !pad.present) return 0;
    const double dead = g_api->config_float(g_self, "camera.deadzone", 0.18);
    *sx = axis(pad.axes[2], dead);
    *sy = axis(pad.axes[3], dead);
    if (g_api->config_bool(g_self, "camera.invert_x", 0)) *sx = -*sx;
    if (g_api->config_bool(g_self, "camera.invert_y", 0)) *sy = -*sy;
    return *sx != 0.0 || *sy != 0.0;
}

/** @brief Whether the ordinary follow camera is the one running (not the look camera, a fly-in or a cutscene). */
static int follow_camera(CPUState* cpu) {
    openpete_mod_pose_t pose = { .struct_size = sizeof pose };
    if (g_api->player_pose(g_self, cpu, &pose) != 0 || !pose.placeable) return 0;
    if (op_read_u32(g_api, PAD_HELD) & PAD_TRIANGLE) return 0;
    return op_read_u32(g_api, CAM_PRESET_PTR) != LOOK_PRESET;
}

/** @brief Clamp @p offset so the target elevation stays inside the band, given the target's own elevation @p base. */
static int32_t clamp_offset(int32_t offset, int32_t base) {
    if (base + offset > ELEV_MAX) offset = ELEV_MAX - base;
    if (base + offset < ELEV_MIN) offset = ELEV_MIN - base;
    /* A game target already outside the band is left as the game set it. */
    if ((base > ELEV_MAX && offset > 0) || (base < ELEV_MIN && offset < 0)) offset = 0;
    return offset;
}

/** @brief Move the height offset by the stick, or ease it home while Spyro runs; update the live target by the change. */
static void update_height(CPUState* cpu) {
    if (!g_state_va || !follow_camera(cpu)) return;
    const double pspeed = g_api->config_float(g_self, "camera.pitch_speed", 1.0);
    int32_t offset = st_get(ST_OFFSET);
    const int32_t applied = st_get(ST_APPLIED);
    const int32_t base = op_read_s32(g_api, CAM_TARGET_ELEV) - applied;

    double sx = 0.0, sy = 0.0;
    right_stick(&sx, &sy);
    if (sy != 0.0 && pspeed > 0.0) {
        int32_t dt = op_read_s32(g_api, OP_GADDR_g_DeltaTime);
        if (dt < 1) dt = 1;
        if (dt > 4) dt = 4;
        /* Stick up (negative) tilts the view up: the camera drops. */
        offset += (int32_t)lrint(sy * ELEV_PER_FRAME * pspeed * dt);
    } else if (offset != 0 &&
               g_api->config_bool(g_self, "camera.recentre_height", 1) &&
               op_read_s32(g_api, PAD_NO_MOVEMENT) == 0 &&
               op_read_s32(g_api, SPYRO_TRUE_SPEED) != 0) {
        /* Running: ease back to the game's own height. */
        int32_t step = offset / 8;
        if (step == 0) step = offset > 0 ? 1 : -1;
        offset -= step;
    }
    offset = clamp_offset(offset, base);
    st_set(ST_OFFSET, offset);
    if (offset != applied) {
        op_write_s32(g_api, CAM_TARGET_ELEV, base + offset);
        st_set(ST_APPLIED, offset);
    }
}

/* Post-hook on ApplySphericalPreset: the game has just set a fresh
 * target from its preset; add the player's height to it. */
static void on_apply_preset(CPUState* cpu) {
    g_api->base(cpu);
    if (!g_state_va) return;
    if (!follow_camera(cpu)) { st_set(ST_APPLIED, 0); return; }
    const int32_t base = op_read_s32(g_api, CAM_TARGET_ELEV);
    const int32_t offset = clamp_offset(st_get(ST_OFFSET), base);
    op_write_s32(g_api, CAM_TARGET_ELEV, base + offset);
    st_set(ST_APPLIED, offset);
}

/* Post-hook on the L2/R2 turn (func_80035F58). */
static void on_shoulder_turn(CPUState* cpu) {
    g_api->base(cpu);

    double sx, sy;
    if (!right_stick(&sx, &sy) || sx == 0.0) return;
    if (op_read_s32(g_api, TURN_SPEED) != 0) return;       /* a shoulder button won */
    const uint32_t held = op_read_u32(g_api, PAD_HELD);
    if (held & (PAD_L2 | PAD_R2 | PAD_TRIANGLE)) return;
    /* The game's own reasons not to turn: Spyro off-centre on screen, or
     * a state that skips camera centring. */
    if (op_read_u32(g_api, SPYRO_CTRL_FLAGS) & CTRL_SKIP_CAMERA_CENTER) return;
    if (op_read_s32(g_api, CAM_OFF_CENTRE) != 0) return;

    const double speed = g_api->config_float(g_self, "camera.speed", 1.0);
    /* R2 sets the negative speed; stick right acts as R2. */
    op_write_s32(g_api, TURN_SPEED, (int32_t)lrint(-sx * SHOULDER_SPEED * speed));
}

/* Pre-hook on the follow-camera update (func_80035FB4), for the look. */
static void on_camera_states(CPUState* cpu) {
    update_height(cpu);
    double sx, sy;
    if (right_stick(&sx, &sy) &&
        (op_read_u32(g_api, PAD_HELD) & PAD_TRIANGLE) &&
        op_read_u32(g_api, CAM_PRESET_PTR) == LOOK_PRESET) {
        const double speed = g_api->config_float(g_self, "camera.look_speed", 1.0);
        /* The game adds (x - centre) / 2 to the yaw and (centre - y) / 2
         * to the pitch for the left stick; the right stick goes the same
         * way, then through the game's clamp. */
        op_write_s32(g_api, CAM_LOOK_YAW, op_read_s32(g_api, CAM_LOOK_YAW) +
                     (int32_t)lrint(sx * LOOK_FULL * speed));
        op_write_s32(g_api, CAM_LOOK_PITCH, op_read_s32(g_api, CAM_LOOK_PITCH) +
                     (int32_t)lrint(-sy * LOOK_FULL * speed));
    }
    g_api->base(cpu);
}

/**
 * @brief Mod entry: hook the L2/R2 turn, the preset target and the follow-camera update.
 * @param api The engine table.
 * @param self This mod's handle.
 * @return 0 on success.
 */
int openpete_mod_entry(const openpete_mod_api_t* api, openpete_mod_t* self) {
    g_api = api; g_self = self;
    void* host = 0;
    g_state_va = api->guest_alloc(self, sizeof(height_state), 8, 0, &host);
    if (!g_state_va)
        api->log(self, OP_MOD_LOG_WARN, "stick-camera: no scratch memory; up/down is off");
    if (api->override_name(self, "func_80035F58", on_shoulder_turn) != 0) return -1;
    if (api->override_name(self, "ApplySphericalPreset", on_apply_preset) != 0) return -1;
    return api->override_name(self, "func_80035FB4", on_camera_states);
}
