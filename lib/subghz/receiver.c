#include "receiver.h"

#include "registry.h"

#include <m-array.h>

typedef struct {
    SubGhzProtocolEncoderBase* base;
} SubGhzReceiverSlot;

typedef struct {
    SubGhzProtocolDecoderBase* base;
    SubGhzDecoderFeed feed;
} SubGhzReceiverActiveSlot;

ARRAY_DEF(SubGhzReceiverSlotArray, SubGhzReceiverSlot, M_POD_OPLIST); //-V658
#define M_OPL_SubGhzReceiverSlotArray_t() ARRAY_OPLIST(SubGhzReceiverSlotArray, M_POD_OPLIST)

struct SubGhzReceiver {
    SubGhzReceiverSlotArray_t slots;
    SubGhzReceiverActiveSlot* active_slots;
    size_t active_slots_count;
    SubGhzProtocolFlag filter;
    SubGhzProtocolFilter ignore_filter;

    SubGhzReceiverCallback callback;
    void* context;
};

static void subghz_receiver_rebuild_active_slots(SubGhzReceiver* instance) {
    size_t count = 0;

    if(instance->active_slots != NULL) {
        for
            M_EACH(slot, instance->slots, SubGhzReceiverSlotArray_t) {
                const SubGhzProtocol* protocol = slot->base->protocol;
                if((protocol->flag & instance->filter) != 0 &&
                   (protocol->filter & instance->ignore_filter) == 0 &&
                   protocol->decoder != NULL && protocol->decoder->feed != NULL) {
                    instance->active_slots[count].base = (SubGhzProtocolDecoderBase*)slot->base;
                    instance->active_slots[count].feed = protocol->decoder->feed;
                    count++;
                }
            }
    }

    instance->active_slots_count = count;
}

SubGhzReceiver* subghz_receiver_alloc_init(SubGhzEnvironment* environment) {
    SubGhzReceiver* instance = malloc(sizeof(SubGhzReceiver));
    SubGhzReceiverSlotArray_init(instance->slots);
    const SubGhzProtocolRegistry* protocol_registry_items =
        subghz_environment_get_protocol_registry(environment);

    for(size_t i = 0; i < subghz_protocol_registry_count(protocol_registry_items); ++i) {
        const SubGhzProtocol* protocol =
            subghz_protocol_registry_get_by_index(protocol_registry_items, i);

        if(protocol->decoder && protocol->decoder->alloc) {
            SubGhzReceiverSlot* slot = SubGhzReceiverSlotArray_push_new(instance->slots);
            slot->base = protocol->decoder->alloc(environment);
        }
    }

    const size_t slot_count = SubGhzReceiverSlotArray_size(instance->slots);
    if(slot_count > 0) {
        instance->active_slots = malloc(slot_count * sizeof(SubGhzReceiverActiveSlot));
    } else {
        instance->active_slots = NULL;
    }
    instance->active_slots_count = 0;
    instance->filter = 0;
    instance->ignore_filter = 0;
    subghz_receiver_rebuild_active_slots(instance);

    instance->callback = NULL;
    instance->context = NULL;
    return instance;
}

void subghz_receiver_free(SubGhzReceiver* instance) {
    furi_check(instance);

    instance->callback = NULL;
    instance->context = NULL;

    free(instance->active_slots);
    instance->active_slots = NULL;
    instance->active_slots_count = 0;

    // Release allocated slots
    for
        M_EACH(slot, instance->slots, SubGhzReceiverSlotArray_t) {
            slot->base->protocol->decoder->free(slot->base);
            slot->base = NULL;
        }
    SubGhzReceiverSlotArray_clear(instance->slots);

    free(instance);
}

void subghz_receiver_decode(SubGhzReceiver* instance, bool level, uint32_t duration) {
    furi_check(instance);
    furi_check(instance->slots);

    SubGhzReceiverActiveSlot* const active_slots = instance->active_slots;
    const size_t active_slots_count = instance->active_slots_count;

    for(size_t i = 0; i < active_slots_count; ++i) {
        active_slots[i].feed(active_slots[i].base, level, duration);
    }
}

void subghz_receiver_reset(SubGhzReceiver* instance) {
    furi_check(instance);
    furi_check(instance->slots);

    for
        M_EACH(slot, instance->slots, SubGhzReceiverSlotArray_t) {
            slot->base->protocol->decoder->reset(slot->base);
        }
}

static void subghz_receiver_rx_callback(SubGhzProtocolDecoderBase* decoder_base, void* context) {
    SubGhzReceiver* instance = context;
    if(instance->callback) {
        instance->callback(instance, decoder_base, instance->context);
    }
}

void subghz_receiver_set_rx_callback(
    SubGhzReceiver* instance,
    SubGhzReceiverCallback callback,
    void* context) {
    furi_check(instance);

    for
        M_EACH(slot, instance->slots, SubGhzReceiverSlotArray_t) {
            subghz_protocol_decoder_base_set_decoder_callback(
                (SubGhzProtocolDecoderBase*)slot->base, subghz_receiver_rx_callback, instance);
        }

    instance->callback = callback;
    instance->context = context;
}

void subghz_receiver_set_filter(SubGhzReceiver* instance, SubGhzProtocolFlag filter) {
    furi_check(instance);
    instance->filter = filter;
    subghz_receiver_rebuild_active_slots(instance);
}

void subghz_receiver_set_ignore_filter(
    SubGhzReceiver* instance,
    SubGhzProtocolFilter ignore_filter) {
    furi_assert(instance);
    instance->ignore_filter = ignore_filter;
    subghz_receiver_rebuild_active_slots(instance);
}

SubGhzProtocolDecoderBase* subghz_receiver_search_decoder_base_by_name(
    SubGhzReceiver* instance,
    const char* decoder_name) {
    furi_check(instance);

    SubGhzProtocolDecoderBase* result = NULL;

    for
        M_EACH(slot, instance->slots, SubGhzReceiverSlotArray_t) {
            if(strcmp(slot->base->protocol->name, decoder_name) == 0) {
                result = (SubGhzProtocolDecoderBase*)slot->base;
                break;
            }
        }
    return result;
}
