#pragma once

#include <gui/scene_manager.h>

// Generate scene id and total number
#define ADD_SCENE(prefix, name, id) VgmBenchScene##id,
typedef enum {
#include "vgm_bench_scene_config.h"
    VgmBenchSceneNum,
} VgmBenchScene;
#undef ADD_SCENE

extern const SceneManagerHandlers vgm_bench_scene_handlers;

// Generate scene handlers declaration
#define ADD_SCENE(prefix, name, id)                                                \
    void prefix##_scene_##name##_on_enter(void* context);                          \
    bool prefix##_scene_##name##_on_event(void* context, SceneManagerEvent event); \
    void prefix##_scene_##name##_on_exit(void* context);
#include "vgm_bench_scene_config.h"
#undef ADD_SCENE
