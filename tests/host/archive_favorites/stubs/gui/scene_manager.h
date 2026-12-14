#pragma once
#include <stdint.h>
#include <stdbool.h>

typedef struct SceneManager SceneManager;
typedef struct {
    uint32_t type;
    uint32_t event;
} SceneManagerEvent;
typedef struct {
    void (*const* on_enter_handlers)(void*);
    bool (*const* on_event_handlers)(void*, SceneManagerEvent);
    void (*const* on_exit_handlers)(void*);
    uint32_t scene_num;
} SceneManagerHandlers;
