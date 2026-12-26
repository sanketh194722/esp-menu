#pragma once
#include <vector>

struct Vec3 { float x, y, z; };
struct Vec2 { float x, y; };

struct Enemy {
    Vec3 pos;
    float health;
    int faction;
    void* ai;
};

extern std::vector<Enemy> enemies;
extern Vec2 screen_size;
extern Vec3 local_pos;
extern Vec3 cam_pos;
extern float cam_yaw;
extern float cam_pitch;
extern float cam_fov;

extern float aimbot_fov;
extern float aimbot_smooth;
extern bool aimbot_on;

bool unity_alive(void* obj);
void init_il2cpp();
void* get_camera_control();
void* get_local_player();
void update_camera();
void esp_update();
void esp_draw();
bool world_to_screen(const Vec3& world, Vec2& out);
void aimbot_tick();