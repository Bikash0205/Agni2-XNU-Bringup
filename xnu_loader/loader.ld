ENTRY(_head)
SECTIONS
{
    . = 0;
    .text.head : { KEEP(*(.text.head)) }
    .text : { *(.text*) }
    .rodata : { *(.rodata*) }
    .data : { *(.data*) }
    . = ALIGN(16);
    _bss_start = .;
    .bss : { *(.bss*) *(COMMON) }
    . = ALIGN(16);
    _bss_end = .;
    . += 0x4000;
    _stack_top = .;
    . = ALIGN(0x1000);
    _end = .;
    /DISCARD/ : {
        *(.ARM.exidx*)
        *(.ARM.attributes*)
        *(.comment*)
        *(.note*)
    }
}
