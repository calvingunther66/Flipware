#include "subghz_history.h"
#include "helpers/subghz_receiver_row.h"
#include <lib/subghz/receiver.h>
#include <rpc/rpc.h>

#include <furi.h>

#define SUBGHZ_HISTORY_MAX       65535 // uint16_t index max, ram limit below
// #define SUBGHZ_HISTORY_FREE_HEAP (23624 * (1 - MIN(rpc_get_sessions_count(instance->rpc), 1U)))
#define SUBGHZ_HISTORY_FREE_HEAP (8 * 1024)

#define TAG "SubGhzHistory"

typedef struct {
    FuriString* item_str;
    FlipperFormat* flipper_string;
    uint8_t type;
    SubGhzRadioPreset* preset;
    DateTime datetime;
    uint32_t hash_data;
    uint32_t protocol_id;
    uint16_t repeats;
    float latitude;
    float longitude;
} SubGhzHistoryItem;

ARRAY_DEF(SubGhzHistoryItemArray, SubGhzHistoryItem, M_POD_OPLIST) //-V658

#define M_OPL_SubGhzHistoryItemArray_t() ARRAY_OPLIST(SubGhzHistoryItemArray, M_POD_OPLIST)

typedef struct {
    SubGhzHistoryItemArray_t data;
} SubGhzHistoryStruct;

struct SubGhzHistory {
    uint32_t last_update_timestamp;
    uint16_t last_index_write;
    uint32_t code_last_hash_data;
    FuriString* tmp_string;
    SubGhzHistoryStruct* history;
    Rpc* rpc;
};

static void subghz_history_item_free(SubGhzHistoryItem* item) {
    furi_string_free(item->item_str);
    item->item_str = NULL;
    if(item->preset) {
        furi_string_free(item->preset->name);
        free(item->preset);
        item->preset = NULL;
    }
    flipper_format_free(item->flipper_string);
    item->flipper_string = NULL;
    item->type = 0;
}

typedef struct {
    uint32_t hash_data;
    uint32_t protocol_id;
    bool occupied;
} SubGhzHistoryDedupSlot;

static size_t subghz_history_dedup_hash(uint32_t hash_data, uint32_t protocol_id) {
    uint32_t h = hash_data ^ protocol_id;
    h ^= h >> 16;
    h *= 0x85ebca6bU;
    h ^= h >> 13;
    h *= 0xc2b2ae35U;
    h ^= h >> 16;
    return (size_t)h;
}

// Protocols live in plugins that are unloaded and loaded again, at another address, while the
// history stays. So items remember the protocol by its name (FNV-1a hash), not by pointer.
static uint32_t subghz_history_protocol_id(const SubGhzProtocol* protocol) {
    uint32_t h = 2166136261U;
    const char* name = (protocol && protocol->name) ? protocol->name : "";
    while(*name) {
        h ^= (uint8_t)*name++;
        h *= 16777619U;
    }
    return h;
}

SubGhzHistory* subghz_history_alloc(void) {
    SubGhzHistory* instance = malloc(sizeof(SubGhzHistory));
    instance->tmp_string = furi_string_alloc();
    instance->history = malloc(sizeof(SubGhzHistoryStruct));
    SubGhzHistoryItemArray_init(instance->history->data);
    instance->rpc = furi_record_open(RECORD_RPC);
    return instance;
}

void subghz_history_free(SubGhzHistory* instance) {
    furi_assert(instance);
    furi_string_free(instance->tmp_string);
    for
        M_EACH(item, instance->history->data, SubGhzHistoryItemArray_t) {
            subghz_history_item_free(item);
        }
    SubGhzHistoryItemArray_clear(instance->history->data);
    free(instance->history);
    furi_record_close(RECORD_RPC);
    free(instance);
}

uint32_t subghz_history_get_hash_data(SubGhzHistory* instance, uint16_t idx) {
    furi_assert(instance);
    SubGhzHistoryItem* item = SubGhzHistoryItemArray_get(instance->history->data, idx);
    return item->hash_data;
}

bool subghz_history_is_protocol(
    SubGhzHistory* instance,
    uint16_t idx,
    const SubGhzProtocol* protocol) {
    furi_assert(instance);
    SubGhzHistoryItem* item = SubGhzHistoryItemArray_get(instance->history->data, idx);
    return item->protocol_id == subghz_history_protocol_id(protocol);
}

uint16_t subghz_history_get_repeats(SubGhzHistory* instance, uint16_t idx) {
    furi_assert(instance);
    SubGhzHistoryItem* item = SubGhzHistoryItemArray_get(instance->history->data, idx);
    return item->repeats;
}

SubGhzRadioPreset* subghz_history_get_radio_preset(SubGhzHistory* instance, uint16_t idx) {
    furi_assert(instance);
    SubGhzHistoryItem* item = SubGhzHistoryItemArray_get(instance->history->data, idx);
    return item->preset;
}

float subghz_history_get_latitude(SubGhzHistory* instance, uint16_t idx) {
    furi_assert(instance);
    SubGhzHistoryItem* item = SubGhzHistoryItemArray_get(instance->history->data, idx);
    return item->latitude;
}

float subghz_history_get_longitude(SubGhzHistory* instance, uint16_t idx) {
    furi_assert(instance);
    SubGhzHistoryItem* item = SubGhzHistoryItemArray_get(instance->history->data, idx);
    return item->longitude;
}

void subghz_history_reset(SubGhzHistory* instance) {
    furi_assert(instance);
    furi_string_reset(instance->tmp_string);
    for
        M_EACH(item, instance->history->data, SubGhzHistoryItemArray_t) {
            subghz_history_item_free(item);
        }
    SubGhzHistoryItemArray_reset(instance->history->data);
    instance->last_index_write = 0;
    instance->code_last_hash_data = 0;
}

void subghz_history_delete_item(SubGhzHistory* instance, uint16_t idx) {
    furi_assert(instance);

    if(idx < SubGhzHistoryItemArray_size(instance->history->data)) {
        SubGhzHistoryItem* item = SubGhzHistoryItemArray_get(instance->history->data, idx);
        subghz_history_item_free(item);
        SubGhzHistoryItemArray_remove_v(instance->history->data, idx, idx + 1);
        instance->last_index_write--;
    }
}

uint16_t subghz_history_get_item(SubGhzHistory* instance) {
    furi_assert(instance);
    return instance->last_index_write;
}

uint8_t subghz_history_get_type_protocol(SubGhzHistory* instance, uint16_t idx) {
    furi_assert(instance);
    SubGhzHistoryItem* item = SubGhzHistoryItemArray_get(instance->history->data, idx);
    return item->type;
}

const char* subghz_history_get_protocol_name(SubGhzHistory* instance, uint16_t idx) {
    furi_assert(instance);
    SubGhzHistoryItem* item = SubGhzHistoryItemArray_get(instance->history->data, idx);
    if(!item || !item->flipper_string) {
        FURI_LOG_E(TAG, "Missing Item");
        furi_string_reset(instance->tmp_string);
        return furi_string_get_cstr(instance->tmp_string);
    }
    flipper_format_rewind(item->flipper_string);
    if(!flipper_format_read_string(item->flipper_string, "Protocol", instance->tmp_string)) {
        FURI_LOG_E(TAG, "Missing Protocol");
        furi_string_reset(instance->tmp_string);
    }
    return furi_string_get_cstr(instance->tmp_string);
}

DateTime subghz_history_get_datetime(SubGhzHistory* instance, uint16_t idx) {
    furi_assert(instance);
    SubGhzHistoryItem* item = SubGhzHistoryItemArray_get(instance->history->data, idx);
    if(item) {
        return item->datetime;
    } else {
        return (DateTime){};
    }
}

FlipperFormat* subghz_history_get_raw_data(SubGhzHistory* instance, uint16_t idx) {
    furi_assert(instance);
    SubGhzHistoryItem* item = SubGhzHistoryItemArray_get(instance->history->data, idx);
    if(item->flipper_string) {
        return item->flipper_string;
    } else {
        return NULL;
    }
}
bool subghz_history_get_text_space_left(
    SubGhzHistory* instance,
    FuriString* output,
    bool ignore_full,
    bool show_sats,
    uint8_t sats) {
    furi_assert(instance);
    if(!ignore_full) {
        if(memmgr_get_free_heap() < SUBGHZ_HISTORY_FREE_HEAP) {
            if(output != NULL) furi_string_set(output, "Memory is FULL");
            return true;
        }
        if(instance->last_index_write == SUBGHZ_HISTORY_MAX) {
            if(output != NULL) furi_string_set(output, "History is FULL");
            return true;
        }
    }
    if(output != NULL) {
        if(show_sats) {
            furi_string_printf(output, "%d", sats);
        } else {
            furi_string_printf(output, "%02u", instance->last_index_write);
        }
    }
    return false;
}

uint16_t subghz_history_get_last_index(SubGhzHistory* instance) {
    return instance->last_index_write;
}
void subghz_history_get_text_item_menu(SubGhzHistory* instance, FuriString* output, uint16_t idx) {
    SubGhzHistoryItem* item = SubGhzHistoryItemArray_get(instance->history->data, idx);
    furi_string_set(output, item->item_str);
}

void subghz_history_get_time_item_menu(SubGhzHistory* instance, FuriString* output, uint16_t idx) {
    SubGhzHistoryItem* item = SubGhzHistoryItemArray_get(instance->history->data, idx);
    DateTime* t = &item->datetime;
    furi_string_printf(output, "%u. %.2d:%.2d:%.2d ", idx + 1U, t->hour, t->minute, t->second);
}

bool subghz_history_add_to_history(
    SubGhzHistory* instance,
    void* context,
    SubGhzRadioPreset* preset) {
    furi_assert(instance);
    furi_assert(context);

    SubGhzProtocolDecoderBase* decoder_base = context;
    uint32_t hash_data = subghz_protocol_decoder_base_get_hash_data_long(decoder_base);
    if((instance->code_last_hash_data == hash_data) &&
       ((furi_get_tick() - instance->last_update_timestamp) < 600)) {
        instance->last_update_timestamp = furi_get_tick();
        return false;
    }

    // scripts/subghz_read_check.py reads this
    FURI_LOG_I(TAG, "Received %s", decoder_base->protocol->name);
    if(subghz_history_full(instance)) return false;

    const uint32_t protocol_id = subghz_history_protocol_id(decoder_base->protocol);
    uint16_t repeats = 0;
    SubGhzHistoryItemArray_it_t it;
    SubGhzHistoryItemArray_it_last(it, instance->history->data);
    while(!SubGhzHistoryItemArray_end_p(it)) {
        SubGhzHistoryItem* search = SubGhzHistoryItemArray_ref(it);
        if(search->hash_data == hash_data && search->protocol_id == protocol_id) {
            repeats = search->repeats + 1;
            break;
        }
        SubGhzHistoryItemArray_previous(it);
    }

    instance->code_last_hash_data = hash_data;
    instance->last_update_timestamp = furi_get_tick();

    SubGhzHistoryItem* item = SubGhzHistoryItemArray_push_raw(instance->history->data);
    item->preset = malloc(sizeof(SubGhzRadioPreset));
    item->type = decoder_base->protocol->type;
    // if(decoder_base->protocol->filter & SubGhzProtocolFilter_Weather) {
    //     // Other code uses protocol type to check if signal is usable
    //     // so we can't change the actual protocol type, we fake it here
    //     item->type = SubGhzProtocolWeatherStation;
    // }
    item->preset->frequency = preset->frequency;
    item->preset->name = furi_string_alloc();
    furi_string_set(item->preset->name, preset->name);
    item->preset->data = preset->data;
    item->preset->data_size = preset->data_size;
    furi_hal_rtc_get_datetime(&item->datetime);
    item->hash_data = hash_data;
    item->protocol_id = protocol_id;
    item->repeats = repeats;
    item->latitude = preset->latitude;
    item->longitude = preset->longitude;

    item->item_str = furi_string_alloc();
    item->flipper_string = flipper_format_string_alloc();
    subghz_protocol_decoder_base_serialize(decoder_base, item->flipper_string, preset);

    if(decoder_base->protocol && decoder_base->protocol->decoder &&
       decoder_base->protocol->decoder->get_string_brief) {
        decoder_base->protocol->decoder->get_string_brief(decoder_base, item->item_str);
        instance->last_index_write++;
        return true;
    }

    FuriString* text = furi_string_alloc();

    do {
        if(!flipper_format_rewind(item->flipper_string)) {
            FURI_LOG_E(TAG, "Rewind error");
            break;
        }
        if(!flipper_format_read_string(item->flipper_string, "Protocol", instance->tmp_string)) {
            FURI_LOG_E(TAG, "Missing Protocol");
            break;
        }
        if(!strcmp(furi_string_get_cstr(instance->tmp_string), "KeeLoq")) {
            furi_string_set(instance->tmp_string, "KL ");
            if(!flipper_format_read_string(item->flipper_string, "Manufacture", text)) {
                FURI_LOG_E(TAG, "Missing Protocol");
                break;
            }
            furi_string_cat(instance->tmp_string, text);
        }
        if(!flipper_format_rewind(item->flipper_string)) {
            FURI_LOG_E(TAG, "Rewind error");
            break;
        }
        uint8_t key_data[sizeof(uint64_t)] = {0};
        if(!flipper_format_read_hex(item->flipper_string, "Key", key_data, sizeof(uint64_t))) {
            FURI_LOG_D(TAG, "No Key");
        }
        uint64_t data = 0;
        for(uint8_t i = 0; i < sizeof(uint64_t); i++) {
            data = (data << 8) | key_data[i];
        }
        subghz_receiver_row_format_item(
            item->item_str, furi_string_get_cstr(instance->tmp_string), data);

    } while(false);

    furi_string_free(text);
    instance->last_index_write++;
    return true;
}

void subghz_history_remove_duplicates(SubGhzHistory* instance) {
    furi_assert(instance);

    size_t count = SubGhzHistoryItemArray_size(instance->history->data);
    if(count <= 1) return;

    SubGhzHistoryDedupSlot* table = NULL;
    size_t capacity = 16;
    if(count <= (SIZE_MAX / 2)) {
        size_t target = count * 2;
        while(capacity < target && capacity <= (SIZE_MAX / 2)) {
            capacity <<= 1;
        }
        if(capacity >= target && capacity <= (SIZE_MAX / sizeof(SubGhzHistoryDedupSlot))) {
            size_t table_bytes = capacity * sizeof(SubGhzHistoryDedupSlot);
            size_t free_heap = memmgr_get_free_heap();
            if(free_heap > SUBGHZ_HISTORY_FREE_HEAP &&
               (free_heap - SUBGHZ_HISTORY_FREE_HEAP) >= table_bytes &&
               // A failed allocation crashes, so one free block must hold the whole table
               memmgr_heap_get_max_free_block() >= table_bytes + 64U) {
                table = calloc(capacity, sizeof(SubGhzHistoryDedupSlot));
            }
        }
    }

    if(table != NULL) {
        size_t mask = capacity - 1;
        for(size_t idx = count; idx > 0; idx--) {
            SubGhzHistoryItem* item = SubGhzHistoryItemArray_get(instance->history->data, idx - 1);
            size_t slot = subghz_history_dedup_hash(item->hash_data, item->protocol_id) & mask;
            bool seen = false;
            while(table[slot].occupied) {
                if(table[slot].hash_data == item->hash_data &&
                   table[slot].protocol_id == item->protocol_id) {
                    seen = true;
                    break;
                }
                slot = (slot + 1) & mask;
            }
            if(seen) {
                subghz_history_item_free(item);
            } else {
                table[slot].hash_data = item->hash_data;
                table[slot].protocol_id = item->protocol_id;
                table[slot].occupied = true;
            }
        }
        free(table);
    } else {
        // Low-heap fallback: zero-allocation in-place O(N^2) mark-and-free scan
        for(size_t i_rev = count; i_rev > 0; i_rev--) {
            size_t i = i_rev - 1;
            SubGhzHistoryItem* item_i = SubGhzHistoryItemArray_get(instance->history->data, i);
            if(item_i->item_str == NULL) continue;

            for(size_t j_rev = i; j_rev > 0; j_rev--) {
                size_t j = j_rev - 1;
                SubGhzHistoryItem* item_j = SubGhzHistoryItemArray_get(instance->history->data, j);
                if(item_j->item_str == NULL) continue;

                if(item_j->hash_data == item_i->hash_data &&
                   item_j->protocol_id == item_i->protocol_id) {
                    subghz_history_item_free(item_j);
                }
            }
        }
    }

    size_t write_idx = 0;
    for(size_t read_idx = 0; read_idx < count; read_idx++) {
        SubGhzHistoryItem* src = SubGhzHistoryItemArray_get(instance->history->data, read_idx);
        if(src->item_str != NULL) {
            if(write_idx != read_idx) {
                SubGhzHistoryItem* dst =
                    SubGhzHistoryItemArray_get(instance->history->data, write_idx);
                *dst = *src;
            }
            write_idx++;
        }
    }

    if(write_idx < count) {
        SubGhzHistoryItemArray_remove_v(instance->history->data, write_idx, count);
    }
    instance->last_index_write = write_idx;
}

bool subghz_history_full(SubGhzHistory* instance) {
    if(memmgr_get_free_heap() < SUBGHZ_HISTORY_FREE_HEAP) return true;
    if(instance->last_index_write >= SUBGHZ_HISTORY_MAX) return true;
    return false;
}
