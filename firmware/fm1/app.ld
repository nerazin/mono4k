/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Leo Kuroshita (@kurogedelic), Hügelton Instruments */
/* Felucca memory map.
 * XIP holds code and constants. The app enters at 0x02000120.
 * LOW holds initialised-on-use buffers. The last 512 bytes before .data
 * stay clear for the debug status word in crt0.S.
 * HOT occupies the space between the worker stacks and the first stack guard.
 * One PC window covers the flash driver, worker loop and audio routines.
 * RAM  : .data/.bss (96 KiB)
 * POOL : big zero-initialised buffers (FX lines, canvases), section .pool
 * STACKS with 256-byte guard bands; NOINIT survives resets and UBOOT entry.
 * 0x01C7FD50.. is reserved: boot_info, boot-state mailbox, vector table. */
MEMORY
{
    XIP    (rx)  : ORIGIN = 0x02000120, LENGTH = 0x8DFBC
    LOW    (rw)  : ORIGIN = 0x01C00000, LENGTH = 0x7E00
    RAM    (rwx) : ORIGIN = 0x01C08000, LENGTH = 96K
    POOL   (rw)  : ORIGIN = 0x01C20000, LENGTH = 0x50F00
    HOT    (rwx) : ORIGIN = 0x01C70F00, LENGTH = 0x3100
    NOINIT (rw)  : ORIGIN = 0x01C7C000, LENGTH = 0x3D50
}
SECTIONS
{
    /* Select these functions before the .text wildcard. The startup copy
       loads both ranges from the flash image immediately after .text. */
    .ram_text : AT(_etext) {
        _rt_start = .; KEEP(*(.ram_text*)) . = ALIGN(4);
        _dsp_start = .;     /* only the code above can run while flash is busy */
        *(.text.m4k_pairs .text.m_cpy .text.mulu_hi .text.mul2_q15 .text.mul_sh .text.dot_x4
          .text.mm_mpy .text.mm_mpysu .text.mm_mac2 .text.mm_ch_read .text.mm_ch_mix .text.mm_curve
          .text.mm_pair .text.mm_resonator .text.mm_channel .text.mm_filter
          .text.m2k_render .text.par_channel .text.par_ready .text.par_publish .text.par_end)
        . = ALIGN(4); _rt_end = .;
    } > HOT
    .text : { KEEP(*(.text.crt0)) *(.text*) *(.rodata*) . = ALIGN(4); _etext = .; } > XIP
    _rt_load = LOADADDR(.ram_text);
    /* Scratch below debug RAM and above the retained boot records. These buffers are explicitly
       reset by the engine before use. The region bounds include the worker stacks and boot guard. */
    .low_buf (NOLOAD) : { *(.low_buf) _low_buf_end = .; } > LOW
    .data : AT(_etext + SIZEOF(.ram_text)) { . = ALIGN(4); _data_start = .; *(.data*) *(.sdata*) . = ALIGN(4); _data_end = .; } > RAM
    _data_load = LOADADDR(.data);
    .bss (NOLOAD) : { _bss_start = .; *(.bss*) *(.sbss*) *(COMMON) . = ALIGN(4); _bss_end = .; } > RAM
    .pool (NOLOAD) : { _pool_start = .; *(.pool*) . = ALIGN(4); _pool_end = .; } > POOL
    .cpu1_stacks (NOLOAD) : {                 /* dual-core: CPU1's 4 KiB user + 4 KiB supervisor stacks */
        . = ALIGN(32); _cpu1_stacks_lo = .;
        KEEP(*(.cpu1_stacks))
        . = ALIGN(32); _cpu1_stacks_hi = .;
    } > POOL
    _cpu1_ustack_top = _cpu1_stacks_lo + 4096;
    _cpu1_sstack_top = _cpu1_stacks_lo + 8192;
    .noinit (NOLOAD) : { *(.noinit*) } > NOINIT
    .high_buf (NOLOAD) : { *(.high_buf) _high_buf_end = .; } > NOINIT
    _guard0 = 0x01C74000; _ustack_lo = 0x01C74100; _ustack_top = 0x01C7A000;
    _guard1 = 0x01C7A000; _sstack_lo = 0x01C7A100; _sstack_top = 0x01C7C000;
    /DISCARD/ : { *(.comment) *(.note*) }
}
