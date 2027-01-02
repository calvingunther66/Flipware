#include <flipper_application/api_hashtable/api_hashtable.h>
#include <flipper_application/api_hashtable/compilesort.hpp>
#include <flipper_application/module_slots/module_slot_i.h>
#include <loader/firmware_api/firmware_api.h>

#include "unit_test_api_table_i.h"

static_assert(!has_hash_collisions(unit_tests_api_table), "Detected API method hash collision!");

static bool
    unit_tests_api_resolver(const ElfApiInterface* interface, uint32_t hash, Elf32_Addr* address) {
    if(!elf_resolve_from_hashtable(interface, hash, address)) return false;
    if(!MODULE_SLOT_IS_MARKER(*address)) return true;
    const HashtableApiInterface* firmware =
        static_cast<const HashtableApiInterface*>(firmware_api_interface);
    return module_slot_resolve(
        static_cast<ModuleSlotId>(*address),
        hash,
        address,
        firmware->table_cbegin,
        firmware->table_cend);
}

constexpr HashtableApiInterface unit_tests_hashtable_api_interface{
    {
        .api_version_major = 0,
        .api_version_minor = 0,
        .resolver_callback = &unit_tests_api_resolver,
    },
    unit_tests_api_table.cbegin(),
    unit_tests_api_table.cend(),
};

extern "C" const ElfApiInterface* const unit_tests_api_interface =
    &unit_tests_hashtable_api_interface;
