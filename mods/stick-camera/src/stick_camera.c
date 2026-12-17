/* stick-camera - drive Spyro 1's own camera controls with the right stick.
 *
 * The mod adds no camera of its own. It feeds the right stick into the
 * places the game already moves the camera from the pad:
 *
 *  - Left/right is an analog L2/R2. Each frame the game zeroes a turn
 *    speed (D_80075924) and, unless Spyro is off-centre or his state
 *    skips camera centring, sets it to a fixed speed while L2 or R2 is
 *    held; the camera's turn velocity then eases toward it. A post-hook on
 *    that function sets the same value from the stick's deflection.
 *
 *  - Up/down moves the height the follow camera aims for. When the game
 *    sets its camera target from a preset (ApplySphericalPreset), a
 *    post-hook adds the player's height offset to the target elevation,
 *    and the game's own smoothing and collision move the camera there.
 *    The offset moves with a velocity that eases exactly as the turn
 *    velocity does: the game's own acceleration and damping, read from its
 *    tables (D_8006C754 and D_8006C79C, entry 0, the follow camera's), so
 *    both axes ramp up and settle alike.
 *
 *  - With triangle held, the stick looks around through the game's look
 *    camera, added the way the game adds the left stick, before its clamp.
 *
 * When the stick applies: it takes hold only while Spyro is standing
 * still, and keeps hold for as long as it stays deflected, even once he
 * walks. Released while he moves, the mod lets go and the camera resets
 * the way it normally does: the game swings it back behind him, and the
 * height eases back to the game's own. Released while he stands still,
 * the camera stays where it was put. At rest the stick writes nothing.
 *
 * While Spyro moves without that hold, left/right still turns the camera
 * exactly as L2/R2 would ("Turn while moving"); up/down does nothing, so
 * the height stays the game's own.
 *
 * All state lives in the guest scratch arena, and every write is a
 * function of the logged pad record and guest RAM, so savestates,
 * replay, rewind and runahead carry the mod like the game itself.
 */

#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <openpete_mod_api.h>
#include <openpete_mod_ui.h>
#include <openpete_imgui.h>
#include <openpete_sdk_symbols.h>

OPENPETE_MOD_IMGUI()

#if !OPENPETE_GAME_SPYRO1
#error "stick-camera: written for Spyro 1's camera only"
#endif

#define PAD_L2       0x0001u
#define PAD_R2       0x0002u
#define PAD_TRIANGLE 0x0010u

#define PAD_HELD          (OP_GADDR_g_Pad + 0x8u)            /* Gamepad.m_Held */
#define SPYRO_CTRL_FLAGS  (OP_GADDR_g_Spyro + 0x1F4u)        /* Spyro.m_ControlFlags */
#define SPYRO_TRUE_SPEED  (OP_GADDR_g_Spyro + 0xC8u + 0x60u) /* m_Physics.m_TrueSpeed */
#define CTRL_SKIP_CAMERA_CENTER 0x1000u
#define CAM_TARGET_AZ     (OP_GADDR_g_Camera + 0x60u)        /* m_LastSimulation.m_Coords.azimuth */
#define CAM_TARGET_ELEV   (OP_GADDR_g_Camera + 0x64u)        /* m_LastSimulation.m_Coords.elevation */
#define CAM_STATE         (OP_GADDR_g_Camera + 0x58u)        /* m_State */
#define CAM_AZ            (OP_GADDR_g_Camera + 0x78u)        /* m_Sphere.m_Coords.azimuth */
#define CAM_ELEV          (OP_GADDR_g_Camera + 0x7Cu)        /* m_Sphere.m_Coords.elevation */
#define CAM_TURN_VEL      (OP_GADDR_g_Camera + 0xA8u)        /* turn velocity the L2/R2 speed eases */
#define CAM_FOCUS_ROT     (OP_GADDR_g_Camera + 0xD4u)        /* m_FocusRotation */
#define CAM_OFF_CENTRE    (OP_GADDR_g_Camera + 0xC8u)        /* m_SpyroOffCenterFrames */
#define CAM_PRESET_PTR    (OP_GADDR_g_Camera + 0xD8u)        /* m_SphericalPreset */
#define CAM_LOOK_YAW      (OP_GADDR_g_Camera + 0xDCu)        /* look-mode yaw offset */
#define CAM_LOOK_PITCH    (OP_GADDR_g_Camera + 0xE0u)        /* look-mode pitch offset */
#define TURN_SPEED        OP_GADDR_D_80075924                /* L2/R2 turn speed */
#define TURN_GAIN_TABLE   OP_GADDR_D_8006C754                /* turn acceleration, per camera */
#define TURN_DAMP_TABLE   OP_GADDR_D_8006C79C                /* turn damping, per camera */
#define LOOK_PRESET       OP_GADDR_D_8006CA0C                /* the look camera's preset */

#define SHOULDER_SPEED 1024.0   /* the turn speed L2/R2 set */
#define LOOK_FULL      64.0     /* what the game adds per frame at full left-stick tilt */

/* Elevation is 4096 per turn; positive puts the camera above Spyro.
 * The target never leaves this band: from a little below level to
 * steeply overhead. */
#define ELEV_MIN  (-0x80)
#define ELEV_MAX  ( 0x380)
#define ELEV_TOP_SPEED 24.0     /* per frame once ramped up, at speed 1.0: about 60 degrees a second */

static const openpete_mod_api_t* g_api;
static openpete_mod_t*           g_self;

/* Timeline state, in the guest scratch arena. */
#define ST_OFFSET   0u   /* the player's height offset */
#define ST_APPLIED  4u   /* the part of it already in the live target */
#define ST_VEL      8u   /* height velocity, in the turn velocity's units */
#define ST_ENGAGED 12u   /* 1 while the stick has hold */
#define ST_SIZE    16u
static uint32_t g_state_va;

static int32_t st_get(uint32_t f) { return op_read_s32(g_api, g_state_va + f); }
static void st_set(uint32_t f, int32_t v) { op_write_s32(g_api, g_state_va + f, v); }

/* ── debug: an always-on panel and a per-frame CSV ─────────────────────
 * A tick hook fills one sample per game frame; the panel (compose
 * thread) reads the newest samples. It is display-only, so a torn read
 * of one sample in the instant it is written costs nothing. */
typedef struct {
    uint32_t vbl;            /* pad record's VBL, the log's key */
    int raw_x, raw_y;        /* right stick bytes */
    float sx, sy;            /* after dead zone and inversion */
    int engaged, still, deflected;
    int true_speed;
    uint32_t held;           /* g_Pad.m_Held */
    uint32_t cam_state;
    int look;                /* look camera's preset active */
    int off_centre, skip_centre;
    int turn_game;           /* L2/R2 speed the game set this frame */
    int turn_mod;            /* what the mod wrote over it, or 0 */
    int turn_vel;            /* camera turn velocity after the update */
    int cam_az, focus_rot;   /* camera azimuth and Spyro's facing */
    int target_az, target_elev, cam_elev;
    int offset, applied, height_vel;
    int look_yaw, look_pitch;
} cam_sample;

#define RING 240
static cam_sample g_ring[RING];
static volatile int g_ring_head;   /* index of the newest sample */
static volatile int g_ring_fill;
static volatile int g_dbg_panel;   /* mirrors config debug.panel for the compose thread */
static cam_sample g_cur;           /* the sample being built this frame */
static FILE* g_log;
static uint32_t g_log_last_vbl;
static unsigned g_log_lines;

/** @brief Wrap an azimuth difference into -2048..2047 (4096 per turn). */
static int wrap12(int a) { a &= 0xFFF; return a >= 0x800 ? a - 0x1000 : a; }

/** @brief Append the finished sample to the CSV, once per pad record. */
static void log_sample(const cam_sample* c) {
    if (!g_api->config_bool(g_self, "debug.log", 0)) {
        if (g_log) { fclose(g_log); g_log = NULL; }
        return;
    }
    if (!g_log) {
        const char* dir = g_api->data_dir(g_self);
        if (!dir) return;
        char path[1024];
        snprintf(path, sizeof path, "%s/camera-log.csv", dir);
        g_log = fopen(path, "w");
        if (!g_log) return;
        g_api->log(g_self, OP_MOD_LOG_INFO, "stick-camera: logging to %s", path);
        fprintf(g_log, "vbl,raw_x,raw_y,sx,sy,engaged,still,true_speed,held,cam_state,look,"
                       "off_centre,skip_centre,turn_game,turn_mod,turn_vel,cam_az,focus_rot,"
                       "az_rel,target_az,target_elev,cam_elev,offset,applied,height_vel,"
                       "look_yaw,look_pitch\n");
        g_log_last_vbl = 0;
    }
    if (c->vbl == g_log_last_vbl) return;   /* a runahead re-run of the same frame */
    g_log_last_vbl = c->vbl;
    fprintf(g_log, "%u,%d,%d,%.3f,%.3f,%d,%d,%d,0x%04X,0x%08X,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d\n",
            c->vbl, c->raw_x, c->raw_y, c->sx, c->sy, c->engaged, c->still, c->true_speed,
            c->held & 0xFFFFu, c->cam_state, c->look, c->off_centre, c->skip_centre,
            c->turn_game, c->turn_mod, c->turn_vel, c->cam_az, c->focus_rot,
            wrap12(c->cam_az - c->focus_rot), c->target_az, c->target_elev, c->cam_elev,
            c->offset, c->applied, c->height_vel, c->look_yaw, c->look_pitch);
    if ((++g_log_lines % 30u) == 0u) fflush(g_log);
}

/** @brief Finish this frame's sample with the camera as the game left it, store it and log it. */
static void finish_sample(void) {
    cam_sample* c = &g_cur;
    c->held = op_read_u32(g_api, OP_GADDR_g_Pad + 0x8u);
    c->cam_state = op_read_u32(g_api, CAM_STATE);
    c->look = op_read_u32(g_api, CAM_PRESET_PTR) == LOOK_PRESET;
    c->off_centre = op_read_s32(g_api, CAM_OFF_CENTRE);
    c->skip_centre = (op_read_u32(g_api, SPYRO_CTRL_FLAGS) & CTRL_SKIP_CAMERA_CENTER) != 0;
    c->turn_vel = op_read_s32(g_api, CAM_TURN_VEL);
    c->cam_az = op_read_s32(g_api, CAM_AZ);
    c->focus_rot = op_read_s32(g_api, CAM_FOCUS_ROT);
    c->target_az = op_read_s32(g_api, CAM_TARGET_AZ);
    c->target_elev = op_read_s32(g_api, CAM_TARGET_ELEV);
    c->cam_elev = op_read_s32(g_api, CAM_ELEV);
    c->true_speed = op_read_s32(g_api, SPYRO_TRUE_SPEED);
    if (g_state_va) {
        c->offset = st_get(ST_OFFSET);
        c->applied = st_get(ST_APPLIED);
        c->height_vel = st_get(ST_VEL);
        c->engaged = st_get(ST_ENGAGED);
    }
    c->look_yaw = op_read_s32(g_api, CAM_LOOK_YAW);
    c->look_pitch = op_read_s32(g_api, CAM_LOOK_PITCH);

    const int next = (g_ring_head + 1) % RING;
    g_ring[next] = *c;
    g_ring_head = next;
    if (g_ring_fill < RING) g_ring_fill = g_ring_fill + 1;
    g_dbg_panel = g_api->config_bool(g_self, "debug.panel", 0);
    log_sample(c);
}

/** @brief Plot one field of the last RING samples, oldest first. */
static void plot(const char* label, size_t field_off, int is_float, float lo, float hi) {
    static float v[RING];
    const int fill = g_ring_fill, head = g_ring_head;
    for (int i = 0; i < fill; i++) {
        const cam_sample* c = &g_ring[(head - fill + 1 + i + RING) % RING];
        const char* p = (const char*)c + field_off;
        v[i] = is_float ? *(const float*)p : (float)*(const int*)p;
    }
    ImGui_PlotLinesEx(label, v, fill, 0, NULL, lo, hi, (ImVec2){ 360.0f, 48.0f }, sizeof(float));
}

/** @brief The debug panel: the newest sample as numbers, and the last eight seconds as plots. */
static void ui_draw(const openpete_mod_ui_t* ui) {
    (void)ui;
    if (!g_dbg_panel || g_ring_fill == 0) return;
    const cam_sample c = g_ring[g_ring_head];
    ImGui_SetNextWindowPos((ImVec2){ 16.0f, 120.0f }, ImGuiCond_FirstUseEver);
    ImGui_SetNextWindowBgAlpha(0.75f);
    if (ImGui_Begin("stick-camera debug", NULL, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui_SeparatorText("Stick");
        ImGui_Text("raw  x %3d  y %3d    after dead zone  x %+.2f  y %+.2f", c.raw_x, c.raw_y, c.sx, c.sy);
        ImGui_Text("hold %s    spyro %s (speed %d)", c.engaged ? "YES" : "no",
                   c.still ? "still" : "moving", c.true_speed);
        ImGui_Text("buttons 0x%04X   L2 %d R2 %d triangle %d", c.held & 0xFFFFu,
                   (c.held & 1u) != 0, (c.held & 2u) != 0, (c.held & 0x10u) != 0);
        ImGui_SeparatorText("Turn (left/right)");
        ImGui_Text("game speed %+5d   mod speed %+5d   turn velocity %+6d", c.turn_game, c.turn_mod, c.turn_vel);
        ImGui_Text("camera az %4d   spyro facing %4d   behind by %+5d", c.cam_az & 0xFFF,
                   c.focus_rot & 0xFFF, wrap12(c.cam_az - c.focus_rot));
        ImGui_Text("blocked: off-centre %d  skip-centre %d", c.off_centre, c.skip_centre);
        ImGui_SeparatorText("Height (up/down)");
        ImGui_Text("target elev %+5d   camera elev %+5d", c.target_elev, c.cam_elev);
        ImGui_Text("offset %+5d   applied %+5d   velocity %+6d", c.offset, c.applied, c.height_vel);
        ImGui_SeparatorText("Camera");
        ImGui_Text("state 0x%08X   look camera %s   look yaw %+5d pitch %+5d",
                   c.cam_state, c.look ? "YES" : "no", c.look_yaw, c.look_pitch);
        ImGui_SeparatorText("Last 8 seconds");
        plot("stick x", offsetof(cam_sample, sx), 1, -1.0f, 1.0f);
        plot("turn velocity", offsetof(cam_sample, turn_vel), 0, -2048.0f, 2048.0f);
        plot("stick y", offsetof(cam_sample, sy), 1, -1.0f, 1.0f);
        plot("height offset", offsetof(cam_sample, offset), 0, -0x400, 0x400);
        plot("camera elev", offsetof(cam_sample, cam_elev), 0, -0x200, 0x400);
        plot("spyro speed", offsetof(cam_sample, true_speed), 0, 0.0f, 0x2000);
    }
    ImGui_End();
}
OPENPETE_MOD_UI_SECTION_FLAGS(ui_draw, OPENPETE_MOD_UI_ALWAYS)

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

/** @brief Read the right stick for this tick; 0 when it rests or no pad drives slot 0. */
static int right_stick(double* sx, double* sy) {
    *sx = *sy = 0.0;
    openpete_mod_pad_t pad = { .struct_size = sizeof pad };
    if (g_api->pad_read(g_self, 0, &pad) != 0 || !pad.present) return 0;
    const double dead = g_api->config_float(g_self, "camera.deadzone", 0.18);
    *sx = axis(pad.axes[2], dead);
    *sy = axis(pad.axes[3], dead);
    if (g_api->config_bool(g_self, "camera.invert_x", 0)) *sx = -*sx;
    if (g_api->config_bool(g_self, "camera.invert_y", 0)) *sy = -*sy;
    g_cur.vbl = pad.vbl;
    g_cur.raw_x = pad.axes[2];
    g_cur.raw_y = pad.axes[3];
    g_cur.sx = (float)*sx;
    g_cur.sy = (float)*sy;
    return *sx != 0.0 || *sy != 0.0;
}

/** @brief Whether Spyro is standing still. */
static int spyro_still(void) {
    return op_read_s32(g_api, SPYRO_TRUE_SPEED) == 0;
}

/** @brief Whether the stick has hold this tick (see the file comment). */
static int engaged(void) {
    return g_state_va && st_get(ST_ENGAGED) != 0;
}

/** @brief Whether the ordinary follow camera is the one running (not the look camera, a fly-in or a cutscene). */
static int follow_camera(CPUState* cpu) {
    /* Not pose.placeable: Spyro 1's also asks for camera state 0, which
     * holds only while Spyro stands still (walking runs states 1, 3 and 5),
     * and the game's own L2/R2 turn does not care. A live level, gameplay
     * under the pad, and no fly-in or scripted camera (state bit 31) is
     * what the shoulder turn needs. */
    openpete_mod_pose_t pose = { .struct_size = sizeof pose };
    if (g_api->player_pose(g_self, cpu, &pose) != 0) return 0;
    if (op_read_u32(g_api, OP_GADDR_g_Gamestate) != 0u) return 0;
    if (op_read_u32(g_api, OP_GADDR_g_DemoMode) != 0u) return 0;
    if (op_read_u32(g_api, CAM_STATE) & 0x80000000u) return 0;
    if (op_read_u32(g_api, PAD_HELD) & PAD_TRIANGLE) return 0;
    return op_read_u32(g_api, CAM_PRESET_PTR) != LOOK_PRESET;
}

/** @brief Clamp @p offset so the player's change cannot carry the target elevation past the band, given the target's own elevation @p base.
 *
 * Only the player's own change is limited: an offset never moves the target
 * the other way, so a game target outside the band (a high or low preset)
 * stays as the game set it with no stick height. */
static int32_t clamp_offset(int32_t offset, int32_t base) {
    if (offset > 0 && base + offset > ELEV_MAX) offset = ELEV_MAX - base > 0 ? ELEV_MAX - base : 0;
    if (offset < 0 && base + offset < ELEV_MIN) offset = ELEV_MIN - base < 0 ? ELEV_MIN - base : 0;
    return offset;
}

/** @brief Update who has hold: take it only while Spyro stands still, keep it while deflected, drop it on release. */
static void update_engaged(CPUState* cpu, int deflected) {
    if (!g_state_va) return;
    int on = st_get(ST_ENGAGED);
    if (!deflected) on = 0;
    else if (!on && spyro_still() && follow_camera(cpu)) on = 1;
    st_set(ST_ENGAGED, on);
}

/** @brief Step the height velocity toward the stick's target with the game's turn acceleration and damping; return the offset change for this tick. */
static double step_height(double sy, int32_t dt) {
    const double gain = op_read_s16(g_api, TURN_GAIN_TABLE);
    const double damp = op_read_s16(g_api, TURN_DAMP_TABLE);
    if (gain <= 0.0 || damp <= 0.0) return 0.0;
    const double terminal = gain * SHOULDER_SPEED / damp;   /* velocity at full stick, settled */
    const double pspeed = g_api->config_float(g_self, "camera.pitch_speed", 1.0);
    double vel = st_get(ST_VEL);
    double change = 0.0;
    for (int32_t i = 0; i < dt; i++) {
        /* The game's per-step turn ramp: v += (gain * target - damp * v) / 256. */
        vel += (gain * (sy * SHOULDER_SPEED) - damp * vel) / 256.0;
        change += vel / terminal * ELEV_TOP_SPEED * pspeed;
    }
    st_set(ST_VEL, (int32_t)lrint(vel));
    return change;
}

/** @brief Move the height offset by the stick, or drop it once the stick lets go while Spyro moves; update the live target by the change. */
static void update_height(CPUState* cpu, double sy) {
    if (!g_state_va) return;
    if (!engaged() && !spyro_still() &&
        g_api->config_bool(g_self, "camera.recentre_height", 1)) {
        /* Moving with the stick released: the player's height is gone for
         * good, as the game resets its own camera when Spyro moves. Take it
         * off the live target if it is still there (the game's camera eases
         * to the new target itself), and forget it, so a later preset or
         * stick touch cannot bring it back. */
        const int32_t applied = st_get(ST_APPLIED);
        if (applied != 0 && follow_camera(cpu))
            op_write_s32(g_api, CAM_TARGET_ELEV, op_read_s32(g_api, CAM_TARGET_ELEV) - applied);
        st_set(ST_OFFSET, 0);
        st_set(ST_APPLIED, 0);
        st_set(ST_VEL, 0);
        return;
    }
    if (!follow_camera(cpu)) { st_set(ST_VEL, 0); return; }
    int32_t dt = op_read_s32(g_api, OP_GADDR_g_DeltaTime);
    if (dt < 1) dt = 1;
    if (dt > 4) dt = 4;

    int32_t offset = st_get(ST_OFFSET);
    const int32_t applied = st_get(ST_APPLIED);
    const int32_t base = op_read_s32(g_api, CAM_TARGET_ELEV) - applied;

    /* Stick up (negative) tilts the view up: the camera drops. */
    const double target = engaged() ? sy : 0.0;
    if (g_api->config_float(g_self, "camera.pitch_speed", 1.0) > 0.0)
        offset += (int32_t)lrint(step_height(target, dt));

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
    g_cur.turn_game = op_read_s32(g_api, TURN_SPEED);

    double sx, sy;
    right_stick(&sx, &sy);
    if (sx == 0.0) return;
    /* The stick's hold, or a turn-only swing while Spyro moves. */
    const int moving_turn = !engaged() && !spyro_still() &&
                            g_api->config_bool(g_self, "camera.turn_while_moving", 1) &&
                            follow_camera(cpu);
    if (!engaged() && !moving_turn) return;
    if (op_read_s32(g_api, TURN_SPEED) != 0) return;       /* a shoulder button won */
    const uint32_t held = op_read_u32(g_api, PAD_HELD);
    if (held & (PAD_L2 | PAD_R2 | PAD_TRIANGLE)) return;
    /* The game's own reasons not to turn: Spyro off-centre on screen, or
     * a state that skips camera centring. */
    if (op_read_u32(g_api, SPYRO_CTRL_FLAGS) & CTRL_SKIP_CAMERA_CENTER) return;
    if (op_read_s32(g_api, CAM_OFF_CENTRE) != 0) return;

    const double speed = g_api->config_float(g_self, "camera.speed", 1.0);
    /* R2 sets the negative speed; stick right acts as R2. */
    g_cur.turn_mod = (int)lrint(-sx * SHOULDER_SPEED * speed);
    op_write_s32(g_api, TURN_SPEED, g_cur.turn_mod);
}

/* Pre-hook on the camera-state update (func_80035FB4): hold, height and look. */
static void on_camera_states(CPUState* cpu) {
    double sx, sy;
    const cam_sample blank = { 0 };
    g_cur = blank;
    const int deflected = right_stick(&sx, &sy);
    g_cur.deflected = deflected;
    g_cur.still = spyro_still();
    update_engaged(cpu, deflected);
    update_height(cpu, sy);

    if (deflected &&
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
    finish_sample();
}

/**
 * @brief Mod entry: hook the L2/R2 turn, the preset target and the camera-state update.
 * @param api The engine table.
 * @param self This mod's handle.
 * @return 0 on success.
 */
int openpete_mod_entry(const openpete_mod_api_t* api, openpete_mod_t* self) {
    g_api = api; g_self = self;
    void* host = 0;
    g_state_va = api->guest_alloc(self, ST_SIZE, 8, 0, &host);
    if (!g_state_va)
        api->log(self, OP_MOD_LOG_WARN, "stick-camera: no scratch memory; the stick only looks with triangle");
    if (api->override_name(self, "func_80035F58", on_shoulder_turn) != 0) return -1;
    if (api->override_name(self, "ApplySphericalPreset", on_apply_preset) != 0) return -1;
    return api->override_name(self, "func_80035FB4", on_camera_states);
}
