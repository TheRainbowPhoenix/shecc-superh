/* Deterministic SH4A-NOFPU freestanding entry for RuK CPU benchmarking.
 * Load at the same EX-word RAM region that the compiled EDL uses.
 */
ENTRY(_main)
SECTIONS
{
  . = 0x8c700000;
  .text : ALIGN(4) { *(.text .text.*) }
  .rodata : ALIGN(4) { *(.rodata .rodata.*) }
  .data : ALIGN(4) { *(.data .data.*) }
  .bss (NOLOAD) : ALIGN(4) { *(.bss .bss.*) *(COMMON) }
  /DISCARD/ : { *(.comment) *(.note*) *(.eh_frame*) }
}
