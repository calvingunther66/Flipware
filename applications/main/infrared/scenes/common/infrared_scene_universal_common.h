#pragma once

#include <gui/scene_manager.h>

bool infrared_scene_universal_common_on_event(void* context, SceneManagerEvent event);

/**
 * @brief Get the number of built-in universal remote definitions.
 *
 * @return count of built-in universal remotes.
 */
size_t infrared_scene_universal_remote_count(void);

/**
 * @brief Get the submenu label for a built-in universal remote by index.
 *
 * @param[in] index index into the built-in universal remote table.
 * @return pointer to the submenu label string.
 */
const char* infrared_scene_universal_remote_name(size_t index);

/**
 * @brief Scene state that tells a universal remote scene it is being returned to after a save.
 *
 * Scenes that ask for a file on enter (Universal From File) skip the browser when they see it.
 */
#define INFRARED_SCENE_UNIVERSAL_STATE_RETURNING (0xFFFFFFFFUL)

/**
 * @brief Go back to the universal remote that the save flow was started from.
 *
 * @param[in] context pointer to the application instance.
 */
void infrared_scene_universal_common_return(void* context);

/**
 * @brief Restore a paused universal sweep overlay after returning from the save flow.
 *
 * Re-opens the database file for the preserved button index without reloading the
 * dictionary, and displays the progress popup paused at the saved signal index.
 *
 * @param[in] context pointer to the application instance.
 */
void infrared_scene_universal_common_restore_paused_sweep(void* context);
