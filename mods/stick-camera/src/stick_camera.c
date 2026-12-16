/* stick-camera - orbit Spyro 1's follow camera with the right stick.
 *
 * A pre-hook on CameraUpdate. While the player has control in the
 * ordinary follow camera (player_pose's `placeable`), the right stick's
 * deflection swings g_Camera.m_Position and m_DestinationPosition around
 * the camera's focus point: horizontally about the vertical axis, and
 * vertically along the arc that keeps the distance. The game then runs
 * its own update from the moved camera, deriving its angles from where
 * the camera now is, so its smoothing, wall handling and the
 * camera-relative movement all follow the player's choice.
 *
 * Every write is a function of the logged pad record and guest RAM, so
 * the mod replays, rewinds and runs ahead like the game itself.
 */

#include <math.h>
#include <openpete_mod_api.h>
#include <openpete_sdk_symbols.h>

#if !OPENPETE_GAME_SPYRO1
#error "stick-camera: written for Spyro 1's camera only"
#endif

/* g_Camera fields (Camera in openpete_game_structs.h). */
#define CAM            OP_GADDR_g_Camera
#define CAM_POS        (CAM + 0x28u)   /* Vector3D m_Position */
#define CAM_DEST       (CAM + 0x34u)   /* Vector3D m_DestinationPosition */
#define CAM_FOCUS_PTR  (CAM + 0xD0u)   /* Vector3D* m_Focus */

/* Full stick at speed 1.0 turns the camera this far per 30 Hz frame:
 * about half a turn a second, close to a modern third-person default. */
#define YAW_PER_FRAME   0.105   /* radians */
#define PITCH_PER_FRAME 0.060   /* radians */

/* The camera's height above Spyro, as an angle, stays inside these:
 * low enough to see the horizon, never under the floor or straight
 * down onto his head. */
#define PITCH_MIN (-0.15)
#define PITCH_MAX ( 1.10)

static const openpete_mod_api_t* g_api;
static openpete_mod_t*           g_self;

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

typedef struct { int32_t x, y, z; } vec3;

static vec3 read_vec(uint32_t va) {
    vec3 v = { op_read_s32(g_api, va), op_read_s32(g_api, va + 4u),
               op_read_s32(g_api, va + 8u) };
    return v;
}

static void write_vec(uint32_t va, vec3 v) {
    op_write_s32(g_api, va, v.x);
    op_write_s32(g_api, va + 4u, v.y);
    op_write_s32(g_api, va + 8u, v.z);
}

/** @brief Swing point @p p around @p f by @p dyaw about the vertical (z) axis and by @p dpitch along its vertical arc. */
static vec3 orbit(vec3 p, vec3 f, double dyaw, double dpitch) {
    double dx = (double)p.x - f.x, dy = (double)p.y - f.y, dz = (double)p.z - f.z;
    double h = sqrt(dx * dx + dy * dy);
    double r = sqrt(h * h + dz * dz);
    if (h < 1.0 || r < 1.0) return p;   /* on top of the focus: nothing to swing */

    double yaw   = atan2(dy, dx) + dyaw;
    double pitch = atan2(dz, h);
    if (dpitch != 0.0) {
        double np = pitch + dpitch;
        /* Clamp only movement that heads further out of range, so a
         * camera the game already placed outside the band is left alone. */
        if (dpitch > 0 && np > PITCH_MAX) np = pitch > PITCH_MAX ? pitch : PITCH_MAX;
        if (dpitch < 0 && np < PITCH_MIN) np = pitch < PITCH_MIN ? pitch : PITCH_MIN;
        pitch = np;
    }
    double nh = r * cos(pitch);
    vec3 out = { (int32_t)lrint(f.x + nh * cos(yaw)),
                 (int32_t)lrint(f.y + nh * sin(yaw)),
                 (int32_t)lrint(f.z + r * sin(pitch)) };
    return out;
}

static void on_camera_update(CPUState* cpu) {
    openpete_mod_pad_t pad = { .struct_size = sizeof pad };
    openpete_mod_pose_t pose = { .struct_size = sizeof pose };

    if (g_api->pad_read(g_self, 0, &pad) == 0 && pad.present &&
        g_api->player_pose(g_self, cpu, &pose) == 0 && pose.placeable) {
        const double dead = g_api->config_float(g_self, "camera.deadzone", 0.18);
        double sx = axis(pad.axes[2], dead);
        double sy = axis(pad.axes[3], dead);
        if (g_api->config_bool(g_self, "camera.invert_x", 0)) sx = -sx;
        if (g_api->config_bool(g_self, "camera.invert_y", 0)) sy = -sy;

        if (sx != 0.0 || sy != 0.0) {
            const uint32_t focus_va = op_read_u32(g_api, CAM_FOCUS_PTR);
            if (focus_va >= 0x80000000u && focus_va < 0x80200000u) {
                int32_t dt = op_read_s32(g_api, OP_GADDR_g_DeltaTime);
                if (dt < 1) dt = 1;
                if (dt > 4) dt = 4;
                const double speed = g_api->config_float(g_self, "camera.speed", 1.0);
                const double pspeed = g_api->config_float(g_self, "camera.pitch_speed", 1.0);
                /* Stick right swings the camera to Spyro's right side,
                 * so the view turns right, as in a modern game. Stick up
                 * (a low byte) raises the camera. */
                const double dyaw = -sx * YAW_PER_FRAME * speed * dt;
                const double dpitch = -sy * PITCH_PER_FRAME * pspeed * dt;

                const vec3 f = read_vec(focus_va);
                write_vec(CAM_POS, orbit(read_vec(CAM_POS), f, dyaw, dpitch));
                write_vec(CAM_DEST, orbit(read_vec(CAM_DEST), f, dyaw, dpitch));
            }
        }
    }
    g_api->base(cpu);
}

/**
 * @brief Mod entry: hook CameraUpdate.
 * @param api The engine table.
 * @param self This mod's handle.
 * @return 0 on success.
 */
int openpete_mod_entry(const openpete_mod_api_t* api, openpete_mod_t* self) {
    g_api = api; g_self = self;
    return api->override_name(self, "CameraUpdate", on_camera_update);
}
