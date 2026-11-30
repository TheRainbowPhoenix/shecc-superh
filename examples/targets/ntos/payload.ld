/* NTOS preferred image base and PE-friendly section alignment. */
ENTRY(main)
SECTIONS
{
  . = 0x00400200;
  .text : ALIGN(0x200) { *(.text*) }
  .rodata : ALIGN(0x200) { *(.rodata*) }
  .data : ALIGN(0x200) { *(.data*) *(.got*) }
  .idata : ALIGN(0x200) { *(.idata*) }
  .bss : ALIGN(0x200) { *(.bss*) *(COMMON) }
  /DISCARD/ : { *(.comment) *(.note*) *(.eh_frame*) }
}
