#pragma once
#include <stdint.h>
typedef struct SceneManager SceneManager;
typedef struct SceneManagerHandlers SceneManagerHandlers;
typedef struct {
    uint32_t type;
    uint32_t event;
} SceneManagerEvent;
uint32_t scene_manager_get_scene_state(const SceneManager* scene_manager, uint32_t scene_id);
