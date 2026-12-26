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

static bool g_imgui_inited = false;
static bool g_il2cpp_inited = false;
static EGLDisplay g_dpy = nullptr;
static EGLSurface g_surf = nullptr;

static std::atomic<float> g_touch_x{0.0f};
static std::atomic<float> g_touch_y{0.0f};
static std::atomic<bool> g_touch_down{false};

static void init_imgui_gl(EGLDisplay dpy, EGLSurface surf) {
    if (g_imgui_inited) return;
    EGLint w = 0, h = 0;
    eglQuerySurface(dpy, surf, EGL_WIDTH, &w);
    eglQuerySurface(dpy, surf, EGL_HEIGHT, &h);
    if (w <= 0 || h <= 0) return;

    screen_size.x = (float)w;
    screen_size.y = (float)h;

    ImGui::CreateContext();
    ImGui::StyleColorsDark();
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
    if (!g_egl_handle) g_egl_handle = dlopen("libEGL.so", RTLD_NOW);
    if (!orig_eglSwapBuffers)
        orig_eglSwapBuffers = (eglSwapBuffers_t)dlsym(g_egl_handle, "eglSwapBuffers");

    g_dpy = dpy;
    g_surf = surf;

    if (!g_imgui_inited) init_imgui_gl(dpy, surf);
    render_frame();

    return orig_eglSwapBuffers ? orig_eglSwapBuffers(dpy, surf) : EGL_FALSE;
}

static EGLBoolean hook_eglSwapBuffersWithDamage(EGLDisplay dpy, EGLSurface surf, EGLint* rects, EGLint n_rects) {
    if (!g_egl_handle) g_egl_handle = dlopen("libEGL.so", RTLD_NOW);
    if (!orig_eglSwapBuffersWithDamage)
        orig_eglSwapBuffersWithDamage = (eglSwapBuffersWithDamage_t)dlsym(g_egl_handle, "eglSwapBuffersWithDamageKHR");

    g_dpy = dpy;
    g_surf = surf;

    if (!g_imgui_inited) init_imgui_gl(dpy, surf);
    render_frame();

    if (orig_eglSwapBuffersWithDamage)
        return orig_eglSwapBuffersWithDamage(dpy, surf, rects, n_rects);
    if (orig_eglSwapBuffers)
        return orig_eglSwapBuffers(dpy, surf);
    return EGL_FALSE;
}

// ---------- GOT patch ----------
static int g_patch_count = 0;

static int patch_got_for_module(uintptr_t base, const Elf64_Phdr* phdr, int phnum) {
    const Elf64_Dyn* dyn = nullptr;
    for (int i = 0; i < phnum; i++) {
        if (phdr[i].p_type == PT_DYNAMIC) {
            dyn = (const Elf64_Dyn*)(base + phdr[i].p_vaddr);
            break;
        }
    }
    if (!dyn) return 0;

    uintptr_t jmprel = 0, pltrelsz = 0, symtab = 0, strtab = 0, rela = 0, relasz = 0;
    for (const Elf64_Dyn* d = dyn; d->d_tag != DT_NULL; ++d) {
        switch (d->d_tag) {
            case DT_JMPREL: jmprel = d->d_un.d_ptr; break;
            case DT_PLTRELSZ: pltrelsz = d->d_un.d_val; break;
            case DT_SYMTAB: symtab = d->d_un.d_ptr; break;
            case DT_STRTAB: strtab = d->d_un.d_ptr; break;
            case DT_RELA: rela = d->d_un.d_ptr; break;
            case DT_RELASZ: relasz = d->d_un.d_val; break;
        }
    }
    if (!symtab || !strtab) return 0;

    int patched = 0;
    auto patch_one = [&](uintptr_t got_addr, uintptr_t hook_addr) {
        uintptr_t* got = (uintptr_t*)got_addr;
        if (*got == hook_addr) return;
        uintptr_t page = got_addr & ~(uintptr_t)(getpagesize() - 1);
        mprotect((void*)page, getpagesize(), PROT_READ | PROT_WRITE);
        *got = hook_addr;
        __builtin___clear_cache((char*)got, (char*)got + sizeof(uintptr_t));
        patched++;
    };

    auto process_rela = [&](uintptr_t rel_addr, size_t rel_size) {
        if (!rel_addr || !rel_size) return;
        Elf64_Rela* r = (Elf64_Rela*)(base + rel_addr);
        size_t count = rel_size / sizeof(Elf64_Rela);
        Elf64_Sym* syms = (Elf64_Sym*)(base + symtab);
        const char* strs = (const char*)(base + strtab);

        for (size_t i = 0; i < count; i++) {
            uint32_t sym_idx = ELF64_R_SYM(r[i].r_info);
            if (sym_idx == 0) continue;
            const char* name = strs + syms[sym_idx].st_name;
            if (!name) continue;

            if (strcmp(name, "eglSwapBuffers") == 0) {
                patch_one(base + r[i].r_offset, (uintptr_t)&hook_eglSwapBuffers);
            } else if (strcmp(name, "eglSwapBuffersWithDamageKHR") == 0) {
                patch_one(base + r[i].r_offset, (uintptr_t)&hook_eglSwapBuffersWithDamage);
            }
        }
    };

    process_rela(jmprel, pltrelsz);
    process_rela(rela, relasz);
    return patched;
}

static int dl_cb(struct dl_phdr_info* info, size_t, void*) {
    if (!info->dlpi_name || !info->dlpi_name[0]) return 0;
    if (strstr(info->dlpi_name, "libEGL.so")) return 0;
    if (strstr(info->dlpi_name, "libmenu.so")) return 0;
    int n = patch_got_for_module(info->dlpi_addr, info->dlpi_phdr, info->dlpi_phnum);
    g_patch_count += n;
    return 0;
}

static void* hook_installer(void*) {
    for (int i = 0; i < 200; i++) {
        dl_iterate_phdr(dl_cb, nullptr);
        if (g_patch_count > 0) break;
        usleep(50000);
    }
    LOGI("EGL hook patched count=%d", g_patch_count);
    return nullptr;
}

__attribute__((constructor))
void on_load() {
    pthread_t t;
    pthread_create(&t, nullptr, hook_installer, nullptr);
}

// ---------- Touch JNI ----------
extern "C" JNIEXPORT void JNICALL
Java_com_unity3d_player_UnityPlayerActivity_nativeTouch(JNIEnv*, jclass, jfloat x, jfloat y, jint action) {
    g_touch_x.store(x);
    g_touch_y.store(y);
    if (action == 0 || action == 5) g_touch_down.store(true);
    else if (action == 1 || action == 6) g_touch_down.store(false);
}
