#include "imgui.h"
#include "esp.h"

bool esp_on = false;

void render_menu() {
    ImGui::Begin("Battle Royale Panel");

    ImGui::Checkbox("ESP Box", &esp_on);
    ImGui::Checkbox("Aimbot", &aimbot_on);
    ImGui::SliderFloat("Aimbot FOV", &aimbot_fov, 10, 400);
    ImGui::SliderFloat("Smooth", &aimbot_smooth, 1, 10);

    ImGui::End();

    if (esp_on || aimbot_on) esp_update();
    if (esp_on) esp_draw();
    if (aimbot_on) aimbot_tick();
}