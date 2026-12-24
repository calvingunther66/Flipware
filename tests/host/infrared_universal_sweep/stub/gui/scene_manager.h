#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct SceneManager SceneManager;

typedef enum {
    SceneManagerEventTypeCustom,
    SceneManagerEventTypeBack,
    SceneManagerEventTypeTick,
} SceneManagerEventType;

typedef struct {
    SceneManagerEventType type;
    uint32_t event;
} SceneManagerEvent;

typedef struct {
    void (*const* on_enter_handlers)(void*);
    bool (*const* on_event_handlers)(void*, SceneManagerEvent);
    void (*const* on_exit_handlers)(void*);
    uint32_t scene_num;
} SceneManagerHandlers;

uint32_t scene_manager_get_current_scene(const SceneManager* scene_manager);
uint32_t scene_manager_get_scene_state(const SceneManager* scene_manager, uint32_t scene_id);
void scene_manager_set_scene_state(SceneManager* scene_manager, uint32_t scene_id, uint32_t state);
void scene_manager_next_scene(SceneManager* scene_manager, uint32_t next_scene);
bool scene_manager_previous_scene(SceneManager* scene_manager);
bool scene_manager_has_previous_scene(const SceneManager* scene_manager, uint32_t scene_id);
bool scene_manager_search_and_switch_to_previous_scene(
    SceneManager* scene_manager,
    uint32_t scene_id);
bool scene_manager_search_and_switch_to_previous_scene_one_of(
    SceneManager* scene_manager,
    const uint32_t* scene_ids,
    size_t scene_ids_size);
