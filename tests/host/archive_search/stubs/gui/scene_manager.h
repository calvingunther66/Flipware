#pragma once
#include_next <gui/scene_manager.h>

typedef enum {
    SceneManagerEventTypeCustom = 0,
    SceneManagerEventTypeBack,
    SceneManagerEventTypeTick,
} SceneManagerEventType;

uint32_t scene_manager_get_scene_state(const SceneManager* scene_manager, uint32_t scene_id);
void scene_manager_set_scene_state(
    SceneManager* scene_manager,
    uint32_t scene_id,
    uint32_t state);
bool scene_manager_previous_scene(SceneManager* scene_manager);
