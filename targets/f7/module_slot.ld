MEMORY {
    SLOT (rx) : ORIGIN = 0x080CE000, LENGTH = 36K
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
        . = ALIGN(4);
    } >SLOT

    .data : {
        *(.data)
        *(.data*)
        *(*_DRIVER_CONTEXT)
    } >SLOT

    .bss (NOLOAD) : {
        *(.bss)
        *(.bss*)
        *(COMMON)
    } >SLOT

    .init_array : {
        *(.preinit_array*)
        *(.init_array*)
        *(.fini_array*)
    } >SLOT

    ASSERT(SIZEOF(.data) == 0, "Module slot must have 0 bytes of .data")
    ASSERT(SIZEOF(.bss) == 0, "Module slot must have 0 bytes of .bss")
    ASSERT(SIZEOF(.init_array) == 0, "Module slot must not use static constructors")

    /DISCARD/ : {
        *(.ARM.exidx* .ARM.extab*)
        *(.ARM.attributes)
        *(.comment)
        *(.note.*)
        *(.gnu.lto_*)
    }
}
