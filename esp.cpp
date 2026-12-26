#include "esp.h"
#include "offsets.h"
#include "imgui.h"
#include <cmath>
#include <cstdio>
#include <dlfcn.h>
#include <unistd.h>
#include <ctime>
#include <sys/mman.h>
#include <cstring>
#include <atomic>

static void* (*il2cpp_domain_get)();
static void** (*il2cpp_domain_get_assemblies)(void*, size_t*);
static void* (*il2cpp_assembly_get_image)(void*);
static void* (*il2cpp_class_from_name)(void*, const char*, const char*);
static void* (*il2cpp_class_get_method_from_name)(void*, const char*, int);
static void* (*il2cpp_resolve_icall)(const char*);
static void* (*il2cpp_thread_attach)(void*);

static void* g_img = nullptr;
static std::atomic<void*> g_camera_control{nullptr};
static bool g_il2cpp_ready = false;
static bool g_hook_installed = false;
static int g_hook_target_type = 0; // 1 = CameraControl, 2 = FPSPlayer

extern "C" __attribute__((visibility("hidden"))) void* g_trampoline_addr = nullptr;

std::vector<Enemy> enemies;
Vec2 screen_size = {1920, 1080};
Vec3 local_pos = {0, 0, 0};
Vec3 cam_pos = {0, 0, 0};
float cam_yaw = 0.0f;
float cam_pitch = 0.0f;
float cam_fov = 60.0f;

// Unity object alive check
bool unity_alive(void* obj) {
    if (!obj) return false;
    void* cached = *(void**)((uintptr_t)obj + 0x10);
    return cached != nullptr;
}

void init_il2cpp() {
    if (g_il2cpp_ready) return;
    void* h = dlopen("libil2cpp.so", RTLD_LAZY);
    if (!h) return;

    il2cpp_domain_get = (decltype(il2cpp_domain_get))dlsym(h, "il2cpp_domain_get");
    il2cpp_domain_get_assemblies = (decltype(il2cpp_domain_get_assemblies))dlsym(h, "il2cpp_domain_get_assemblies");
    il2cpp_assembly_get_image = (decltype(il2cpp_assembly_get_image))dlsym(h, "il2cpp_assembly_get_image");
    il2cpp_class_from_name = (decltype(il2cpp_class_from_name))dlsym(h, "il2cpp_class_from_name");
    il2cpp_class_get_method_from_name = (decltype(il2cpp_class_get_method_from_name))dlsym(h, "il2cpp_class_get_method_from_name");
    il2cpp_resolve_icall = (decltype(il2cpp_resolve_icall))dlsym(h, "il2cpp_resolve_icall");
    il2cpp_thread_attach = (decltype(il2cpp_thread_attach))dlsym(h, "il2cpp_thread_attach");

    if (il2cpp_thread_attach && il2cpp_domain_get) {
        void* dom = il2cpp_domain_get();
        if (dom) il2cpp_thread_attach(dom);
    }
    g_il2cpp_ready = true;
}

static void* find_class_any(const char* ns, const char* name) {
    if (!il2cpp_domain_get || !il2cpp_domain_get_assemblies) return nullptr;
    size_t n = 0;
    void** asms = il2cpp_domain_get_assemblies(il2cpp_domain_get(), &n);
    for (size_t i = 0; i < n; i++) {
        void* im = il2cpp_assembly_get_image(asms[i]);
        if (!im) continue;
        void* cls = il2cpp_class_from_name(im, ns, name);
        if (cls) return cls;
    }
    return nullptr;
}

static void* get_image() {
    if (g_img) return g_img;
    if (!il2cpp_domain_get || !il2cpp_domain_get_assemblies) return nullptr;
    size_t n = 0;
    void** asms = il2cpp_domain_get_assemblies(il2cpp_domain_get(), &n);
    for (size_t i = 0; i < n; i++) {
        void* im = il2cpp_assembly_get_image(asms[i]);
        if (!im) continue;
        if (il2cpp_class_from_name(im, "", "FPSPlayer")) {
            g_img = im;
            return im;
        }
    }
    return nullptr;
}

// ---------- ARM64 inline hook ----------
extern "C" __attribute__((visibility("hidden"))) void on_update_hook(void* this_ptr) {
    if (!this_ptr) return;
    if (g_hook_target_type == 1) {
        g_camera_control.store(this_ptr);
    } else if (g_hook_target_type == 2) {
        if (unity_alive(this_ptr)) {
            void* cc = *(void**)((uintptr_t)this_ptr + offsets::fp_camera_ctrl);
            if (cc) g_camera_control.store(cc);
        }
    }
}

__attribute__((naked))
void hook_stub() {
    __asm__ volatile(
        "stp x29, x30, [sp, #-16]!\n"
        "stp x0, x1, [sp, #-16]!\n"
        "bl on_update_hook\n"
        "ldp x0, x1, [sp], #16\n"
        "ldp x29, x30, [sp], #16\n"
        "adrp x16, g_trampoline_addr\n"
        "ldr x16, [x16, :lo12:g_trampoline_addr]\n"
        "br x16\n"
    );
}

static void* patch_arm64_code(void* target) {
    uintptr_t t = (uintptr_t)target;

    void* tramp = mmap(nullptr, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (tramp == MAP_FAILED) return nullptr;

    uint32_t* tr = (uint32_t*)tramp;
    uint32_t* src = (uint32_t*)t;

    for (int i = 0; i < 4; i++) tr[i] = src[i];

    tr[4] = 0x58000050; // ldr x16, #8
    tr[5] = 0xD61F0200; // br x16
    uint64_t ret_addr = (uint64_t)(t + 16);
    memcpy(tr + 6, &ret_addr, 8);

    __builtin___clear_cache((char*)tramp, (char*)tramp + 32);
    mprotect(tramp, 4096, PROT_READ | PROT_EXEC);

    uintptr_t page = t & ~(uintptr_t)(getpagesize() - 1);
    mprotect((void*)page, getpagesize(), PROT_READ | PROT_WRITE);

    src[0] = 0x58000050; // ldr x16, #8
    src[1] = 0xD61F0200; // br x16
    uint64_t hook_addr = (uint64_t)&hook_stub;
    memcpy(src + 2, &hook_addr, 8);

    __builtin___clear_cache((char*)t, (char*)t + 16);
    mprotect((void*)page, getpagesize(), PROT_READ | PROT_EXEC);

    return tramp;
}

static void* get_method_ptr(void* cls, const char* name) {
    if (!cls || !il2cpp_class_get_method_from_name) return nullptr;
    void* m = il2cpp_class_get_method_from_name(cls, name, 0);
    if (!m) return nullptr;
    void* ptr = *(void**)m;
    if (!ptr) return nullptr;
    Dl_info info;
    if (dladdr(ptr, &info) && info.dli_fname && strstr(info.dli_fname, "libil2cpp.so"))
        return ptr;
    return nullptr;
}

static void ensure_hook_installed() {
    if (g_hook_installed) return;
    if (!g_il2cpp_ready) init_il2cpp();
    void* img = get_image();
    if (!img) return;

    // 1. CameraControl Update / LateUpdate
    void* cc_cls = il2cpp_class_from_name(img, "", "CameraControl");
    if (cc_cls) {
        void* ptr = get_method_ptr(cc_cls, "Update");
        if (!ptr) ptr = get_method_ptr(cc_cls, "LateUpdate");
        if (ptr) {
            void* tramp = patch_arm64_code(ptr);
            if (tramp) {
                g_hook_target_type = 1;
                g_trampoline_addr = tramp;
                g_hook_installed = true;
                return;
            }
        }
    }

    // 2. FPSPlayer Update / LateUpdate
    void* fp_cls = il2cpp_class_from_name(img, "", "FPSPlayer");
    if (fp_cls) {
        void* ptr = get_method_ptr(fp_cls, "Update");
        if (!ptr) ptr = get_method_ptr(fp_cls, "LateUpdate");
        if (ptr) {
            void* tramp = patch_arm64_code(ptr);
            if (tramp) {
                g_hook_target_type = 2;
                g_trampoline_addr = tramp;
                g_hook_installed = true;
            }
        }
    }
}

void* get_camera_control() {
    ensure_hook_installed();
    void* cc = g_camera_control.load();
    if (cc && unity_alive(cc)) return cc;
    return nullptr;
}

void* get_local_player() {
    void* cc = get_camera_control();
    if (!unity_alive(cc)) return nullptr;
    void* p = *(void**)((uintptr_t)cc + offsets::cam_fpsplayer);
    return unity_alive(p) ? p : nullptr;
}

// ---------- Transform position ----------
typedef Vec3 (*get_pos_t)(void*);
typedef void (*get_pos_inj_t)(void*, Vec3*);

static get_pos_t g_get_pos = nullptr;
static get_pos_inj_t g_get_pos_injected = nullptr;
static bool g_pos_resolved = false;

static Vec3 read_transform_pos(void* tr) {
    Vec3 out = {0, 0, 0};
    if (!unity_alive(tr)) return out;

    if (!g_pos_resolved && il2cpp_resolve_icall) {
        g_get_pos_injected = (get_pos_inj_t)il2cpp_resolve_icall("UnityEngine.Transform::get_position_Injected");
        if (!g_get_pos_injected)
            g_get_pos = (get_pos_t)il2cpp_resolve_icall("UnityEngine.Transform::get_position");
        g_pos_resolved = true;
    }

    if (g_get_pos_injected) {
        g_get_pos_injected(tr, &out);
        return out;
    }
    if (g_get_pos) {
        return g_get_pos(tr);
    }
    return *(Vec3*)((uintptr_t)tr + offsets::transform_pos);
}

void update_camera() {
    void* cc = get_camera_control();
    if (!unity_alive(cc)) return;

    void* ml = *(void**)((uintptr_t)cc + offsets::cam_mouselook);
    if (unity_alive(ml)) {
        cam_yaw = *(float*)((uintptr_t)ml + offsets::mlook_rot_x);
        cam_pitch = *(float*)((uintptr_t)ml + offsets::mlook_rot_y);
    }

    void* tr = *(void**)((uintptr_t)cc + offsets::cam_main_tr);
    if (unity_alive(tr)) cam_pos = read_transform_pos(tr);
    else cam_pos = *(Vec3*)((uintptr_t)cc + offsets::cam_pos);

    void* walker = *(void**)((uintptr_t)cc + offsets::cam_walker);
    if (unity_alive(walker)) {
        void* wtr = *(void**)((uintptr_t)walker + offsets::walker_transform);
        if (unity_alive(wtr)) local_pos = read_transform_pos(wtr);
    }
}

bool world_to_screen(const Vec3& world, Vec2& out) {
    float dx = world.x - cam_pos.x;
    float dy = world.y - cam_pos.y;
    float dz = world.z - cam_pos.z;

    float yaw_r = cam_yaw * 3.14159265f / 180.0f;
    float pitch_r = cam_pitch * 3.14159265f / 180.0f;

    float cos_y = cosf(yaw_r), sin_y = sinf(yaw_r);
    float x1 = dx * cos_y - dz * sin_y;
    float z1 = dx * sin_y + dz * cos_y;
    float y1 = dy;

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

void esp_update() {
    ImGuiIO& io = ImGui::GetIO();
    if (io.DisplaySize.x > 0 && io.DisplaySize.y > 0) {
        screen_size.x = io.DisplaySize.x;
        screen_size.y = io.DisplaySize.y;
    }

    enemies.clear();
    update_camera();

    void* local = get_local_player();
    if (!unity_alive(local)) return;

    void* registry = *(void**)((uintptr_t)local + offsets::fp_npc_registry);
    if (!unity_alive(registry)) return;

    void* list = *(void**)((uintptr_t)registry + offsets::npc_list);
    if (!list) return;

    int count = *(int*)((uintptr_t)list + offsets::list_size);
    void** items = *(void***)((uintptr_t)list + offsets::list_items);
    if (!items || count <= 0 || count > 300) return;

    for (int i = 0; i < count; i++) {
        void* ai = items[i];
        if (!unity_alive(ai)) continue;

        int faction = *(int*)((uintptr_t)ai + offsets::ai_faction);
        if (faction != 2 && faction != 3) continue;

        void* tr = *(void**)((uintptr_t)ai + offsets::ai_transform);
        if (!unity_alive(tr)) continue;

        Vec3 pos = read_transform_pos(tr);

        float hp = 100.0f;
        void* dmg = *(void**)((uintptr_t)ai + offsets::ai_damage);
        if (unity_alive(dmg)) hp = *(float*)((uintptr_t)dmg + offsets::dmg_hitpoints);
        if (hp <= 0.0f) continue;

        enemies.push_back({pos, hp, faction, ai});
    }
}

void esp_draw() {
    ImDrawList* draw = ImGui::GetBackgroundDrawList();
    for (auto& e : enemies) {
        Vec2 s;
        if (!world_to_screen(e.pos, s)) continue;
        if (s.x < 0 || s.x > screen_size.x) continue;

        float dist = sqrtf(powf(e.pos.x - local_pos.x, 2) +
                           powf(e.pos.y - local_pos.y, 2) +
                           powf(e.pos.z - local_pos.z, 2));
        if (dist < 1.0f) continue;

        float box_h = 800.0f / dist;
        float box_w = box_h * 0.5f;

        ImVec2 tl = {s.x - box_w / 2, s.y - box_h / 2};
        ImVec2 br = {s.x + box_w / 2, s.y + box_h / 2};

        draw->AddRect(tl, br, IM_COL32(255, 0, 0, 255), 0, 0, 2.0f);

        float hp_pct = e.health / 100.0f;
        if (hp_pct > 1.0f) hp_pct = 1.0f;
        if (hp_pct < 0.0f) hp_pct = 0.0f;
        draw->AddRectFilled({tl.x - 6, tl.y + box_h * (1 - hp_pct)},
                            {tl.x - 2, br.y},
                            IM_COL32(0, 255, 0, 255));

        char buf[32];
        snprintf(buf, sizeof(buf), "%.0fm", dist);
        draw->AddText({tl.x, tl.y - 15}, IM_COL32(255, 255, 255, 255), buf);
    }
}