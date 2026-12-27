/* SPDX-License-Identifier: GPL-3.0-or-later */
MEMORY
{
  FLASH (rx)  : ORIGIN = 0x00000000, LENGTH = 0x2000
  RAM   (rwx) : ORIGIN = 0x20000000, LENGTH = 0x7FE0
}
ENTRY(boot_reset)
SECTIONS
{
  .text : { KEEP(*(.vectors)) *(.text*) *(.rodata*) . = ALIGN(4); } > FLASH
  .ARM.exidx : { *(.ARM.exidx*) } > FLASH
  .data : { _sdata = .; *(.data*) . = ALIGN(4); _edata = .; } > RAM AT > FLASH
  _ldata = LOADADDR(.data);
  .bss (NOLOAD) : { _sbss = .; *(.bss*) *(COMMON) . = ALIGN(4); _ebss = .; } > RAM
  end = .;
}
