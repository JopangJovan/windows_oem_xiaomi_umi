/* same shape as Qualcomm's DSP libraries: one RX and one RW segment, file offset = address, page aligned */
PHDRS { text PT_LOAD FILEHDR PHDRS FLAGS(5); data PT_LOAD FLAGS(6); dynamic PT_DYNAMIC FLAGS(6); }
SECTIONS {
  . = SIZEOF_HEADERS;
  .dynsym : { *(.dynsym) } :text  .dynstr : { *(.dynstr) } :text  .hash : { *(.hash) } :text
  .rela.dyn : { *(.rela.dyn) } :text  .rela.plt : { *(.rela.plt) } :text
  .plt : ALIGN(16) { *(.plt) } :text  .text : ALIGN(16) { *(.text .text.*) } :text  .rodata : ALIGN(16) { *(.rodata .rodata.*) } :text
  . = ALIGN(0x1000);
  .dynamic : { *(.dynamic) } :data :dynamic
  .data : { *(.data .data.*) } :data  .got : { *(.got) } :data  .got.plt : { *(.got.plt) } :data  .bss : { *(.bss .bss.* COMMON) } :data
}
