#include "imgui.h"
#include "imgui_impl_android.h"
#include "imgui_impl_opengl3.h"
#include "esp.h"
#include <pthread.h>
#include <unistd.h>

void render_menu();

void* loop(void*) {
    init_il2cpp();

    ImGui::CreateContext();
    ImGui::StyleColorsDark();
    ImGui_ImplAndroid_Init(nullptr);
    ImGui_ImplOpenGL3_Init("#version 300 es");

    while (true) {
        ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplAndroid_NewFrame();
        ImGui::NewFrame();

        render_menu();

        ImGui::Render();
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());

        usleep(16000);
    }
    return nullptr;
}

__attribute__((constructor))
void on_load() {
    pthread_t t;
    pthread_create(&t, nullptr, loop, nullptr);
}