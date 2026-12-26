#include "esp.h"
#include "offsets.h"
#include <cmath>

float aimbot_fov = 150.0f;
float aimbot_smooth = 2.0f;
bool aimbot_on = false;

static void set_camera_rotation(float yaw, float pitch) {
    void* cc = get_camera_control();
    if (!unity_alive(cc)) return;

    void* ml = *(void**)((uintptr_t)cc + offsets::cam_mouselook);
    if (!unity_alive(ml)) return;

    if (pitch >  89.0f) pitch =  89.0f;
    if (pitch < -89.0f) pitch = -89.0f;

    *(float*)((uintptr_t)ml + offsets::mlook_rot_x) = yaw;
    *(float*)((uintptr_t)ml + offsets::mlook_rot_y) = pitch;
}

void aimbot_tick() {
    if (!aimbot_on || enemies.empty()) return;

    Vec2 center = {screen_size.x / 2, screen_size.y / 2};

    Enemy* best = nullptr;
    float best_dist = aimbot_fov;

    for (auto& e : enemies) {
        Vec2 s;
        if (!world_to_screen(e.pos, s)) continue;

        float d = sqrtf(powf(s.x - center.x, 2) + powf(s.y - center.y, 2));
        if (d < best_dist) {
            best_dist = d;
            best = &e;
        }
    }

    if (!best) return;

    Vec3 delta = {
        best->pos.x - cam_pos.x,
        best->pos.y - cam_pos.y,
        best->pos.z - cam_pos.z
    };

    float yaw   = atan2f(delta.x, delta.z) * 180.0f / 3.14159265f;
    float horiz = sqrtf(delta.x * delta.x + delta.z * delta.z);
    float pitch = atan2f(delta.y, horiz) * 180.0f / 3.14159265f;

    static float cur_yaw = 0, cur_pitch = 0;
    cur_yaw   += (yaw - cur_yaw) / aimbot_smooth;
    cur_pitch += (pitch - cur_pitch) / aimbot_smooth;

    set_camera_rotation(cur_yaw, cur_pitch);
}