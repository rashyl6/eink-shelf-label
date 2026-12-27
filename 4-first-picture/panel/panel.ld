SECTIONS {
  .vectors 0x20000000 : { KEEP(*(.vectors)) }
  .text 0x20000100 : { *(.text*) *(.rodata*) *(.data*) *(.bss*) *(COMMON) }
  /DISCARD/ : { *(.ARM*) *(.comment*) *(.note*) }
  ASSERT(. < 0x20001000, "program too large")
}
