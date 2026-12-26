#include "esp.h"
#include <ctime>
#include "offsets.h"
#include "imgui.h"
#include <cmath>
#include <cstdio>
#include <dlfcn.h>
#include <unistd.h>

// ---------- il2cpp function pointers ----------
static void* (*il2cpp_domain_get)();
static void** (*il2cpp_domain_get_assemblies)(void*, size_t*);
static void* (*il2cpp_assembly_get_image)(void*);
static void* (*il2cpp_class_from_name)(void*, const char*, const char*);
static void* (*il2cpp_class_get_method_from_name)(void*, const char*, int);
static void* (*il2cpp_runtime_invoke)(void*, void*, void**, void**);
static void* (*il2cpp_resolve_icall)(const char*);

static void* g_img = nullptr;
static void* g_camera_control = nullptr;
static time_t g_last_cc_search = 0;

std::vector<Enemy> enemies;
Vec2 screen_size = {1920, 1080};
Vec3 local_pos = {0, 0, 0};
Vec3 cam_pos = {0, 0, 0};
float cam_yaw = 0.0f;
float cam_pitch = 0.0f;
float cam_fov = 60.0f;

// ---------- init ----------
void init_il2cpp() {
    void* h = dlopen("libil2cpp.so", RTLD_LAZY);
    if (!h) return;

    il2cpp_domain_get                = (decltype(il2cpp_domain_get))dlsym(h, "il2cpp_domain_get");
    il2cpp_domain_get_assemblies     = (decltype(il2cpp_domain_get_assemblies))dlsym(h, "il2cpp_domain_get_assemblies");
    il2cpp_assembly_get_image        = (decltype(il2cpp_assembly_get_image))dlsym(h, "il2cpp_assembly_get_image");
    il2cpp_class_from_name           = (decltype(il2cpp_class_from_name))dlsym(h, "il2cpp_class_from_name");
    il2cpp_class_get_method_from_name = (decltype(il2cpp_class_get_method_from_name))dlsym(h, "il2cpp_class_get_method_from_name");
    il2cpp_runtime_invoke           = (decltype(il2cpp_runtime_invoke))dlsym(h, "il2cpp_runtime_invoke");
    il2cpp_resolve_icall             = (decltype(il2cpp_resolve_icall))dlsym(h, "il2cpp_resolve_icall");

    // assembly image cache
    size_t n = 0;
    void** asms = il2cpp_domain_get_assemblies(il2cpp_domain_get(), &n);
    for (size_t i = 0; i < n; i++) {
        void* im = il2cpp_assembly_get_image(asms[i]);
        if (il2cpp_class_from_name(im, "", "FPSPlayer")) { g_img = im; break; }
    }
}

static void* get_image() {
    if (g_img) return g_img;
    if (!il2cpp_domain_get) return nullptr;
    size_t n = 0;
    void** asms = il2cpp_domain_get_assemblies(il2cpp_domain_get(), &n);
    for (size_t i = 0; i < n; i++) {
        void* im = il2cpp_assembly_get_image(asms[i]);
        if (il2cpp_class_from_name(im, "", "FPSPlayer")) { g_img = im; return im; }
    }
    return nullptr;
}

// ---------- CameraControl ಹುಡುಕು ----------
void* get_camera_control() {
    if (g_camera_control) return g_camera_control;

    time_t now = time(nullptr);
    if (now - g_last_cc_search < 2) return nullptr;
    g_last_cc_search = now;

    void* img = get_image();
    if (!img || !il2cpp_class_get_method_from_name) return nullptr;

    void* obj_cls = il2cpp_class_from_name(img, "UnityEngine", "Object");
    void* cc_cls  = il2cpp_class_from_name(img, "", "CameraControl");
    if (!obj_cls || !cc_cls) return nullptr;

    void* method = il2cpp_class_get_method_from_name(obj_cls, "FindObjectOfType", 1);
    if (method) {
        void* args[1] = { cc_cls };
        void* obj = il2cpp_runtime_invoke(method, nullptr, args, nullptr);
        if (obj) g_camera_control = obj;
    }
    return g_camera_control;
}

void* get_local_player() {
    void* cc = get_camera_control();
    if (!cc) return nullptr;
    return *(void**)((uintptr_t)cc + offsets::cam_fpsplayer);
}

// ---------- Transform position ----------
typedef void (*get_pos_t)(void*, void*, Vec3*);
static get_pos_t g_get_pos = nullptr;

static Vec3 read_transform_pos(void* tr) {
    Vec3 out = {0, 0, 0};
    if (!tr) return out;

    if (!g_get_pos && il2cpp_resolve_icall)
        g_get_pos = (get_pos_t)il2cpp_resolve_icall("UnityEngine.Transform::get_position");

    if (g_get_pos) {
        g_get_pos(nullptr, tr, &out);
        if (out.x != 0 || out.y != 0 || out.z != 0) return out;
    }
    return *(Vec3*)((uintptr_t)tr + offsets::transform_pos);
}

// ---------- camera update ----------
void update_camera() {
    void* cc = get_camera_control();
    if (!cc) return;

    // angle
    void* ml = *(void**)((uintptr_t)cc + offsets::cam_mouselook);
    if (ml) {
        cam_yaw   = *(float*)((uintptr_t)ml + offsets::mlook_rot_x);
        cam_pitch = *(float*)((uintptr_t)ml + offsets::mlook_rot_y);
    }

    // camera position
    void* tr = *(void**)((uintptr_t)cc + offsets::cam_main_tr);
    if (tr) cam_pos = read_transform_pos(tr);
    else cam_pos = *(Vec3*)((uintptr_t)cc + offsets::cam_pos);

    // local player position
    void* walker = *(void**)((uintptr_t)cc + offsets::cam_walker);
    if (walker) {
        void* wtr = *(void**)((uintptr_t)walker + offsets::walker_transform);
        if (wtr) local_pos = read_transform_pos(wtr);
    }
}

// ---------- world → screen ----------
bool world_to_screen(const Vec3& world, Vec2& out) {
    float dx = world.x - cam_pos.x;
    float dy = world.y - cam_pos.y;
    float dz = world.z - cam_pos.z;

    float yaw_r   = cam_yaw   * 3.14159265f / 180.0f;
    float pitch_r = cam_pitch * 3.14159265f / 180.0f;

    float cos_y = cosf(yaw_r), sin_y = sinf(yaw_r);
    float x1 =  dx * cos_y - dz * sin_y;
    float z1 =  dx * sin_y + dz * cos_y;
    float y1 =  dy;

    float cos_p = cosf(pitch_r), sin_p = sinf(pitch_r);
    float y2 = y1 * cos_p - z1 * sin_p;
    float z2 = y1 * sin_p + z1 * cos_p;

    if (z2 < 0.1f) return false;

    float fov_r = cam_fov * 3.14159265f / 180.0f;
    float f = 1.0f / tanf(fov_r * 0.5f);

    float ndc_x = (x1 * f) / z2;
    float ndc_y = (y2 * f) / z2;

    out.x = (ndc_x + 1.0f) * 0.5f * screen_size.x;
    out.y = (1.0f - ndc_y) * 0.5f * screen_size.y;
    return true;
}

// ---------- ESP update ----------
void esp_update() {
    ImGuiIO& io = ImGui::GetIO();
    if (io.DisplaySize.x > 0 && io.DisplaySize.y > 0) {
        screen_size.x = io.DisplaySize.x;
        screen_size.y = io.DisplaySize.y;
    }

    enemies.clear();
    update_camera();

    void* local = get_local_player();
    if (!local) return;

    void* registry = *(void**)((uintptr_t)local + offsets::fp_npc_registry);
    if (!registry) return;

    void* list = *(void**)((uintptr_t)registry + offsets::npc_list);
    if (!list) return;

    int count = *(int*)((uintptr_t)list + offsets::list_size);
    void** items = *(void***)((uintptr_t)list + offsets::list_items);
    if (!items || count <= 0 || count > 500) return;

    for (int i = 0; i < count; i++) {
        void* ai = items[i];
        if (!ai) continue;

        int faction = *(int*)((uintptr_t)ai + offsets::ai_faction);
        if (faction == 1) continue;   // friendly skip

        void* tr = *(void**)((uintptr_t)ai + offsets::ai_transform);
        if (!tr) continue;

        Vec3 pos = read_transform_pos(tr);

        float hp = 100.0f;
        void* dmg = *(void**)((uintptr_t)ai + offsets::ai_damage);
        if (dmg) hp = *(float*)((uintptr_t)dmg + offsets::dmg_hitpoints);

        enemies.push_back({pos, hp, faction, ai});
    }
}

// ---------- ESP draw ----------
void esp_draw() {
    ImDrawList* draw = ImGui::GetBackgroundDrawList();

    for (auto& e : enemies) {
        Vec2 s;
        if (!world_to_screen(e.pos, s)) continue;
        if (s.x < 0 || s.x > screen_size.x) continue;

        float dist = sqrtf(powf(e.pos.x - local_pos.x, 2) +
                           powf(e.pos.y - local_pos.y, 2) +
                           powf(e.pos.z - local_pos.z, 2));

        float box_h = 800.0f / dist;
        float box_w = box_h * 0.5f;

        ImVec2 tl = {s.x - box_w / 2, s.y - box_h / 2};
        ImVec2 br = {s.x + box_w / 2, s.y + box_h / 2};

        draw->AddRect(tl, br, IM_COL32(255, 0, 0, 255), 0, 0, 2.0f);

        float hp_pct = e.health / 100.0f;
        if (hp_pct > 1.0f) hp_pct = 1.0f;
        if (hp_pct < 0.0f) hp_pct = 0.0f;
        draw->AddRectFilled(
            {tl.x - 6, tl.y + box_h * (1 - hp_pct)},
            {tl.x - 2, br.y},
            IM_COL32(0, 255, 0, 255)
        );

        char buf[32];
        snprintf(buf, sizeof(buf), "%.0fm", dist);
        draw->AddText({tl.x, tl.y - 15}, IM_COL32(255, 255, 255, 255), buf);
    }
}
