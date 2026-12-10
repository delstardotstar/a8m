OUTPUT_ARCH(arm)
ENTRY(_start)

MEMORY
{
    DDR (rwx) : ORIGIN = 0x80000000, LENGTH = 512M
}

SECTIONS
{
    .text : {
        KEEP(*(.vectors))
        KEEP(*(.fwversion))
        *(.text*)
        *(.rodata*)
        . = ALIGN(4);
        __text_end = .;
    } > DDR
    .data : { *(.data*) . = ALIGN(4); } > DDR
    /* Nothing runs static constructors (start.S): C++ must not need any. */
    .init_array : { *(.init_array*) *(.ctors*) } > DDR
    ASSERT(SIZEOF(.init_array) == 0, "static constructors in the image")
    /* Image check block, last in the image, sized to what precedes it:
     * a CRC-32 per 512-byte sector, a copy of sector 0, then a 16-byte
     * trailer (magic, sectors, block bytes, CRC-32 of everything before
     * that word). tools/mkapp.py fills in all but the trailer's constants.
     * The last 16908 bytes are the layout 2026.4.0's Load Software looks for
     * ("AMCK" at length - 16908, total CRC last): magic, zeros, sector 0
     * copy, trailer. */
    .imagecheck : {
        . = ALIGN(4);
        __ic_table = .;
        __ic_sectors = ABSOLUTE((__ic_table - ORIGIN(DDR) + 511) / 512);
        . += __ic_sectors * 4;
        __ic_tail = .;
        LONG(0x4b434d41)
        . = __ic_tail + 16908 - 16 - 512;
        __ic_sector0 = .;
        . += 512;
        __ic_trailer = .;
        LONG(0x31544d41)
        LONG(__ic_sectors)
        LONG(__ic_trailer + 16 - __ic_table)
        LONG(0)
    } > DDR
    __image_end = .;
    .bss (NOLOAD) : {
        __bss_start = .;
        *(.bss*) *(COMMON)
        . = ALIGN(4);
        __bss_end = .;
    } > DDR
    . = ALIGN(16);
    . += 0x10000;
    __irq_stack_top = .;
    . += 0x10000;
    __svc_stack_top = .;
    /* Not zeroed at boot (folder kept-lines arena). */
    .noinit __svc_stack_top (NOLOAD) : { *(.noinit*) }
    /* Sample memory: from here to the DMA region (samples.c). */
    __sample_pool = ALIGN(0x100000);
    /* Uncached DMA buffers (mmu.h DMA_REGION); not in the image. */
    .dma 0x9ff00000 (NOLOAD) : { *(.dma*) }
    /* The debug build maps code and constants read-only through
     * mmu.c L2_TABLES (4 MB); beyond that they'd be silently writable. */
    ASSERT(__text_end <= ORIGIN(DDR) + 0x400000, "code and constants exceed the 4 MB read-only mapping (mmu.c L2_TABLES): shrink the build or extend the mapping")
    ASSERT(__sample_pool < 0x9ff00000 - 0x100000, "image leaves no room for the sample pool below the DMA region")
    /DISCARD/ : { *(.comment) *(.ARM.attributes) *(.ARM.exidx*) *(.ARM.extab*) }
}
