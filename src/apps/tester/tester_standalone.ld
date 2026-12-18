/* Linker script for ST STM32F405RGTx (1024K flash, 192K RAM) */

/* Define memory regions. */
MEMORY
{
	ROM (rx) : ORIGIN = 0x08000000, LENGTH = 1024K
	RAM (rwx) : ORIGIN = 0x20000000, LENGTH = 128K
	CCMRAM (rw) : ORIGIN = 0x10000000, LENGTH = 64K
}

/* Enforce emmition of the vector table. */
EXTERN (vector_table)

/* Enforce emmition of the version tag. */
EXTERN (version_tag)

/* Define the entry point of the output file. */
ENTRY(reset_handler)

/* Define sections. */
SECTIONS
{
	.text : {
		*(.vectors)	/* Vector table */
		. = ALIGN(1024);
		*(.version)	/* Version tag */
		. = ALIGN(4);
		*(.text*)	/* Program code */
		. = ALIGN(4);
		*(.rodata*)	/* Read-only data */
		. = ALIGN(4);
	} >ROM

	/* C++ Static constructors/destructors, also used for __attribute__
	 * ((constructor)) and the likes */
	.preinit_array : {
		. = ALIGN(4);
		__preinit_array_start = .;
		KEEP (*(.preinit_array))
		__preinit_array_end = .;
	} >ROM
	.init_array : {
		. = ALIGN(4);
		__init_array_start = .;
		KEEP (*(SORT(.init_array.*)))
		KEEP (*(.init_array))
		__init_array_end = .;
	} >ROM
	.fini_array : {
		. = ALIGN(4);
		__fini_array_start = .;
		KEEP (*(.fini_array))
		KEEP (*(SORT(.fini_array.*)))
		__fini_array_end = .;
	} >ROM

	/*
	 * Another section used by C++ stuff, appears when using newlib with
	 * 64bit (long long) printf support
	 */
	.ARM.extab : {
		*(.ARM.extab*)
	} >ROM
	.ARM.exidx : {
		__exidx_start = .;
		*(.ARM.exidx*)
		__exidx_end = .;
	} >ROM

	. = ALIGN(4);
	_etext = .;

	.data : {
		_data = .;
		*(.data*)	/* Read-write initialized data */
		. = ALIGN(4);
		_edata = .;
	} >RAM AT >ROM
	_data_loadaddr = LOADADDR(.data);

	.bss : {
		*(.bss*)	/* Read-write zero initialized data */
		*(COMMON)
		. = ALIGN(4);
		_ebss = .;
	} >RAM

	.ccmram_bss (NOLOAD) : {
		. = ALIGN(4);
		_sccmram_bss = .; 	/* create a global symbol at ccmram_bss start */
		*(.ccmram_bss)
		*(.ccmram_bss*)
		. = ALIGN(4);
		_eccmram_bss = .;   /* create a global symbol at ccmram_bss end */
	} >CCMRAM

	/*
	 * The .eh_frame section appears to be used for C++ exception handling.
	 * You may need to fix this if you're using C++.
	 */
	/DISCARD/ : { *(.eh_frame) }

	/*
	 * Heap (malloc / new): the rest of CCM RAM after .ccmram_bss. It used to start at an unchecked "end = ." after
	 * .ccmram_bss and grow without any limit, so when .ccmram_bss grew the heap silently ran past the end of CCM
	 * (bus fault). Now _heap_start.._heap_end is the rest of CCM RAM, _sbrk() (os/board.cpp) never goes
	 * past _heap_end, and the build fails if less than HEAP_MIN_SIZE is left.
	 */
	_heap_start = ALIGN(_eccmram_bss, 8);
	_heap_end = ORIGIN(CCMRAM) + LENGTH(CCMRAM);
	end = _heap_start;
}

PROVIDE(_stack = ORIGIN(RAM) + LENGTH(RAM));

/* the heap needs about 10 KB at runtime (settings, lookup tables, temporary copies in the UI) */
HEAP_MIN_SIZE = 13K;
ASSERT(_heap_end - _heap_start >= HEAP_MIN_SIZE, "CCM RAM: not enough left for the heap (HEAP_MIN_SIZE)")

/* main RAM after .bss is the interrupt / startup stack (MSP); main() needs about 1.4 KB, interrupts much less */
MSP_MIN_SIZE = 3K;
ASSERT(_stack - _ebss >= MSP_MIN_SIZE, "RAM: not enough left for the interrupt stack (MSP_MIN_SIZE)")
