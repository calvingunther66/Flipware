#include "vgm_bench_scene.h"

#define ADD_SCENE(prefix, name, id) prefix##_scene_##name##_on_enter,
static void (*const on_enter_handlers[])(void*) = {
#include "vgm_bench_scene_config.h"
};
#undef ADD_SCENE

#define ADD_SCENE(prefix, name, id) prefix##_scene_##name##_on_event,
static bool (*const on_event_handlers[])(void* context, SceneManagerEvent event) = {
#include "vgm_bench_scene_config.h"
};
#undef ADD_SCENE

#define ADD_SCENE(prefix, name, id) prefix##_scene_##name##_on_exit,
static void (*const on_exit_handlers[])(void* context) = {
#include "vgm_bench_scene_config.h"
};
#undef ADD_SCENE

const SceneManagerHandlers vgm_bench_scene_handlers = {
    .on_enter_handlers = on_enter_handlers,
    .on_event_handlers = on_event_handlers,
    .on_exit_handlers = on_exit_handlers,
    .scene_num = VgmBenchSceneNum,
};
