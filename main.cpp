#include "imgui.h"
#include "imgui_impl_opengl3.h"
#include "esp.h"
#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <dlfcn.h>
#include <link.h>
#include <elf.h>
#include <sys/mman.h>
#include <unistd.h>
#include <pthread.h>
#include <atomic>
#include <cmath>
#include <cstring>
#include <jni.h>
#include <android/log.h>

#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, "MENU", __VA_ARGS__)

void render_menu();

typedef EGLBoolean (*eglSwapBuffers_t)(EGLDisplay, EGLSurface);
typedef EGLBoolean (*eglSwapBuffersWithDamage_t)(EGLDisplay, EGLSurface, EGLint*, EGLint);

static eglSwapBuffers_t orig_eglSwapBuffers = nullptr;
static eglSwapBuffersWithDamage_t orig_eglSwapBuffersWithDamage = nullptr;
static void* g_egl_handle = nullptr;

static EGLContext g_ctx = EGL_NO_CONTEXT;
static bool g_imgui_inited = false;
static bool g_il2cpp_inited = false;
static EGLDisplay g_dpy = nullptr;
static EGLSurface g_surf = nullptr;

static std::atomic<float> g_touch_x{0.0f};
static std::atomic<float> g_touch_y{0.0f};
static std::atomic<bool> g_touch_down{false};

static void* get_egl_handle() {
    if (!g_egl_handle) g_egl_handle = dlopen("libEGL.so", RTLD_NOW);
    return g_egl_handle;
}

static eglSwapBuffers_t get_orig_swap() {
    if (!orig_eglSwapBuffers) {
        void* h = get_egl_handle();
        if (h) orig_eglSwapBuffers = (eglSwapBuffers_t)dlsym(h, "eglSwapBuffers");
    }
    return orig_eglSwapBuffers;
}

static eglSwapBuffersWithDamage_t get_orig_swap_damage() {
    if (!orig_eglSwapBuffersWithDamage) {
        void* h = get_egl_handle();
        if (h) orig_eglSwapBuffersWithDamage = (eglSwapBuffersWithDamage_t)dlsym(h, "eglSwapBuffersWithDamageKHR");
    }
    return orig_eglSwapBuffersWithDamage;
}

// ಈ swap call Unity ನಿಂದ ಬರುತ್ತಾ ಅಂತ ಚೆಕ್ ಮಾಡು
static bool is_unity_caller(void* ret_addr) {
    Dl_info info;
    if (dladdr(ret_addr, &info) && info.dli_fname) {
        const char* n = info.dli_fname;
        if (strstr(n, "libunity.so")) return true;
        if (strstr(n, "libil2cpp.so")) return true;
        if (strstr(n, "libmain.so")) return true;
    }
    return false;
}

static void ensure_imgui_context(EGLDisplay dpy, EGLSurface surf) {
    EGLContext cur = eglGetCurrentContext();
    if (cur == EGL_NO_CONTEXT) return;

    if (cur != g_ctx) {
        // ಹೊಸ GL context — ಹೊಸ ImGui context ಮಾಡು
        g_ctx = cur;
        g_imgui_inited = false;
        g_dpy = dpy;
        g_surf = surf;

        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.LogFilename = nullptr;
        io.MouseDrawCursor = true;
        ImGui::StyleColorsDark();
    }
}

static void init_imgui_gl(EGLDisplay dpy, EGLSurface surf) {
    if (g_imgui_inited) return;

    EGLint w = 0, h = 0;
    eglQuerySurface(dpy, surf, EGL_WIDTH, &w);
    eglQuerySurface(dpy, surf, EGL_HEIGHT, &h);
    if (w <= 0 || h <= 0) return;

    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = ImVec2((float)w, (float)h);
    io.DeltaTime = 1.0f / 60.0f;

    ImGui_ImplOpenGL3_Init("#version 300 es");
    g_imgui_inited = true;
    LOGI("ImGui initialized %dx%d", w, h);
}

static void render_frame() {
    if (!g_imgui_inited || !g_dpy || !g_surf) return;

    if (!g_il2cpp_inited) {
        init_il2cpp();
        g_il2cpp_inited = true;
    }

    EGLint w = 0, h = 0;
    eglQuerySurface(g_dpy, g_surf, EGL_WIDTH, &w);
    eglQuerySurface(g_dpy, g_surf, EGL_HEIGHT, &h);
    if (w > 0 && h > 0) {
        screen_size.x = (float)w;
        screen_size.y = (float)h;
    }

    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(screen_size.x, screen_size.y);
    io.DeltaTime = 1.0f / 60.0f;

    float tx = g_touch_x.load();
    float ty = g_touch_y.load();
    bool down = g_touch_down.load();

    io.AddMousePosEvent(tx, ty);
    io.AddMouseButtonEvent(0, down);

    ImGui_ImplOpenGL3_NewFrame();
    ImGui::NewFrame();
    render_menu();
    ImGui::Render();
    ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
}

static EGLBoolean hook_eglSwapBuffers(EGLDisplay dpy, EGLSurface surf) {
    eglSwapBuffers_t orig = get_orig_swap();

    void* ret = __builtin_return_address(0);
    if (!is_unity_caller(ret)) {
        return orig ? orig(dpy, surf) : EGL_TRUE;
    }

    g_dpy = dpy;
    g_surf = surf;

    ensure_imgui_context(dpy, surf);
    if (!g_imgui_inited) init_imgui_gl(dpy, surf);
    render_frame();

    if (orig) return orig(dpy, surf);
    return EGL_TRUE;
}

static EGLBoolean hook_eglSwapBuffersWithDamage(EGLDisplay dpy, EGLSurface surf, EGLint* rects, EGLint n_rects) {
    eglSwapBuffersWithDamage_t orig_dmg = get_orig_swap_damage();
    eglSwapBuffers_t orig = get_orig_swap();

    void* ret = __builtin_return_address(0);
    if (!is_unity_caller(ret)) {
        if (orig_dmg) return orig_dmg(dpy, surf, rects, n_rects);
        if (orig) return orig(dpy, surf);
        return EGL_TRUE;
    }

    g_dpy = dpy;
    g_surf = surf;

    ensure_imgui_context(dpy, surf);
    if (!g_imgui_inited) init_imgui_gl(dpy, surf);
    render_frame();

    if (orig_dmg) return orig_dmg(dpy, surf, rects, n_rects);
    if (orig) return orig(dpy, surf);
    return EGL_TRUE;
}

static void* hook_dlsym(void* handle, const char* symbol) {
    if (symbol) {
        if (strcmp(symbol, "eglSwapBuffers") == 0) {
            if (!orig_eglSwapBuffers) {
                void* h = get_egl_handle();
                if (h) orig_eglSwapBuffers = (eglSwapBuffers_t)dlsym(h, symbol);
            }
            return (void*)&hook_eglSwapBuffers;
        }
        if (strcmp(symbol, "eglSwapBuffersWithDamageKHR") == 0) {
            if (!orig_eglSwapBuffersWithDamage) {
                void* h = get_egl_handle();
                if (h) orig_eglSwapBuffersWithDamage = (eglSwapBuffersWithDamage_t)dlsym(h, symbol);
            }
            return (void*)&hook_eglSwapBuffersWithDamage;
        }
    }
    return dlsym(handle, symbol);
}

static int patch_got_for_module(uintptr_t base, const Elf64_Phdr* phdr, int phnum) {
    const Elf64_Dyn* dyn = nullptr;
    for (int i = 0; i < phnum; i++) {
        if (phdr[i].p_type == PT_DYNAMIC) {
            dyn = (const Elf64_Dyn*)(base + phdr[i].p_vaddr);
            break;
        }
    }
    if (!dyn) return 0;

    uintptr_t jmprel = 0, pltrelsz = 0, symtab = 0, strtab = 0;
    for (const Elf64_Dyn* d = dyn; d->d_tag != DT_NULL; ++d) {
        switch (d->d_tag) {
            case DT_JMPREL: jmprel = d->d_un.d_ptr; break;
            case DT_PLTRELSZ: pltrelsz = d->d_un.d_val; break;
            case DT_SYMTAB: symtab = d->d_un.d_ptr; break;
            case DT_STRTAB: strtab = d->d_un.d_ptr; break;
        }
    }
    if (!symtab || !strtab || !jmprel || !pltrelsz) return 0;

    Elf64_Rela* r = (Elf64_Rela*)(base + jmprel);
    size_t count = pltrelsz / sizeof(Elf64_Rela);
    Elf64_Sym* syms = (Elf64_Sym*)(base + symtab);
    const char* strs = (const char*)(base + strtab);

    int patched = 0;
    for (size_t i = 0; i < count; i++) {
        uint32_t sym_idx = ELF64_R_SYM(r[i].r_info);
        if (sym_idx == 0) continue;
        const char* name = strs + syms[sym_idx].st_name;
        if (!name) continue;

        uintptr_t hook = 0;
        if (strcmp(name, "dlsym") == 0) hook = (uintptr_t)&hook_dlsym;
        else if (strcmp(name, "eglSwapBuffers") == 0) hook = (uintptr_t)&hook_eglSwapBuffers;
        else if (strcmp(name, "eglSwapBuffersWithDamageKHR") == 0) hook = (uintptr_t)&hook_eglSwapBuffersWithDamage;

        if (hook) {
            uintptr_t got_addr = base + r[i].r_offset;
            uintptr_t* got = (uintptr_t*)got_addr;
            uintptr_t page = got_addr & ~(uintptr_t)(getpagesize() - 1);
            mprotect((void*)page, getpagesize(), PROT_READ | PROT_WRITE);
            *got = hook;
            __builtin___clear_cache((char*)got, (char*)got + sizeof(uintptr_t));
            patched++;
            LOGI("patched %s", name);
        }
    }
    return patched;
}

static int dl_cb(struct dl_phdr_info* info, size_t, void*) {
    if (!info->dlpi_name || !info->dlpi_name[0]) return 0;
    if (strstr(info->dlpi_name, "libmenu.so")) return 0;
    if (strstr(info->dlpi_name, "libdl.so")) return 0;
    if (strstr(info->dlpi_name, "libc.so")) return 0;
    if (strstr(info->dlpi_name, "libEGL.so")) return 0;
    if (strstr(info->dlpi_name, "libGLESv2.so")) return 0;
    if (strstr(info->dlpi_name, "libandroid.so")) return 0;
    if (strstr(info->dlpi_name, "liblog.so")) return 0;
    patch_got_for_module(info->dlpi_addr, info->dlpi_phdr, info->dlpi_phnum);
    return 0;
}

static void* hook_installer(void*) {
    for (int i = 0; i < 600; i++) {
        dl_iterate_phdr(dl_cb, nullptr);
        usleep(50000);
    }
    return nullptr;
}

__attribute__((constructor))
void on_load() {
    pthread_t t;
    pthread_create(&t, nullptr, hook_installer, nullptr);
}

extern "C" JNIEXPORT void JNICALL
Java_com_unity3d_player_UnityPlayerActivity_nativeTouch(JNIEnv*, jclass, jfloat x, jfloat y, jint action) {
    g_touch_x.store(x);
    g_touch_y.store(y);
    if (action == 0 || action == 5) g_touch_down.store(true);
    else if (action == 1 || action == 6) g_touch_down.store(false);
}