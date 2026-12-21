ENTRY(_start)

SECTIONS
{
    . = 0x1C4400000;

    .text : {
        KEEP(*(.text.boot))
        *(.text .text.*)
    }

    .rodata : ALIGN(16) {
        *(.rodata .rodata.*)
    }

    .data : ALIGN(16) {
        *(.data .data.*)
    }

    __image_load_end = .;
    ASSERT((__image_load_end - 0x1C4400000) <= 0x00300000, "LANTERN.TXT exceeds 3 MiB loader cap!")

    . = ALIGN(128);
    __bss_start = .;
    .bss (NOLOAD) : ALIGN(128) {
        *(.bss .bss.*)
        *(COMMON)
        . = ALIGN(16);
    }
    __bss_end = .;

    ASSERT((__bss_end - 0x1C4400000) <= 0x00400000, "LANTERN.TXT + BSS exceeds 4 MiB slot!")

    /DISCARD/ : {
        *(.comment)
        *(.eh_frame*)
        *(.note*)
        *(.ARM.attributes)
    }
}
