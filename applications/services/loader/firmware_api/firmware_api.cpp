#include "firmware_api.h"

#include <flipper_application/api_hashtable/api_hashtable.h>
#include <flipper_application/api_hashtable/compilesort.hpp>
#include <flipper_application/module_slots/module_slot_i.h>

/* Generated table */
#include <firmware_api_table.h>

#include <furi_hal_info.h>

static_assert(!has_hash_collisions(elf_api_table), "Detected API method hash collision!");

static bool
    firmware_api_resolver(const ElfApiInterface* interface, uint32_t hash, Elf32_Addr* address) {
    Elf32_Addr resolved = 0;
    if(!elf_resolve_from_hashtable(interface, hash, &resolved)) {
        return false;
    }
    if(MODULE_SLOT_IS_MARKER(resolved)) {
        const HashtableApiInterface* ht = static_cast<const HashtableApiInterface*>(interface);
        return module_slot_resolve(
            static_cast<ModuleSlotId>(resolved), hash, address, ht->table_cbegin, ht->table_cend);
    }
    *address = resolved;
    return true;
}

constexpr HashtableApiInterface elf_api_interface{
    {
        .api_version_major = (elf_api_version >> 16),
        .api_version_minor = (elf_api_version & 0xFFFF),
        .resolver_callback = &firmware_api_resolver,
    },
    elf_api_table.cbegin(),
    elf_api_table.cend(),
};
const ElfApiInterface* const firmware_api_interface = &elf_api_interface;

extern "C" void furi_hal_info_get_api_version(uint16_t* major, uint16_t* minor) {
    *major = firmware_api_interface->api_version_major;
    *minor = firmware_api_interface->api_version_minor;
}
