#pragma once

#include "generic.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Serialize 128-bit data SubGhzBlockGeneric ("Key" and "Data").
 * @param instance Pointer to a SubGhzBlockGeneric instance
 * @param flipper_format Pointer to a FlipperFormat instance
 * @param preset The modulation on which the signal was received, SubGhzRadioPreset
 * @return Status Error
 */
SubGhzProtocolStatus subghz_block_generic_serialize_128(
    SubGhzBlockGeneric* instance,
    FlipperFormat* flipper_format,
    SubGhzRadioPreset* preset);

/**
 * Rewind FlipperFormat and deserialize the 64-bit "Data" field into SubGhzBlockGeneric.data_2.
 * @param instance Pointer to a SubGhzBlockGeneric instance
 * @param flipper_format Pointer to a FlipperFormat instance
 * @return Status Error
 */
SubGhzProtocolStatus subghz_block_generic_deserialize_data_2(
    SubGhzBlockGeneric* instance,
    FlipperFormat* flipper_format);

/**
 * Deserialize 128-bit data SubGhzBlockGeneric ("Key" and "Data") and verify bit count.
 * @param instance Pointer to a SubGhzBlockGeneric instance
 * @param flipper_format Pointer to a FlipperFormat instance
 * @param count_bit Count bit protocol
 * @return Status Error
 */
SubGhzProtocolStatus subghz_block_generic_deserialize_128_check_count_bit(
    SubGhzBlockGeneric* instance,
    FlipperFormat* flipper_format,
    uint16_t count_bit);

/**
 * Rewind FlipperFormat and update both 64-bit "Key" and "Data" hex fields from SubGhzBlockGeneric.
 * @param instance Pointer to a SubGhzBlockGeneric instance
 * @param flipper_format Pointer to a FlipperFormat instance
 * @return Status Error
 */
SubGhzProtocolStatus subghz_block_generic_update_128(
    const SubGhzBlockGeneric* instance,
    FlipperFormat* flipper_format);

#ifdef __cplusplus
}
#endif
