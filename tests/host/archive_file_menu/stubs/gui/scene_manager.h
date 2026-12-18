#pragma once
#include_next <gui/scene_manager.h>
#include <stdint.h>

void scene_manager_set_scene_state(SceneManager* scene_manager, uint32_t scene_id, uint32_t state);
