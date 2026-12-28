/* Libraries that run from the module slot, see documentation/ModuleSlots.md.
 * Keep SLOT in step with furi_hal_flash_i.h and stm32wb55xx_flash.ld. */
MEMORY {
    SLOT (rx) : ORIGIN = 0x080B7000, LENGTH = 124K
}

SECTIONS {
    .slot_header : {
        . = ALIGN(4);
        KEEP(*(.slot_header))
        KEEP(*(.slot_symtab))
        . = ALIGN(8);
    } >SLOT

    .text : {
        . = ALIGN(4);
        *(.text)
        *(.text*)
        *(.glue_7)
        *(.glue_7t)
        *(.rodata)
        *(.rodata*)
        . = ALIGN(8);
        __slot_text_end__ = .;
    } >SLOT

    /* Both run in a small block of RAM that the firmware reserves for the slot. The loader
     * copies .data there and clears .bss when the first app starts to use the library. */
    .data module_slot_ram : AT(__slot_text_end__) {
        *(.data)
        *(.data*)
        *(*_DRIVER_CONTEXT)
        . = ALIGN(8);
    }

    .bss module_slot_ram + SIZEOF(.data) (NOLOAD) : {
        *(.bss)
        *(.bss*)
        *(COMMON)
        . = ALIGN(4);
    }

    .init_array : {
        *(.preinit_array*)
        *(.init_array*)
        *(.fini_array*)
    } >SLOT

    __slot_size__ = LENGTH(SLOT);
    __slot_ram__ = module_slot_ram;
    __slot_data_offset__ = __slot_text_end__ - ORIGIN(SLOT);
    __slot_data_size__ = SIZEOF(.data);
    __slot_bss_size__ = SIZEOF(.bss);

    ASSERT(SIZEOF(.data) + SIZEOF(.bss) <= 64, "Module slot uses more than MODULE_SLOT_RAM_SIZE")
    ASSERT(__slot_data_offset__ + SIZEOF(.data) <= LENGTH(SLOT), "Module slot image is too big")
    ASSERT(SIZEOF(.init_array) == 0, "Module slot must not use static constructors")

    /DISCARD/ : {
        *(.ARM.exidx* .ARM.extab*)
        *(.ARM.attributes)
        *(.comment)
        *(.note.*)
        *(.gnu.lto_*)
    }
}
