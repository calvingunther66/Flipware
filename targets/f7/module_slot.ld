/* Libraries that run from a module slot, see documentation/ModuleSlots.md.
 * SLOT_LAYOUT in firmware.scons has the values that are passed in with --defsym. */
MEMORY {
    SLOT (rx) : ORIGIN = __slot_origin__, LENGTH = __slot_length__
}

__slot_ram__ = module_slot_ram + __slot_ram_offset__;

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

    /* Both are in a small block of RAM that the firmware reserves for the slot. The loader
     * copies .data there and clears .bss when the first app starts to use the library. */
    .data __slot_ram__ : AT(__slot_text_end__) {
        *(.data)
        *(.data*)
        *(*_DRIVER_CONTEXT)
        . = ALIGN(8);
    }

    .bss __slot_ram__ + SIZEOF(.data) (NOLOAD) : {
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

    __slot_data_offset__ = __slot_text_end__ - __slot_origin__;
    __slot_data_size__ = SIZEOF(.data);
    __slot_bss_size__ = SIZEOF(.bss);

    /* Otherwise an empty .data is padded, and the header counts bytes that the image lacks */
    ASSERT((__slot_ram__ & 7) == 0, "module_slot_ram must be aligned to 8 bytes")
    ASSERT(SIZEOF(.data) + SIZEOF(.bss) <= 64, "Module slot uses more than MODULE_SLOT_RAM_SIZE")
    ASSERT(__slot_data_offset__ + SIZEOF(.data) <= __slot_length__, "Module slot image is too big")
    ASSERT(SIZEOF(.init_array) == 0, "Module slot must not use static constructors")

    /DISCARD/ : {
        *(.ARM.exidx* .ARM.extab*)
        *(.ARM.attributes)
        *(.comment)
        *(.note.*)
        *(.gnu.lto_*)
    }
}
