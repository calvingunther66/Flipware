#pragma once
#include <stdint.h>
#include <stdbool.h>

typedef struct SceneManager SceneManager;
typedef struct SceneManagerHandlers SceneManagerHandlers;

typedef enum {
    SceneManagerEventTypeCustom,
    SceneManagerEventTypeBack,
    SceneManagerEventTypeTick,
} SceneManagerEventType;

typedef struct {
    SceneManagerEventType type;
    uint32_t event;
} SceneManagerEvent;

void scene_manager_next_scene(SceneManager* scene_manager, uint32_t next_scene_id);
