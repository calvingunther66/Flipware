#include "nfc_supported_cards.h"

#include "../plugins/supported_cards/nfc_supported_card_plugin.h"

#include <flipper_application/flipper_application.h>
#include <storage/storage.h>

#include <furi.h>
#include <m-array.h>

#define TAG "NfcSupportedCards"

#define NFC_SUPPORTED_CARDS_PLUGINS_PATH  APP_DATA_PATH("plugins")
#define NFC_SUPPORTED_CARDS_PLUGIN_SUFFIX "_parser.fal"
#define NFC_SUPPORTED_CARDS_INDEX_PATH    NFC_SUPPORTED_CARDS_PLUGINS_PATH "/.plugin_index.bin"
#define NFC_SUPPORTED_CARDS_INDEX_TMP     NFC_SUPPORTED_CARDS_PLUGINS_PATH "/.plugin_index.tmp"

#define NFC_SUPPORTED_CARDS_INDEX_MAGIC       0x4E464349UL // "NFCI"
#define NFC_SUPPORTED_CARDS_INDEX_VERSION     1U
#define NFC_SUPPORTED_CARDS_INDEX_MAX_ENTRIES 256U

#define NFC_SUPPORTED_CARDS_LRU_CAPACITY 4U
// Leave sufficient free heap on STM32WB55 (RAM1 = 0x2FFF8) for NFC pollers,
// GUI views, and active RPC/system allocations.
#define NFC_SUPPORTED_CARDS_HEAP_RESERVE (28 * 1024U)

#define NFC_SUPPORTED_CARDS_FNV1A_OFFSET 2166136261UL
#define NFC_SUPPORTED_CARDS_FNV1A_PRIME  16777619UL

typedef enum {
    NfcSupportedCardsPluginFeatureHasVerify = (1U << 0),
    NfcSupportedCardsPluginFeatureHasRead = (1U << 1),
    NfcSupportedCardsPluginFeatureHasParse = (1U << 2),
} NfcSupportedCardsPluginFeature;

#define NFC_SUPPORTED_CARDS_FEATURE_ALL                                                \
    (NfcSupportedCardsPluginFeatureHasVerify | NfcSupportedCardsPluginFeatureHasRead | \
     NfcSupportedCardsPluginFeatureHasParse)

typedef struct {
    FuriString* name;
    NfcProtocol protocol;
    NfcSupportedCardsPluginFeature feature;
    uint64_t file_size;
    uint32_t timestamp;
} NfcSupportedCardsPluginCache;

ARRAY_DEF(NfcSupportedCardsPluginCache, NfcSupportedCardsPluginCache, M_POD_OPLIST); //-V658

typedef struct FURI_PACKED {
    uint32_t magic;
    uint16_t version;
    uint16_t api_version;
    uint16_t protocol_num;
    uint16_t entry_count;
} NfcSupportedCardsIndexHeader;

typedef struct FURI_PACKED {
    uint64_t file_size;
    uint32_t timestamp;
    uint16_t protocol;
    uint8_t feature;
    uint8_t name_len;
} NfcSupportedCardsIndexRecord;

typedef enum {
    NfcSupportedCardsLoadStateIdle,
    NfcSupportedCardsLoadStateInProgress,
    NfcSupportedCardsLoadStateSuccess,
    NfcSupportedCardsLoadStateFail,
} NfcSupportedCardsLoadState;

typedef struct {
    size_t cache_index;
    FlipperApplication* app;
    const NfcSupportedCardsPlugin* plugin;
} NfcSupportedCardsLruEntry;

struct NfcSupportedCards {
    CompositeApiResolver* api_resolver;
    Storage* storage;
    NfcSupportedCardsPluginCache_t plugins_cache_arr;
    NfcSupportedCardsLoadState load_state;
    NfcSupportedCardsLruEntry lru[NFC_SUPPORTED_CARDS_LRU_CAPACITY];
    size_t lru_count;
};

static uint32_t nfc_supported_cards_fnv1a_update(uint32_t hash, const void* data, size_t len) {
    const uint8_t* bytes = (const uint8_t*)data;
    for(size_t i = 0; i < len; i++) {
        hash ^= bytes[i];
        hash *= NFC_SUPPORTED_CARDS_FNV1A_PRIME;
    }
    return hash;
}

static void nfc_supported_cards_cache_arr_clear(NfcSupportedCardsPluginCache_t arr) {
    NfcSupportedCardsPluginCache_it_t iter;
    for(NfcSupportedCardsPluginCache_it(iter, arr); !NfcSupportedCardsPluginCache_end_p(iter);
        NfcSupportedCardsPluginCache_next(iter)) {
        NfcSupportedCardsPluginCache* plugin_cache = NfcSupportedCardsPluginCache_ref(iter);
        furi_string_free(plugin_cache->name);
    }
    NfcSupportedCardsPluginCache_clear(arr);
}

static void nfc_supported_cards_lru_evict_last(NfcSupportedCards* instance) {
    furi_assert(instance);
    furi_assert(instance->lru_count > 0);

    size_t last = instance->lru_count - 1;
    if(instance->lru[last].app) {
        flipper_application_free(instance->lru[last].app);
        instance->lru[last].app = NULL;
    }
    instance->lru[last].plugin = NULL;
    instance->lru_count--;
}

static void nfc_supported_cards_lru_clear(NfcSupportedCards* instance) {
    furi_assert(instance);

    while(instance->lru_count > 0) {
        nfc_supported_cards_lru_evict_last(instance);
    }
}

static void nfc_supported_cards_lru_promote(NfcSupportedCards* instance, size_t slot) {
    furi_assert(instance);
    furi_assert(slot < instance->lru_count);

    if(slot == 0) return;

    NfcSupportedCardsLruEntry entry = instance->lru[slot];
    memmove(&instance->lru[1], &instance->lru[0], slot * sizeof(NfcSupportedCardsLruEntry));
    instance->lru[0] = entry;
}

static void nfc_supported_cards_lru_trim(NfcSupportedCards* instance, size_t min_entries) {
    furi_assert(instance);

    while(instance->lru_count > min_entries &&
          memmgr_get_free_heap() < NFC_SUPPORTED_CARDS_HEAP_RESERVE) {
        nfc_supported_cards_lru_evict_last(instance);
    }
}

static bool nfc_supported_cards_load_plugin_app(
    Storage* storage,
    const char* name,
    const ElfApiInterface* api_interface,
    FlipperApplication** out_app,
    const NfcSupportedCardsPlugin** out_plugin) {
    furi_assert(storage);
    furi_assert(name);
    furi_assert(out_app);
    furi_assert(out_plugin);

    *out_app = NULL;
    *out_plugin = NULL;

    bool loaded = false;
    FuriString* plugin_path = furi_string_alloc_printf(
        "%s/%s%s", NFC_SUPPORTED_CARDS_PLUGINS_PATH, name, NFC_SUPPORTED_CARDS_PLUGIN_SUFFIX);
    FlipperApplication* app = flipper_application_alloc(storage, api_interface);

    do {
        if(flipper_application_preload(app, furi_string_get_cstr(plugin_path)) !=
           FlipperApplicationPreloadStatusSuccess)
            break;
        if(!flipper_application_is_plugin(app)) break;
        if(flipper_application_map_to_memory(app) != FlipperApplicationLoadStatusSuccess) break;

        const FlipperAppPluginDescriptor* descriptor =
            flipper_application_plugin_get_descriptor(app);
        if(descriptor == NULL) break;

        if(strcmp(descriptor->appid, NFC_SUPPORTED_CARD_PLUGIN_APP_ID) != 0) break;
        if(descriptor->ep_api_version != NFC_SUPPORTED_CARD_PLUGIN_API_VERSION) break;
        if(descriptor->entry_point == NULL) break;

        *out_app = app;
        *out_plugin = descriptor->entry_point;
        loaded = true;
    } while(false);

    if(!loaded) {
        flipper_application_free(app);
    }

    furi_string_free(plugin_path);
    return loaded;
}

static const NfcSupportedCardsPlugin* nfc_supported_cards_get_plugin(
    NfcSupportedCards* instance,
    size_t cache_index,
    const ElfApiInterface* api_interface) {
    furi_assert(instance);
    furi_assert(cache_index < NfcSupportedCardsPluginCache_size(instance->plugins_cache_arr));

    for(size_t i = 0; i < instance->lru_count; i++) {
        if(instance->lru[i].cache_index == cache_index) {
            nfc_supported_cards_lru_promote(instance, i);
            return instance->lru[0].plugin;
        }
    }

    // Evict LRU entries before loading another ELF when cache is full or heap headroom is low.
    while(instance->lru_count >= NFC_SUPPORTED_CARDS_LRU_CAPACITY) {
        nfc_supported_cards_lru_evict_last(instance);
    }
    nfc_supported_cards_lru_trim(instance, 0);

    const NfcSupportedCardsPluginCache* plugin_cache =
        NfcSupportedCardsPluginCache_get(instance->plugins_cache_arr, cache_index);

    FlipperApplication* app = NULL;
    const NfcSupportedCardsPlugin* plugin = NULL;
    if(!nfc_supported_cards_load_plugin_app(
           instance->storage,
           furi_string_get_cstr(plugin_cache->name),
           api_interface,
           &app,
           &plugin)) {
        return NULL;
    }

    // Insert as MRU at index 0.
    if(instance->lru_count > 0) {
        memmove(
            &instance->lru[1],
            &instance->lru[0],
            instance->lru_count * sizeof(NfcSupportedCardsLruEntry));
    }
    instance->lru[0].cache_index = cache_index;
    instance->lru[0].app = app;
    instance->lru[0].plugin = plugin;
    instance->lru_count++;

    // Keep the newly loaded plugin alive for the caller, but evict older entries if low on heap.
    nfc_supported_cards_lru_trim(instance, 1);

    return plugin;
}

#define NFC_SUPPORTED_CARDS_INDEX_MIN_SIZE \
    (sizeof(NfcSupportedCardsIndexHeader) + sizeof(uint32_t))
#define NFC_SUPPORTED_CARDS_INDEX_MAX_SIZE                            \
    (sizeof(NfcSupportedCardsIndexHeader) +                           \
     (size_t)NFC_SUPPORTED_CARDS_INDEX_MAX_ENTRIES *                  \
         (sizeof(NfcSupportedCardsIndexRecord) + (size_t)UINT8_MAX) + \
     sizeof(uint32_t))
#define NFC_SUPPORTED_CARDS_MALLOC_OVERHEAD 64U

static void* nfc_supported_cards_try_malloc(size_t size) {
    // Guard against pvPortMalloc's furi_check("out of memory") crash on STM32WB55.
    if(size == 0 ||
       memmgr_heap_get_max_free_block() < size + NFC_SUPPORTED_CARDS_MALLOC_OVERHEAD) {
        return NULL;
    }
    return malloc(size);
}

static bool
    nfc_supported_cards_index_read(Storage* storage, NfcSupportedCardsPluginCache_t out_arr) {
    furi_assert(storage);

    File* file = storage_file_alloc(storage);
    uint8_t* buf = NULL;
    size_t total_size = 0;
    bool read_ok = false;

    do {
        if(!storage_file_open(
               file, NFC_SUPPORTED_CARDS_INDEX_PATH, FSAM_READ, FSOM_OPEN_EXISTING)) {
            break;
        }

        uint64_t file_size = storage_file_size(file);
        if(file_size < NFC_SUPPORTED_CARDS_INDEX_MIN_SIZE ||
           file_size > NFC_SUPPORTED_CARDS_INDEX_MAX_SIZE) {
            break;
        }

        total_size = (size_t)file_size;
        buf = nfc_supported_cards_try_malloc(total_size);
        if(!buf) break;

        if(storage_file_read(file, buf, total_size) != total_size) break;

        read_ok = true;
    } while(false);

    storage_file_close(file);
    storage_file_free(file);

    bool success = false;
    char name_buf[256];

    if(read_ok) {
        do {
            const size_t payload_end = total_size - sizeof(uint32_t);
            size_t offset = 0;

            NfcSupportedCardsIndexHeader header;
            memcpy(&header, buf + offset, sizeof(header));
            offset += sizeof(header);

            if(header.magic != NFC_SUPPORTED_CARDS_INDEX_MAGIC) break;
            if(header.version != NFC_SUPPORTED_CARDS_INDEX_VERSION) break;
            if(header.api_version != NFC_SUPPORTED_CARD_PLUGIN_API_VERSION) break;
            if(header.protocol_num != NfcProtocolNum) break;
            if(header.entry_count > NFC_SUPPORTED_CARDS_INDEX_MAX_ENTRIES) break;

            uint32_t stored_hash = 0;
            memcpy(&stored_hash, buf + payload_end, sizeof(stored_hash));
            uint32_t hash = nfc_supported_cards_fnv1a_update(
                NFC_SUPPORTED_CARDS_FNV1A_OFFSET, buf, payload_end);
            if(stored_hash != hash) break;

            bool records_ok = true;
            for(uint16_t i = 0; i < header.entry_count; i++) {
                if(offset + sizeof(NfcSupportedCardsIndexRecord) > payload_end) {
                    records_ok = false;
                    break;
                }

                NfcSupportedCardsIndexRecord rec;
                memcpy(&rec, buf + offset, sizeof(rec));
                offset += sizeof(rec);

                if(rec.name_len == 0) {
                    records_ok = false;
                    break;
                }
                if(rec.protocol >= NfcProtocolNum) {
                    records_ok = false;
                    break;
                }
                if((rec.feature & ~NFC_SUPPORTED_CARDS_FEATURE_ALL) != 0) {
                    records_ok = false;
                    break;
                }
                if(offset + rec.name_len > payload_end) {
                    records_ok = false;
                    break;
                }

                const uint8_t* name_ptr = buf + offset;
                bool name_valid = true;
                for(uint8_t j = 0; j < rec.name_len; j++) {
                    if(name_ptr[j] == '\0' || name_ptr[j] == '/') {
                        name_valid = false;
                        break;
                    }
                }
                if(!name_valid) {
                    records_ok = false;
                    break;
                }

                memcpy(name_buf, name_ptr, rec.name_len);
                name_buf[rec.name_len] = '\0';
                offset += rec.name_len;

                NfcSupportedCardsPluginCache entry = {
                    .name = furi_string_alloc_set(name_buf),
                    .protocol = (NfcProtocol)rec.protocol,
                    .feature = (NfcSupportedCardsPluginFeature)rec.feature,
                    .file_size = rec.file_size,
                    .timestamp = rec.timestamp,
                };
                NfcSupportedCardsPluginCache_push_back(out_arr, entry);
            }
            if(!records_ok) break;
            if(offset != payload_end) break;

            success = true;
        } while(false);
    }

    free(buf);

    if(!success) {
        nfc_supported_cards_cache_arr_clear(out_arr);
        NfcSupportedCardsPluginCache_init(out_arr);
    }

    return success;
}

static bool
    nfc_supported_cards_index_write(Storage* storage, const NfcSupportedCardsPluginCache_t arr) {
    furi_assert(storage);

    size_t count = NfcSupportedCardsPluginCache_size(arr);
    if(count > NFC_SUPPORTED_CARDS_INDEX_MAX_ENTRIES) {
        return false;
    }

    size_t total_size = sizeof(NfcSupportedCardsIndexHeader) + sizeof(uint32_t);
    for(size_t i = 0; i < count; i++) {
        const NfcSupportedCardsPluginCache* entry = NfcSupportedCardsPluginCache_get(arr, i);
        size_t name_len = furi_string_size(entry->name);
        if(name_len == 0 || name_len > UINT8_MAX) {
            return false;
        }
        total_size += sizeof(NfcSupportedCardsIndexRecord) + name_len;
    }

    uint8_t* buf = nfc_supported_cards_try_malloc(total_size);
    if(!buf) {
        storage_common_remove(storage, NFC_SUPPORTED_CARDS_INDEX_TMP);
        FURI_LOG_W(TAG, "Failed to persist plugin index");
        return false;
    }

    size_t offset = 0;
    NfcSupportedCardsIndexHeader header = {
        .magic = NFC_SUPPORTED_CARDS_INDEX_MAGIC,
        .version = NFC_SUPPORTED_CARDS_INDEX_VERSION,
        .api_version = NFC_SUPPORTED_CARD_PLUGIN_API_VERSION,
        .protocol_num = NfcProtocolNum,
        .entry_count = (uint16_t)count,
    };
    memcpy(buf + offset, &header, sizeof(header));
    offset += sizeof(header);

    for(size_t i = 0; i < count; i++) {
        const NfcSupportedCardsPluginCache* entry = NfcSupportedCardsPluginCache_get(arr, i);
        const char* name_cstr = furi_string_get_cstr(entry->name);
        size_t name_len = furi_string_size(entry->name);

        NfcSupportedCardsIndexRecord rec = {
            .file_size = entry->file_size,
            .timestamp = entry->timestamp,
            .protocol = (uint16_t)entry->protocol,
            .feature = (uint8_t)entry->feature,
            .name_len = (uint8_t)name_len,
        };
        memcpy(buf + offset, &rec, sizeof(rec));
        offset += sizeof(rec);
        memcpy(buf + offset, name_cstr, name_len);
        offset += name_len;
    }

    uint32_t hash =
        nfc_supported_cards_fnv1a_update(NFC_SUPPORTED_CARDS_FNV1A_OFFSET, buf, offset);
    memcpy(buf + offset, &hash, sizeof(hash));
    offset += sizeof(hash);
    furi_assert(offset == total_size);

    File* file = storage_file_alloc(storage);
    bool write_ok = false;

    if(storage_file_open(file, NFC_SUPPORTED_CARDS_INDEX_TMP, FSAM_WRITE, FSOM_CREATE_ALWAYS)) {
        write_ok = (storage_file_write(file, buf, total_size) == total_size);
    }

    storage_file_close(file);
    storage_file_free(file);
    free(buf);

    if(write_ok) {
        if(storage_common_rename(
               storage, NFC_SUPPORTED_CARDS_INDEX_TMP, NFC_SUPPORTED_CARDS_INDEX_PATH) == FSE_OK) {
            return true;
        }
    }

    storage_common_remove(storage, NFC_SUPPORTED_CARDS_INDEX_TMP);
    FURI_LOG_W(TAG, "Failed to persist plugin index");
    return false;
}

typedef struct {
    const char* name;
    size_t saved_idx;
} NfcSupportedCardsSavedLookupEntry;

typedef struct {
    const NfcSupportedCardsPluginCache_t* saved_arr;
    NfcSupportedCardsSavedLookupEntry* sorted;
    size_t count;
    bool sorted_attempted;
} NfcSupportedCardsSavedLookup;

static void nfc_supported_cards_saved_lookup_sift_down(
    NfcSupportedCardsSavedLookupEntry* arr,
    size_t start,
    size_t count) {
    size_t root = start;
    while(true) {
        size_t left = 2 * root + 1;
        if(left >= count) break;

        size_t largest = root;
        if(strcmp(arr[left].name, arr[largest].name) > 0) {
            largest = left;
        }
        size_t right = left + 1;
        if(right < count && strcmp(arr[right].name, arr[largest].name) > 0) {
            largest = right;
        }
        if(largest == root) break;

        NfcSupportedCardsSavedLookupEntry tmp = arr[root];
        arr[root] = arr[largest];
        arr[largest] = tmp;
        root = largest;
    }
}

static void
    nfc_supported_cards_saved_lookup_sort(NfcSupportedCardsSavedLookupEntry* arr, size_t count) {
    if(count < 2) return;

    for(size_t i = count / 2; i > 0; i--) {
        nfc_supported_cards_saved_lookup_sift_down(arr, i - 1, count);
    }
    for(size_t end = count - 1; end > 0; end--) {
        NfcSupportedCardsSavedLookupEntry tmp = arr[0];
        arr[0] = arr[end];
        arr[end] = tmp;
        nfc_supported_cards_saved_lookup_sift_down(arr, 0, end);
    }
}

static bool nfc_supported_cards_find_saved_entry(
    NfcSupportedCardsSavedLookup* lookup,
    const char* name,
    size_t hint_idx,
    size_t* out_idx) {
    if(lookup->count == 0) return false;

    // Fast path: warm in-order hits take a single strcmp with no extra allocation.
    if(hint_idx < lookup->count) {
        const NfcSupportedCardsPluginCache* hint =
            NfcSupportedCardsPluginCache_get(*lookup->saved_arr, hint_idx);
        if(strcmp(furi_string_get_cstr(hint->name), name) == 0) {
            *out_idx = hint_idx;
            return true;
        }
    }

    // Slow path: lazily build a sorted index table on first out-of-order / missing hit.
    if(!lookup->sorted_attempted) {
        lookup->sorted_attempted = true;
        lookup->sorted = nfc_supported_cards_try_malloc(
            lookup->count * sizeof(NfcSupportedCardsSavedLookupEntry));
        if(lookup->sorted) {
            for(size_t i = 0; i < lookup->count; i++) {
                const NfcSupportedCardsPluginCache* entry =
                    NfcSupportedCardsPluginCache_get(*lookup->saved_arr, i);
                lookup->sorted[i].name = furi_string_get_cstr(entry->name);
                lookup->sorted[i].saved_idx = i;
            }
            nfc_supported_cards_saved_lookup_sort(lookup->sorted, lookup->count);
        }
    }

    if(lookup->sorted) {
        size_t lo = 0;
        size_t hi = lookup->count;
        while(lo < hi) {
            size_t mid = lo + (hi - lo) / 2;
            int cmp = strcmp(lookup->sorted[mid].name, name);
            if(cmp == 0) {
                *out_idx = lookup->sorted[mid].saved_idx;
                return true;
            } else if(cmp < 0) {
                lo = mid + 1;
            } else {
                hi = mid;
            }
        }
        return false;
    }

    // OOM fallback: linear scan if the small sorted table could not be allocated.
    for(size_t i = 0; i < lookup->count; i++) {
        const NfcSupportedCardsPluginCache* entry =
            NfcSupportedCardsPluginCache_get(*lookup->saved_arr, i);
        if(strcmp(furi_string_get_cstr(entry->name), name) == 0) {
            *out_idx = i;
            return true;
        }
    }
    return false;
}

NfcSupportedCards* nfc_supported_cards_alloc(CompositeApiResolver* api_resolver) {
    NfcSupportedCards* instance = malloc(sizeof(NfcSupportedCards));
    instance->api_resolver = api_resolver;
    instance->storage = furi_record_open(RECORD_STORAGE);
    instance->load_state = NfcSupportedCardsLoadStateIdle;
    instance->lru_count = 0;

    NfcSupportedCardsPluginCache_init(instance->plugins_cache_arr);

    return instance;
}

void nfc_supported_cards_free(NfcSupportedCards* instance) {
    furi_assert(instance);

    nfc_supported_cards_lru_clear(instance);
    nfc_supported_cards_cache_arr_clear(instance->plugins_cache_arr);
    furi_record_close(RECORD_STORAGE);

    free(instance);
}

void nfc_supported_cards_load_cache(NfcSupportedCards* instance) {
    furi_assert(instance);

    if((instance->load_state == NfcSupportedCardsLoadStateSuccess) ||
       (instance->load_state == NfcSupportedCardsLoadStateFail)) {
        return;
    }

    NfcSupportedCardsPluginCache_t saved_index;
    NfcSupportedCardsPluginCache_init(saved_index);
    bool index_loaded = nfc_supported_cards_index_read(instance->storage, saved_index);
    bool index_dirty = !index_loaded;
    size_t matched_saved_count = 0;

    NfcSupportedCardsSavedLookup saved_lookup = {
        .saved_arr = &saved_index,
        .sorted = NULL,
        .count = NfcSupportedCardsPluginCache_size(saved_index),
        .sorted_attempted = false,
    };

    File* directory = storage_file_alloc(instance->storage);
    char file_name[256];
    const size_t suffix_len = strlen(NFC_SUPPORTED_CARDS_PLUGIN_SUFFIX);

    if(storage_dir_open(directory, NFC_SUPPORTED_CARDS_PLUGINS_PATH)) {
        FileInfo dir_info;
        uint32_t timestamp = 0;
        bool timestamp_ok =
            (storage_common_timestamp(
                 instance->storage, NFC_SUPPORTED_CARDS_PLUGINS_PATH, &timestamp) == FSE_OK);

        while(storage_dir_read(directory, &dir_info, file_name, sizeof(file_name))) {
            if(file_info_is_dir(&dir_info)) continue;

            const size_t file_name_len = strlen(file_name);
            if(file_name_len <= suffix_len) continue;

            size_t suffix_start_pos = file_name_len - suffix_len;
            if(memcmp(
                   &file_name[suffix_start_pos], NFC_SUPPORTED_CARDS_PLUGIN_SUFFIX, suffix_len) !=
               0) {
                continue;
            }

            // Trim suffix from file_name to save memory. The suffix will be concatenated on plugin load.
            file_name[suffix_start_pos] = '\0';

            size_t current_pos = NfcSupportedCardsPluginCache_size(instance->plugins_cache_arr);
            size_t saved_idx = 0;
            bool cache_hit = false;
            if(index_loaded && timestamp_ok &&
               nfc_supported_cards_find_saved_entry(
                   &saved_lookup, file_name, current_pos, &saved_idx)) {
                const NfcSupportedCardsPluginCache* saved =
                    NfcSupportedCardsPluginCache_get(saved_index, saved_idx);
                if(saved->file_size == dir_info.size && saved->timestamp == timestamp) {
                    if(saved_idx != current_pos) {
                        index_dirty = true;
                    }
                    NfcSupportedCardsPluginCache entry = {
                        .name = furi_string_alloc_set(file_name),
                        .protocol = saved->protocol,
                        .feature = saved->feature,
                        .file_size = dir_info.size,
                        .timestamp = timestamp,
                    };
                    NfcSupportedCardsPluginCache_push_back(instance->plugins_cache_arr, entry);
                    matched_saved_count++;
                    cache_hit = true;
                }
            }

            if(!cache_hit) {
                index_dirty = true;
                const ElfApiInterface* api_interface =
                    composite_api_resolver_get(instance->api_resolver);
                FlipperApplication* app = NULL;
                const NfcSupportedCardsPlugin* plugin = NULL;
                if(nfc_supported_cards_load_plugin_app(
                       instance->storage, file_name, api_interface, &app, &plugin)) {
                    NfcSupportedCardsPluginCache plugin_cache = {
                        .name = furi_string_alloc_set(file_name),
                        .protocol = plugin->protocol,
                        .feature = 0,
                        .file_size = dir_info.size,
                        .timestamp = timestamp,
                    };
                    if(plugin->verify) {
                        plugin_cache.feature |= NfcSupportedCardsPluginFeatureHasVerify;
                    }
                    if(plugin->read) {
                        plugin_cache.feature |= NfcSupportedCardsPluginFeatureHasRead;
                    }
                    if(plugin->parse) {
                        plugin_cache.feature |= NfcSupportedCardsPluginFeatureHasParse;
                    }
                    NfcSupportedCardsPluginCache_push_back(
                        instance->plugins_cache_arr, plugin_cache);
                    flipper_application_free(app);
                }
            }
        }
    } else {
        FURI_LOG_D(TAG, "Failed to open directory: %s", NFC_SUPPORTED_CARDS_PLUGINS_PATH);
    }

    storage_dir_close(directory);
    storage_file_free(directory);
    free(saved_lookup.sorted);

    if(index_loaded && matched_saved_count != NfcSupportedCardsPluginCache_size(saved_index)) {
        index_dirty = true;
    }

    nfc_supported_cards_cache_arr_clear(saved_index);

    size_t plugins_loaded = NfcSupportedCardsPluginCache_size(instance->plugins_cache_arr);
    if(index_dirty) {
        if(plugins_loaded > 0) {
            nfc_supported_cards_index_write(instance->storage, instance->plugins_cache_arr);
        } else if(index_loaded) {
            storage_common_remove(instance->storage, NFC_SUPPORTED_CARDS_INDEX_PATH);
        }
    }

    if(plugins_loaded == 0) {
        FURI_LOG_D(TAG, "Plugins not found");
        instance->load_state = NfcSupportedCardsLoadStateFail;
    } else {
        FURI_LOG_D(TAG, "Loaded %zu plugins", plugins_loaded);
        instance->load_state = NfcSupportedCardsLoadStateSuccess;
    }
}

static bool
    nfc_supported_cards_index_was_tried(const size_t* tried, size_t tried_count, size_t idx) {
    for(size_t i = 0; i < tried_count; i++) {
        if(tried[i] == idx) return true;
    }
    return false;
}

bool nfc_supported_cards_read(NfcSupportedCards* instance, NfcDevice* device, Nfc* nfc) {
    furi_assert(instance);
    furi_assert(device);
    furi_assert(nfc);

    if(instance->load_state != NfcSupportedCardsLoadStateSuccess) {
        return false;
    }

    bool card_read = false;
    NfcProtocol protocol = nfc_device_get_protocol(device);

    size_t tried_indices[NFC_SUPPORTED_CARDS_LRU_CAPACITY];
    size_t tried_count = 0;

    // Pass 1: check cached plugins first in MRU-to-LRU order.
    for(size_t i = 0; i < instance->lru_count; i++) {
        size_t cache_index = instance->lru[i].cache_index;
        const NfcSupportedCardsPluginCache* plugin_cache =
            NfcSupportedCardsPluginCache_get(instance->plugins_cache_arr, cache_index);
        if(plugin_cache->protocol != protocol) continue;
        if((plugin_cache->feature & NfcSupportedCardsPluginFeatureHasRead) == 0) continue;

        tried_indices[tried_count++] = cache_index;

        const NfcSupportedCardsPlugin* plugin = instance->lru[i].plugin;
        if(plugin->verify && !plugin->verify(nfc)) continue;

        if(plugin->read && plugin->read(nfc, device)) {
            nfc_supported_cards_lru_promote(instance, i);
            nfc_supported_cards_lru_trim(instance, 0);
            return true;
        }
    }

    // Pass 2: load and evaluate remaining uncached plugins in exact index order.
    const ElfApiInterface* api_interface = composite_api_resolver_get(instance->api_resolver);
    size_t total = NfcSupportedCardsPluginCache_size(instance->plugins_cache_arr);
    for(size_t idx = 0; idx < total; idx++) {
        const NfcSupportedCardsPluginCache* plugin_cache =
            NfcSupportedCardsPluginCache_get(instance->plugins_cache_arr, idx);
        if(plugin_cache->protocol != protocol) continue;
        if((plugin_cache->feature & NfcSupportedCardsPluginFeatureHasRead) == 0) continue;
        if(nfc_supported_cards_index_was_tried(tried_indices, tried_count, idx)) continue;

        const NfcSupportedCardsPlugin* plugin =
            nfc_supported_cards_get_plugin(instance, idx, api_interface);
        if(plugin == NULL) continue;

        if(plugin->verify && !plugin->verify(nfc)) {
            nfc_supported_cards_lru_trim(instance, 0);
            continue;
        }

        if(plugin->read && plugin->read(nfc, device)) {
            card_read = true;
            nfc_supported_cards_lru_trim(instance, 0);
            break;
        }

        nfc_supported_cards_lru_trim(instance, 0);
    }

    return card_read;
}

bool nfc_supported_cards_parse(
    NfcSupportedCards* instance,
    NfcDevice* device,
    FuriString* parsed_data) {
    furi_assert(instance);
    furi_assert(device);
    furi_assert(parsed_data);

    if(instance->load_state != NfcSupportedCardsLoadStateSuccess) {
        return false;
    }

    bool card_parsed = false;
    NfcProtocol protocol = nfc_device_get_protocol(device);

    size_t tried_indices[NFC_SUPPORTED_CARDS_LRU_CAPACITY];
    size_t tried_count = 0;

    // Pass 1: check cached plugins first in MRU-to-LRU order.
    for(size_t i = 0; i < instance->lru_count; i++) {
        size_t cache_index = instance->lru[i].cache_index;
        const NfcSupportedCardsPluginCache* plugin_cache =
            NfcSupportedCardsPluginCache_get(instance->plugins_cache_arr, cache_index);
        if(plugin_cache->protocol != protocol) continue;
        if((plugin_cache->feature & NfcSupportedCardsPluginFeatureHasParse) == 0) continue;

        tried_indices[tried_count++] = cache_index;

        const NfcSupportedCardsPlugin* plugin = instance->lru[i].plugin;
        if(plugin->parse && plugin->parse(device, parsed_data)) {
            nfc_supported_cards_lru_promote(instance, i);
            nfc_supported_cards_lru_trim(instance, 0);
            return true;
        }
    }

    // Pass 2: load and evaluate remaining uncached plugins in exact index order.
    const ElfApiInterface* api_interface = composite_api_resolver_get(instance->api_resolver);
    size_t total = NfcSupportedCardsPluginCache_size(instance->plugins_cache_arr);
    for(size_t idx = 0; idx < total; idx++) {
        const NfcSupportedCardsPluginCache* plugin_cache =
            NfcSupportedCardsPluginCache_get(instance->plugins_cache_arr, idx);
        if(plugin_cache->protocol != protocol) continue;
        if((plugin_cache->feature & NfcSupportedCardsPluginFeatureHasParse) == 0) continue;
        if(nfc_supported_cards_index_was_tried(tried_indices, tried_count, idx)) continue;

        const NfcSupportedCardsPlugin* plugin =
            nfc_supported_cards_get_plugin(instance, idx, api_interface);
        if(plugin == NULL) continue;

        if(plugin->parse && plugin->parse(device, parsed_data)) {
            card_parsed = true;
            nfc_supported_cards_lru_trim(instance, 0);
            break;
        }

        nfc_supported_cards_lru_trim(instance, 0);
    }

    return card_parsed;
}
