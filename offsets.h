#pragma once
#include <cstdint>

namespace offsets {
    // FPSPlayer
    constexpr uintptr_t fp_walker       = 0x30;
    constexpr uintptr_t fp_mouselook    = 0x50;
    constexpr uintptr_t fp_camera_ctrl  = 0x68;
    constexpr uintptr_t fp_npc_registry = 0x70;

    // FPSRigidBodyWalker
    constexpr uintptr_t walker_transform = 0x60;

    // NPCRegistry
    constexpr uintptr_t npc_list        = 0x28;

    // AI
    constexpr uintptr_t ai_faction     = 0xF0;
    constexpr uintptr_t ai_transform   = 0x100;
    constexpr uintptr_t ai_damage      = 0x70;

    // CharacterDamage
    constexpr uintptr_t dmg_hitpoints  = 0x38;

    // CameraControl
    constexpr uintptr_t cam_player_obj = 0x28;
    constexpr uintptr_t cam_walker     = 0x40;
    constexpr uintptr_t cam_mouselook  = 0x50;
    constexpr uintptr_t cam_fpsplayer  = 0x60;
    constexpr uintptr_t cam_main_tr    = 0x128;
    constexpr uintptr_t cam_pos        = 0x14C;

    // SmoothMouseLook
    constexpr uintptr_t mlook_rot_x    = 0x50;
    constexpr uintptr_t mlook_rot_y    = 0x54;
    constexpr uintptr_t mlook_transform = 0x98;

    // Unity Transform position fallback
    constexpr uintptr_t transform_pos  = 0x38;

    // List<T>
    constexpr uintptr_t list_items     = 0x10;
    constexpr uintptr_t list_size      = 0x18;
}