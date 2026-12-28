#pragma once

/**
 * @file subghz_plugins.h
 * @brief Loads Sub-GHz protocol plugins (.fal files) and builds the protocol registry the
 * receiver is allocated from. Lives in the app, not in the firmware, so it costs no firmware
 * flash. Design: documentation/SubGhzPlugins.md
 */

#include <lib/subghz/registry.h>
#include <lib/subghz/types.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct SubGhzPlugins SubGhzPlugins;

/** Which plugin bundles are wanted for the radio preset in use. */
typedef enum {
    SubGhzPluginsModulationAM,
    SubGhzPluginsModulationFM,
} SubGhzPluginsModulation;

/** Why a plugin bundle was skipped on the last load attempt. */
typedef enum {
    SubGhzPluginSkipReasonNone,
    SubGhzPluginSkipReasonDisabled,
    SubGhzPluginSkipReasonMissing,
    SubGhzPluginSkipReasonLowHeap,
} SubGhzPluginSkipReason;

/** Current display status of a plugin bundle. */
typedef enum {
    SubGhzPluginStatusIdle,
    SubGhzPluginStatusLoaded,
    SubGhzPluginStatusDisabled,
    SubGhzPluginStatusLowHeap,
    SubGhzPluginStatusMissing,
} SubGhzPluginStatus;

/**
 * @brief Allocate the plugin set. Nothing is loaded yet.
 * @param base Registry of the protocols built into the firmware; its entries come first
 * @return instance
 */
SubGhzPlugins* subghz_plugins_alloc(const SubGhzProtocolRegistry* base);

/**
 * @brief Unload every plugin and free the instance.
 * The receiver and transmitters built from the registry must be freed before.
 */
void subghz_plugins_free(SubGhzPlugins* instance);

/**
 * @brief Modulation class of a Sub-GHz preset name ("AM650", "FM476", "2FSK ...", custom ones).
 */
SubGhzPluginsModulation subghz_plugins_modulation_for_preset(const char* preset_name);

/**
 * @brief Band of a frequency, as one of the SubGhzProtocolFlag_315/433/868 flags.
 * 315 stands for everything the North American remotes use (300 to 390 and 418 MHz).
 * @param frequency Hz, 0 (hopping between bands) gives all three
 */
SubGhzProtocolFlag subghz_plugins_band(uint32_t frequency);

/**
 * @brief Load the bundles that suit a modulation and unload the ones that do not.
 * The ones for the band of the frequency come first, so what is left out when memory runs short
 * is what is least likely to be heard.
 * Bundles loaded earlier for a single protocol (see subghz_plugins_ensure_protocol) stay.
 * Bundles listed in the disabled list, or that do not fit in the free heap, are skipped.
 * The receiver and transmitters built from the old registry must be freed before.
 * @return true if the registry changed, so the receiver has to be allocated again
 */
bool subghz_plugins_select(
    SubGhzPlugins* instance,
    SubGhzPluginsModulation modulation,
    uint32_t frequency);

/**
 * @brief Is the set for this modulation and frequency already loaded, as far as it fits?
 * If so there is no reason to free the receiver and call subghz_plugins_select().
 */
bool subghz_plugins_is_selected(
    SubGhzPlugins* instance,
    SubGhzPluginsModulation modulation,
    uint32_t frequency);

/** @brief Have the next subghz_plugins_is_selected() say no. */
void subghz_plugins_invalidate(SubGhzPlugins* instance);

/**
 * @brief Unload every bundle, to give their memory to something else.
 * The receiver and transmitters built from the registry must be freed before.
 * @return true if any was loaded, so the receiver has to be allocated again
 */
bool subghz_plugins_unload_all(SubGhzPlugins* instance);

/**
 * @brief Make sure the bundle that holds a protocol is loaded (for a saved file or a captured
 * signal, whatever the current modulation is). Does nothing for a firmware protocol or an unknown
 * name. When memory is short, the bundles that subghz_plugins_select() loaded are unloaded for it.
 * The bundle stays loaded until subghz_plugins_unpin().
 * The receiver and transmitters built from the old registry must be freed before.
 * @param to_send The protocol's encoder is needed too. Bundles are loaded for receiving without
 * their encoders where there is such a file.
 * @return true if the registry changed, so the receiver has to be allocated again
 */
bool subghz_plugins_ensure_protocol(
    SubGhzPlugins* instance,
    const char* protocol_name,
    bool to_send);

/**
 * @brief Would subghz_plugins_ensure_protocol() load a bundle for this protocol?
 * Use it to know whether the receiver has to be freed before calling it.
 */
bool subghz_plugins_protocol_needs_load(
    SubGhzPlugins* instance,
    const char* protocol_name,
    bool to_send);

/** @brief Let the next subghz_plugins_select() unload what was loaded for a single protocol. */
void subghz_plugins_unpin(SubGhzPlugins* instance);

/**
 * @brief The registry to give to the environment: firmware protocols, then plugin protocols.
 * The pointer stays valid for the life of the instance; its contents change with the set loaded.
 */
const SubGhzProtocolRegistry* subghz_plugins_get_registry(SubGhzPlugins* instance);

/** @brief Number of plugin bundles loaded now. */
size_t subghz_plugins_loaded_count(SubGhzPlugins* instance);

/** @brief Number of wanted bundles skipped at runtime (missing/broken file or low memory, excluding user-disabled). */
size_t subghz_plugins_skipped_count(SubGhzPlugins* instance);

/** @brief Total number of known plugin bundles. */
size_t subghz_plugins_bundle_count(void);

/** @brief Bundle ID (e.g. "remotes1", "ws1") for the given bundle index. */
const char* subghz_plugins_get_bundle_id(size_t index);

/** @brief Modulation flags (AM, FM, or AM | FM) for the given bundle index. */
SubGhzProtocolFlag subghz_plugins_get_bundle_modulation(size_t index);

/** @brief Whether the given bundle is marked disabled by the user. */
bool subghz_plugins_is_bundle_disabled(SubGhzPlugins* instance, size_t index);

/** @brief Mark the given bundle enabled or disabled in memory. */
void subghz_plugins_set_bundle_disabled(SubGhzPlugins* instance, size_t index, bool disabled);

/** @brief Bitmask of currently disabled bundles (bit i corresponds to bundle index i). */
uint32_t subghz_plugins_get_disabled_mask(SubGhzPlugins* instance);

/** @brief Reconcile cached skip reasons after committing disabled-mask changes. */
void subghz_plugins_apply_disabled_changes(SubGhzPlugins* instance, uint32_t changed_mask);

/** @brief Current status of the given bundle (Loaded, Off, Low RAM, Missing, or Idle). */
SubGhzPluginStatus subghz_plugins_get_bundle_status(SubGhzPlugins* instance, size_t index);

/** @brief Persist the disabled bundle list to /ext/subghz/assets/disabled_plugins.txt (or delete it if none disabled). */
bool subghz_plugins_save_disabled(SubGhzPlugins* instance);

#ifdef __cplusplus
}
#endif
